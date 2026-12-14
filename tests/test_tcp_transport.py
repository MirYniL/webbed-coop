import asyncio
import io
import mmap
import os
import socket
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from helper import link


class Game:
    def __init__(self, path, host, text):
        self.profile = path / "default"
        self.profile.mkdir(parents=True)
        self.patch = path / "patch"
        self.mem = mmap.mmap(-1, link.HEAD.size)
        self.worldmem = io.BytesIO()
        self.tiesmem = io.BytesIO()
        self.cutsmem = io.BytesIO()
        self.words = {1: int(host) or 2, 2: 0, 5: 0}
        self.world = {
            "current_room": "start",
            "room_maps": {"start": {"example": 1}},
            "collectables_found": [0, 0, 0, 0],
        }
        self.loaded = None
        self.exports = 0
        link.setstr(self.mem, 36, 192, text)

    def word(self, n):
        return self.words[n]

    def status(self, value, message):
        self.words[2] = value

    async def snapshot(self):
        self.exports += 1
        return self.world

    async def load(self, world):
        self.loaded = world


class DirectTransportTests(unittest.IsolatedAsyncioTestCase):
    def test_numeric_endpoint(self):
        for text, address, port in (
            ("100.64.13.4", "100.64.13.4", 37942),
            ("192.168.10.11:40000", "192.168.10.11", 40000),
            ("fd7a:115c:a1e0::1", "fd7a:115c:a1e0::1", 37942),
            ("[::1]:40000", "::1", 40000),
        ):
            with self.subTest(text=text):
                result, actual_port = link.tcp_endpoint(text)
                self.assertEqual((str(result), actual_port), (address, port))
        invalid = (
            "0.0.0.0", "::", "[::ffff:0.0.0.0]", "224.0.0.1", "localhost",
            "127.0.0.1:0", "127.0.0.1:65536",
        )
        for text in invalid:
            with self.subTest(text=text), self.assertRaises(ValueError):
                link.tcp_endpoint(text)

    async def test_host_snapshot_reconnect_and_listener_cleanup(self):
        with tempfile.TemporaryDirectory() as temp, socket.socket() as reserve:
            reserve.bind(("127.0.0.1", 0))
            port = reserve.getsockname()[1]
            reserve.close()
            root = Path(temp)
            host = Game(root / "host", True, f"127.0.0.1:{port}")
            pid = os.getpid()

            async def play_until_disconnect(play):
                play.g.status(3, "Connected")
                while not play.g.word(5):
                    # The other end closing its socket raises IncompleteReadError.
                    try:
                        await asyncio.wait_for(play.w.recv(), 0.05)
                    except TimeoutError:
                        pass

            async def wait_status(game, value):
                async with asyncio.timeout(5):
                    while game.word(2) != value:
                        await asyncio.sleep(0.01)

            tasks = []
            try:
                with (
                    patch.object(link, "Game", return_value=host),
                    patch.object(link, "need_porthole") as porthole,
                    patch.object(link.Play, "run", play_until_disconnect),
                ):
                    tasks.append(asyncio.create_task(link.link(pid, tcp_host=True)))
                    await wait_status(host, 1)
                    invite = link.getstr(host.mem, 36, 192)
                    self.assertTrue(invite.startswith(f"WBT1/127.0.0.1:{port}/"))
                    reader, writer = await asyncio.open_connection("127.0.0.1", port)
                    try:
                        hello = await asyncio.wait_for(reader.readexactly(28), 5)
                        self.assertEqual(hello[:4], b"WB04")
                        writer.write(bytes(32))
                        await writer.drain()
                        self.assertEqual(await asyncio.wait_for(reader.read(), 5), b"")
                        self.assertEqual(host.exports, 0)
                    finally:
                        writer.close()
                        await writer.wait_closed()

                    for index in range(2):
                        guest = Game(root / f"guest-{index}", False, invite)
                        with patch.object(link, "Game", return_value=guest):
                            task = asyncio.create_task(link.link(pid))
                            tasks.append(task)
                            await wait_status(guest, 3)
                            await wait_status(host, 3)
                            self.assertEqual(guest.loaded, host.world)
                            guest.words[5] = 1
                            await asyncio.wait_for(task, 5)
                        await wait_status(host, 1)

                    host.words[5] = 1
                    await asyncio.wait_for(tasks[0], 5)
                    porthole.assert_not_called()
                    with self.assertRaises(OSError):
                        await asyncio.open_connection("127.0.0.1", port)
            finally:
                for task in tasks:
                    task.cancel()
                await asyncio.gather(*tasks, return_exceptions=True)
