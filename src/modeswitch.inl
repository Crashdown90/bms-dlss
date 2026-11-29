// Rezim monitoru pro hru na cele obrazovce se zarizenim v okne ([present] FgModeSwitch=1, vychozi; soucast present.cpp,
// v103k44m6).
// S presmerovanim (FG, Present_PrepareCreate) dostane DXVK zarizeni v okne a rezim monitoru nemeni. Hra na cele obrazovce
// v jinem rozliseni nez plocha (1920x1080 na 2560x1440) pak zustala malym oknem uprostred plochy (hra okno vycentruje
// podle plochy, na pocatek monitoru ho jinak posune D3D9 / DXVK pri zmene rezimu): presenter FG pres kompozici DWM,
// vkQueuePresent ~7,5 ms, zobrazi ~87 snimku/s, zbytek preskakuje (2026-11-29, tools/testauto/res). Proto mod rezim
// prepne sam:
//   * zapnuti: CreateDevice / Reset hlavniho zarizeni s Windowed 0 a backbufferem W x H jinym nez rezim monitoru okna
//     hry -> ChangeDisplaySettingsExW s CDS_FULLSCREEN (docasne, bez zapisu do registru) na W x H se stejnou frekvenci
//     jako plocha (neni-li, nejblizsi vyssi, jinak nejvyssi) a okno hry pres cely monitor. Jen kdyz je hra v popredi
//     a neni minimalizovana, jinak az s prvnim snimkem v popredi (MsOnPresent). Rezim W x H neexistuje = nic, jen log.
//   * zpet na puvodni rezim: ztrata popredi / minimalizace (vlakno oken, MsTick z AtTick; hra sama pri ztrate popredi
//     vola ChangeDisplaySettings(NULL, 0) - pak uz jen zaznam), po navratu do popredi prvni Present prepne znovu; Reset
//     do okna nebo do rozliseni plochy; Release zarizeni; zaniknute okno hry; konec procesu (DLL_PROCESS_DETACH)
//     a neosetrena vyjimka (proxy.cpp). Dokumentace CDS_FULLSCREEN rika jen "docasny rezim" a navrat pri konci procesu
//     nezarucuje - proto ho vraci mod sam.
//   * FG zap / vyp za behu na rezim nesaha: zarizeni zustava presmerovane a bez FG DXVK prezentuje primo do okna hry,
//     ktere monitor pokryva (flip). Rezim patri k pozadavku zarizeni, ne ke stavu FG, takze se nezdvoji ani nezasekne.
//   * V rozliseni plochy (W x H = rezim monitoru) se nic nemeni: zadne ChangeDisplaySettings, zadny posun okna.
// Zamek g_msBusy bez cekani v ovladaci pod zamkem jineho vlakna: kdo ho nedostane, zkusi to pri dalsim snimku / tiku.
// Okno hry posouva jen vlakno hry (CreateDevice, Reset, Present; SWP_ASYNCWINDOWPOS, kdyby to bylo jine vlakno).

bool g_msOn = true;             // [present] FgModeSwitch
volatile LONG g_msBusy;         // zamek zmen rezimu (vlakno hry, vlakno oken, konec procesu)
volatile LONG g_msHzDirty;      // vlakno hry: po zmene rezimu hned UpdateFgTarget (frekvence monitoru pro auto cil)
volatile LONG g_msDxKick;       // DxQueuePresent: swapchain DXVK na okne hry po zmene rezimu jednou znovu
// Posledni CreateDevice / Reset hlavniho zarizeni
bool g_msFs;                    // hra chce celou obrazovku (Windowed 0; i s FgModeSwitch=0 - samokontrola SC_FSCOVER)
UINT g_msFsW, g_msFsH;
volatile bool g_msReq;          // pozadavek: rezim monitoru g_msW x g_msH (hra na cele obrazovce v jinem rozliseni)
UINT g_msW, g_msH, g_msGameHz;  // ... a frekvence, kterou chtela hra (jen log; plati frekvence plochy)
wchar_t g_msDev[32];            // monitor okna hry (\\.\DISPLAYn)
IDirect3DDevice9* g_msDevice;   // zarizeni, ke kteremu pozadavek patri (Release -> zpet)
void* g_msTok;                  // CreateDevice: token Present_PrepareCreate s timto pozadavkem (Present_AfterCreate)
// Stav
volatile bool g_msActive;       // rezim modu je nastaven
DEVMODEW g_msOrig;              // puvodni rezim monitoru (plocha) pred prvnim prepnutim
bool g_msOrigOk;
DWORD g_msHz;                   // frekvence nastaveneho rezimu
RECT g_msMonRc;                 // monitor v nastavenem rezimu (souradnice plochy)
unsigned g_msFails, g_msRestFails;  // nepovedena prepnuti / navraty po sobe
unsigned g_msExt;               // rezim zmeneny mimo mod, kdyz byla hra v popredi (za jeden pozadavek)
ULONGLONG g_msRetryAt, g_msRestRetryAt, g_msNextChk, g_msNextPlace;
volatile bool g_msLostRestore;  // rezim vracen kvuli ztrate popredi (AtTick: hru, ktera se neminimalizuje, minimalizovat)
volatile bool g_msLostSeen;     // od posledniho prepnuti byla hra mimo popredi (hra pak rezim vraci sama - nepocitat)
unsigned g_msPlaceLogs;

const char* MsCdsStr(LONG r) {
    switch (r) {
    case DISP_CHANGE_SUCCESSFUL: return "DISP_CHANGE_SUCCESSFUL";
    case DISP_CHANGE_RESTART: return "DISP_CHANGE_RESTART";
    case DISP_CHANGE_FAILED: return "DISP_CHANGE_FAILED";
    case DISP_CHANGE_BADMODE: return "DISP_CHANGE_BADMODE";
    case DISP_CHANGE_NOTUPDATED: return "DISP_CHANGE_NOTUPDATED";
    case DISP_CHANGE_BADFLAGS: return "DISP_CHANGE_BADFLAGS";
    case DISP_CHANGE_BADPARAM: return "DISP_CHANGE_BADPARAM";
    case DISP_CHANGE_BADDUALVIEW: return "DISP_CHANGE_BADDUALVIEW";
    default: return "?";
    }
}

bool MsLock(DWORD waitMs) {
    const ULONGLONG t0 = GetTickCount64();
    while (InterlockedCompareExchange(&g_msBusy, 1, 0) != 0) {
        if (GetTickCount64() - t0 >= waitMs) return false;
        Sleep(1);
    }
    return true;
}
void MsUnlock() { InterlockedExchange(&g_msBusy, 0); }

bool MsMode(const wchar_t* dev, DWORD which, DEVMODEW* dm) {
    memset(dm, 0, sizeof *dm);
    dm->dmSize = sizeof *dm;
    return dev[0] && EnumDisplaySettingsW(dev, which, dm) != FALSE;
}

// Monitor okna -> jmeno zarizeni (\\.\DISPLAYn)
bool MsMonDev(HWND w, wchar_t* dev) {
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof mi;
    const HMONITOR m = w ? MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) : nullptr;
    if (!m || !GetMonitorInfoW(m, &mi)) return false;
    wcsncpy(dev, mi.szDevice, 31);
    dev[31] = 0;
    return dev[0] != 0;
}

// Plocha monitoru podle jmena zarizeni (HMONITOR se po zmene rezimu muze zmenit)
struct MsMonQ {
    const wchar_t* dev;
    RECT rc;
    bool ok;
};
BOOL CALLBACK MsMonProc(HMONITOR m, HDC, LPRECT, LPARAM p) {
    MsMonQ* q = (MsMonQ*)p;
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof mi;
    if (GetMonitorInfoW(m, &mi) && !wcscmp(mi.szDevice, q->dev)) {
        q->rc = mi.rcMonitor;
        q->ok = true;
        return FALSE;
    }
    return TRUE;
}
bool MsMonRect(const wchar_t* dev, RECT* rc) {
    MsMonQ q = {dev, {}, false};
    EnumDisplayMonitors(nullptr, nullptr, MsMonProc, (LPARAM)&q);
    if (q.ok) *rc = q.rc;
    return q.ok;
}

bool MsForeground() {
    DWORD pid = 0;
    const HWND fw = GetForegroundWindow();
    if (fw) GetWindowThreadProcessId(fw, &pid);
    return fw && pid == GetCurrentProcessId();
}

// Klientska plocha okna hry pokryva monitor rc
bool MsCovers(const RECT& rc) {
    RECT cr = {};
    POINT p = {0, 0};
    return g_gameWnd && GetClientRect(g_gameWnd, &cr) && ClientToScreen(g_gameWnd, &p) && p.x <= rc.left &&
           p.y <= rc.top && p.x + cr.right >= rc.right && p.y + cr.bottom >= rc.bottom;
}

// Frekvence rezimu w x h (bpp, bez prokladani): frekvence plochy hz, neni-li, nejblizsi vyssi, jinak nejvyssi.
// 0 = rozliseni w x h monitor nema. list = frekvence tohoto rozliseni (log), how = jak se vybrala.
DWORD MsPickHz(const wchar_t* dev, UINT w, UINT h, DWORD bpp, DWORD hz, const char** how, char* list, size_t n) {
    DWORD f[24];
    int nf = 0;
    for (DWORD i = 0; nf < 24; ++i) {
        DEVMODEW m = {};
        m.dmSize = sizeof m;
        if (!EnumDisplaySettingsW(dev, i, &m)) break;
        if (m.dmPelsWidth != w || m.dmPelsHeight != h || (bpp && m.dmBitsPerPel != bpp)) continue;
        if ((m.dmFields & DM_DISPLAYFLAGS) && (m.dmDisplayFlags & DM_INTERLACED)) continue;
        bool dup = false;
        for (int k = 0; k < nf; ++k) dup = dup || f[k] == m.dmDisplayFrequency;
        if (!dup) f[nf++] = m.dmDisplayFrequency;
    }
    std::sort(f, f + nf);
    list[0] = 0;
    size_t o = 0;
    for (int k = 0; k < nf && o + 12 < n; ++k)
        o += (size_t)snprintf(list + o, n - o, k ? " %lu" : "%lu", (unsigned long)f[k]);
    if (!nf) return 0;
    if (hz <= 1) {
        *how = "frekvence plochy neznama - nejvyssi";
        return f[nf - 1];
    }
    for (int k = 0; k < nf; ++k)
        if (f[k] == hz) {
            *how = "frekvence plochy";
            return hz;
        }
    for (int k = 0; k < nf; ++k)
        if (f[k] > hz) {
            *how = "frekvence plochy neni - nejblizsi vyssi";
            return f[k];
        }
    *how = "frekvence plochy neni - nejvyssi";
    return f[nf - 1];
}

LONG MsSet(const wchar_t* dev, DWORD w, DWORD h, DWORD bpp, DWORD hz) {
    DEVMODEW dm = {};
    dm.dmSize = sizeof dm;
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | (bpp ? DM_BITSPERPEL : 0) | (hz > 1 ? DM_DISPLAYFREQUENCY : 0);
    dm.dmPelsWidth = w;
    dm.dmPelsHeight = h;
    dm.dmBitsPerPel = bpp;
    dm.dmDisplayFrequency = hz;
    return ChangeDisplaySettingsExW(dev, &dm, nullptr, CDS_FULLSCREEN, nullptr);
}

// Puvodni rezim zpet: rezim z registru (NULL, 0 - "navrat po dynamicke zmene"), kdyz je stejny jako puvodni, jinak puvodni
// s CDS_FULLSCREEN. Bez logu (i z filtru neosetrenych vyjimek).
LONG MsRestoreRaw(bool* reg) {
    DEVMODEW r;
    const bool same = g_msOrigOk && MsMode(g_msDev, ENUM_REGISTRY_SETTINGS, &r) &&
                      r.dmPelsWidth == g_msOrig.dmPelsWidth && r.dmPelsHeight == g_msOrig.dmPelsHeight &&
                      r.dmDisplayFrequency == g_msOrig.dmDisplayFrequency;
    *reg = same || !g_msOrigOk;
    return *reg ? ChangeDisplaySettingsExW(g_msDev, nullptr, nullptr, 0, nullptr)
                : MsSet(g_msDev, g_msOrig.dmPelsWidth, g_msOrig.dmPelsHeight, g_msOrig.dmBitsPerPel,
                        g_msOrig.dmDisplayFrequency);
}

// Okno hry pres cely monitor rc (center = okno na stred rc, velikost beze zmeny - hra v okne). true = okno posunuto.
bool MsPlace(const RECT& rc, bool center, const char* why) {
    if (!g_gameWnd || !IsWindow(g_gameWnd) || IsIconic(g_gameWnd)) return false;
    RECT wr = {}, cr = {};
    POINT p = {0, 0};
    if (!GetWindowRect(g_gameWnd, &wr) || !GetClientRect(g_gameWnd, &cr) || !ClientToScreen(g_gameWnd, &p)) return false;
    const LONG mw = rc.right - rc.left, mh = rc.bottom - rc.top;
    LONG w = wr.right - wr.left, h = wr.bottom - wr.top, x, y;
    if (center) {
        x = std::max(rc.left, rc.left + (mw - w) / 2);
        y = std::max(rc.top, rc.top + (mh - h) / 2);
    } else {  // klientska plocha = monitor (ramecek okna, pokud nejaky je, mimo monitor)
        x = rc.left - (p.x - wr.left);
        y = rc.top - (p.y - wr.top);
        w = mw + (w - cr.right);
        h = mh + (h - cr.bottom);
    }
    if (x == wr.left && y == wr.top && w == wr.right - wr.left && h == wr.bottom - wr.top) return false;
    const BOOL ok = SetWindowPos(g_gameWnd, nullptr, x, y, w, h,
                                 SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    if (g_msPlaceLogs < 12) {
        ++g_msPlaceLogs;
        Log("rezim monitoru: okno hry %ld,%ld %ldx%ld -> %ld,%ld %ldx%ld (%s)%s%s", wr.left, wr.top, wr.right - wr.left,
            wr.bottom - wr.top, x, y, w, h, why, ok ? "" : " - SetWindowPos selhal",
            g_msPlaceLogs == 12 ? " (dalsi posuny uz bez logu)" : "");
    }
    return ok != FALSE;
}

// Po zmene rezimu: presenter FG i DXVK na okne hry swapchain znovu (vznikl na starem rezimu, mozna pres kompozici),
// vlakno hry znovu zjisti frekvenci monitoru (auto cil f - f^2/3600)
void MsAfterChange() {
    InterlockedExchange(&g_gpRecreateReq, 2);
    InterlockedExchange(&g_msDxKick, 1);
    InterlockedExchange(&g_msHzDirty, 1);
}

// Prepnout na pozadovany rezim (zamek drzen). true = rezim plati.
bool MsApplyL(const char* why) {
    const ULONGLONG now = GetTickCount64();
    DEVMODEW cur;
    if (!MsMode(g_msDev, ENUM_CURRENT_SETTINGS, &cur)) {
        Log("rezim monitoru: rezim %ls nejde zjistit (%lu) - dalsi pokus za 3 s", g_msDev, GetLastError());
        if (++g_msFails >= 2) g_msReq = false;
        g_msRetryAt = now + 3000;
        return false;
    }
    const bool already = cur.dmPelsWidth == g_msW && cur.dmPelsHeight == g_msH;
    if (!already && !g_msActive) {
        g_msOrig = cur;
        g_msOrigOk = true;
    }
    if (!g_msOrigOk && MsMode(g_msDev, ENUM_REGISTRY_SETTINGS, &g_msOrig))  // rezim uz byl W x H: plocha z registru
        g_msOrigOk = g_msOrig.dmPelsWidth > 0;
    const DWORD bpp = cur.dmBitsPerPel ? cur.dmBitsPerPel : 32;
    const DWORD want = g_msOrigOk ? g_msOrig.dmDisplayFrequency : cur.dmDisplayFrequency;
    const char* how = "";
    char list[128];
    const DWORD hz = MsPickHz(g_msDev, g_msW, g_msH, bpp, want, &how, list, sizeof list);
    if (!hz) {
        Log("rezim monitoru: rezim %ux%u (%lu bit) monitor %ls nema - rezim se nemeni (okno hry zustava, jak ho hra "
            "umistila; zobrazeni muze jit pres kompozici DWM)",
            g_msW, g_msH, (unsigned long)bpp, g_msDev);
        g_msReq = false;
        return false;
    }
    bool changed = !g_msActive;
    if (already && cur.dmDisplayFrequency == hz) {  // uz plati (Reset na stejne rozliseni, nebo ho nastavil nekdo jiny)
        if (!g_msActive)
            Log("rezim monitoru: %ls uz je %lux%lu %lu Hz (%s) - beze zmeny", g_msDev, (unsigned long)cur.dmPelsWidth,
                (unsigned long)cur.dmPelsHeight, (unsigned long)cur.dmDisplayFrequency, why);
        g_msActive = true;
        g_msHz = hz;
        g_msFails = 0;
        g_msLostRestore = g_msLostSeen = false;
    } else {
        const LONGLONG t0 = Qpc();
        const LONG r = MsSet(g_msDev, g_msW, g_msH, bpp, hz);
        const double ms = Ms(t0, Qpc());
        DEVMODEW nw;
        const bool nok = MsMode(g_msDev, ENUM_CURRENT_SETTINGS, &nw);
        Log("rezim monitoru: %ls %lux%lu %lu Hz -> %ux%u %lu Hz (%s; %s, rezimy %ux%u: %s Hz; hra chce %u Hz) -> "
            "ChangeDisplaySettingsEx(CDS_FULLSCREEN) %ld %s za %.0f ms, ted %lux%lu %lu Hz",
            g_msDev, (unsigned long)cur.dmPelsWidth, (unsigned long)cur.dmPelsHeight,
            (unsigned long)cur.dmDisplayFrequency, g_msW, g_msH, (unsigned long)hz, why, how, g_msW, g_msH, list,
            g_msGameHz, (long)r, MsCdsStr(r), ms, nok ? (unsigned long)nw.dmPelsWidth : 0ul,
            nok ? (unsigned long)nw.dmPelsHeight : 0ul, nok ? (unsigned long)nw.dmDisplayFrequency : 0ul);
        if (r != DISP_CHANGE_SUCCESSFUL) {
            if (++g_msFails >= 2) {
                g_msReq = false;
                Log("rezim monitoru: prepnuti se %u x nepovedlo - dal se nezkousi (az pri dalsim CreateDevice / Reset)",
                    g_msFails);
            }
            g_msRetryAt = now + 3000;
            return false;
        }
        g_msActive = true;
        g_msHz = hz;
        g_msFails = 0;
        g_msLostRestore = g_msLostSeen = false;
        changed = true;
    }
    RECT rc;
    if (MsMonRect(g_msDev, &rc)) {
        g_msMonRc = rc;
        if (MsPlace(rc, false, "pres cely monitor")) changed = true;
    }
    if (changed) MsAfterChange();
    return true;
}

// Zpet na puvodni rezim (zamek drzen). place: 0 = okno nechat, 1 = okno pres cely monitor (hra chce celou obrazovku
// v rozliseni plochy), 2 = okno na stred plochy (hra prepnula do okna a okno lezelo na monitoru v rezimu modu).
// false = navrat selhal (zkusi se znovu).
bool MsRestoreL(const char* why, int place) {
    if (!g_msActive) return true;
    DEVMODEW cur;
    const bool cok = MsMode(g_msDev, ENUM_CURRENT_SETTINGS, &cur);
    const RECT old = g_msMonRc;
    if (cok && g_msOrigOk && cur.dmPelsWidth == g_msOrig.dmPelsWidth && cur.dmPelsHeight == g_msOrig.dmPelsHeight &&
        cur.dmDisplayFrequency == g_msOrig.dmDisplayFrequency) {
        Log("rezim monitoru: puvodni rezim %ls %lux%lu %lu Hz uz plati (vratila ho hra nebo system) - %s", g_msDev,
            (unsigned long)cur.dmPelsWidth, (unsigned long)cur.dmPelsHeight, (unsigned long)cur.dmDisplayFrequency, why);
    } else {
        bool reg = false;
        const LONGLONG t0 = Qpc();
        const LONG r = MsRestoreRaw(&reg);
        const double ms = Ms(t0, Qpc());
        DEVMODEW nw;
        const bool nok = MsMode(g_msDev, ENUM_CURRENT_SETTINGS, &nw);
        const bool fail = r != DISP_CHANGE_SUCCESSFUL;
        if (!fail || g_msRestFails < 3 || (g_msRestFails + 1) % 20 == 0)
            Log("rezim monitoru: zpet %ls %lux%lu %lu Hz -> %lux%lu %lu Hz (%s; %s) -> ChangeDisplaySettingsEx %ld %s za "
                "%.0f ms, ted %lux%lu %lu Hz%s",
                g_msDev, cok ? (unsigned long)cur.dmPelsWidth : 0ul, cok ? (unsigned long)cur.dmPelsHeight : 0ul,
                cok ? (unsigned long)cur.dmDisplayFrequency : 0ul, (unsigned long)g_msOrig.dmPelsWidth,
                (unsigned long)g_msOrig.dmPelsHeight, (unsigned long)g_msOrig.dmDisplayFrequency, why,
                reg ? "rezim z registru" : "puvodni rezim, CDS_FULLSCREEN", (long)r, MsCdsStr(r), ms,
                nok ? (unsigned long)nw.dmPelsWidth : 0ul, nok ? (unsigned long)nw.dmPelsHeight : 0ul,
                nok ? (unsigned long)nw.dmDisplayFrequency : 0ul,
                fail ? " - dalsi pokus za 1 s (dalsi neuspechy jen kazdy 20.)" : "");
        if (fail) {  // nevzdavat: plocha nesmi zustat v rozliseni hry (pokus kazdou sekundu, i pri konci procesu)
            ++g_msRestFails;
            g_msRestRetryAt = GetTickCount64() + 1000;
            return false;
        }
    }
    g_msRestFails = 0;
    g_msActive = false;
    RECT rc;
    if (place && MsMonRect(g_msDev, &rc)) {
        RECT wr = {};
        if (place == 1) MsPlace(rc, false, "pres cely monitor");
        else if (GetWindowRect(g_gameWnd, &wr) && wr.left >= old.left && wr.top >= old.top && wr.right <= old.right &&
                 wr.bottom <= old.bottom)
            MsPlace(rc, true, "hra v okne - na stred plochy");
    }
    MsAfterChange();
    return true;
}

// CreateDevice / Reset hlavniho zarizeni (vlakno hry, pred presmerovanim; pp = parametry hry)
void MsOnDevice(HWND target, const D3DPRESENT_PARAMETERS* pp, const char* what) {
    const bool fs = !pp->Windowed && pp->BackBufferWidth && pp->BackBufferHeight;
    g_msFs = fs;
    g_msFsW = fs ? pp->BackBufferWidth : 0;
    g_msFsH = fs ? pp->BackBufferHeight : 0;
    if (!g_msOn) return;
    wchar_t dev[32] = L"";
    if (!MsMonDev(target, dev)) return;
    if (!MsLock(3000)) {
        Log("rezim monitoru: WARN - zamek drzi jine vlakno pres 3 s (%s), bez zmeny", what);
        return;
    }
    if (g_msActive && wcscmp(dev, g_msDev) != 0 && !MsRestoreL("okno hry je na jinem monitoru", 0)) {
        MsUnlock();  // stary monitor jeste v rezimu modu: novy pozadavek az po navratu
        return;
    }
    if (!fs) {
        g_msReq = false;
        if (g_msActive) MsRestoreL(pp->Windowed ? "hra prepnula do okna" : "hra nezadala velikost backbufferu",
                                   pp->Windowed ? 2 : 0);
        MsUnlock();
        return;
    }
    DEVMODEW cur;
    if (!MsMode(dev, ENUM_CURRENT_SETTINGS, &cur)) {
        MsUnlock();
        return;
    }
    // rozliseni plochy = puvodni rezim, kdyz plati rezim modu, jinak aktualni rezim monitoru
    const bool act = g_msActive && g_msOrigOk;
    const DWORD dw = act ? g_msOrig.dmPelsWidth : cur.dmPelsWidth, dh = act ? g_msOrig.dmPelsHeight : cur.dmPelsHeight;
    if (pp->BackBufferWidth == dw && pp->BackBufferHeight == dh) {  // rozliseni plochy: nic (nebo zpet z rezimu modu)
        g_msReq = false;
        if (g_msActive) MsRestoreL("hra prepnula na rozliseni plochy", 1);
        MsUnlock();
        return;
    }
    const bool same = g_msReq && g_msW == pp->BackBufferWidth && g_msH == pp->BackBufferHeight && !wcscmp(g_msDev, dev);
    wcscpy(g_msDev, dev);
    g_msW = pp->BackBufferWidth;
    g_msH = pp->BackBufferHeight;
    g_msGameHz = pp->FullScreen_RefreshRateInHz;
    g_msReq = true;
    if (!same) {
        g_msFails = 0;
        g_msExt = 0;
        g_msRetryAt = 0;
    }
    const bool fore = MsForeground() && g_gameWnd && !IsIconic(g_gameWnd);
    Log("rezim monitoru: %s %ux%u, Windowed 0 (hra chce %u Hz), plocha %ls %lux%lu %lu Hz - DXVK dostane zarizeni v okne, "
        "rezim monitoru prepne mod ([present] FgModeSwitch=1)%s",
        what, g_msW, g_msH, g_msGameHz, dev, (unsigned long)dw, (unsigned long)dh,
        (unsigned long)(act ? g_msOrig.dmDisplayFrequency : cur.dmDisplayFrequency),
        fore ? "" : "; hra neni v popredi - az s prvnim snimkem v popredi");
    if (fore) MsApplyL(what);
    MsUnlock();
}

// Zarizeni s pozadavkem (CreateDevice uspelo / Reset): Release -> zpet na puvodni rezim
void MsSetDevice(IDirect3DDevice9* dev) {
    g_msDevice = dev;
    if (dev && (g_msReq || g_msActive)) Proxy_HookDeviceRelease(dev);
}

void MsOnCreated(void* tok, HRESULT hr, IDirect3DDevice9* dev) {
    if (!tok || tok != g_msTok) return;
    g_msTok = nullptr;
    if (SUCCEEDED(hr) && dev) {
        MsSetDevice(dev);
        return;
    }
    if (!MsLock(3000)) return;
    g_msReq = false;
    if (g_msActive) MsRestoreL("CreateDevice selhalo", 0);
    MsUnlock();
}

void MsOnRelease(IDirect3DDevice9* dev) {
    if (!g_msOn || !dev || dev != g_msDevice) return;
    g_msDevice = nullptr;
    g_msFs = false;
    if (!MsLock(2000)) {
        g_msReq = false;
        return;
    }
    g_msReq = false;
    if (g_msActive) MsRestoreL("Release zarizeni", 0);
    MsUnlock();
}

// Kazdy Present hlavniho presmerovaneho zarizeni (vlakno hry): po navratu do popredi prepnout znovu, hlidat, ze rezim
// plati (hra ho pri ztrate popredi vraci sama) a ze okno hry monitor pokryva (hra ho po navratu znovu centruje).
void MsOnPresent() {
    if (!g_msOn) return;
    if (InterlockedExchange(&g_msHzDirty, 0) && cfg.inMain && g_sh) UpdateFgTarget();
    if (!g_msReq && !g_msActive) return;
    const ULONGLONG now = GetTickCount64();
    if (now < g_msNextChk) return;
    g_msNextChk = now + 100;
    if (!g_gameWnd || IsIconic(g_gameWnd) || !MsForeground() || !MsLock(0)) return;
    if (!g_msActive) {
        if (g_msReq && now >= g_msRetryAt) MsApplyL(g_msLostRestore ? "hra zase v popredi" : "prvni snimek v popredi");
    } else if (!g_msReq) {  // pozadavek zrusen (Reset, Release), ale navrat se nepovedl: znovu
        if (now >= g_msRestRetryAt) MsRestoreL("dalsi pokus o navrat", 0);
    } else if (now >= g_msNextPlace) {  // rezim a okno hry kontrolovat po 0,5 s
        g_msNextPlace = now + 500;
        DEVMODEW cur;
        if (MsMode(g_msDev, ENUM_CURRENT_SETTINGS, &cur) && (cur.dmPelsWidth != g_msW || cur.dmPelsHeight != g_msH)) {
            g_msActive = false;
            if (!g_msLostSeen) ++g_msExt;  // po ztrate popredi ho vraci hra sama (ChangeDisplaySettings(NULL, 0))
            Log("rezim monitoru: rezim %ux%u uz neplati (ted %lux%lu %lu Hz, zmenila ho hra nebo system)%s", g_msW, g_msH,
                (unsigned long)cur.dmPelsWidth, (unsigned long)cur.dmPelsHeight, (unsigned long)cur.dmDisplayFrequency,
                g_msExt >= 4 ? " - opakovane, dal se neprepina" : "");
            if (g_msExt >= 4) {
                g_msReq = false;
                InterlockedExchange(&g_msHzDirty, 1);
            } else {
                MsApplyL("rezim zmeneny mimo mod");
            }
        } else {
            RECT rc;
            if (MsMonRect(g_msDev, &rc) && !MsCovers(rc)) {
                g_msMonRc = rc;
                if (MsPlace(rc, false, "okno hry nepokryva monitor")) MsAfterChange();
            }
        }
    }
    MsUnlock();
}

// Vlakno oken (AtTick, ~50 ms a zmena popredi): hra mimo popredi / minimalizovana / okno zaniklo -> puvodni rezim
void MsTick(bool lost, bool icon, ULONGLONG lostAt, ULONGLONG now) {
    if (!g_msOn || !g_msActive) return;
    if (lost) g_msLostSeen = true;
    if (now < g_msRestRetryAt) return;
    const bool gone = !IsWindow(g_gameWnd);
    const char* why = gone ? "okno hry zaniklo"
                      : icon ? "okno hry minimalizovane"
                      : lost && lostAt && now - lostAt >= 150 ? "hra neni v popredi"
                                                              : nullptr;
    if (!why || !MsLock(0)) return;
    if (gone) g_msReq = false;
    if (MsRestoreL(why, 0) && !gone) g_msLostRestore = true;
    MsUnlock();
}

// Konec procesu / uvolneni knihovny: rezim modu zpet (log jen kdyz jde)
void MsShutdown(bool procExit) {
    if (!g_msOn || !g_msActive) return;
    const bool lk = MsLock(200);  // i bez zamku: proces konci
    g_msReq = false;
    MsRestoreL(procExit ? "konec procesu" : "uvolneni d3d9.dll", 0);
    if (lk) MsUnlock();
}

// Samokontrola SC_FSCOVER: popis stavu
const char* MsDescribe(char* b, size_t n) {
    RECT wr = {};
    if (g_gameWnd) GetWindowRect(g_gameWnd, &wr);
    wchar_t dev[32] = L"";
    DEVMODEW cur;
    const bool ok = g_gameWnd && MsMonDev(g_gameWnd, dev) && MsMode(dev, ENUM_CURRENT_SETTINGS, &cur);
    snprintf(b, n, "hra %ux%u, okno hry %ld,%ld %ldx%ld, monitor %ls %lux%lu %lu Hz, FgModeSwitch %d, rezim modu %s%s",
             g_msFsW, g_msFsH, wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top, dev,
             ok ? (unsigned long)cur.dmPelsWidth : 0ul, ok ? (unsigned long)cur.dmPelsHeight : 0ul,
             ok ? (unsigned long)cur.dmDisplayFrequency : 0ul, (int)g_msOn,
             g_msActive ? "nastaven" : g_msReq ? "ceka" : "nenastaven", g_msFails ? " (prepnuti selhalo)" : "");
    return b;
}
