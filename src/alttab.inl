// Alt+Tab (soucast present.cpp): hlidani popredi okna hry na vlakne oken proxy a tabulka zarizeni pro hacek
// vkCreateSwapchainKHR. Hra na cele obrazovce po ztrate popredi minimalizuje okno a hned prestane kreslit; ovladac
// celoobrazovkovy flip uvolni jen podle okna nejvyssi urovne, proto DXVK bez FG kresli primo do okna hry. Presenter FG
// (gamepresent.inl) svuj swapchain pri minimalizaci nici sam.

struct AtDev {
    VkDevice dev;
    PFN_vkCreateSwapchainKHR create;
};
AtDev g_atDev[8];
volatile LONG g_atLostTop;  // hra neni v popredi, ale neminimalizovala se (nacitani) a kryje monitor okna v popredi (vlakno oken)
ULONGLONG g_atLostAt;  // hra neni v popredi / minimalizovana od (0 = je v popredi); jen vlakno oken

AtDev* AtDevOf(VkDevice dev) {
    for (AtDev& d : g_atDev)
        if (d.dev == dev) return &d;
    return nullptr;
}
AtDev* AtDevGet(VkDevice dev) {
    if (AtDev* d = AtDevOf(dev)) return d;
    for (AtDev& d : g_atDev)
        if (!d.dev) {
            d.dev = dev;
            return &d;
        }
    return nullptr;
}
// Okno hry pres cely monitor
bool AtCovers() {
    MONITORINFO mi = {sizeof mi};
    RECT cr = {};
    POINT p = {};
    HMONITOR mon = MonitorFromWindow(g_gameWnd, MONITOR_DEFAULTTONULL);
    return mon && GetMonitorInfoW(mon, &mi) && GetClientRect(g_gameWnd, &cr) && ClientToScreen(g_gameWnd, &p) &&
           p.x <= mi.rcMonitor.left && p.y <= mi.rcMonitor.top && p.x + cr.right >= mi.rcMonitor.right &&
           p.y + cr.bottom >= mi.rcMonitor.bottom;
}

// Drzi tento proces vystup monitoru vyhradne? (jadro grafiky; samokontrola)
bool AtOwnsOutput() {
    struct Q {
        HANDLE process;
        UINT source;
        LUID luid;
        UINT owner;
    };
    typedef LONG(WINAPI * Fn)(Q*);
    static Fn s_fn = (Fn)(void*)GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "D3DKMTQueryVidPnExclusiveOwnership");
    Q q = {GetCurrentProcess()};
    return s_fn && s_fn(&q) == 0 && q.owner >= 2;
}

void AtTick() {
    if (!g_gameWnd || !cfg.on) return;
    DWORD fp = 0;
    const HWND fw = GetForegroundWindow();
    if (fw) GetWindowThreadProcessId(fw, &fp);
    const bool icon = IsIconic(g_gameWnd) != FALSE;
    const bool lost = icon || fp != GetCurrentProcessId();
    const ULONGLONG now = GetTickCount64();
    static bool s_icon;
    if (lost != (g_atLostAt != 0) || icon != s_icon)
        Log("alt+tab: okno hry %s%s", lost ? "neni v popredi" : "v popredi", icon ? ", minimalizovane" : "");
    s_icon = icon;
    if (!lost) g_atLostAt = 0;
    else if (!g_atLostAt) g_atLostAt = now;
    // [present] FgModeSwitch (modeswitch.inl): hra mimo popredi / minimalizovana -> rezim monitoru modu zpet (pred
    // posouzenim "hra se neminimalizovala": okno hry pak monitor v puvodnim rezimu nepokryva)
    MsTick(lost, icon, g_atLostAt, now);
    // Pri nacitani se hra po Alt+Tabu neminimalizuje a kresli dal: flip by drzel jeji obraz pres okno v popredi. Po 250 ms
    // presenter i DXVK swapchain znovu bez flipu (mimo popredi = kompozice), po navratu zase s flipem.
    const LONG top = lost && !icon && fw && now - g_atLostAt >= 250 && IsWindowVisible(g_gameWnd) && AtCovers() &&
                     MonitorFromWindow(fw, MONITOR_DEFAULTTONULL) == MonitorFromWindow(g_gameWnd, MONITOR_DEFAULTTONULL);
    if (InterlockedExchange(&g_atLostTop, top) != top && top)
        Log("alt+tab: hra se neminimalizovala - zobrazeni zatim bez flipu");
    // Hra, ktera se po ztrate popredi jinak minimalizuje, zustala nahore (vzacne): minimalizovat ji, jednou za ztratu popredi.
    // Totez po navratu rezimu monitoru modu (hra chce celou obrazovku, jeji okno je nad plochou jine aplikace).
    static bool s_mins, s_forced;
    const bool msTop = lost && !icon && g_msLostRestore && IsWindowVisible(g_gameWnd);
    if (icon) s_mins = true;
    if (!top && !msTop) s_forced = false;
    if (((top && s_mins) || msTop) && !s_forced && now - g_atLostAt >= 700) {
        s_forced = true;
        // bez aktivace jineho okna (jinak Windows obcas aktivuje minimalizovane okno hry, gamethreads.inl Md_ShowWindow)
        ShowWindowAsync(g_gameWnd, g_minNoAct ? SW_SHOWMINNOACTIVE : SW_MINIMIZE);
        Log("alt+tab: hra se ani po 0,7 s neminimalizovala - minimalizuji");
    }
    // Samokontrola: hra > 1 s neni v popredi (minimalizovana) a proces hry dal drzi vystup monitoru / swapchain flip
    if (g_scOn && icon && g_atLostAt && now - g_atLostAt > 1000) {
        static ULONGLONG s_chk;
        static unsigned s_bad;
        if (now - s_chk >= 500) {
            s_chk = now;
            const bool own = AtOwnsOutput();
            const HWND c = g_child;
            const bool vis = c && (GetWindowLongW(c, GWL_STYLE) & WS_VISIBLE);
            s_bad = own || g_gpSc ? s_bad + 1 : 0;
            if (s_bad >= 2)
                ScReport(SC_ALTTAB, "hra je minimalizovana, ale jeji obraz dal drzi vystup monitoru (Alt+Tab) | mimo popredi "
                         "%.1f s, vystup drzi proces hry %s, swapchain presenteru %s, dcerine okno "
                         "DXVK %s, stav %d",
                         (now - g_atLostAt) / 1000.0, own ? "ANO" : "ne", g_gpSc ? "EXISTUJE" : "ne",
                         vis ? "viditelne" : "skryte / zadne", (int)g_state);
        }
    }
}

void CALLBACK AtWinEvent(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) { AtTick(); }
