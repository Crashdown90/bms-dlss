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
// ReShade prave kresli (od prvniho draw s pixel shaderem ReShade po konci sceny, PreDraw, nebo SetPixelShader shaderu
// ReShade, do naseho Present): drawy a stav sampleru nejsou hry. ReShade po efektech vrati stav zarizeni sam (state
// block), proto se jeho hodnoty nikam neukladaji.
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

// Kresleni ReShade rozpoznane pri draw (PreDraw): pocitadla za 300 snimku pro radek "stat frame" a jeden radek do logu
static unsigned g_rsStatDraws, g_rsStatFrames;
static bool g_rsDrawLogged;
static void RsNoteDrawStart() {
    ++g_rsStatFrames;
    if (!g_rsDrawLogged) {
        g_rsDrawLogged = true;
        Log("ReShade: kresleni efektu rozpoznano pri draw (prvni draw ReShade po konci sceny) - drawy ReShade nejsou "
            "drawy hry (konec sceny, mip bias, statistiky)");
    }
}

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

// ---------------------------------------------------------------------------
// Obraz bez HUD pro generator snimku pri ReShade D3D9 v retezu ([fg] HudLessReShade=2 vychozi, 3 test;
// Present_HudlessRsCompose)
// ---------------------------------------------------------------------------
// ReShade kresli efekty v Present do hotoveho backbufferu (po HUD), kopie sceny pred HUD (K5) je bez nich. FSR FG
// bere jako UI kazdy pixel, ve kterem se obraz bez HUD lisi od hotoveho, takze surova kopie nejde pouzit (efekt by
// byl "HUD" pres celou plochu). Proto se obraz bez HUD slozi az v nasem Present ze tri obrazu tehoz snimku:
//   S = scena pred HUD (kopie K5), H = backbuffer tesne pred kreslenim ReShade (scena + HUD, bez efektu),
//   F = backbuffer po ReShade (pred menu modu);  vysledek = F - H + S (src/shaders/hudrs.hlsl).
// Mimo HUD je H = S, vysledek je presne F (s efekty) a generator tam zadne UI nevidi; v pixelech HUD se od F odecte
// prispevek HUD. Bod "ReShade zacina kreslit" = prvni draw po konci sceny s pixel shaderem ReShade (HrIsRsDraw
// z PreDraw; ReShade nastavuje shadery pres state block, hacek SetPixelShader je pri kresleni nevidi). Snimek, ve
// kterem ReShade nekreslil (zadny zapnuty efekt, efekty vypnute klavesou), ma obraz bez HUD = S jako bez ReShade.
// Omezeni: efekt, ktery pred svym prvnim draw backbuffer maze (ClearRenderTargets u pruchodu do backbufferu), da
// H az po smazani.
#include "hudrs_ps.h"  // kHudRsPs
static struct {
    IDirect3DTexture9* tex[3];   // 0 = S, 1 = H, 2 = F (cile, velikost a format RT HUD-less presenteru)
    IDirect3DSurface9* surf[3];
    IDirect3DPixelShader9* ps;
    UINT w, h;
    D3DFORMAT fmt;
    bool broken;     // textury / shader nejdou vytvorit nebo maji jiny Vulkan format: do Resetu bez HUD-less
    bool active;     // ReShade v minulem snimku kreslil: S se kopiruje do tex[0] (jinak rovnou do RT presenteru)
    bool sInTex;     // S tohoto snimku je v tex[0]
    bool preValid;   // H tohoto snimku je v tex[1]
    bool spoiled;    // ReShade zacal kreslit a S tohoto snimku je uz v RT presenteru: snimek bez HUD-less
    bool rsSeen;     // ReShade v tomto snimku uz kreslil (HrIsRsDraw se dal nevola)
    bool logged, failLogged;
    unsigned stFrames, stComposed, stPlain, stSpoiled, stFail;  // za interval radku "vykon"
} g_hr;

static void HlSnap(IDirect3DDevice9* d);  // K5 (definice u PreDraw)
static bool HrOn() { return g_rsChain && Present_HudlessRsCompose(); }

static void HrRelease() {
    for (int i = 0; i < 3; ++i) {
        if (g_hr.surf[i]) g_hr.surf[i]->Release();
        if (g_hr.tex[i]) g_hr.tex[i]->Release();
        g_hr.surf[i] = nullptr;
        g_hr.tex[i] = nullptr;
    }
    if (g_hr.ps) g_hr.ps->Release();
    g_hr.ps = nullptr;
    g_hr.w = g_hr.h = 0;
    g_hr.sInTex = g_hr.preValid = g_hr.spoiled = g_hr.rsSeen = false;
}
static void HrBeforeReset() {
    HrRelease();
    g_hr.broken = g_hr.active = false;
}

// Textury S / H / F podle RT presenteru (rt); false = nejde (snimek bez HUD-less)
static bool HrEnsure(IDirect3DDevice9* d, IDirect3DSurface9* rt) {
    if (g_hr.broken) return false;
    D3DSURFACE_DESC desc = {};
    if (FAILED(rt->GetDesc(&desc))) return false;
    if (g_hr.tex[0] && (g_hr.w != desc.Width || g_hr.h != desc.Height || g_hr.fmt != desc.Format)) HrRelease();
    if (g_hr.tex[0]) return true;
    bool ok = true;
    for (int i = 0; i < 3 && ok; ++i) {
        ok = SUCCEEDED(d->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, desc.Format, D3DPOOL_DEFAULT,
                                        &g_hr.tex[i], nullptr)) && g_hr.tex[i] &&
             SUCCEEDED(g_hr.tex[i]->GetSurfaceLevel(0, &g_hr.surf[i])) && g_hr.surf[i];
        // DXVK s upgradem formatu povysuje cile zvlast: kopie mezi ruznymi formaty Vulkan by byla nesmysl
        if (ok && !Present_SameVkFormat(g_hr.surf[i], rt)) ok = false;
    }
    if (ok)
        ok = SUCCEEDED(o_CreatePS ? o_CreatePS(d, (const DWORD*)kHudRsPs, &g_hr.ps)
                                  : d->CreatePixelShader((const DWORD*)kHudRsPs, &g_hr.ps)) && g_hr.ps;
    if (!ok) {
        HrRelease();
        g_hr.broken = true;
        Log("WARN: HUD-less s ReShade: pomocne cile %ux%u D3DFMT %d nebo shader nejdou vytvorit (nebo jiny format "
            "Vulkan) - generator bez HUD-less", desc.Width, desc.Height, (int)desc.Format);
        return false;
    }
    g_hr.w = desc.Width;
    g_hr.h = desc.Height;
    g_hr.fmt = desc.Format;
    return true;
}

// HlSnap: kam zkopirovat scenu pred HUD. rt = RT presenteru; vraci tex S (ReShade kresli), rt (ReShade v minulem
// snimku nekreslil) nebo nullptr (nejde).
static IDirect3DSurface9* HrSnapTarget(IDirect3DDevice9* d, IDirect3DSurface9* rt) {
    g_hr.sInTex = false;
    if (!g_hr.active) return rt;
    if (!HrEnsure(d, rt)) return nullptr;
    g_hr.sInTex = true;
    return g_hr.surf[0];
}

// PreDraw: ma tento draw pixel shader ReShade? (jen do prvniho takoveho draw ve snimku)
static bool HrIsRsDraw(IDirect3DDevice9* d) {
    IDirect3DPixelShader9* ps = nullptr;
    if (FAILED(d->GetPixelShader(&ps)) || !ps) return false;
    ps->Release();
    return RsIsPs(ps);
}

// Prvni draw ReShade ve snimku (ReShade jeste do backbufferu nekreslil): H = kopie backbufferu
static void HrOnReShadeStart(IDirect3DDevice9* d) {
    if (!HrOn() || !Present_Enabled() || OmGuarded()) return;
    if (g_hl.pending && g_sceneEndDone) HlSnap(d);  // snimek bez draw HUD: bod pred HUD je nejpozdeji ted
    if (!g_hl.valid) {
        g_hr.active = true;  // FG negeneruje nebo snimek bez bodu pred HUD: jen pripravit dalsi snimek
        return;
    }
    if (!g_hr.sInTex) {  // S je uz v RT presenteru (minuly snimek ReShade nekreslil)
        g_hr.active = true;
        g_hr.spoiled = true;
        return;
    }
    if (g_hr.preValid) return;
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) return;
    g_hr.preValid = SUCCEEDED(o_StretchRect(d, bb, nullptr, g_hr.surf[1], nullptr, D3DTEXF_NONE));
    bb->Release();
}

// HlFrameEnd (nas Present, pred menu modu): slozit obraz bez HUD do RT presenteru. false = snimek bez HUD-less.
static bool HrCompose(IDirect3DDevice9* d) {
    const bool sInTex = g_hr.sInTex, pre = g_hr.preValid, spoiled = g_hr.spoiled;
    g_hr.sInTex = g_hr.preValid = g_hr.spoiled = false;
    ++g_hr.stFrames;
    if (spoiled) {
        ++g_hr.stSpoiled;
        return false;
    }
    if (!sInTex) return true;  // S je primo v RT presenteru a ReShade nekreslil
    IDirect3DSurface9* rt = Present_HudlessTarget(d);
    if (!rt || !g_hr.surf[0]) return false;
    if (!pre) {  // ReShade v tomto snimku nekreslil: obraz bez HUD = S
        g_hr.active = false;
        ++g_hr.stPlain;
        return SUCCEEDED(o_StretchRect(d, g_hr.surf[0], nullptr, rt, nullptr, D3DTEXF_NONE));
    }
    IDirect3DSurface9* bb = nullptr;
    if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) return false;
    const bool copied = SUCCEEDED(o_StretchRect(d, bb, nullptr, g_hr.surf[2], nullptr, D3DTEXF_NONE));
    bb->Release();
    if (!copied) return false;
    g_omGuardThread = GetCurrentThreadId();  // hooky behem pruchodu jen propousteji
    IDirect3DStateBlock9* sb = nullptr;
    if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) {
        g_omGuardThread = 0;
        ++g_hr.stFail;
        return false;
    }
    IDirect3DSurface9* oldRT[4] = {};
    IDirect3DSurface9* oldDS = nullptr;
    for (DWORD i = 0; i < 4; ++i)
        if (FAILED(d->GetRenderTarget(i, &oldRT[i]))) oldRT[i] = nullptr;
    if (FAILED(d->GetDepthStencilSurface(&oldDS))) oldDS = nullptr;
    D3DVIEWPORT9 oldVP = {};
    const bool haveVP = SUCCEEDED(d->GetViewport(&oldVP));
    RECT oldSc = {};
    const bool haveSc = SUCCEEDED(d->GetScissorRect(&oldSc));
    bool ok = oldRT[0] != nullptr;
    if (ok) {
        for (DWORD i = 3; i >= 1; --i)
            if (oldRT[i]) o_SetRT(d, i, nullptr);
        ok = SUCCEEDED(o_SetRT(d, 0, rt));
    }
    if (ok) {
        o_SetDS(d, nullptr);
        const bool scene = SUCCEEDED(d->BeginScene());  // Present je mimo scenu hry
        static const DWORD rs[][2] = {
            {D3DRS_ZENABLE, D3DZB_FALSE}, {D3DRS_ZWRITEENABLE, FALSE}, {D3DRS_ALPHABLENDENABLE, FALSE},
            {D3DRS_ALPHATESTENABLE, FALSE}, {D3DRS_STENCILENABLE, FALSE}, {D3DRS_CULLMODE, D3DCULL_NONE},
            {D3DRS_FOGENABLE, FALSE}, {D3DRS_COLORWRITEENABLE, 0xF}, {D3DRS_SCISSORTESTENABLE, FALSE},
            {D3DRS_CLIPPLANEENABLE, 0}, {D3DRS_SRGBWRITEENABLE, FALSE}, {D3DRS_FILLMODE, D3DFILL_SOLID}};
        for (const auto& r : rs) d->SetRenderState((D3DRENDERSTATETYPE)r[0], r[1]);
        for (DWORD s = 0; s < 3; ++s) {
            d->SetTexture(s, g_hr.tex[s]);
            d->SetSamplerState(s, D3DSAMP_MINFILTER, D3DTEXF_POINT);
            d->SetSamplerState(s, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
            d->SetSamplerState(s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            d->SetSamplerState(s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            d->SetSamplerState(s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            d->SetSamplerState(s, D3DSAMP_SRGBTEXTURE, FALSE);
        }
        d->SetVertexShader(nullptr);
        d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        ScrSetPs(d, g_hr.ps);
        const float w = (float)g_hr.w - 0.5f, h = (float)g_hr.h - 0.5f;
        const float v[4][6] = {{-0.5f, -0.5f, 0.5f, 1.0f, 0.0f, 0.0f}, {w, -0.5f, 0.5f, 1.0f, 1.0f, 0.0f},
                               {-0.5f, h, 0.5f, 1.0f, 0.0f, 1.0f},     {w, h, 0.5f, 1.0f, 1.0f, 1.0f}};
        ok = SUCCEEDED(o_DrawPrimUP(d, D3DPT_TRIANGLESTRIP, 2, v, sizeof v[0]));
        if (scene) d->EndScene();
    }
    if (oldRT[0]) o_SetRT(d, 0, oldRT[0]);
    for (DWORD i = 1; i < 4; ++i)
        if (oldRT[i]) o_SetRT(d, i, oldRT[i]);
    o_SetDS(d, oldDS);
    sb->Apply();
    sb->Release();
    if (haveVP) o_SetViewport(d, &oldVP);
    if (haveSc) d->SetScissorRect(&oldSc);
    g_omGuardThread = 0;
    for (IDirect3DSurface9*& s : oldRT)
        if (s) s->Release();
    if (oldDS) oldDS->Release();
    if (!ok) {
        ++g_hr.stFail;
        if (!g_hr.failLogged) {
            g_hr.failLogged = true;
            Log("WARN: HUD-less s ReShade: slozeni obrazu bez HUD selhalo - snimek bez HUD-less");
        }
        return false;
    }
    ++g_hr.stComposed;
    if (!g_hr.logged) {
        g_hr.logged = true;
        Log("HUD-less s ReShade: prvni slozeny obraz bez HUD (%ux%u, scena pred HUD + efekty ReShade z hotoveho "
            "obrazu; [fg] HudLessReShade=0 vypne)", g_hr.w, g_hr.h);
    }
    return true;
}

// Souhrn do logu ~5 s (jen kdyz se obraz bez HUD s ReShade sklada)
static void HrLogStats() {
    static ULONGLONG s_next;
    const ULONGLONG now = GetTickCount64();
    if (now < s_next) return;
    s_next = now + 5000;
    if (g_hr.stFrames)
        Log("HUD-less s ReShade: snimku %u, slozeno %u, bez kresleni ReShade %u, vynechano %u, chyb %u", g_hr.stFrames,
            g_hr.stComposed, g_hr.stPlain, g_hr.stSpoiled, g_hr.stFail);
    g_hr.stFrames = g_hr.stComposed = g_hr.stPlain = g_hr.stSpoiled = g_hr.stFail = 0;
}
