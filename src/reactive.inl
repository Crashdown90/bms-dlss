// bms-dlss: maska reaktivity (BMSD_VERSION 14), cast proxy. Vklada se do proxy.cpp (#include) a pouziva jeho stinovy
// stav (g_rt0, g_sceneRT, g_sceneDS, g_rs*, g_vp) a originalni funkce zarizeni (o_*).
//
// DLSS a FSR skladaji obraz z historie podle MV. Castice, kour, ohen, jiskry, zablesky vystrelu a sprity ale nemaji
// vlastni MV (kresli se pres neco jineho, co se hybe jinak) -> za nimi zustava stopa (ghosting). Proxy proto behem
// sceny oznaci pixely, kam se kresli pruhledne a aditivni draw, do vlastniho cile MASKA (A8R8G8B8 velikosti sceny):
//   RGB = soucet pridane barvy aditivnich draw (DESTBLEND = ONE: ohen, jiskry, zablesky, zare),
//   A   = pokryti pruhlednych draw (DESTBLEND = INVSRCALPHA: kour, prach, sklo): a' = a + a_dst * (1 - a).
// Helper z ni udela jednokanalovou masku (max(RGB, A) * [upscale] ReactiveScale) a preda ji DLSS (Bias Current Color
// Mask) a FSR (reactive).
//
// Jak: tesne PRED kazdym draw do barvy sceny (pred koncem sceny, perspektivni matice, zapis barvy) se tentyz draw
// zopakuje s cilem MASKA - stejny VS, PS, textury, konstanty, hloubka hry (D24S8 sceny, test hloubky beze zmeny, bez
// zapisu), jen jiny blend:
//   ADD   (aditivni):   blend hry, zapis jen RGB,
//   ALPHA (pruhledny):  zapis jen A, SRCBLENDALPHA = ONE, DESTBLENDALPHA = INVSRCALPHA (pokryti),
//   CLEAR (nepruhledny draw po prvnim pruhlednem): blend ZERO / ZERO = vynulovat - neco nepruhledneho (zbran v ruce,
//         entita razena mezi pruhlednymi) zakrylo pruhledne, co bylo pod nim. Pred prvnim pruhlednym draw snimku se
//         nepruhledne draw neopakuji (maska je tam stejne nulova).
// Vynechava se: decaly a overlaye (DEPTHBIAS / SLOPESCALEDEPTHBIAS != 0 - staticke na stenach, tem historie pomaha),
// modulate (DESTCOLOR x SRCCOLOR - stiny, decaly), jiny blend a draw s MRT. Replay pred puvodnim draw: hloubka je jeste
// pred jeho zapisem, takze test hloubky dopadne stejne jako u hry.
// Mazani hloubky sceny (zacatek 3D skyboxu i sveta) masku "nabije": prvni replay po nem cil smaze. Pruhledne veci
// skyboxu, ktere svet zakryl, tak v masce nezustanou.
// Cena: jedno prepnuti cile + ~10 stavu a draw navic na kazdy pruhledny draw (a nepruhledny po nem). V casti B se
// kresli do sub-rectu (viewport hry), most kopiruje jen render.

#include "water_kill_ps.h"  // kWaterKillPs (src/shaders/water.hlsl)
#include "water_edge_vs.h"   // kWaterEdgeVs: zuzeni hladiny u toho, co ji zakryva ([upscale] WaterEdge)
#include "water_edge1_ps.h"  // kWaterEdge1Ps
#include "water_edge2_ps.h"  // kWaterEdge2Ps
#include "water_edge3_ps.h"  // kWaterEdge3Ps

static IDirect3DTexture9* g_rmTex;
static IDirect3DSurface9* g_rmRT;
static UINT g_rmW, g_rmH;
static bool& g_rmOn = g_cfg.reactiveMask;  // [upscale] ReactiveMask (za behu jen pres ini)
static bool g_rmBroken;       // vytvoreni cile selhalo -> do Resetu nic
static bool g_rmArmed;        // tento snimek: hloubka sceny smazana, replay povolen
static bool g_rmCleared;      // od nabiti uz maska smazana (prvni replay)
static bool g_rmDirty;        // od smazani uz byl pruhledny replay (nepruhledne draw ji pak nuluji)
static bool g_rmPersp;        // posledni PreDraw: perspektivni draw hlavniho pohledu
static unsigned g_rmDraws;    // pruhlednych replayu od posledniho smazani masky (0 = maska se neposila)
static bool g_rmLoggedArm, g_rmLoggedFirst, g_rmLoggedGlass;
static IDirect3DSurface9* g_rmLastDS;  // depth-stencil sceny minuleho snimku (jen identita; g_sceneDS se nuluje v Present)
// Statistika intervalu radku "vykon" (RmPerf)
static struct {
    unsigned frames, masked, add, alpha, clear, decal, modulate, mrt, fail, glass, screen, water, resolve, edge;
    uint64_t qpc;
} g_rmSt;

// Zive obrazovky ([upscale] LiveScreens): monitor s obrazem kamery (func_monitor) je nepruhledny draw hlavniho pohledu,
// ktery cte texturu = barevny cil jineho pohledu (point_camera kresli do _rt_Camera). Obsah textury se meni sam a draw
// k nemu pridava animovany sum, plocha monitoru ale ma MV = 0: DLSS / FSR obraz na ni prumeruji (sum zmizi, pohyb
// v obraze se rozmaze). Takovy draw se proto zopakuje do masky s vlastnim PS jako RGBA = 1 (jinde v masce plna
// jednicka ve vsech ctyrech kanalech nevznika) a helper tem pixelum zneplatni historii (mv.comp).
// Poznani: textura stage 0 je kontejner cile, do ktereho se v posledni sekunde kreslilo perspektivne (ScrNoteView
// z PreDraw; hra obraz kamery obnovuje jen ~60x za sekundu, ne kazdy snimek), a pixel shader ma sampler
// BaseTextureSampler v s0 (ScrNotePs; voda a lom ctou sve cile pres samplery jinych jmen).
static struct { void* tex; void* surf; uint64_t frame; ULONGLONG ms; } g_scrView[8];
static void* g_scrLastSurf;
static uint64_t g_scrLastFrame;
static std::mutex g_scrPsMx;
static std::unordered_set<void*> g_scrPs;  // PS se samplerem BaseTextureSampler v s0
static IDirect3DPixelShader9* g_scrWhitePs;
static bool g_scrLogged;

static void ScrNotePs(void* ps, const DWORD* code) {
    if (!ps || !code || (code[0] >> 16) != 0xFFFF) return;
    const std::string t = ParseShader(code).text + " ";
    const bool hit = t.find(" BaseTextureSampler=s0 ") != std::string::npos;
    std::lock_guard<std::mutex> lk(g_scrPsMx);
    if (hit) g_scrPs.insert(ps);
    else g_scrPs.erase(ps);
}

// PreDraw: perspektivni draw do barevneho cile, ktery neni hlavni pohled
static inline void ScrNoteView() {
    if (g_rt0 == g_scrLastSurf && g_scrLastFrame == g_frame) return;  // rychla cesta: stejny cil jako minuly draw
    g_scrLastSurf = g_rt0;
    g_scrLastFrame = g_frame;
    if (!g_rt0) return;
    int slot = 0;
    for (int i = 0; i < 8; ++i) {
        if (g_scrView[i].surf == g_rt0) {
            g_scrView[i].frame = g_frame;
            g_scrView[i].ms = GetTickCount64();
            return;
        }
        if (g_scrView[i].frame < g_scrView[slot].frame) slot = i;
    }
    IDirect3DTexture9* tex = nullptr;
    if (FAILED(g_rt0->GetContainer(__uuidof(IDirect3DTexture9), (void**)&tex)) || !tex) return;
    tex->Release();  // jen identita
    g_scrView[slot] = {tex, g_rt0, g_frame, GetTickCount64()};
}

static inline bool ScrIsLiveDraw(IDirect3DDevice9* d) {
    void* t0 = g_tex4[0];
    if (!t0) return false;
    int v = -1;
    for (int i = 0; i < 8 && v < 0; ++i)
        if (g_scrView[i].tex == t0) v = i;
    if (v < 0 || GetTickCount64() - g_scrView[v].ms > 1000) return false;
    IDirect3DPixelShader9* ps = nullptr;
    if (FAILED(d->GetPixelShader(&ps)) || !ps) return false;
    ps->Release();
    std::lock_guard<std::mutex> lk(g_scrPsMx);
    return g_scrPs.count(ps) != 0;
}

// ps_2_0: def c0, 1, 1, 1, 1; mov oC0, c0
static IDirect3DPixelShader9* ScrWhitePs(IDirect3DDevice9* d) {
    if (g_scrWhitePs) return g_scrWhitePs;
    static const DWORD code[] = {0xFFFF0200, 0x05000051, 0xA00F0000, 0x3F800000, 0x3F800000, 0x3F800000, 0x3F800000,
                                 0x02000001, 0x800F0800, 0xA0E40000, 0x0000FFFF};
    if (FAILED(o_CreatePS ? o_CreatePS(d, code, &g_scrWhitePs) : d->CreatePixelShader(code, &g_scrWhitePs)))
        g_scrWhitePs = nullptr;
    return g_scrWhitePs;
}

static inline void ScrSetPs(IDirect3DDevice9* d, IDirect3DPixelShader9* ps) {
    if (o_SetPS) o_SetPS(d, ps);
    else d->SetPixelShader(ps);
}

// Vodni hladina ([upscale] WaterReactive > 0): pixel shader vody posouva normalove mapy a micha odraz s lomem, plocha
// hladiny ale ma jen MV kamery. DLSS / FSR proto menici se obsah prumeruji a hladina se rozmaze. Draw s pixel shaderem
// vody (poznany podle jmen v CTAB: sampler odrazu nebo konstanty vodni mlhy; WtrNotePs z H_CreatePS) se zopakuje do
// masky s vlastnim PS jako RGBA = WaterReactive (vsechny ctyri kanaly stejne, vzdy < 0.99, aby se nepletl s zivou
// obrazovkou). Helper hodnotu preda FSR jako reactive (mene historie, vyhlazeni hran zustava); s DLSS
// ([upscale] WaterDlss) da pixelum hladiny MV mimo obraz jako zivym obrazovkam (presety K / L / M masku neberou).
// Kresli se jen pro upscaler, ktery hladinu pouzije (g_wtrFrame).
// Aktualni PS hry se sleduje v H_SetPS (g_wtrBound); tabulka shaderu vody se cte bez zamku.
static std::atomic<void*> g_wtrPs[64];
static std::atomic<bool> g_wtrPsTop[64];  // shader horni strany hladiny (ma sampler odrazu ReflectSampler)
static std::atomic<int> g_wtrHi;  // pocet pouzitych mist tabulky (horni mez)
static std::mutex g_wtrMx;        // zapis do tabulky + mnozina vypsanych shaderu
static std::unordered_set<std::string> g_wtrLoggedTxt;
static bool g_wtrBound;           // hra ma nastaveny PS vody
static bool g_wtrBoundTop;        // ... a je to horni strana hladiny (pohled shora, s odrazem)
static IDirect3DPixelShader9* g_wtrConstPs;
static bool g_wtrLogged;
// Zakryti hladiny: draw vody jde v poradi hry pred modely a predmety, ktere ji pak zakryji (hloubka sceny v te chvili
// jeste neni hotova), a nulovat masku kazdym pozdejsim nepruhlednym draw je drahe. Hladina se proto do masky kresli
// s vlastni hloubkou (textura INTZ velikosti sceny, test hloubky jen mezi fragmenty vody) a na konci sceny jeden pruchod
// pres celou masku (WtrResolve, src/shaders/water.hlsl) vynuluje pixely, kde je v hotove hloubce sceny neco bliz nez
// hladina. Bez INTZ nebo s [debug] WaterOcclusion=0: test proti hloubce sceny v okamziku draw (to, co hladinu zakryje
// pozdeji, v masce zustane).
static IDirect3DTexture9* g_wtrZTex;
static IDirect3DSurface9* g_wtrZ;
static bool g_wtrZBroken;         // INTZ nejde vytvorit -> do Resetu bez vlastni hloubky
static bool g_wtrZCleared;        // od nabiti masky uz vlastni hloubka smazana
static unsigned g_wtrZDraws;      // draw hladiny s vlastni hloubkou od nabiti masky
static IDirect3DPixelShader9* g_wtrKillPs;
static bool g_wtrResolveLogged;
// Zuzeni hladiny ([upscale] WaterEdge = N px, vychozi 3, 0 = jako 1.2.6): tenka stebla travy a hrany vetvi ve vode se s jitterem
// kazdou fazi kresli do jinych pixelu. Pixel na jejich okraji pak stridave byl a nebyl v masce (DLSS bez historie /
// s historii, FSR reactive / bez) a trava se trasla. Po pruchodu zakryti se proto z masky vynuluji pixely hladiny,
// ktere maji do N px pixel bez masky (kopie masky + jeden pruchod, src/shaders/water.hlsl PSEdgeN).
static IDirect3DTexture9* g_wtrEdgeTex;  // kopie masky po zakryti (A8R8G8B8, velikost masky)
static IDirect3DSurface9* g_wtrEdgeSurf;
static IDirect3DVertexShader9* g_wtrEdgeVs;
static IDirect3DPixelShader9* g_wtrEdgePs;
static bool g_wtrEdgeBroken;             // do Resetu bez zuzeni (chyba vytvoreni)
static bool g_wtrEdgeLogged;

static bool g_wtrFrame;           // tento snimek se hladina do masky kresli (podle beziciho upscaleru, RmOnZClear)
static bool g_wtrTopOnly;         // tento snimek jen horni strana hladiny (DLSS s WaterDlss=2)

static inline bool WtrOn() { return g_cfg.waterReactive > 0.0f || g_cfg.waterDlss; }
// Hodnota hladiny v masce: sila pro FSR; s vypnutym WaterReactive (jen DLSS) pevna znacka
static inline float WtrValue() { return g_cfg.waterReactive > 0.0f ? g_cfg.waterReactive : 0.5f; }

static void WtrNotePs(void* ps, const DWORD* code) {
    if (!ps || !code || (code[0] >> 16) != 0xFFFF) return;
    const std::string t = ParseShader(code).text + " ";
    // Voda Source / Black Mesa: sampler odrazu, nebo konstanty vodni mlhy / meritka odrazu a lomu. Obecny lom (sklo,
    // horky vzduch) ma jen RefractSampler + g_RefractTint a vodou neni.
    const bool top = t.find(" ReflectSampler=") != std::string::npos;
    const bool hit = top || t.find(" g_WaterFogColor=") != std::string::npos || t.find(" g_ReflectRefractScale=") != std::string::npos;
    std::lock_guard<std::mutex> lk(g_wtrMx);
    int freeSlot = -1, at = -1;
    const int hi = g_wtrHi.load(std::memory_order_relaxed);
    for (int i = 0; i < hi; ++i) {
        void* v = g_wtrPs[i].load(std::memory_order_relaxed);
        if (v == ps) at = i;
        else if (!v && freeSlot < 0) freeSlot = i;
    }
    if (!hit) {
        if (at >= 0) g_wtrPs[at].store(nullptr, std::memory_order_relaxed);  // adresa po uvolnenem shaderu vody
        return;
    }
    if (at < 0) {
        if (freeSlot < 0 && hi < 64) {
            freeSlot = hi;
            g_wtrHi.store(hi + 1, std::memory_order_release);
        }
        if (freeSlot >= 0) {
            g_wtrPsTop[freeSlot].store(top, std::memory_order_relaxed);
            g_wtrPs[freeSlot].store(ps, std::memory_order_release);
        }
    } else {
        g_wtrPsTop[at].store(top, std::memory_order_relaxed);
    }
    if (g_wtrLoggedTxt.size() < 24 && g_wtrLoggedTxt.insert(t).second)
        Log("vodni hladina: pixel shader vody (%s) %s%s", top ? "horni strana" : "zespodu", t.c_str(),
            at < 0 && freeSlot < 0 ? " (tabulka plna)" : "");
}

// H_SetPS (hlavni zarizeni): je nastaveny PS shader vody?
static inline void WtrOnSetPs(void* ps) {
    bool b = false, top = false;
    if (ps) {
        const int hi = g_wtrHi.load(std::memory_order_acquire);
        for (int i = 0; i < hi && !b; ++i)
            if (g_wtrPs[i].load(std::memory_order_relaxed) == ps) {
                b = true;
                top = g_wtrPsTop[i].load(std::memory_order_relaxed);
            }
    }
    g_wtrBound = b;
    g_wtrBoundTop = top;
}

// ps_2_0: def c0, w, w, w, w; mov oC0, c0 (w = WaterReactive)
static IDirect3DPixelShader9* WtrConstPs(IDirect3DDevice9* d) {
    if (g_wtrConstPs) return g_wtrConstPs;
    DWORD w;
    const float f = WtrValue();
    memcpy(&w, &f, sizeof w);
    const DWORD code[] = {0xFFFF0200, 0x05000051, 0xA00F0000, w, w, w, w, 0x02000001, 0x800F0800, 0xA0E40000, 0x0000FFFF};
    if (FAILED(o_CreatePS ? o_CreatePS(d, code, &g_wtrConstPs) : d->CreatePixelShader(code, &g_wtrConstPs)))
        g_wtrConstPs = nullptr;
    return g_wtrConstPs;
}

static bool WtrEnsureZ(IDirect3DDevice9* d, UINT w, UINT h) {
    if (g_wtrZBroken || !w || !h) return false;
    if (g_wtrZ) return true;
    HRESULT hr = d->CreateTexture(w, h, 1, D3DUSAGE_DEPTHSTENCIL, (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z'),
                                  D3DPOOL_DEFAULT, &g_wtrZTex, nullptr);
    if (SUCCEEDED(hr) && g_wtrZTex) hr = g_wtrZTex->GetSurfaceLevel(0, &g_wtrZ);
    if (FAILED(hr) || !g_wtrZ) {
        if (g_wtrZTex) g_wtrZTex->Release();
        g_wtrZTex = nullptr;
        g_wtrZ = nullptr;
        g_wtrZBroken = true;
        Log("WARN: vodni hladina: hloubka %ux%u INTZ nejde vytvorit (0x%08X) - hladina v masce bez zakryti pozdejsimi "
            "draw", w, h, (unsigned)hr);
        return false;
    }
    Log("vodni hladina: vlastni hloubka %ux%u INTZ vytvorena", w, h);
    return true;
}

// Maska se kresli a posila: maska reaktivity, zive obrazovky nebo vodni hladina
static inline bool RmWanted() { return g_rmOn || g_cfg.liveScreens || WtrOn(); }

static void RmReleaseTargets() {
    if (g_rmRT) g_rmRT->Release();
    if (g_rmTex) g_rmTex->Release();
    if (g_wtrZ) g_wtrZ->Release();
    if (g_wtrZTex) g_wtrZTex->Release();
    g_wtrZ = nullptr;
    g_wtrZTex = nullptr;
    if (g_wtrEdgeSurf) g_wtrEdgeSurf->Release();
    if (g_wtrEdgeTex) g_wtrEdgeTex->Release();
    g_wtrEdgeSurf = nullptr;
    g_wtrEdgeTex = nullptr;
    g_wtrZCleared = false;
    g_wtrZDraws = 0;
    g_rmRT = nullptr;
    g_rmTex = nullptr;
    g_rmW = g_rmH = 0;
    g_rmArmed = g_rmCleared = g_rmDirty = false;
    g_rmDraws = 0;
}

static bool RmEnsure(IDirect3DDevice9* d, UINT w, UINT h) {
    if (g_rmBroken || !w || !h) return false;
    if (g_rmRT && (g_rmW != w || g_rmH != h)) RmReleaseTargets();
    if (g_rmRT) return true;
    HRESULT hr = d->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_rmTex, nullptr);
    if (SUCCEEDED(hr) && g_rmTex) hr = g_rmTex->GetSurfaceLevel(0, &g_rmRT);
    if (FAILED(hr) || !g_rmRT) {
        RmReleaseTargets();
        g_rmBroken = true;
        Log("WARN: maska reaktivity: vytvoreni cile %ux%u A8R8G8B8 selhalo (0x%08X) - maska vypnuta do Resetu", w, h,
            (unsigned)hr);
        return false;
    }
    g_rmW = w;
    g_rmH = h;
    Log("maska reaktivity: cil %ux%u A8R8G8B8 vytvoren", w, h);
    return true;
}

// Clear hloubky sceny pred koncem sceny (H_Clear): maska znovu od nuly (3D skybox, svet)
static inline void RmOnZClear(IDirect3DDevice9* d) {
    IDirect3DSurface9* sds = g_sceneDS ? g_sceneDS : g_rmLastDS;
    if (!RmWanted() || d != g_main || g_sceneEndDone || !sds || g_ds != sds) return;
    if (Interop_GetMode() != BMSD_MODE_DLAA) return;
    {  // hloubka sceny s MSAA ([msaa] StripMsaa=0): cil masky je bez MSAA a s ni nejde pouzit (most MSAA stejne nebere)
        D3DSURFACE_DESC dd = {};
        if (FAILED(sds->GetDesc(&dd)) || dd.MultiSampleType != D3DMULTISAMPLE_NONE) {
            static bool s_logged;
            if (!s_logged) {
                s_logged = true;
                Log("maska reaktivity: hloubka sceny s MSAA (%d) - maska se nekresli", (int)dd.MultiSampleType);
            }
            return;
        }
    }
    g_rmArmed = true;
    g_rmCleared = g_rmDirty = false;
    g_rmDraws = 0;
    g_wtrZCleared = false;
    g_wtrZDraws = 0;
    {
        const int up = Interop_ActiveUpscaler(nullptr);
        g_wtrFrame = up == BMSD_UPSCALER_FSR ? g_cfg.waterReactive > 0.0f : up == BMSD_UPSCALER_DLSS && g_cfg.waterDlss;
        g_wtrTopOnly = up == BMSD_UPSCALER_DLSS && g_cfg.waterDlss == 2;
    }
    if (!g_rmLoggedArm) {
        g_rmLoggedArm = true;
        Log("maska reaktivity: prvni nabiti (mazani hloubky sceny %p, draw %u snimku)", (void*)sds, g_drawSeq);
    }
}

enum { RM_NONE = 0, RM_ADD = 1, RM_ALPHA = 2, RM_CLEAR = 3, RM_SCREEN = 4, RM_WATER = 5 };

static inline DWORD RmGetRS(IDirect3DDevice9* d, D3DRENDERSTATETYPE st) {
    DWORD v = 0;
    d->GetRenderState(st, &v);
    return v;
}

// Co s draw udelat (volat jen pro hlavni zarizeni po PreDraw, ktery draw pustil dal)
static inline int RmClassify(IDirect3DDevice9* d) {
    if (!g_rmArmed || d != g_main || OmGuarded() || g_sceneEndDone || !g_rmPersp || !g_sceneRT || g_rt0 != g_sceneRT ||
        !(g_rsColorWrite & 7))
        return RM_NONE;
    // Otevreny okluzni dotaz hry: replay do masky by mu pricetl vzorky podruhe
    if (g_nOcclOpen > 0) return RM_NONE;
    // vodni hladina (nepruhledna i michana); s DLSS a WaterDlss=2 jen horni strana, zespodu jako bez masky (historie)
    if (g_wtrBound && g_wtrFrame && (g_wtrBoundTop || !g_wtrTopOnly)) return RM_WATER;
    if (!g_rsAlphaBlend) {
        if (g_cfg.liveScreens && ScrIsLiveDraw(d)) return RM_SCREEN;
        // Jen zive obrazovky (bez masky reaktivity): nulovat jen zbrani v ruce (viewport Z 0..0.1). Nulovani kazdym
        // nepruhlednym draw po obrazovce stalo ~15-20 % FPS (119 prepnuti cile na snimek); svet pred monitorem
        // kresleny az po nem je vzacny a ztrati jen historii v prekryvu.
        if (!g_rmOn && g_vpMaxZ >= 1.0f) return RM_NONE;
        return g_rmDirty ? RM_CLEAR : RM_NONE;
    }
    if (!g_rmOn) return RM_NONE;  // jen zive obrazovky: pruhledne a aditivni draw se do masky nekresli
    // Jen bezne michani (ADD); MIN / MAX / (REV)SUBTRACT nejsou pruhlednost ani aditivni svetlo
    if (RmGetRS(d, D3DRS_BLENDOP) != D3DBLENDOP_ADD) {
        ++g_rmSt.modulate;
        return RM_NONE;
    }
    if (RmGetRS(d, D3DRS_DEPTHBIAS) || RmGetRS(d, D3DRS_SLOPESCALEDEPTHBIAS)) {
        ++g_rmSt.decal;
        return RM_NONE;
    }
    const DWORD sb = RmGetRS(d, D3DRS_SRCBLEND), db = RmGetRS(d, D3DRS_DESTBLEND);
    if (db == D3DBLEND_ONE && sb != D3DBLEND_ZERO) return RM_ADD;
    if (db == D3DBLEND_INVSRCALPHA && (sb == D3DBLEND_SRCALPHA || sb == D3DBLEND_ONE)) {
        // Pruhledne castice (kour, prach, ohen) maji VS s cProj nebo ViewportTransformScaled (spritecard). Ostatni
        // pruhledne draw (sklo oken a aut, pruhledne modely) stoji ve svete a historie jim pomaha: jen s
        // [upscale] ReactiveGlass=1.
        bool particle = g_curInfo && g_curInfo->vpScaledReg >= 0;
        for (uint8_t i = 0; g_curInfo && i < g_curInfo->nClip && !particle; ++i)
            particle = g_curInfo->clipKind[i] == CK_PROJ;
        if (!particle && !g_cfg.reactiveGlass) {
            ++g_rmSt.glass;
            if (!g_rmLoggedGlass && g_curInfo) {
                g_rmLoggedGlass = true;
                Log("maska reaktivity: pruhledny draw bez castic (sklo apod.) se vynechava, napr. VS %s",
                    g_curInfo->text.c_str());
            }
            return RM_NONE;
        }
        return RM_ALPHA;
    }
    ++g_rmSt.modulate;
    return RM_NONE;
}

// Prepnout zarizeni na cil MASKA (a po draw zpet). Vraci false = replay se nedela (MRT, chyba).
struct RmSaved {
    D3DVIEWPORT9 vp;
    RECT sc;
    DWORD cw, zw, ab, sb, db, bop, sep, sba, dba, bopa, sp, sf, szf, ccwp, ccwf, ccwzf;
    bool wz;                      // RM_WATER: kresli se s vlastni hloubkou hladiny
    DWORD se;                     // RM_WATER s vlastni hloubkou: STENCILENABLE hry
    DWORD srgb;                   // RM_WATER: SRGBWRITEENABLE hry
    IDirect3DSurface9* ds;        // RM_WATER s vlastni hloubkou: hloubka hry (jen ukazatel)
    DWORD fog, at;                // RM_SCREEN, RM_WATER
    IDirect3DPixelShader9* ps;    // RM_SCREEN, RM_WATER: pixel shader hry (drzena reference do RmEnd)
};

static bool RmBegin(IDirect3DDevice9* d, int kind, RmSaved& s) {
    IDirect3DSurface9* rt1 = nullptr;
    if (SUCCEEDED(d->GetRenderTarget(1, &rt1)) && rt1) {
        rt1->Release();
        ++g_rmSt.mrt;
        return false;
    }
    if (!RmEnsure(d, g_sceneW, g_sceneH)) return false;
    s.ps = nullptr;
    if (kind == RM_SCREEN && !ScrWhitePs(d)) return false;
    if (kind == RM_WATER && !WtrConstPs(d)) return false;
    if (FAILED(d->GetViewport(&s.vp))) return false;
    d->GetScissorRect(&s.sc);
    s.cw = RmGetRS(d, D3DRS_COLORWRITEENABLE);
    s.zw = RmGetRS(d, D3DRS_ZWRITEENABLE);
    s.ab = RmGetRS(d, D3DRS_ALPHABLENDENABLE);
    s.sb = RmGetRS(d, D3DRS_SRCBLEND);
    s.db = RmGetRS(d, D3DRS_DESTBLEND);
    s.bop = RmGetRS(d, D3DRS_BLENDOP);
    s.sep = RmGetRS(d, D3DRS_SEPARATEALPHABLENDENABLE);
    s.sba = RmGetRS(d, D3DRS_SRCBLENDALPHA);
    s.dba = RmGetRS(d, D3DRS_DESTBLENDALPHA);
    s.bopa = RmGetRS(d, D3DRS_BLENDOPALPHA);
    s.sp = RmGetRS(d, D3DRS_STENCILPASS);
    s.sf = RmGetRS(d, D3DRS_STENCILFAIL);
    s.szf = RmGetRS(d, D3DRS_STENCILZFAIL);
    s.ccwp = RmGetRS(d, D3DRS_CCW_STENCILPASS);
    s.ccwf = RmGetRS(d, D3DRS_CCW_STENCILFAIL);
    s.ccwzf = RmGetRS(d, D3DRS_CCW_STENCILZFAIL);
    if (FAILED(o_SetRT(d, 0, g_rmRT))) {
        ++g_rmSt.fail;
        o_SetRT(d, 0, g_sceneRT);
        o_SetViewport(d, &s.vp);
        d->SetScissorRect(&s.sc);
        return false;
    }
    s.wz = false;
    if (kind == RM_WATER && g_cfg.waterOccl && g_ds && WtrEnsureZ(d, g_sceneW, g_sceneH)) {
        s.ds = g_ds;
        if (SUCCEEDED(o_SetDS(d, g_wtrZ))) s.wz = true;
        else o_SetDS(d, s.ds);
    }
    if (!g_rmCleared) {
        // SetRenderTarget nastavil viewport na cely cil -> Clear smaze celou masku
        o_Clear(d, 0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
        g_rmCleared = true;
    }
    if (s.wz && !g_wtrZCleared) {
        o_Clear(d, 0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
        g_wtrZCleared = true;
    }
    o_SetViewport(d, &s.vp);  // SetRenderTarget(0) viewport i scissor resetoval
    d->SetScissorRect(&s.sc);
    o_SetRenderState(d, D3DRS_ZWRITEENABLE, FALSE);
    o_SetRenderState(d, D3DRS_STENCILPASS, D3DSTENCILOP_KEEP);
    o_SetRenderState(d, D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
    o_SetRenderState(d, D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP);
    o_SetRenderState(d, D3DRS_CCW_STENCILPASS, D3DSTENCILOP_KEEP);
    o_SetRenderState(d, D3DRS_CCW_STENCILFAIL, D3DSTENCILOP_KEEP);
    o_SetRenderState(d, D3DRS_CCW_STENCILZFAIL, D3DSTENCILOP_KEEP);
    if (kind == RM_ADD) {
        o_SetRenderState(d, D3DRS_COLORWRITEENABLE, s.cw & 7);
    } else if (kind == RM_ALPHA) {
        o_SetRenderState(d, D3DRS_COLORWRITEENABLE, D3DCOLORWRITEENABLE_ALPHA);
        o_SetRenderState(d, D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
        o_SetRenderState(d, D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
        o_SetRenderState(d, D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
        o_SetRenderState(d, D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
    } else if (kind == RM_SCREEN) {
        // nepruhledny draw hry s vlastnim PS: RGBA = 1 (mlha a alfa test by vysledek zmenily)
        s.fog = RmGetRS(d, D3DRS_FOGENABLE);
        s.at = RmGetRS(d, D3DRS_ALPHATESTENABLE);
        d->GetPixelShader(&s.ps);
        o_SetRenderState(d, D3DRS_COLORWRITEENABLE, 0xF);
        o_SetRenderState(d, D3DRS_FOGENABLE, FALSE);
        o_SetRenderState(d, D3DRS_ALPHATESTENABLE, FALSE);
        ScrSetPs(d, g_scrWhitePs);
    } else if (kind == RM_WATER) {
        // draw hladiny s vlastnim PS: RGBA = WaterReactive, bez michani (hodnota se nescita s tim, co uz v masce je)
        s.fog = RmGetRS(d, D3DRS_FOGENABLE);
        s.at = RmGetRS(d, D3DRS_ALPHATESTENABLE);
        d->GetPixelShader(&s.ps);
        o_SetRenderState(d, D3DRS_COLORWRITEENABLE, 0xF);
        o_SetRenderState(d, D3DRS_ALPHABLENDENABLE, FALSE);
        o_SetRenderState(d, D3DRS_FOGENABLE, FALSE);
        o_SetRenderState(d, D3DRS_ALPHATESTENABLE, FALSE);
        // hodnota masky je linearni cislo, ne barva: bez prevodu na sRGB (hra ho ma pri kresleni sceny zapnuty)
        s.srgb = RmGetRS(d, D3DRS_SRGBWRITEENABLE);
        o_SetRenderState(d, D3DRS_SRGBWRITEENABLE, FALSE);
        if (s.wz) {
            // vlastni hloubka: zapis zapnout, stencil hry vypnout (stencil vlastni hloubky nema obsah hry)
            s.se = RmGetRS(d, D3DRS_STENCILENABLE);
            o_SetRenderState(d, D3DRS_ZWRITEENABLE, TRUE);
            o_SetRenderState(d, D3DRS_STENCILENABLE, FALSE);
        }
        ScrSetPs(d, g_wtrConstPs);
    } else {  // RM_CLEAR
        o_SetRenderState(d, D3DRS_COLORWRITEENABLE, 0xF);
        o_SetRenderState(d, D3DRS_ALPHABLENDENABLE, TRUE);
        o_SetRenderState(d, D3DRS_SRCBLEND, D3DBLEND_ZERO);
        o_SetRenderState(d, D3DRS_DESTBLEND, D3DBLEND_ZERO);
        o_SetRenderState(d, D3DRS_BLENDOP, D3DBLENDOP_ADD);  // ZERO/ZERO mazou jen s ADD (MIN / MAX faktory ignoruji)
        o_SetRenderState(d, D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    }
    return true;
}

static void RmEnd(IDirect3DDevice9* d, int kind, const RmSaved& s) {
    o_SetRT(d, 0, g_sceneRT);
    if (s.wz) {
        o_SetDS(d, s.ds);
        o_SetRenderState(d, D3DRS_STENCILENABLE, s.se);
        ++g_wtrZDraws;
    }
    o_SetViewport(d, &s.vp);
    d->SetScissorRect(&s.sc);
    o_SetRenderState(d, D3DRS_COLORWRITEENABLE, s.cw);
    o_SetRenderState(d, D3DRS_ZWRITEENABLE, s.zw);
    o_SetRenderState(d, D3DRS_STENCILPASS, s.sp);
    o_SetRenderState(d, D3DRS_STENCILFAIL, s.sf);
    o_SetRenderState(d, D3DRS_STENCILZFAIL, s.szf);
    o_SetRenderState(d, D3DRS_CCW_STENCILPASS, s.ccwp);
    o_SetRenderState(d, D3DRS_CCW_STENCILFAIL, s.ccwf);
    o_SetRenderState(d, D3DRS_CCW_STENCILZFAIL, s.ccwzf);
    if (kind == RM_ALPHA) {
        o_SetRenderState(d, D3DRS_SEPARATEALPHABLENDENABLE, s.sep);
        o_SetRenderState(d, D3DRS_SRCBLENDALPHA, s.sba);
        o_SetRenderState(d, D3DRS_DESTBLENDALPHA, s.dba);
        o_SetRenderState(d, D3DRS_BLENDOPALPHA, s.bopa);
    } else if (kind == RM_SCREEN) {
        o_SetRenderState(d, D3DRS_FOGENABLE, s.fog);
        o_SetRenderState(d, D3DRS_ALPHATESTENABLE, s.at);
        ScrSetPs(d, s.ps);
        if (s.ps) s.ps->Release();
    } else if (kind == RM_WATER) {
        o_SetRenderState(d, D3DRS_SRGBWRITEENABLE, s.srgb);
        o_SetRenderState(d, D3DRS_ALPHABLENDENABLE, s.ab);
        o_SetRenderState(d, D3DRS_FOGENABLE, s.fog);
        o_SetRenderState(d, D3DRS_ALPHATESTENABLE, s.at);
        ScrSetPs(d, s.ps);
        if (s.ps) s.ps->Release();
    } else if (kind == RM_CLEAR) {
        o_SetRenderState(d, D3DRS_ALPHABLENDENABLE, s.ab);
        o_SetRenderState(d, D3DRS_SRCBLEND, s.sb);
        o_SetRenderState(d, D3DRS_DESTBLEND, s.db);
        o_SetRenderState(d, D3DRS_BLENDOP, s.bop);
        o_SetRenderState(d, D3DRS_SEPARATEALPHABLENDENABLE, s.sep);
    }
}

// Replay draw do masky (volat z H_Draw* po PreDraw, pred puvodnim draw). draw = volani originalni funkce draw.
template <class F>
static inline void RmReplay(IDirect3DDevice9* d, F draw) {
    if (!g_rmArmed) return;  // rychla cesta: maska vypnuta / snimek bez sceny
    const int kind = RmClassify(d);
    if (kind == RM_NONE) return;
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    RmSaved s;
    if (RmBegin(d, kind, s)) {
        draw();
        RmEnd(d, kind, s);
        if (kind == RM_CLEAR) {
            ++g_rmSt.clear;
        } else {
            // hladinu s vlastni hloubkou zakryje pruchod na konci sceny (i zbrani v ruce): nulovani kvuli ni netreba
            if (!(kind == RM_WATER && s.wz)) g_rmDirty = true;
            ++g_rmDraws;
            ++(kind == RM_ADD ? g_rmSt.add : kind == RM_SCREEN ? g_rmSt.screen : kind == RM_WATER ? g_rmSt.water : g_rmSt.alpha);
            if (kind == RM_WATER && !g_wtrLogged) {
                g_wtrLogged = true;
                Log("vodni hladina: prvni draw hladiny do masky (hodnota %.2f, michani hry %d, viewport %u,%u %ux%u, %s)",
                    WtrValue(), (int)(s.ab != 0), (unsigned)s.vp.X, (unsigned)s.vp.Y, (unsigned)s.vp.Width,
                    (unsigned)s.vp.Height, s.wz ? "vlastni hloubka" : "hloubka sceny v okamziku draw");
            }
            if (kind == RM_SCREEN && !g_scrLogged) {
                g_scrLogged = true;
                Log("zive obrazovky: prvni draw obrazovky do masky (textura %p = cil jineho pohledu, viewport %u,%u "
                    "%ux%u)", (void*)g_tex4[0], (unsigned)s.vp.X, (unsigned)s.vp.Y, (unsigned)s.vp.Width,
                    (unsigned)s.vp.Height);
            }
            if (kind != RM_SCREEN && kind != RM_WATER && !g_rmLoggedFirst) {
                g_rmLoggedFirst = true;
                Log("maska reaktivity: prvni %s draw do masky (cil %p %ux%u, viewport %u,%u %ux%u)",
                    kind == RM_ADD ? "aditivni" : "pruhledny", (void*)g_rmRT, g_rmW, g_rmH, (unsigned)s.vp.X,
                    (unsigned)s.vp.Y, (unsigned)s.vp.Width, (unsigned)s.vp.Height);
            }
        }
    }
    QueryPerformanceCounter(&t1);
    g_rmSt.qpc += (uint64_t)(t1.QuadPart - t0.QuadPart);
}

// Kopie masky a shadery pro zuzeni hladiny ([upscale] WaterEdge); false = zuzeni se tento snimek nedela
static bool WtrEdgeEnsure(IDirect3DDevice9* d) {
    if (g_wtrEdgeBroken) return false;
    const char* what = nullptr;
    HRESULT hr = S_OK;
    if (!g_wtrEdgeTex) {
        hr = d->CreateTexture(g_rmW, g_rmH, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_wtrEdgeTex,
                              nullptr);
        if (SUCCEEDED(hr) && g_wtrEdgeTex) hr = g_wtrEdgeTex->GetSurfaceLevel(0, &g_wtrEdgeSurf);
        if (FAILED(hr) || !g_wtrEdgeSurf) what = "kopie masky";
    }
    if (!what && !g_wtrEdgeVs) {
        hr = o_CreateVS ? o_CreateVS(d, (const DWORD*)kWaterEdgeVs, &g_wtrEdgeVs)
                        : d->CreateVertexShader((const DWORD*)kWaterEdgeVs, &g_wtrEdgeVs);
        if (FAILED(hr) || !g_wtrEdgeVs) what = "vertex shader";
    }
    if (!what && !g_wtrEdgePs) {
        const int r = g_cfg.waterEdge;
        const DWORD* code = (const DWORD*)(r <= 1 ? kWaterEdge1Ps : r == 2 ? kWaterEdge2Ps : kWaterEdge3Ps);
        hr = o_CreatePS ? o_CreatePS(d, code, &g_wtrEdgePs) : d->CreatePixelShader(code, &g_wtrEdgePs);
        if (FAILED(hr) || !g_wtrEdgePs) what = "pixel shader";
    }
    if (what) {
        g_wtrEdgeBroken = true;
        Log("WARN: vodni hladina: zuzeni u zakryti (WaterEdge) nejde pripravit (%s, 0x%08X) - hladina v masce bez "
            "zuzeni", what, (unsigned)hr);
        return false;
    }
    return true;
}

// Konec sceny (ScenePrep): vynulovat masku tam, kde hladinu zakryva neco blizsiho v hotove hloubce sceny. Stav hry se
// uklada a vraci jako u davky MV objektu (state block + cile, viewport, scissor; hooky behem toho jen propousteji).
static void WtrResolve(IDirect3DDevice9* d) {
    if (!g_wtrZDraws || !g_rmRT || !g_rmCleared || !g_wtrZTex || !g_sceneDS) return;
    if (!g_wtrKillPs) {
        if (FAILED(o_CreatePS ? o_CreatePS(d, (const DWORD*)kWaterKillPs, &g_wtrKillPs)
                              : d->CreatePixelShader((const DWORD*)kWaterKillPs, &g_wtrKillPs)))
            g_wtrKillPs = nullptr;
        if (!g_wtrKillPs) {
            if (!g_wtrResolveLogged) {
                g_wtrResolveLogged = true;
                Log("WARN: vodni hladina: shader pruchodu zakryti nejde vytvorit - hladina v masce bez zakryti");
            }
            return;
        }
    }
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    g_omGuardThread = GetCurrentThreadId();
    IDirect3DStateBlock9* sb = nullptr;
    if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) {
        g_omGuardThread = 0;
        ++g_rmSt.fail;
        return;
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
        ok = SUCCEEDED(o_SetRT(d, 0, g_rmRT)) && SUCCEEDED(o_SetDS(d, g_sceneDS));
    }
    if (ok) {
        static const DWORD rs[][2] = {
            {D3DRS_ZENABLE, D3DZB_TRUE}, {D3DRS_ZFUNC, D3DCMP_GREATER}, {D3DRS_ZWRITEENABLE, FALSE},
            {D3DRS_ALPHABLENDENABLE, FALSE}, {D3DRS_ALPHATESTENABLE, FALSE}, {D3DRS_STENCILENABLE, FALSE},
            {D3DRS_CULLMODE, D3DCULL_NONE}, {D3DRS_FOGENABLE, FALSE}, {D3DRS_COLORWRITEENABLE, 0xF},
            {D3DRS_SCISSORTESTENABLE, FALSE}, {D3DRS_CLIPPLANEENABLE, 0}, {D3DRS_SRGBWRITEENABLE, FALSE},
            {D3DRS_FILLMODE, D3DFILL_SOLID}, {D3DRS_DEPTHBIAS, 0}, {D3DRS_SLOPESCALEDEPTHBIAS, 0}};
        for (const auto& r : rs) d->SetRenderState((D3DRENDERSTATETYPE)r[0], r[1]);
        d->SetTexture(0, g_wtrZTex);
        d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
        d->SetVertexShader(nullptr);
        d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        ScrSetPs(d, g_wtrKillPs);
        // odstup 4 kroky D24: hloubka hladiny prectena z textury a znovu zapsana se smi lisit o zaokrouhleni
        const float c0[4] = {4.0f / 16777215.0f, 0.0f, 0.0f, 0.0f};
        d->SetPixelShaderConstantF(0, c0, 1);
        const float w = (float)g_rmW - 0.5f, h = (float)g_rmH - 0.5f;
        const float v[4][6] = {{-0.5f, -0.5f, 0.5f, 1.0f, 0.0f, 0.0f}, {w, -0.5f, 0.5f, 1.0f, 1.0f, 0.0f},
                               {-0.5f, h, 0.5f, 1.0f, 0.0f, 1.0f},     {w, h, 0.5f, 1.0f, 1.0f, 1.0f}};
        o_DrawPrimUP(d, D3DPT_TRIANGLESTRIP, 2, v, sizeof v[0]);
        ++g_rmSt.resolve;
        if (!g_wtrResolveLogged) {
            g_wtrResolveLogged = true;
            Log("vodni hladina: prvni pruchod zakryti na konci sceny (maska %ux%u, draw hladiny %u)", g_rmW, g_rmH,
                g_wtrZDraws);
        }
        // Zuzeni hladiny u toho, co ji zakryva (WaterEdge px): kopie masky po zakryti, pak pruchod, ktery pixel hladiny
        // s pixelem bez masky v okoli vynuluje (cil je dal maska, bez testu hloubky)
        if (g_cfg.waterEdge > 0 && WtrEdgeEnsure(d) &&
            SUCCEEDED(o_StretchRect(d, g_rmRT, nullptr, g_wtrEdgeSurf, nullptr, D3DTEXF_POINT))) {
            d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
            d->SetTexture(1, g_wtrEdgeTex);
            d->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_POINT);
            d->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
            d->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            d->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            d->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            d->SetSamplerState(1, D3DSAMP_SRGBTEXTURE, FALSE);
            d->SetVertexShader(g_wtrEdgeVs);
            d->SetFVF(D3DFVF_XYZW | D3DFVF_TEX1);
            ScrSetPs(d, g_wtrEdgePs);
            const float iw = 1.0f / (float)g_rmW, ih = 1.0f / (float)g_rmH;
            // hodnota hladiny tak, jak ji cil A8R8G8B8 ulozil (8 bitu)
            const float c1[4] = {iw, ih, floorf(WtrValue() * 255.0f + 0.5f) / 255.0f, 0.0f};
            d->SetPixelShaderConstantF(1, c1, 1);
            // ctyruhelnik v prostoru orezu posunuty o pul pixelu: stred pixelu i cte texel i (D3D9)
            const float x0 = -1.0f - iw, x1 = 1.0f - iw, y0 = 1.0f + ih, y1 = -1.0f + ih;
            const float q[4][6] = {{x0, y0, 0.5f, 1.0f, 0.0f, 0.0f}, {x1, y0, 0.5f, 1.0f, 1.0f, 0.0f},
                                   {x0, y1, 0.5f, 1.0f, 0.0f, 1.0f}, {x1, y1, 0.5f, 1.0f, 1.0f, 1.0f}};
            o_DrawPrimUP(d, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]);
            ++g_rmSt.edge;
            if (!g_wtrEdgeLogged) {
                g_wtrEdgeLogged = true;
                Log("vodni hladina: prvni zuzeni u zakryti (WaterEdge %d px, hodnota hladiny %.4f)", g_cfg.waterEdge,
                    c1[2]);
            }
        }
    } else {
        ++g_rmSt.fail;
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
    g_wtrZDraws = 0;
    QueryPerformanceCounter(&t1);
    g_rmSt.qpc += (uint64_t)(t1.QuadPart - t0.QuadPart);
}

// Most (SceneBridge): cil masky pro tento snimek, nullptr = bez masky
static IDirect3DSurface9* RmForBridge(uint32_t* draws) {
    *draws = 0;
    if (!RmWanted() || !g_rmRT || !g_rmCleared || !g_rmDraws || g_rmW != g_sceneW || g_rmH != g_sceneH) return nullptr;
    *draws = g_rmDraws;
    ++g_rmSt.masked;
    return g_rmRT;
}

static void RmFrameEnd() {
    if (RmWanted()) ++g_rmSt.frames;
    if (g_sceneDS) g_rmLastDS = g_sceneDS;
    g_rmArmed = g_rmCleared = g_rmDirty = false;
    g_rmDraws = 0;
    g_wtrZCleared = false;
    g_wtrZDraws = 0;
    g_rmPersp = false;
}

static void RmBeforeReset() {
    RmReleaseTargets();
    g_rmLastDS = nullptr;
    g_rmBroken = false;
    if (g_scrWhitePs) g_scrWhitePs->Release();
    g_scrWhitePs = nullptr;
    if (g_wtrConstPs) g_wtrConstPs->Release();
    g_wtrConstPs = nullptr;
    if (g_wtrKillPs) g_wtrKillPs->Release();
    g_wtrKillPs = nullptr;
    if (g_wtrEdgeVs) g_wtrEdgeVs->Release();
    if (g_wtrEdgePs) g_wtrEdgePs->Release();
    g_wtrEdgeVs = nullptr;
    g_wtrEdgePs = nullptr;
    g_wtrEdgeBroken = false;
    g_wtrZBroken = false;
    g_wtrBound = false;
    memset(g_scrView, 0, sizeof g_scrView);
    g_scrLastSurf = nullptr;
}

// Cast radku "vykon" (interop.cpp): prazdne pri vypnute masce; volani pocitadla vynuluje
void ProxyReactivePerf(char* buf, size_t n) {
    if (!n) return;
    buf[0] = 0;
    if (RmWanted() && g_rmSt.frames) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        const double fr = (double)g_rmSt.frames;
        snprintf(buf, n,
                 " | maska: %.0f %% snimku, na snimek adit %.1f pruhl %.1f obrazovky %.2f voda %.2f (zakryti %.2f zuzeni %.2f) nulovani %.1f (vynech. decal "
                 "%.1f sklo %.1f blend %.1f MRT %u chyb %u), CPU %.3f ms",
                 100.0 * g_rmSt.masked / fr, g_rmSt.add / fr, g_rmSt.alpha / fr, g_rmSt.screen / fr, g_rmSt.water / fr, g_rmSt.resolve / fr, g_rmSt.edge / fr,
                 g_rmSt.clear / fr,
                 g_rmSt.decal / fr,
                 g_rmSt.glass / fr, g_rmSt.modulate / fr, g_rmSt.mrt, g_rmSt.fail,
                 1000.0 * (double)g_rmSt.qpc / (double)f.QuadPart / fr);
    }
    memset(&g_rmSt, 0, sizeof g_rmSt);
}
