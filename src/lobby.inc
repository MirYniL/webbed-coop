#include "steam_friends.inc"
static void clipboard_copy(const char *s)
{
    if (!s[0] || !OpenClipboard(NULL))
        return;
    size_t n = strlen(s) + 1;
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, n);
    if (h)
    {
        char *d = GlobalLock(h);
        if (d)
        {
            memcpy(d, s, n);
            GlobalUnlock(h);
            EmptyClipboard();
            if (!SetClipboardData(CF_TEXT, h))
                GlobalFree(h);
        }
        else
            GlobalFree(h);
    }
    CloseClipboard();
}
static int tcp_address_char(int c)
{
    return c > 0 && c < 128 && (isxdigit(c) || c == '.' || c == ':' || c == '[' || c == ']');
}
static int invite_key_char(int c)
{
    return c > 0 && c < 128 && (isalnum(c) || c == '-' || c == '_');
}
static int valid_invite(const char *code)
{
    if (strncmp(code, "WBT1/", 5))
        return valid_steam_invite(code);
    const char *endpoint = code + 5, *end = endpoint;
    while (tcp_address_char((unsigned char)*end))
        end++;
    if (end == endpoint || *end != '/' || strlen(end + 1) != 22)
        return 0;
    for (const char *key = end + 1; *key; key++)
        if (!invite_key_char((unsigned char)*key))
            return 0;
    return 1;
}
/* Chat messages can contain either kind of invite, followed by punctuation. */
static int clipboard_invite(void)
{
    if (!OpenClipboard(NULL))
        return 0;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *s = h ? GlobalLock(h) : NULL;
    int good = 0;
    if (s)
    {
        for (const wchar_t *at = s; *at && !good; at++)
        {
            int tcp = !wcsncmp(at, L"WBT1/", 5);
            if (!tcp && wcsncmp(at, L"WB3/", 4))
                continue;
            char code[192];
            size_t n = tcp ? 5 : 4;
            memcpy(code, tcp ? "WBT1/" : "WB3/", n);
            if (tcp)
            {
                while (n < sizeof(code) - 1 && tcp_address_char(at[n]))
                {
                    code[n] = (char)at[n];
                    n++;
                }
            }
            while (n < sizeof(code) - 1 && (invite_key_char(at[n]) || at[n] == L'/'))
            {
                code[n] = (char)at[n];
                n++;
            }
            code[n] = 0;
            if (valid_invite(code))
            {
                snprintf(bus->invite, sizeof(bus->invite), "%s", code);
                good = 1;
            }
        }
        GlobalUnlock(h);
    }
    CloseClipboard();
    return good;
}
static int clipboard_tcp_address(void)
{
    if (!OpenClipboard(NULL))
        return 0;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *s = h ? GlobalLock(h) : NULL;
    int good = 0;
    if (s)
    {
        while (iswspace(*s))
            s++;
        char address[64];
        size_t n = 0;
        while (n < sizeof(address) - 1 && tcp_address_char(s[n]))
        {
            address[n] = (char)s[n];
            n++;
        }
        s += n;
        while (iswspace(*s))
            s++;
        if (n && !*s)
        {
            address[n] = 0;
            snprintf(bus->invite, sizeof(bus->invite), "%s", address);
            good = 1;
        }
        GlobalUnlock(h);
    }
    CloseClipboard();
    return good;
}
static int russian(void *self);
#define T(ru, en) (russian(io) ? (ru) : (en))
static void start_link(int role, int tcp_host)
{
    if (helper || bus->role)
        return;
    if (role == GUEST && !valid_invite(bus->invite))
    {
        snprintf(bus->status_text, 192, "%s", T("Скопируйте приглашение друга", "Copy your friend's invite first"));
        return;
    }
    if (role == HOST && !player)
    {
        snprintf(bus->status_text, 192, "%s", T("Сначала загрузите сохранение", "Load a save first"));
        return;
    }
    /* The network helper runs on the signed CPython runtime the installer put in WebbedCoop\. */
    wchar_t exe[MAX_PATH], cmd[3 * MAX_PATH];
    swprintf(exe, MAX_PATH, L"%ls\\WebbedCoop\\pythonw.exe", runtimeDir);
    swprintf(cmd, 3 * MAX_PATH, L"\"%ls\" \"%ls\\WebbedCoop\\app\\coop.py\" --link %lu%ls%ls", exe, runtimeDir,
             GetCurrentProcessId(), tcp_host ? L" --tcp-host" : L"", russian(io) ? L"" : L" --english");
    STARTUPINFOW si = {.cb = sizeof(si)};
    PROCESS_INFORMATION pi = {0};
    if (role == HOST && !tcp_host)
        bus->invite[0] = 0;
    snprintf(bus->status_text, sizeof(bus->status_text), "%s",
             tcp_host || (role == GUEST && !strncmp(bus->invite, "WBT1/", 5))
                 ? T("Открываю TCP-соединение...", "Opening TCP connection...")
                 : T("Запускается Porthole...", "Starting Porthole..."));
    discoveryStarted = 0;
    bus->role = role;
    bus->status = CONNECTING;
    bus->disconnect = 0;
    if (!CreateProcessW(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, runtimeDir, &si, &pi))
    {
        bus->role = 0;
        bus->status = FAILED;
        snprintf(bus->status_text, 192, "%s", T("Не удалось открыть сетевой модуль", "Could not start the network helper"));
        return;
    }
    helper = pi.hProcess;
    CloseHandle(pi.hThread);
    if (role == GUEST)
        guestSlotPending = 1;
}
/* Looks for a Steam friend whose game advertises an open world (rich presence). */
static void coop_find(void)
{
    if (bus->role || discoveryStarted)
        return;
    char found[192];
    find_friend_world(found, 1);
    discoveryStarted = GetTickCount();
    snprintf(bus->status_text, 192, "%s", T("Ищу открытый мир у друзей в Steam...", "Looking for an open world among Steam friends..."));
}
static void menu_input(void *self)
{
    if (helper && WaitForSingleObject(helper, 0) == WAIT_OBJECT_0)
    {
        CloseHandle(helper);
        helper = NULL;
        bus->role = 0;
        bus->status = IDLE;
        guestSlotPending = 0;
        if (guestSlot)
        {
            /* Restart into the player's own menu before the guest world can save to the solo slot. */
            guestSlot = 0;
            drop(&originalSlot);
            FN0(self, game_restart);
        }
    }
    steam_setup();
    announce_world();
    if (!bus->role && pendingSteamInvite[0])
    {
        snprintf(bus->invite, sizeof(bus->invite), "%s", pendingSteamInvite);
        pendingSteamInvite[0] = 0;
        discoveryStarted = 0;
        start_link(GUEST, 0);
    }
    if (discoveryStarted && GetTickCount() - discoveryStarted > 1600 && !bus->role)
    {
        char found[192] = {0};
        int count = find_friend_world(found, 0);
        if (count == 1)
        {
            snprintf(bus->invite, sizeof(bus->invite), "%s", found);
            start_link(GUEST, 0);
        }
        else
            snprintf(bus->status_text, 192, "%s",
                     count > 1 ? T("Мир открыли несколько друзей · скопируйте приглашение нужного",
                                   "Several friends are hosting · copy the invite you want")
                               : T("У друзей в Steam нет открытого мира · войдите по приглашению",
                                   "No open world among Steam friends · join with an invite"));
        discoveryStarted = 0;
    }
}
