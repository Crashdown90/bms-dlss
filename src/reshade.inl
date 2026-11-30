// ReShade v procesu hry (vlozeno do proxy.cpp). Dve podporovane podoby:
//  - D3D9 v retezu: ReShade (ReShade32.dll) se jmenuje d3d9.dll a pres ReShade.ini [PROXY] EnableProxyLibrary /
//    ProxyLibrary nacte tuto proxy (bms_dlss_d3d9.dll, nastavi install.bat). Efekty se kresli v Present ReShade do
//    backbufferu pred nasim H_Present, takze jsou i v obrazu pro Frame Generation a menu modu zustava nad nimi.
//  - vrstva Vulkan (ReShade nainstalovany s API Vulkan): efekty jsou jen na swapchainu DXVK, ktery s FG neni videt.
// Rozpoznani: modul s exportem ReShadeRegisterAddon (ma ho kazdy build ReShade 5 a novejsi).
static HMODULE g_rsChain;          // ReShade D3D9, ktery tuto proxy nacetl (nullptr = proxy je d3d9.dll hry)
static uintptr_t g_rsLo, g_rsHi;   // rozsah obrazu g_rsChain (adresy kodu ReShade)
static HMODULE g_rsVkLayer;        // vrstva Vulkan ReShade v procesu (RsFrameEnd)
static bool g_rsDetectDone;        // radek "ReShade: ..." uz je v logu
static bool g_rsVkHintShown;       // upozorneni vrstva Vulkan + FG uz bylo na obrazovce
// Pixel shadery ReShade (efekty i vlastni, napr. overlay): pole jen pro pridavani pod zamkem, cteni bez zamku
// (ukazatele se jen nastavuji / nuluji, pocet roste). Hledani je linearni - shaderu ReShade jsou desitky.
static const int kRsMaxPs = 1024;
static std::atomic<void*> g_rsPs[kRsMaxPs];
static std::atomic<int> g_rsPsN;
static std::mutex g_rsPsMx;
// Misto v ReShade, odkud vola CreatePixelShader pro sve shadery (zjisti se z prvniho shaderu efektu se samplerem
// "__V__..."; shadery hry jdou pres jine misto - preposilajici obal zarizeni ReShade). Pocitadla volani podle mista
// chrani pred omylem (misto, ze ktereho prislo hodne shaderu bez "__V__", neni ReShade).
struct RsRa { void* ra; int n, v; };
static RsRa g_rsRa[16];
static void* g_rsCreateRa;
static bool g_rsRaBad;
struct RsEarly { void* ps; void* ra; };
static RsEarly g_rsEarly[64];  // prvni shadery pred zjistenim mista (shadery overlaye vznikaji pri startu runtime)
static int g_rsEarlyN;
// ReShade prave kresli (od prvniho pixel shaderu ReShade ve snimku do naseho Present): drawy a stav sampleru nejsou
// hry. ReShade po efektech vrati stav zarizeni sam (state block), proto se jeho hodnoty nikam neukladaji.
static bool g_rsPhase;

static bool RsIsReShadeModule(HMODULE m) { return m && GetProcAddress(m, "ReShadeRegisterAddon") != nullptr; }

// Verze souboru z prostredku VERSIONINFO modulu ("6.8.0.2157"); bez version.lib (hledani VS_FIXEDFILEINFO)
static std::string RsModuleVersion(HMODULE m) {
    HRSRC r = FindResourceW(m, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(16));  // RT_VERSION
    HGLOBAL g = r ? LoadResource(m, r) : nullptr;
    const BYTE* p = g ? (const BYTE*)LockResource(g) : nullptr;
    const DWORD n = r ? SizeofResource(m, r) : 0;
    for (DWORD i = 0; p && i + 16 <= n; i += 4) {
        DWORD sig;
        memcpy(&sig, p + i, 4);
        if (sig != 0xFEEF04BDu) continue;
        DWORD ms, ls;
        memcpy(&ms, p + i + 8, 4);
        memcpy(&ls, p + i + 12, 4);
        char b[48];
        snprintf(b, sizeof b, "%lu.%lu.%lu.%lu", ms >> 16, ms & 0xFFFF, ls >> 16, ls & 0xFFFF);
        return b;
    }
    return "?";
}

static std::wstring RsModulePath(HMODULE m) {
    wchar_t p[MAX_PATH] = L"?";
    GetModuleFileNameW(m, p, MAX_PATH);
    return p;
}
static bool RsBaseNameIs(HMODULE m, const wchar_t* name) {
    const std::wstring p = RsModulePath(m);
    const size_t s = p.find_last_of(L"\\/");
    return _wcsicmp(p.c_str() + (s == std::wstring::npos ? 0 : s + 1), name) == 0;
}

// DllMain, pred nactenim DXVK: nacetl nas ReShade D3D9? Plati jen, kdyz se tato proxy nejmenuje d3d9.dll (retez ji
// nacita jako bms_dlss_d3d9.dll) a v procesu je jiny modul ReShade s exporty D3D9 - prednost ma ten, ktery se
// jmenuje d3d9.dll (nespoleha se na prvni modul toho jmena). Pak se vypne vrstva Vulkan ReShade (jinak by efekty
// bezely dvakrat: v D3D9 a znovu na swapchainu DXVK); vrstva cte promennou az pri vkCreateInstance v DXVK.
// Promennou zdedi i bms_dlss_helper.exe (CreateProcess) - zamerne: helper nema mit ReShade v zadne podobe.
static void RsDetectEarly(HMODULE self) {
    if (RsBaseNameIs(self, L"d3d9.dll")) return;
    HMODULE mods[1024];
    DWORD need = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) return;
    HMODULE pick = nullptr;
    for (DWORD i = 0; i < need / sizeof(HMODULE) && i < 1024; ++i) {
        HMODULE m = mods[i];
        if (m == self || !RsIsReShadeModule(m) || !GetProcAddress(m, "Direct3DCreate9Ex")) continue;
        if (!pick || RsBaseNameIs(m, L"d3d9.dll")) pick = m;
    }
    if (!pick) return;
    g_rsChain = pick;
    MODULEINFO mi = {};
    if (K32GetModuleInformation(GetCurrentProcess(), pick, &mi, sizeof mi)) {
        g_rsLo = (uintptr_t)mi.lpBaseOfDll;
        g_rsHi = g_rsLo + mi.SizeOfImage;
    }
    SetEnvironmentVariableW(L"DISABLE_VK_LAYER_reshade_1", L"1");
}

static bool RsIsReShadeAddr(const void* a) {
    if (!g_rsChain || !a) return false;
    if ((uintptr_t)a >= g_rsLo && (uintptr_t)a < g_rsHi) return true;
    HMODULE m = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              (LPCWSTR)a, &m) && RsIsReShadeModule(m);
}

static bool RsIsPs(void* ps) {
    if (!ps) return false;
    const int n = g_rsPsN.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i)
        if (g_rsPs[i].load(std::memory_order_relaxed) == ps) return true;
    return false;
}
static void RsAddPsLocked(void* ps) {  // (g_rsPsMx drzen)
    if (RsIsPs(ps)) return;
    const int n = g_rsPsN.load(std::memory_order_relaxed);
    for (int i = 0; i < n; ++i)
        if (!g_rsPs[i].load(std::memory_order_relaxed)) {
            g_rsPs[i].store(ps, std::memory_order_release);
            return;
        }
    if (n < kRsMaxPs) {
        g_rsPs[n].store(ps, std::memory_order_relaxed);
        g_rsPsN.store(n + 1, std::memory_order_release);
    }
}

// CreatePixelShader pri retezu (ra = navratova adresa naseho hacku = misto volani v ReShade nebo v jeho obalu).
// Shader ReShade: sampler "__V__..." (ReShade FX: ReShade::BackBuffer -> __V__ReShade__BackBuffer_s) nebo vznikl
// ze stejneho mista v ReShade jako shadery efektu (overlay, efekty bez sampleru).
static void RsNotePs(void* ps, const DWORD* code, void* ra) {
    if (!g_rsChain || !ps) return;
    const bool named = code && (code[0] >> 16) == 0xFFFF && (" " + ParseShader(code).text + " ").find(" __V__") != std::string::npos;
    std::lock_guard<std::mutex> lk(g_rsPsMx);
    const int n = g_rsPsN.load(std::memory_order_relaxed);
    for (int i = 0; i < n; ++i)  // adresa uvolneneho shaderu ReShade muze pripadnout shaderu hry
        if (g_rsPs[i].load(std::memory_order_relaxed) == ps) g_rsPs[i].store(nullptr, std::memory_order_relaxed);
    RsRa* slot = nullptr;
    for (RsRa& r : g_rsRa)
        if (r.ra == ra || !r.ra) {
            slot = &r;
            break;
        }
    if (slot) {
        slot->ra = ra;
        ++slot->n;
        if (named) ++slot->v;
    }
    if (named && !g_rsCreateRa && !g_rsRaBad && slot) {
        if (slot->n - slot->v <= 64) {
            g_rsCreateRa = ra;
            int early = 0;
            for (int i = 0; i < g_rsEarlyN; ++i)
                if (g_rsEarly[i].ra == ra) {
                    RsAddPsLocked(g_rsEarly[i].ps);
                    ++early;
                }
            Log("ReShade: shadery ReShade (efekty i overlay) vyrazeny z mip biasu a zpracovani drawu (drivejsich %d z %d)",
                early, g_rsEarlyN);
        } else {
            g_rsRaBad = true;  // stejne misto vytvorilo i mnoho shaderu hry: jen podle jmena sampleru
            Log("ReShade: shadery ReShade jen podle jmena sampleru (misto vytvoreni neni jednoznacne)");
        }
    }
    if (g_rsCreateRa && slot && slot->ra == g_rsCreateRa && slot->n - slot->v > 64 && !g_rsRaBad) {
        g_rsRaBad = true;
        g_rsCreateRa = nullptr;
        Log("WARN: ReShade: misto vytvoreni shaderu ReShade vytvorilo i shadery hry - dal jen podle jmena sampleru");
    }
    const bool rs = named || (g_rsCreateRa && ra == g_rsCreateRa);
    if (rs) RsAddPsLocked(ps);
    else if (!g_rsCreateRa && g_rsEarlyN < 64) g_rsEarly[g_rsEarlyN++] = {ps, ra};
}

// SetPixelShader hlavniho zarizeni pri retezu: prvni shader ReShade ve snimku zahaji kresleni ReShade
static void RsOnSetPs(void* ps) {
    if (!g_rsPhase && RsIsPs(ps)) g_rsPhase = true;
}
static bool RsDrawing() { return g_rsChain && g_rsPhase; }

// Prvni snimky hlavniho zarizeni (DXVK uz ma instanci Vulkan, vrstvy jsou nactene): jeden radek do logu, ktera podoba
// ReShade bezi. Vrstva Vulkan + FG: varovani do logu a na obrazovku (efekty nejsou videt, jen stoji vykon).
// Vola se z OnFrameEnd (uvnitr naseho Present, ReShade uz dokreslil): konec kresleni ReShade v tomto snimku.
static void RsFrameEnd(bool fgOn) {
    g_rsPhase = false;
    if (!g_rsDetectDone) {
        g_rsDetectDone = true;
        HMODULE mods[1024];
        DWORD need = 0;
        if (K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need))
            for (DWORD i = 0; i < need / sizeof(HMODULE) && i < 1024; ++i)
                if (mods[i] != g_rsChain && RsIsReShadeModule(mods[i])) g_rsVkLayer = mods[i];
        if (g_rsChain)
            Log("ReShade: D3D9 chained (ReShade %s, %ls) - effects are drawn before frame generation", RsModuleVersion(g_rsChain).c_str(),
                RsModulePath(g_rsChain).c_str());
        if (g_rsVkLayer)
            Log("ReShade: %sVulkan layer (ReShade %s, %ls)%s", g_rsChain ? "WARNING: also the " : "",
                RsModuleVersion(g_rsVkLayer).c_str(), RsModulePath(g_rsVkLayer).c_str(),
                g_rsChain ? " - effects may run twice; uninstall the Vulkan version of ReShade" : "");
        if (!g_rsChain && !g_rsVkLayer) Log("ReShade: none");
    }
    if (g_rsVkLayer && !g_rsChain && fgOn && !g_rsVkHintShown) {
        g_rsVkHintShown = true;
        Log("WARNING: ReShade (Vulkan layer) with frame generation: ReShade effects are not visible (they still cost "
            "GPU time). Fix: install ReShade for Direct3D 9 instead of Vulkan, then run bms-dlss install.bat again "
            "(README, section ReShade)");
        OsdNotify(OSD_RESHADE_VK);
    }
}
