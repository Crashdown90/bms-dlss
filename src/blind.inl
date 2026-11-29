// Slepy test plynulosti ([debug] BlindTest=1, vychozi 0): v plynulem rezimu FG se zadany podil obrazu schvalne zobrazi o zadany
// cas pozdeji, hrac po kazdem bloku odpovi klavesou a vysledek ukaze, jakou nepravidelnost okem pozna.
//   BlindLevels=0,0.5,1,2,3,5,10  podil posunutych obrazu (%), BlindMs=1,2,4  o kolik (ms, nejvys 0,9 intervalu obrazu),
//   BlindSec=18  delka bloku, BlindReps=2  kolikrat kazda uroven, BlindKeys=97,98,99,96  klavesy plynule / nevim / sekalo /
//   zacatek-konec (numpad 1 2 3 0), BlindAuto=1 bez odpovedi (overeni vlozene urovne merenim), BlindNote=text do vystupu.
// Poradi je nahodne a na obrazovce se neukaze, jen v bms_dlss_blind.csv a v logu (souhrn bms_dlss_blind.txt). Kazdy blok zacina
// 1,5 s bez posunu; odpovedet jde od 5. sekundy bloku (blok tim konci), nebo po nem bez casoveho limitu (hra bezi bez posunu).
// Bez okna hry v popredi blok zacne znovu. Regulatory rytmu po dobu testu mereni nedostavaji (GpQualPush), aby vlozene posuny
// nemenily FPS.
static bool g_blCfg, g_blAuto;
static int g_blSec = 18, g_blReps = 2, g_blKeys[4] = {VK_NUMPAD1, VK_NUMPAD2, VK_NUMPAD3, VK_NUMPAD0};
static std::vector<double> g_blLev, g_blMsV;
static wchar_t g_blNote[64];
static wchar_t g_blText[160];  // radek na obrazovce (OSD), prazdny = nic; jen vlakno Present
struct BlBlock {
    double pct, ms;
    int answer;  // 0 nic, 1 plynule, 2 nevim, 3 sekalo
    double mimo, hit, sd, iv;
};
static std::vector<BlBlock> g_blB;

static std::vector<double> BlList(const wchar_t* key, const wchar_t* def, const wchar_t* ini) {
    wchar_t b[256];
    GetPrivateProfileStringW(L"debug", key, def, b, 256, ini);
    std::vector<double> v;
    for (const wchar_t* s = b; *s;) {
        wchar_t* e = nullptr;
        const double x = wcstod(s, &e);
        if (e == s) break;
        v.push_back(x);
        for (s = e; *s == L',' || *s == L';' || *s == L' ';) ++s;
    }
    return v;
}
static void BlindLoad(const wchar_t* ini) {
    g_blCfg = GetPrivateProfileIntW(L"debug", L"BlindTest", 0, ini) != 0;
    if (!g_blCfg) return;
    InitializeCriticalSection(&g_blCs);
    g_blLev = BlList(L"BlindLevels", L"0,0.5,1,2,3,5,10", ini);
    g_blMsV = BlList(L"BlindMs", L"1,2,4", ini);
    g_blSec = std::max(6, (int)GetPrivateProfileIntW(L"debug", L"BlindSec", 18, ini));
    g_blReps = std::max(1, (int)GetPrivateProfileIntW(L"debug", L"BlindReps", 2, ini));
    g_blAuto = GetPrivateProfileIntW(L"debug", L"BlindAuto", 0, ini) != 0;
    const std::vector<double> k = BlList(L"BlindKeys", L"97,98,99,96", ini);
    for (size_t i = 0; i < 4 && i < k.size(); ++i) g_blKeys[i] = (int)k[i];
    GetPrivateProfileStringW(L"debug", L"BlindNote", L"", g_blNote, 64, ini);
    Log("config [debug]: BlindTest=1, %zu urovni x %zu posunu x %d, blok %d s%s", g_blLev.size(), g_blMsV.size(), g_blReps, g_blSec,
        g_blAuto ? ", bez odpovedi" : "");
}
static FILE* BlOpen(const wchar_t* name, const wchar_t* mode) {
    wchar_t p[MAX_PATH];
    swprintf(p, MAX_PATH, L"%s\\%s", ProxyDir(), name);
    return _wfopen(p, mode);
}
static void BlSummary() {
    FILE* f = BlOpen(L"bms_dlss_blind.txt", L"a");
    SYSTEMTIME t;
    GetLocalTime(&t);
    if (f) fprintf(f, "%04u-%02u-%02u %02u:%02u:%02u %ls\nposun_ms podil_%% bloku plynule nevim sekalo | vlozeno_%% mimo_pasmo_%% sd_ms interval_ms\n", t.wYear, t.wMonth,
                   t.wDay, t.wHour, t.wMinute, t.wSecond, g_blNote);
    Log("slepy test: souhrn (posun ms, podil %% | bloku: plynule / nevim / sekalo | skutecne vlozeno %%, mimo pasmo %%)");
    for (double ms : g_blMsV)
        for (double pct : g_blLev) {
            int n = 0, a[4] = {};
            double mimo = 0.0, hit = 0.0, sd = 0.0, iv = 0.0;
            for (const BlBlock& b : g_blB)
                if (b.answer && b.ms == ms && b.pct == pct) ++n, ++a[b.answer], mimo += b.mimo, hit += b.hit, sd += b.sd, iv += b.iv;
            if (!n) continue;
            Log("slepy test: %.1f ms %5.2f %% | %d: %d / %d / %d | %.2f %%, %.2f %%", ms, pct, n, a[1], a[2], a[3], hit / n, mimo / n);
            if (f) fprintf(f, "%.1f %.2f %d %d %d %d | %.2f %.2f %.3f %.2f\n", ms, pct, n, a[1], a[2], a[3], hit / n, mimo / n, sd / n, iv / n);
        }
    if (f) fclose(f);
}
// Vlakno Present, kazdy snimek
static void BlindTick() {
    if (!g_blCfg) return;
    static int s_st;  // 0 ceka na zacatek, 1 uvod bloku, 2 blok, 3 ceka na odpoved, 4 pauza po odpovedi
    static size_t s_i;
    static LONGLONG s_t, s_tBlk;
    static bool s_key[4];
    const LONGLONG now = Qpc(), q = g_qpf.QuadPart;
    const bool fore = g_gameWnd && GetForegroundWindow() == g_gameWnd;
    bool edge[4];
    for (int i = 0; i < 4; ++i) {
        const bool d = fore && (GetAsyncKeyState(g_blKeys[i]) & 0x8000);
        edge[i] = d && !s_key[i];
        s_key[i] = d;
    }
    if (!edge[3]) {  // zacatek i souborem bms_dlss_blind.go (testy)
        static LONGLONG s_chk;
        if (now - s_chk > q / 4) {
            s_chk = now;
            wchar_t go[MAX_PATH];
            swprintf(go, MAX_PATH, L"%s\\bms_dlss_blind.go", ProxyDir());
            if (GetFileAttributesW(go) != INVALID_FILE_ATTRIBUTES && DeleteFileW(go)) edge[3] = true;
        }
    }
    auto inject = [](double pct, double ms) {
        InterlockedExchange(&g_blUs, (LONG)(ms * 1000.0));
        InterlockedExchange(&g_blPpm, (LONG)(pct * 10000.0));
    };
    auto stop = [&](const char* why) {
        inject(0.0, 0.0);
        InterlockedExchange(&g_blOn, 0);
        Log("slepy test: konec (%s)", why);
        if (s_i) BlSummary();
        s_st = 0;
        s_t = now;
        swprintf(g_blText, 160, L"Test plynulosti: konec, děkuji");
    };
    if (s_st == 0) {
        if (g_blText[0] && s_t && now - s_t > 5 * q) g_blText[0] = 0;
        if (!edge[3]) return;
        g_blB.clear();
        for (int r = 0; r < g_blReps; ++r)  // v kazdem opakovani vsechny urovne jednou, v nahodnem poradi
        {
            std::vector<BlBlock> v;
            for (double ms : g_blMsV)
                for (double p : g_blLev) v.push_back({p, ms});
            uint32_t x = (uint32_t)now ^ (uint32_t)(now >> 32) ^ (0x9E3779B9u * (uint32_t)(r + 1));
            if (!x) x = 1;
            for (size_t i = v.size(); i > 1; --i) {
                x ^= x << 13, x ^= x >> 17, x ^= x << 5;
                std::swap(v[i - 1], v[x % (uint32_t)i]);
            }
            g_blB.insert(g_blB.end(), v.begin(), v.end());
        }
        if (g_blB.empty()) return;
        s_i = 0;
        s_st = 1;
        s_t = now;
        InterlockedExchange(&g_blOn, 1);
        if (FILE* f = BlOpen(L"bms_dlss_blind.csv", L"w")) {
            fprintf(f, "blok;podil_%%;posun_ms;zacatek;konec;odpoved;cas_odpovedi;vlozeno_%%;mimo_pasmo_%%;sd_ms;interval_ms\n");
            fclose(f);
        }
        Log("slepy test: zacatek, %zu bloku", g_blB.size());
    }
    if (edge[3] && s_t != now) {
        stop("preruseno klavesou");
        return;
    }
    static SYSTEMTIME s_wall, s_wallEnd;
    BlBlock& b = g_blB[s_i];
    const double el = Ms(s_t, now) / 1000.0;
    if (!fore && s_st <= 2) {  // mimo hru: blok od zacatku
        inject(0.0, 0.0);
        s_st = 1;
        s_t = now;
        return;
    }
    int ans = edge[0] ? 1 : edge[1] ? 2 : edge[2] ? 3 : 0;
    if (s_st == 1) {
        swprintf(g_blText, 160, L"Test plynulosti: blok %u / %u", (unsigned)(s_i + 1), (unsigned)g_blB.size());
        if (el < 1.5) return;
        g_blText[0] = 0;
        EnterCriticalSection(&g_blCs);
        g_blIv.clear();
        LeaveCriticalSection(&g_blCs);
        InterlockedExchange(&g_blShown, 0);
        InterlockedExchange(&g_blHit, 0);
        inject(b.pct, b.ms);
        GetLocalTime(&s_wall);
        Log("slepy test: blok %zu zacatek, podil %.2f %%, posun %.1f ms", s_i + 1, b.pct, b.ms);
        s_tBlk = s_t = now;
        s_st = 2;
        return;
    }
    if (s_st == 2) {
        if (el < 5.0) ans = 0;
        if (!ans && el < (double)g_blSec) return;
        inject(0.0, 0.0);
        GetLocalTime(&s_wallEnd);
        std::vector<float> iv;
        EnterCriticalSection(&g_blCs);
        iv.swap(g_blIv);
        LeaveCriticalSection(&g_blCs);
        const LONG sh = g_blShown, hit = g_blHit;
        b.hit = sh > 0 ? 100.0 * hit / sh : 0.0;
        b.mimo = b.sd = b.iv = 0.0;
        if (iv.size() > 20) {
            std::vector<float> so = iv;
            std::nth_element(so.begin(), so.begin() + so.size() / 2, so.end());
            const double m = so[so.size() / 2];
            double s = 0.0, s2 = 0.0;
            for (float v : iv) {
                if (v < 0.75 * m || v > 1.33 * m) b.mimo += 100.0 / (double)iv.size();
                s += v;
                s2 += (double)v * v;
            }
            s /= (double)iv.size();
            b.sd = sqrt(std::max(0.0, s2 / (double)iv.size() - s * s));
            b.iv = m;
        }
        s_st = 3;
        s_t = now;
        if (g_blAuto) ans = 2;
    }
    if (s_st == 3) {
        swprintf(g_blText, 160, L"Blok %u / %u: 1 plynulé · 2 nevím · 3 sekalo (numerická klávesnice)", (unsigned)(s_i + 1),
                 (unsigned)g_blB.size());
        if (!ans) return;
        b.answer = ans;
        SYSTEMTIME t;
        GetLocalTime(&t);
        static const char* const k[] = {"-", "plynule", "nevim", "sekalo"};
        if (FILE* f = BlOpen(L"bms_dlss_blind.csv", L"a")) {
            fprintf(f, "%zu;%.2f;%.1f;%02u:%02u:%02u.%03u;%02u:%02u:%02u.%03u;%s;%02u:%02u:%02u.%03u;%.2f;%.2f;%.3f;%.2f\n", s_i + 1, b.pct, b.ms,
                    s_wall.wHour, s_wall.wMinute, s_wall.wSecond, s_wall.wMilliseconds, s_wallEnd.wHour, s_wallEnd.wMinute, s_wallEnd.wSecond,
                    s_wallEnd.wMilliseconds, g_blAuto ? "auto" : k[ans], t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, b.hit, b.mimo, b.sd, b.iv);
            fclose(f);
        }
        Log("slepy test: blok %zu odpoved %s (podil %.2f %%, posun %.1f ms; vlozeno %.2f %%, mimo pasmo %.2f %%, sd %.3f ms)", s_i + 1,
            g_blAuto ? "auto" : k[ans], b.pct, b.ms, b.hit, b.mimo, b.sd);
        s_t = now;
        if (++s_i >= g_blB.size()) {
            stop("hotovo");
            return;
        }
        s_st = 1;
    }
}
