"""Entry point the game starts: WebbedCoop\\pythonw.exe WebbedCoop\\app\\coop.py --link <pid>."""

import asyncio
import sys

from link import link

if __name__ == "__main__":
    if len(sys.argv) >= 3 and sys.argv[1] == "--link":
        flags = sys.argv[3:]
        asyncio.run(link(int(sys.argv[2]), tcp_host="--tcp-host" in flags, english="--english" in flags))
