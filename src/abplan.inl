// Ladici plan A/B za behu ([debug] AbPlan, AbSec): kroky se stridaji po AbSec s v jednom spusteni hry, aby se srovnavala
// presne stejna scena. Krok: rezim a volby oddelene mezerou, kroky oddelene '/', napr.
//   AbPlan=off / dg2 / dg2 r3 / dga t482 r6 q1
// rezim: off | dg<n> DLSS-G n x | fs<n> FSR n x | dga DLSS-G adaptivni | fsa FSR adaptivni; rN = rezerva GPU N % (bez r
// plati bezny regulator), tN = TargetFps, oN = strop vystupu presenteru N FPS (napodobeni vnejsiho omezeni), mN = pevny nasobek N mrizkou A (dga / fsa se zamkem jen 1/N), cN = strop FPS N (i bez FG), qN = pokusne priznaky (g_abFlags), lN = predstih prvniho
// generovaneho obrazu N us. Vychozi prazdny = nic.
static double g_abT = -1.0;            // cilove vytizeni GPU (1 - rezerva), -1 = bezne chovani
static double g_abCap = 0.0;             // strop FPS bez FG (krok cN), jen plan
static char g_abPlan[1024];
static int g_abSec = 40;
// Zaznam casove osy GPU (priznak 256 planu): surove casove znacky ze vsech zarizeni (stejne hodiny GPU) do
// bms_dlss_tl_p.csv (proxy) a bms_dlss_tl_h.csv (helper). Typy: A/B kopie mostu (A0,A1 / B0,B1), G snimek hry (zacatek, konec
// kresleni), C kopie presenteru; helper S = DLSS SR, F = generator, K = kopie pro zobrazeni. Radek P = Present (QPC).
struct TlRec {
    char t;
    uint64_t id, a, b;
};
static std::vector<TlRec> g_tl;
static CRITICAL_SECTION g_tlCs;
static bool g_tlInit;
static void TlAdd(char t, uint64_t id, uint64_t a, uint64_t b) {
    if (!g_tlOn) return;
    EnterCriticalSection(&g_tlCs);
    if (g_tl.size() < 60000) g_tl.push_back({t, id, a, b});
    LeaveCriticalSection(&g_tlCs);
}
static void TlSwitch(bool on) {
    if (!g_tlInit) g_tlInit = true, InitializeCriticalSection(&g_tlCs);
    if (on) {
        InterlockedExchange(&g_tlOn, 1);
        return;
    }
    if (!g_tlOn) return;
    InterlockedExchange(&g_tlOn, 0);
    EnterCriticalSection(&g_tlCs);
    wchar_t p[MAX_PATH];
    static int s_n;
    swprintf(p, MAX_PATH, L"%s\\bms_dlss_tl_p%d.csv", ProxyDir(), s_n++);
    if (FILE* f = _wfopen(p, L"w")) {
        for (const TlRec& r : g_tl) fprintf(f, "%c,%llu,%llu,%llu\n", r.t, r.id, r.a, r.b);
        fclose(f);
    }
    g_tl.clear();
    LeaveCriticalSection(&g_tlCs);
}
static void AbTick() {
    if (!g_abPlan[0]) return;
    static LONGLONG s_t0;
    static int s_i = -1, s_n;
    static bool s_run;
    static char s_tok[32][64];
    const LONGLONG now = Qpc();
    static LONGLONG s_chk;
    if (!s_chk || now - s_chk > g_qpf.QuadPart / 4) {  // start (znovu) souborem bms_dlss_ab.go ve slozce proxy
        s_chk = now;
        wchar_t go[MAX_PATH];
        swprintf(go, MAX_PATH, L"%s\\bms_dlss_ab.go", ProxyDir());
        if (GetFileAttributesW(go) != INVALID_FILE_ATTRIBUTES && DeleteFileW(go)) {
            s_run = true;
            s_i = -1;
            s_t0 = 0;
        }
    }
    if (!s_run) return;
    if (!s_n) {
        char buf[1024];
        strncpy(buf, g_abPlan, sizeof buf - 1);
        buf[sizeof buf - 1] = 0;
        for (char* p = strtok(buf, "/"); p && s_n < 32; p = strtok(nullptr, "/")) {
            while (*p == ' ') ++p;
            strncpy(s_tok[s_n], p, 63);
            s_tok[s_n][63] = 0;
            ++s_n;
        }
        if (!s_n) {
            g_abPlan[0] = 0;
            return;
        }
    }
    if (s_t0 && now - s_t0 < (LONGLONG)g_abSec * g_qpf.QuadPart) return;
    s_t0 = now;
    s_i = (s_i + 1) % s_n;
    char t[64];
    strncpy(t, s_tok[s_i], sizeof t);
    t[63] = 0;
    int mode = -1, mult = 0, target = -1, flags = -1, lead = -1, pin = 0;
    double T = -1.0, cap = 0.0, outCap = 0.0;
    for (char* p = strtok(t, " "); p; p = strtok(nullptr, " ")) {
        if (!strcmp(p, "off")) mode = BMSD_FG_OFF;
        else if (!strcmp(p, "dga")) mode = BMSD_FG_DLSSGADAPT;
        else if (!strcmp(p, "fsa")) mode = BMSD_FG_FSRADAPT;
        else if (!strncmp(p, "dg", 2)) mode = BMSD_FG_DLSSG, mult = p[2] == 'u' ? -1 : atoi(p + 2);
        else if (!strncmp(p, "fs", 2)) mode = BMSD_FG_FSR2X, mult = p[2] == 'u' ? -1 : atoi(p + 2);
        else if (p[0] == 'r') T = 1.0 - atof(p + 1) / 100.0;
        else if (p[0] == 't') target = atoi(p + 1);
        else if (p[0] == 'q') flags = atoi(p + 1);
        else if (p[0] == 'o') outCap = atof(p + 1);
        else if (p[0] == 'm') pin = atoi(p + 1);
        else if (p[0] == 'c') cap = atof(p + 1);
        else if (p[0] == 'l') lead = atoi(p + 1);
    }
    g_abT = T;
    g_abCap = cap;
    g_adPin = pin;
    g_abOutCap = outCap;
    InterlockedExchange(&g_abFlags, flags);
    g_abLead = lead;
    TlSwitch(flags > 0 && (flags & 256));
    if (g_sh) {
        if (flags >= 0) g_sh->abFlags = (uint32_t)flags;
        else FgPublishAdapt();
        if (lead >= 0) g_sh->genLeadUs = (uint32_t)lead;
    }
    if (target >= 0 && target != cfg.fgTargetFps) Present_FgSetTargetFps(target);
    if (mult) Present_FgSetMult(mult > 0 ? mult : 0);  // dgu / fsu = automaticky nasobek
    if (mode >= 0 && mode != (int)g_fgMode) Present_FgSetMode(mode);
    Log("AB: krok %d/%d '%s' (cil vytizeni %.2f, priznaky %d)", s_i + 1, s_n, s_tok[s_i], g_abT, flags);
}
