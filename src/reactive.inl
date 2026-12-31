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
// Cena: jedno prepnuti cile + ~10 stavu a draw navic na kazdy pruhledny draw (a nepruhledny po nem).

#include "water_kill_ps.h"  // kWaterKillPs (src/shaders/water.hlsl)
#include "water_kill_keep_ps.h"  // kWaterKillKeepPs
#include "lasertex_ps.h"    // kLasTexPs (src/shaders/lasermask.hlsl)
#include "water_edge_vs.h"   // kWaterEdgeVs: zuzeni hladiny u toho, co ji zakryva ([upscale] WaterEdge)
#include "water_edge1_ps.h"  // kWaterEdge1Ps
#include "water_edge2_ps.h"  // kWaterEdge2Ps
#include "water_edge3_ps.h"  // kWaterEdge3Ps

static IDirect3DTexture9* g_rmTex;
static IDirect3DSurface9* g_rmRT;
static UINT g_rmW, g_rmH;
static bool g_rmBroken;       // vytvoreni cile selhalo -> do Resetu nic
static bool g_rmArmed;        // tento snimek: hloubka sceny smazana, replay povolen
static bool g_rmCleared;      // od nabiti uz maska smazana (prvni replay)
static bool g_rmDirty;        // od smazani uz byl pruhledny replay (nepruhledne draw ji pak nuluji)
static bool g_rmPersp;        // posledni PreDraw: perspektivni draw hlavniho pohledu
static unsigned g_rmDraws;    // pruhlednych replayu od posledniho smazani masky (0 = maska se neposila)
static unsigned g_rmScreenDraws; // z toho zive obrazovky (RGBA = 1)
static unsigned g_rmArcDraws; // z toho elektricke vyboje s FSR (g_lasArcPs, 248/255)
static bool g_rmLoggedArm, g_rmLoggedFirst, g_rmLoggedGlass;
static IDirect3DSurface9* g_rmLastDS;  // depth-stencil sceny minuleho snimku (jen identita; g_sceneDS se nuluje v Present)
// Statistika intervalu radku "vykon" (RmPerf)
static struct {
    unsigned frames, masked, add, alpha, alphaOff, mist, clear, decal, modulate, mrt, fail, glass, screen, water, resolve, edge, laser,
        scroll, laserTex, arcSpr, arcSprNoUv, addFlat;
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
static const int kWtrPsMax = 128;
static std::atomic<void*> g_wtrPs[kWtrPsMax];
// 0 = hladina zespodu, 1 = horni strana (ma sampler odrazu ReflectSampler), 2 = horni strana s barevnou vrstvou
// (BaseTextureSampler: pena a povlak na sesti hladinach v Blue Shiftu)
static std::atomic<uint8_t> g_wtrPsKind[kWtrPsMax];
static std::atomic<int> g_wtrHi;  // pocet pouzitych mist tabulky (horni mez)
static std::mutex g_wtrMx;        // zapis do tabulky + mnozina vypsanych shaderu
static std::unordered_set<std::string> g_wtrLoggedTxt;
static bool g_wtrBound;           // hra ma nastaveny PS vody
static bool g_wtrBoundTop;        // ... a je to horni strana hladiny (pohled shora, s odrazem)
static bool g_wtrBoundBase;       // ... a hladina ma barevnou vrstvu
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
static IDirect3DPixelShader9* g_wtrKillKeepPs;  // nemaze castice a vyboje pred schovanou vodou (potrebuje kopii masky)
static bool g_wtrResolveLogged;
// Vlastni hloubka pletiv ([debug] SurfFix bit 64): draty se kresli sem a do hloubky sceny az na konci sceny (MeshZMerge).
// Primo v hloubce sceny by behem kresleni zakryvaly hernim dotazum svetla lamp a kour, ktery hra kresli po pletivu.
static IDirect3DTexture9* g_meshZTex;
static IDirect3DSurface9* g_meshZ;
static UINT g_meshZW, g_meshZH;
static bool g_meshZBroken;        // INTZ nejde vytvorit -> do Resetu bez hloubky dratu
static bool g_meshZCleared;       // od posledniho mazani hloubky sceny uz smazana
static unsigned g_meshZDraws;     // draw pletiv od posledniho mazani hloubky sceny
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
static bool g_wtrBaseSkip;        // tento snimek hladina s barevnou vrstvou do masky nejde (DLSS, SurfFix bit 1024)

static inline bool WtrOn() { return g_cfg.waterReactive > 0.0f || g_cfg.waterDlss; }
// Hodnota hladiny v masce: sila pro FSR; s vypnutym WaterReactive (jen DLSS) pevna znacka
static inline float WtrValue() { return g_cfg.waterReactive > 0.0f ? g_cfg.waterReactive : 0.5f; }

// [upscale] ScrollWaterDlss / ScrollReactive: rozpoznani vody mezi posouvanymi plochami (ScrlWaterKind, RmClassify).
// Voda je hladina kreslena shaderem Refract (krome rek ze sady 9 otisku a skla nadrze) nebo textura ze sady 8 otisku.
// S obema vypinaci (ScrollWaterDlss=0 a ScrollReactive=1) se nic nepoznava a znaceni je jako pred touto zmenou.
static inline bool ScrlWaterOn() {
    return g_cfg.scrollFix && (g_cfg.scrollReactive < 1.0f || g_cfg.scrollWaterDlss > 0);
}
// Shadery Refract, kterymi hra muze kreslit vodni hladinu: PS -> stage normaly. Vlastni mnozina, tabulka hladiny Water
// (g_wtrPs) se timto neplni; cte se jen u posouvaneho kresleni (jako g_scrPs u zivych obrazovek).
struct ScrlRefrPs {
    int st;           // stage normalove mapy (0 - 3)
    uint8_t said;     // 1 = text shaderu uz vypsan jako voda, 2 = jako reka ze sady 9
    std::string txt;  // tabulka konstant (do logu)
};
static std::mutex g_scrlRefrMx;
static std::unordered_map<void*, ScrlRefrPs> g_scrlRefrPs;
static std::unordered_set<std::string> g_scrlRefrLoggedTxt;  // pod g_scrlRefrMx

// Z WtrNotePs (H_CreatePS); t = text tabulky konstant shaderu s mezerou na konci
static void ScrlRefrNote(void* ps, const std::string& t) {
    if (!ScrlWaterOn()) return;
    // Lom s normalou ve stage 0 - 3; cloak ma navic BaseSampler, portal FlowmapSampler. Odstin lomu z textury bez odlesku
    // prostredi ma jen sklo nadrze (tank_glass001); vsechny vodni hladiny maji EnvmapSampler.
    const size_t ns = t.find(" NormalSampler=s");
    int st = -1;
    if (ns != std::string::npos && t.find(" RefractSampler=") != std::string::npos &&
        t.find(" BaseSampler=") == std::string::npos && t.find(" FlowmapSampler=") == std::string::npos &&
        !(t.find(" RefractTintSampler=") != std::string::npos && t.find(" EnvmapSampler=") == std::string::npos))
        st = atoi(t.c_str() + ns + 16);
    std::lock_guard<std::mutex> lk(g_scrlRefrMx);
    if (st >= 0 && st < 4) g_scrlRefrPs[ps] = ScrlRefrPs{st, 0, t};
    else g_scrlRefrPs.erase(ps);  // adresa po uvolnenem shaderu
}

static void WtrNotePs(void* ps, const DWORD* code) {
    if (!ps || !code || (code[0] >> 16) != 0xFFFF) return;
    const std::string t = ParseShader(code).text + " ";
    ScrlRefrNote(ps, t);
    // Voda Source / Black Mesa: sampler odrazu, nebo konstanty vodni mlhy / meritka odrazu a lomu. Obecny lom (sklo,
    // horky vzduch) ma jen RefractSampler + g_RefractTint a vodou neni.
    const bool top = t.find(" ReflectSampler=") != std::string::npos;
    bool hit = top || t.find(" g_WaterFogColor=") != std::string::npos || t.find(" g_ReflectRefractScale=") != std::string::npos;
    const uint8_t kind = !top ? 0 : t.find(" BaseTextureSampler=") != std::string::npos ? 2 : 1;
    // Leskle podlahy a okna (LightmappedReflective) maji taky ReflectSampler, vodou ale nejsou: voda nikdy nema
    // g_FresnelConstants ani EnvMapMaskSampler
    if (hit && (g_cfg.surfFix & 8) &&
        (t.find(" g_FresnelConstants=") != std::string::npos || t.find(" EnvMapMaskSampler=") != std::string::npos))
        hit = false;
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
        if (freeSlot < 0 && hi < kWtrPsMax) {
            freeSlot = hi;
            g_wtrHi.store(hi + 1, std::memory_order_release);
        }
        if (freeSlot >= 0) {
            g_wtrPsKind[freeSlot].store(kind, std::memory_order_relaxed);
            g_wtrPs[freeSlot].store(ps, std::memory_order_release);
        } else {
            static bool s_full;  // pod g_wtrMx
            if (!s_full) {
                s_full = true;
                Log("WARN: vodni hladina: tabulka shaderu vody je plna (%d), dalsi hladina se neoznaci", kWtrPsMax);
            }
        }
    } else {
        g_wtrPsKind[at].store(kind, std::memory_order_relaxed);
    }
    if (g_wtrLoggedTxt.size() < 24 && g_wtrLoggedTxt.insert(t).second)
        Log("vodni hladina: pixel shader vody (%s) %s%s", kind == 2 ? "horni strana s barevnou vrstvou" : top ? "horni strana" : "zespodu", t.c_str(),
            at < 0 && freeSlot < 0 ? " (tabulka plna)" : "");
}

// H_SetPS (hlavni zarizeni): je nastaveny PS shader vody?
static inline void WtrOnSetPs(void* ps) {
    bool b = false;
    uint8_t kind = 0;
    if (ps) {
        const int hi = g_wtrHi.load(std::memory_order_acquire);
        for (int i = 0; i < hi && !b; ++i)
            if (g_wtrPs[i].load(std::memory_order_relaxed) == ps) {
                b = true;
                kind = g_wtrPsKind[i].load(std::memory_order_relaxed);
            }
    }
    g_wtrBound = b;
    g_wtrBoundTop = kind != 0;
    g_wtrBoundBase = kind == 2;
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

static void MeshZRelease() {
    if (g_meshZ) g_meshZ->Release();
    if (g_meshZTex) g_meshZTex->Release();
    g_meshZ = nullptr;
    g_meshZTex = nullptr;
    g_meshZCleared = false;
    g_meshZDraws = 0;
}

static bool MeshZEnsure(IDirect3DDevice9* d, UINT w, UINT h) {
    if (g_meshZBroken || !w || !h) return false;
    if (g_meshZ && g_meshZW == w && g_meshZH == h) return true;
    MeshZRelease();
    HRESULT hr = d->CreateTexture(w, h, 1, D3DUSAGE_DEPTHSTENCIL, (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z'),
                                  D3DPOOL_DEFAULT, &g_meshZTex, nullptr);
    if (SUCCEEDED(hr) && g_meshZTex) hr = g_meshZTex->GetSurfaceLevel(0, &g_meshZ);
    if (FAILED(hr) || !g_meshZ) {
        MeshZRelease();
        g_meshZBroken = true;
        Log("WARN: pletivo: hloubka %ux%u INTZ nejde vytvorit (0x%08X) - draty bez hloubky", w, h, (unsigned)hr);
        return false;
    }
    g_meshZW = w;
    g_meshZH = h;
    Log("pletivo: vlastni hloubka %ux%u INTZ vytvorena", w, h);
    return true;
}

// Laserove paprsky ([upscale] LaserFix): paprsek (env_beam / env_laser, miny, vez) je animovany (posun textury, sum),
// plocha paprsku ale ma jen MV kamery, takze ho DLSS / FSR prumeruji a vypada klidneji nez ve hre bez modu. Draw
// s texturou laseru ve stage 0 se proto zopakuje do masky jako vodni hladina: vlastni PS s konstantou ve vsech ctyrech
// kanalech (hodnota o par kroku jina nez hladina, aby ji zuzeni hladiny - WaterEdge - nebralo jako vodu), bez michani,
// hloubka sceny v okamziku draw. Helper ji bere stejne jako hladinu: DLSS (s WaterDlss) MV mimo obraz, FSR reactive.
// Textura se pozna podle otisku dat (FNV-1a 64 jedne mipmapy) pri nahrani hrou: LockRect / UnlockRect textury nebo
// povrchu, UpdateTexture / UpdateSurface ze systemove pameti. Tabulka otisku je src/laser_tex.inl (generuje
// tools/testauto/lasery/gen_laser_table.py ze souboru hry). Tytez ukazatel nove vytvorene textury se z tabulky maze.
#include "laser_tex.inl"

static const uint32_t kLasDxt1 = MAKEFOURCC('D', 'X', 'T', '1'), kLasDxt5 = MAKEFOURCC('D', 'X', 'T', '5');
struct LasSlot {
    std::atomic<void*> tex;
    uint32_t fmt;   // GetLevelDesc(0) textury v okamziku oznaceni (kontrola, ze ukazatel stale patri teze texture)
    uint16_t w, h;
    int entry;      // polozka kLaserTex
};
static LasSlot g_lasSlot[256];
static std::atomic<int> g_lasHi;      // pocet pouzitych mist (horni mez)
static std::atomic<int> g_lasCount;   // oznacenych textur
static std::mutex g_lasMx;            // zapis do tabulky, sledovane zamky, hacky vtable
static bool g_lasHooked;
static bool g_lasEnFrame;             // ... a ostatni energeticke paprsky (FSR, DLSS presety K a M; viz LasEn)
static bool g_lasArcFrame;            // tento snimek jdou elektricke vyboje do masky vzdy (FSR, DLSS preset K; viz LasArc)
static bool g_lasArcBound;            // posledni LasBound: textura je elektricky vyboj (sprites/lgtning)
static bool g_lasSprBound;            // ... textura je vyboj z castic (sada 3: electrical_arc_sprites*)
static bool g_lasEnBound;             // ... textura je jiny energeticky paprsek (zbytek sady 2, viz LasEn)
static bool g_lasFrame;               // tento snimek se lasery do masky kresli (podle beziciho upscaleru, RmOnZClear)
static IDirect3DPixelShader9* g_lasConstPs;
static IDirect3DPixelShader9* g_lasArcPs;  // elektricky vyboj s FSR: RGBA = 248/255 (helper: MV mimo obraz i pro FSR)
static IDirect3DPixelShader9* g_scrlCodePs;  // posouvana plocha s FSR: RGBA = BMSD_MASK_SCROLL
static bool g_scrlCode;                      // posledni draw RM_SCROLL z RmClassify: kreslit hodnotou BMSD_MASK_SCROLL
static bool g_scrlCodeLogged;
static int g_scrlWater;                      // posledni draw RM_SCROLL: 0 = neni voda, 1 = hladina Refract, 2 = textura sady 8, 3 = plovouci rasa
static bool g_scrlAlgaeSkip;                 // tento snimek plovouci rasa do masky nejde (DLSS, SurfFix bit 512)
static bool g_scrlWaterSkip;                 // tento snimek hladina Refract do masky nejde (DLSS s ScrollWaterDlss, RmOnZClear)
static bool g_lasArcFsr;                   // tento snimek bezi FSR
static bool g_lasSprFrame;                 // tento snimek jdou do masky i vyboje z castic (FSR, DLSS preset K)
static IDirect3DPixelShader9* g_lasTexPs;  // [upscale] LaserMaskMin: maska jen svitici casti paprsku (lasermask.hlsl)
static bool g_lasTexBroken;
static bool g_lasLogged;
static thread_local int t_lasGuard;   // uvnitr zamku textury (DXVK muze volat zamek povrchu) / vlastniho cteni
static struct {
    std::atomic<unsigned> created, lockTex, lockSurf, upd, hashed, matched, unmarked;
    std::atomic<unsigned> partial, updRect;  // diagnostika: zamek kandidata jen casti / UpdateSurface s obdelnikem
    std::atomic<unsigned> rectWhole, rectPart, rectBad;  // UpdateSurface s obdelnikem: cela uroven / casti (jen pocet) /
                                                          // nepouzitelny obdelnik nebo zdroj
} g_lasSt;
static std::atomic<int> g_lasLogLines, g_lasMissLines;
static std::atomic<uint64_t> g_lasHashQpc;  // cas otisku textur od startu
// Sledovany zamek urovne kandidata (format a velikost jako polozka tabulky)
struct LasLock {
    void* obj;   // textura (uroven lv) nebo povrch (lv = -1)
    int lv;
    const uint8_t* bits;
    int pitch;
    uint32_t fmt;
    UINT w, h;
};
static std::vector<LasLock> g_lasLocks;

static std::atomic<int> g_lasRectLines;

// Paprsky podle shaderu: Source kresli paprsky (env_beam, env_laser, point_tesla, stopy) shaderem Sprite. Sprite PS se
// pozna podle jmen v CTAB (TexSampler + g_Color + cLightScale + g_HDRColorScale; BeamNotePs z H_CreatePS). U nej jde do
// masky jen svitici cast paprsku (LasTexWanted, LaserMaskMin).
static std::atomic<void*> g_beamPs[64];
static std::atomic<int> g_beamHi;
static bool g_beamBound;            // nastaveny pixel shader je Sprite (H_SetPS)
static D3DPRIMITIVETYPE g_rmPrim;   // typ primitiv zpracovavaneho draw (H_Draw* pred RmReplay)
static uint64_t g_rmGeo;            // identita geometrie zpracovavaneho draw v ramci snimku (argumenty draw, H_Draw*)
static unsigned g_beamPsLines;

static void BeamNotePs(void* ps, const DWORD* code) {
    if (!ps || !code || (code[0] >> 16) != 0xFFFF) return;
    const std::string t = ParseShader(code).text + " ";
    const bool hit = t.find(" TexSampler=") != std::string::npos && t.find(" g_Color=") != std::string::npos &&
                     t.find(" cLightScale=") != std::string::npos && t.find(" g_HDRColorScale=") != std::string::npos;
    std::lock_guard<std::mutex> lk(g_lasMx);
    int freeSlot = -1, at = -1;
    const int hi = g_beamHi.load(std::memory_order_relaxed);
    for (int i = 0; i < hi; ++i) {
        void* v = g_beamPs[i].load(std::memory_order_relaxed);
        if (v == ps) at = i;
        else if (!v && freeSlot < 0) freeSlot = i;
    }
    if (!hit) {
        if (at >= 0) g_beamPs[at].store(nullptr, std::memory_order_relaxed);  // adresa po uvolnenem shaderu
        return;
    }
    if (at >= 0) return;
    if (freeSlot < 0 && hi < 64) {
        freeSlot = hi;
        g_beamHi.store(hi + 1, std::memory_order_release);
    }
    if (freeSlot >= 0) g_beamPs[freeSlot].store(ps, std::memory_order_release);
    if (g_beamPsLines < 8) {
        ++g_beamPsLines;
        Log("lasery: pixel shader paprsku (Sprite)%s%s", t.c_str(), freeSlot < 0 ? " (tabulka plna)" : "");
    }
}

// Svitilna hrace: hra ji kresli do svetelneho bufferu shaderem bodoveho svetla (spotDirPhi) jako kazde jine, ale svetlo je
// u oka hrace (namereno 4 az 28 jednotek, pri behu ze schodu az 46) a ma obrazek kuzele (gTexCookieParams). Reflektory map bez obrazku byvaji taky blizko
// (tramvaj 72 az 100 jednotek). Helper podle toho pousti opravu stopy za svitilnou ([dlaa] LightFlashOnly).
// Oko se pocita z matCamProjToWorld (c52..55): g_eyePos (c51) nemaji shadery pri kvalite svetel 0 az 2 (nr_lights_quality).
static std::atomic<void*> g_flashPs[4096];  // hash podle adresy (hra vytvari stovky variant), 1 = uvolnene misto
static unsigned FlashSlot(void* ps) { return ((unsigned)(uintptr_t)ps >> 3) * 2654435761u >> 20; }
static bool FlashIs(void* ps) {
    for (unsigned i = FlashSlot(ps), n = 0; n < 64; i = (i + 1) & 4095, ++n) {
        void* v = g_flashPs[i].load(std::memory_order_acquire);
        if (v == ps) return true;
        if (!v) return false;
    }
    return false;
}
static std::atomic<bool> g_flashWide;  // hra uz vytvorila shader reflektoru se znamymi konstantami = svitilnu umime poznat
static std::atomic<bool> g_flashFull;  // tabulka plna = neumime
static bool g_flashCur;           // je nastaveny shader reflektoru s obrazkem kuzele
static bool g_flashLit;           // v tomto snimku uz nakreslila svetlo u oka
static unsigned g_flashFrames;    // statistika radku vykon: snimky se svitilnou
static void FlashNotePs(void* ps, const DWORD* code) {
    if (!ps || !code || (code[0] >> 16) != 0xFFFF) return;
    const std::string t = ParseShader(code).text;
    const bool wide = t.find(" spotDirPhi=") != std::string::npos && t.find(" matCamProjToWorld=c52..55 ") != std::string::npos &&
                      t.find(" lightWorldPosRange=c8 ") != std::string::npos;
    const bool hit = wide && t.find(" gTexCookieParams=") != std::string::npos;
    if (wide && !g_flashWide.exchange(true)) Log("svitilna: shader reflektoru nalezen");
    std::lock_guard<std::mutex> lk(g_wtrMx);
    int freeSlot = -1;
    for (unsigned i = FlashSlot(ps), n = 0; n < 64; i = (i + 1) & 4095, ++n) {
        void* v = g_flashPs[i].load(std::memory_order_relaxed);
        if (v == ps) {
            if (!hit) g_flashPs[i].store((void*)1, std::memory_order_relaxed);  // adresa po uvolnenem shaderu
            return;
        }
        if (freeSlot < 0 && (!v || v == (void*)1)) freeSlot = (int)i;
        if (!v) break;
    }
    if (!hit) return;
    if (freeSlot >= 0) g_flashPs[freeSlot].store(ps, std::memory_order_release);
    else if (!g_flashFull.exchange(true)) Log("svitilna: tabulka shaderu plna, LightDemod pobezi porad");
    static bool s_logged;
    if (!s_logged) {
        s_logged = true;
        Log("svitilna: shader s obrazkem kuzele nalezen");
    }
}
static inline void FlashOnSetPs(void* ps) {
    g_flashCur = false;
    if (!ps || g_flashLit) return;
    g_flashCur = FlashIs(ps);
}
// Pred draw s nastavenym shaderem bodoveho svetla (jednotky za snimek)
static void FlashOnDraw(IDirect3DDevice9* d) {
    float l[4], m[16];
    // jen hlavni pohled: monitory maji vlastni kameru a mensi cil
    if (d != g_main || g_rt0W != g_bbW || g_rt0H != g_bbH || FAILED(d->GetPixelShaderConstantF(8, l, 1)) ||
        FAILED(d->GetPixelShaderConstantF(52, m, 4)) || fabsf(m[14]) < 1e-12f)
        return;
    // m = clip -> svet po radcich; oko je obraz bodu (0, 0, 1, 0), tedy treti sloupec delene w
    const float x = l[0] - m[2] / m[14], y = l[1] - m[6] / m[14], z = l[2] - m[10] / m[14];
    if (l[3] > 1.0f && x * x + y * y + z * z < 60.0f * 60.0f) {
        g_flashLit = true;
        g_flashCur = false;
    }
}
// Konec sceny: priznaky pro helper (bit 1 = proxy svitilnu umi poznat, bit 2 = sviti). Bez bitu 1 bezi LightDemod porad.
static uint32_t FlashFlags() {
    static int s_hold;   // vynechany snimek jeste neni zhasnuti (helper pri zmene maze historii)
    if (g_flashLit) s_hold = 4;
    else if (s_hold > 0) --s_hold;
    const bool lit = s_hold > 0;
    g_flashLit = false;
    const bool umi = g_flashWide.load(std::memory_order_relaxed) && !g_flashFull.load(std::memory_order_relaxed);
    static int s_lit = -1, s_lines;
    if ((int)lit != s_lit) {
        s_lit = (int)lit;
        if (s_lines < 40) {
            ++s_lines;
            Log("svitilna: %s", lit ? "sviti" : "nesviti");
        }
    }
    if (lit) ++g_flashFrames;
    return (umi ? 2u : 0u) | (lit ? 4u : 0u);
}

// H_SetPS (hlavni zarizeni): je nastaveny Sprite PS?
static inline void BeamOnSetPs(void* ps) {
    bool b = false;
    if (ps) {
        const int hi = g_beamHi.load(std::memory_order_acquire);
        for (int i = 0; i < hi && !b; ++i) b = g_beamPs[i].load(std::memory_order_relaxed) == ps;
    }
    g_beamBound = b;
}

typedef HRESULT(STDMETHODCALLTYPE* PFN_TexLock)(IDirect3DTexture9*, UINT, D3DLOCKED_RECT*, const RECT*, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* PFN_TexUnlock)(IDirect3DTexture9*, UINT);
typedef HRESULT(STDMETHODCALLTYPE* PFN_SurfLock)(IDirect3DSurface9*, D3DLOCKED_RECT*, const RECT*, DWORD);
typedef HRESULT(STDMETHODCALLTYPE* PFN_SurfUnlock)(IDirect3DSurface9*);
static PFN_TexLock o_TexLock;
static PFN_TexUnlock o_TexUnlock;
static PFN_SurfLock o_SurfLock;
static PFN_SurfUnlock o_SurfUnlock;

// Elektricke vyboje (sprites/lgtning ze sady 2: castice c1a2a_water_electric*, env_beam, paprsek tau): FSR a DLSS preset
// K je bez masky skoro vyhladi (Blue Shift bs_c2m0a: jen utrzky), proto s nimi do masky uz pri LaserFix=1 a cely pas
// (tenky vyboj ma jen slaby stred, LaserMaskMin by ho orizl). Presety L a M je kresli dobre: pri LaserFix=1 beze zmeny.
static inline bool LasArc(const LaserTexEntry& e) { return !strcmp(kLaserTexName[e.name], "sprites/lgtning"); }
// Vyboje z castic (particle/electrical/electrical_arc_*; desitky efektu v Black Mese i Blue Shiftu): jen s FSR a jen
// svitici cast textury ([upscale] ArcMaskMin). Ctverce castic jsou velke a pruhledne: znacka pres cely ctverec by vzala
// historii i plotu za vybojem.
static inline bool LasSpr(const LaserTexEntry& e) { return e.set == 3; }
// Ostatni energeticke paprsky (zbytek sady 2: bendibeam mezi draty v Office Complex, bluelight1, crystal_beam1, physbeam,
// teleporty ...): FSR a DLSS preset K je roztrhaji stejne jako sprites/lgtning, preset M z nich vyhladi kresbu (paprsek z rukou
// Vortigaunta do teleportu, bm_c4a3a). S nimi do masky silnou hodnotou vyboje, ale jen svitici cast textury (ArcMaskMin) -
// nektere jsou siroke a znacka pres cely pas by vzala historii i mrizi za paprskem. Preset L je kresli dobre: beze zmeny.
static inline bool LasEn(const LaserTexEntry& e) { return e.set == 2 && !LasArc(e); }
// Mlha a kour z castic (sada 4): s ParticleFix=1 se do masky nekresli. Skrz mlhu jsou videt vzdalene hrany (krystaly a trava
// v arene Gonarchy) a znacka by jim vzala historii FSR, takze by se ve stoje chvely.
static inline bool LasMist(const LaserTexEntry& e) { return e.set == 4; }
static inline bool MistOn() { return g_cfg.reactiveMask == 2 && g_cfg.particleFix == 1 && g_cfg.partMist; }
// Televize se zrnenim (sada 5, 8 snimku textury az 28x za sekundu): FSR zrneni prumeruje a obraz zmekne. Jen s FSR do masky
// jako posouvana textura; DLSS ho kresli dobre.
static inline bool LasTv(const LaserTexEntry& e) { return e.set == 5; }
static inline bool TvOn() { return g_cfg.liveScreens && (g_cfg.surfFix & 32); }
// Pletiva a rosty kreslene michanim (sada 6): hra jim nezapise hloubku, drat pak ma pohyb pozadi a DLSS K / M ho pri ukroku rozpadne
static inline bool LasMesh(const LaserTexEntry& e) { return e.set == 6; }
static inline bool MeshOn() { return (g_cfg.surfFix & 64) != 0; }
// Voda a vodopady mezi posouvanymi plochami (sada 8, textura stage 0) a normaly rek kreslenych lomem, ktere voda nejsou
// (sada 9, stage normaly shaderu Refract): ctou se jen u posouvaneho kresleni (ScrlWaterKind), laserem nejsou (LasBound)
static inline bool LasWater(const LaserTexEntry& e) { return e.set == 8; }
static inline bool LasNotWater(const LaserTexEntry& e) { return e.set == 9; }
static inline bool TexIdOn() { return g_cfg.laserFix || MistOn() || TvOn() || MeshOn() || ScrlWaterOn(); }
static inline bool LasEntryOn(const LaserTexEntry& e) {
    if (LasWater(e) || LasNotWater(e)) return ScrlWaterOn();
    if (LasTv(e)) return TvOn();
    if (LasMesh(e)) return MeshOn();
    if (!LasMist(e)) return g_cfg.laserFix != 0;
    return MistOn() && (g_cfg.partMist & (!strcmp(kLaserTexName[e.name], "particle/smoke1/smoke2") ? 1 : 2));
}

// Format a velikost urovne odpovida nektere polozce tabulky (jen ty se hashuji)
static bool LasCandidate(uint32_t fmt, UINT w, UINT h) {
    if (!TexIdOn() || (fmt != kLasDxt1 && fmt != kLasDxt5)) return false;
    for (const LaserTexEntry& e : kLaserTex)
        if (e.fmt == fmt && e.w == w && e.h == h && LasEntryOn(e)) return true;
    return false;
}

// Rychle vyrazeni: otisk nejvys 64 bajtu uprostred urovne (radek bloku rows / 2) proti tabulce. Pri nacitani mapy projde
// kandidatu tisice (velikosti vyboju z castic jsou bezne) a cely otisk kazdeho by nacitani na pomalem CPU prodlouzil.
static bool LasMidKnown(const uint8_t* bits, int pitch, uint32_t fmt, UINT w, UINT h) {
    const UINT rowBytes = ((w + 3) / 4) * (fmt == kLasDxt1 ? 8u : 16u), rows = (h + 3) / 4, n = std::min(64u, rowBytes);
    const uint8_t* p = bits + (size_t)(rows / 2) * (size_t)pitch + (rowBytes - n) / 2;
    uint32_t x = 0x811C9DC5u;
    for (UINT i = 0; i < n; ++i) x = (x ^ p[i]) * 0x01000193u;
    for (const LaserTexEntry& e : kLaserTex)
        if (e.mid == x && e.fmt == fmt && e.w == w && e.h == h && LasEntryOn(e)) return true;
    return false;
}

// Otisk urovne DXT: radky bloku 4x4 bez vyplne (pitch) - tak, jak je uklada VTF. 0 = neni v tabulce (LasMidKnown)
static uint64_t LasHash(const uint8_t* bits, int pitch, uint32_t fmt, UINT w, UINT h) {
    const UINT rowBytes = ((w + 3) / 4) * (fmt == kLasDxt1 ? 8u : 16u), rows = (h + 3) / 4;
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    struct Cas {  // cas otisku do radku "lasery:"
        LARGE_INTEGER &a, &b;
        ~Cas() { QueryPerformanceCounter(&b); g_lasHashQpc.fetch_add((uint64_t)(b.QuadPart - a.QuadPart), std::memory_order_relaxed); }
    } cas{t0, t1};
    if (!LasMidKnown(bits, pitch, fmt, w, h)) return 0;
    uint64_t x = 0xCBF29CE484222325ULL;
    for (UINT r = 0; r < rows; ++r) {
        const uint8_t* p = bits + (size_t)r * (size_t)pitch;
        for (UINT i = 0; i < rowBytes; ++i) x = (x ^ p[i]) * 0x100000001B3ULL;
    }
    return x;
}

static int LasMatch(uint32_t fmt, UINT w, UINT h, uint64_t hash) {
    for (int i = 0; i < (int)(sizeof kLaserTex / sizeof kLaserTex[0]); ++i) {
        const LaserTexEntry& e = kLaserTex[i];
        if (e.hash == hash && e.fmt == fmt && e.w == w && e.h == h && LasEntryOn(e)) return i;
    }
    return -1;
}

static int LasFindLocked(void* t) {  // pod g_lasMx
    const int hi = g_lasHi.load(std::memory_order_relaxed);
    for (int i = 0; i < hi; ++i)
        if (g_lasSlot[i].tex.load(std::memory_order_relaxed) == t) return i;
    return -1;
}

static int LasFindEntry(void* t) {
    if (!g_lasCount.load(std::memory_order_relaxed)) return -1;
    std::lock_guard<std::mutex> lk(g_lasMx);
    const int i = LasFindLocked(t);
    return i < 0 ? -1 : g_lasSlot[i].entry;
}

static void LasUnmarkLocked(void* t) {
    const int i = LasFindLocked(t);
    if (i < 0) return;
    g_lasSlot[i].tex.store(nullptr, std::memory_order_release);
    g_lasCount.fetch_sub(1, std::memory_order_relaxed);
    ++g_lasSt.unmarked;
}

// Hlidac zivota oznacene textury (soukroma data textury, D3DSPD_IUNKNOWN): kdyz textura zanikne, zarizeni hlidac pusti
// a misto v tabulce se uvolni. Bez nej po kazde zmene rozliseni a nactene mape zustaly v tabulce ukazatele zaniklych
// textur, tabulka se zaplnila a nove paprsky se prestaly poznavat.
struct LasGuard final : IUnknown {
    std::atomic<ULONG> ref{1};
    void* tex;
    explicit LasGuard(void* t) : tex(t) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** o) override {
        if (!o) return E_POINTER;
        *o = riid == __uuidof(IUnknown) ? this : nullptr;
        if (!*o) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --ref;
        if (!n) {
            {
                std::lock_guard<std::mutex> lk(g_lasMx);
                LasUnmarkLocked(tex);
            }
            delete this;
        }
        return n;
    }
};
// {6E0B5C1E-3F0D-4A57-9C55-1B7A5D2C9E41}
static const GUID kLasGuardId = {0x6e0b5c1e, 0x3f0d, 0x4a57, {0x9c, 0x55, 0x1b, 0x7a, 0x5d, 0x2c, 0x9e, 0x41}};

static void LasMark(IDirect3DTexture9* t, int entry, const char* how) {
    if (!t || entry < 0) return;
    D3DSURFACE_DESC sd = {};
    if (FAILED(t->GetLevelDesc(0, &sd))) return;
    if (LasFindEntry(t) < 0) {
        // Mimo g_lasMx a pred zapisem do tabulky: nahrazeny starsi hlidac teze textury se pri tom pusti a znacku maze
        LasGuard* g = new LasGuard(t);
        const HRESULT hr = t->SetPrivateData(kLasGuardId, g, sizeof(IUnknown*), D3DSPD_IUNKNOWN);
        g->Release();
        static std::atomic<bool> logged;
        if (FAILED(hr) && !logged.exchange(true))
            Log("lasery: WARN hlidac zaniku textury nejde pripojit (0x%08lX), mista v tabulce se uvolni az novou texturou "
                "na stejne adrese", (unsigned long)hr);
    }
    bool added = false, full = false;
    {
        std::lock_guard<std::mutex> lk(g_lasMx);
        int i = LasFindLocked(t);
        if (i < 0) {
            const int hi = g_lasHi.load(std::memory_order_relaxed);
            for (int k = 0; k < hi && i < 0; ++k)
                if (!g_lasSlot[k].tex.load(std::memory_order_relaxed)) i = k;
            if (i < 0 && hi < (int)(sizeof g_lasSlot / sizeof g_lasSlot[0])) {
                i = hi;
                g_lasHi.store(hi + 1, std::memory_order_release);
            }
            full = i < 0;
            if (!full) {
                added = true;
                g_lasCount.fetch_add(1, std::memory_order_relaxed);
            }
        }
        if (!full) {
            g_lasSlot[i].fmt = (uint32_t)sd.Format;
            g_lasSlot[i].w = (uint16_t)sd.Width;
            g_lasSlot[i].h = (uint16_t)sd.Height;
            g_lasSlot[i].entry = entry;
            g_lasSlot[i].tex.store(t, std::memory_order_release);
        }
    }
    if (full) {
        static std::atomic<bool> logged;
        if (!logged.exchange(true))
            Log("lasery: WARN tabulka oznacenych textur je plna (%u), dalsi paprsky a vyboje se neoznaci",
                (unsigned)(sizeof g_lasSlot / sizeof g_lasSlot[0]));
        return;
    }
    // mlha ma vlastni strop radku: sprites/physbeam jich sam spotrebuje 40 a z logu by neslo poznat, jestli se mlha rozpoznala
    static std::atomic<unsigned> s_mistLines, s_waterLines;  // voda (sady 8 a 9) ma take vlastni strop
    const LaserTexEntry& e = kLaserTex[entry];
    if (added && (LasMist(e) ? s_mistLines.fetch_add(1) < 20
                  : LasWater(e) || LasNotWater(e) ? s_waterLines.fetch_add(1) < 32 : g_lasLogLines.fetch_add(1) < 48)) {
        Log("lasery: textura %s (snimek %d, mipmapa VTF %d, %s %ux%u, sada %d) rozpoznana - %p, uroven 0 %ux%u, pool %d, "
            "%s", kLaserTexName[e.name], e.frame, e.mip, e.fmt == kLasDxt1 ? "DXT1" : "DXT5", e.w, e.h, e.set,
            (void*)t, sd.Width, sd.Height, (int)sd.Pool, how);
    }
}

// Hotovy otisk urovne: shoda -> oznacit; uroven 0 bez shody -> textura (pripadne znovu pouzita) uz laser neni
static void LasOnHashed(IDirect3DTexture9* t, int lv, uint64_t hash, uint32_t fmt, UINT w, UINT h, const char* how) {
    ++g_lasSt.hashed;
    const int e = LasMatch(fmt, w, h, hash);
    if (e >= 0) {
        ++g_lasSt.matched;
        LasMark(t, e, how);
        return;
    }
    if (hash && g_lasMissLines.fetch_add(1) < 32)  // otisky dohleda gen_laser_table.py --lookup <log>
        Log("lasery: kandidat bez shody (%s %ux%u, uroven %d, otisk %016llX, %s) - jina textura stejne velikosti",
            fmt == kLasDxt1 ? "DXT1" : "DXT5", w, h, lv, (unsigned long long)hash, how);
    if (lv == 0 && t) {
        std::lock_guard<std::mutex> lk(g_lasMx);
        LasUnmarkLocked(t);
    }
}

// Hotova data urovne (zamek textury nebo povrchu)
static void LasOnData(IDirect3DTexture9* t, int lv, const uint8_t* bits, int pitch, uint32_t fmt, UINT w, UINT h,
                      const char* how) {
    LasOnHashed(t, lv, LasHash(bits, pitch, fmt, w, h), fmt, w, h, how);
}

static void LasTrack(void* obj, int lv, const D3DLOCKED_RECT* lr, const D3DSURFACE_DESC& sd) {
    std::lock_guard<std::mutex> lk(g_lasMx);
    for (LasLock& l : g_lasLocks)
        if (l.obj == obj && l.lv == lv) {
            l = {obj, lv, (const uint8_t*)lr->pBits, lr->Pitch, (uint32_t)sd.Format, sd.Width, sd.Height};
            return;
        }
    if (g_lasLocks.size() < 64)
        g_lasLocks.push_back({obj, lv, (const uint8_t*)lr->pBits, lr->Pitch, (uint32_t)sd.Format, sd.Width, sd.Height});
}

static bool LasUntrack(void* obj, int lv, LasLock* out) {
    std::lock_guard<std::mutex> lk(g_lasMx);
    for (size_t i = 0; i < g_lasLocks.size(); ++i)
        if (g_lasLocks[i].obj == obj && g_lasLocks[i].lv == lv) {
            *out = g_lasLocks[i];
            g_lasLocks[i] = g_lasLocks.back();
            g_lasLocks.pop_back();
            return true;
        }
    return false;
}

static inline bool LasFullRect(const RECT* r, UINT w, UINT h) {
    return !r || (r->left <= 0 && r->top <= 0 && r->right >= (LONG)w && r->bottom >= (LONG)h);
}

static HRESULT STDMETHODCALLTYPE H_TexLock(IDirect3DTexture9* t, UINT lv, D3DLOCKED_RECT* lr, const RECT* r, DWORD fl) {
    ++t_lasGuard;
    const HRESULT hr = o_TexLock(t, lv, lr, r, fl);
    --t_lasGuard;
    if (FAILED(hr) || t_lasGuard || !lr || !lr->pBits || (fl & D3DLOCK_READONLY) || !TexIdOn()) return hr;
    D3DSURFACE_DESC sd = {};
    if (SUCCEEDED(t->GetLevelDesc(lv, &sd)) && LasCandidate((uint32_t)sd.Format, sd.Width, sd.Height)) {
        if (!LasFullRect(r, sd.Width, sd.Height)) {
            ++g_lasSt.partial;
        } else {
            ++g_lasSt.lockTex;
            LasTrack(t, (int)lv, lr, sd);
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE H_TexUnlock(IDirect3DTexture9* t, UINT lv) {
    LasLock l;
    if (!t_lasGuard && LasUntrack(t, (int)lv, &l)) LasOnData(t, l.lv, l.bits, l.pitch, l.fmt, l.w, l.h, "LockRect textury");
    ++t_lasGuard;
    const HRESULT hr = o_TexUnlock(t, lv);
    --t_lasGuard;
    return hr;
}

static HRESULT STDMETHODCALLTYPE H_SurfLock(IDirect3DSurface9* s, D3DLOCKED_RECT* lr, const RECT* r, DWORD fl) {
    const HRESULT hr = o_SurfLock(s, lr, r, fl);
    if (FAILED(hr) || t_lasGuard || !lr || !lr->pBits || (fl & D3DLOCK_READONLY) || !TexIdOn()) return hr;
    D3DSURFACE_DESC sd = {};
    if (SUCCEEDED(s->GetDesc(&sd)) && LasCandidate((uint32_t)sd.Format, sd.Width, sd.Height)) {
        if (!LasFullRect(r, sd.Width, sd.Height)) {
            ++g_lasSt.partial;
        } else {
            ++g_lasSt.lockSurf;
            LasTrack(s, -1, lr, sd);
        }
    }
    return hr;
}

// Uroven textury, ktere povrch patri (-1 = povrch neni uroven textury)
static int LasSurfLevel(IDirect3DSurface9* s, IDirect3DTexture9** tex) {
    *tex = nullptr;
    IDirect3DTexture9* t = nullptr;
    if (FAILED(s->GetContainer(__uuidof(IDirect3DTexture9), (void**)&t)) || !t) return -1;
    const DWORD n = t->GetLevelCount();
    for (DWORD i = 0; i < n; ++i) {
        IDirect3DSurface9* l = nullptr;
        if (SUCCEEDED(t->GetSurfaceLevel(i, &l)) && l) {
            l->Release();
            if (l == s) {
                *tex = t;  // drzena reference: Release vola volajici
                return (int)i;
            }
        }
    }
    t->Release();
    return -1;
}

static HRESULT STDMETHODCALLTYPE H_SurfUnlock(IDirect3DSurface9* s) {
    LasLock l;
    if (!t_lasGuard && LasUntrack(s, -1, &l)) {
        IDirect3DTexture9* t = nullptr;
        ++t_lasGuard;
        const int lv = LasSurfLevel(s, &t);
        --t_lasGuard;
        if (t) {
            LasOnData(t, lv, l.bits, l.pitch, l.fmt, l.w, l.h, "LockRect povrchu");
            t->Release();
        }
    }
    return o_SurfUnlock(s);
}

// CreateTexture (H_CreateTex): novy objekt na adrese drive oznacene textury laserem neni; prvni textura nainstaluje
// hacky zamku textury a povrchu (vtable DXVK je spolecna vsem texturam / povrchum)
static void LasOnCreateTex(IDirect3DTexture9* t, D3DFORMAT f) {
    if (!TexIdOn() || !t) return;
    if (f == (D3DFORMAT)kLasDxt1 || f == (D3DFORMAT)kLasDxt5) ++g_lasSt.created;
    std::lock_guard<std::mutex> lk(g_lasMx);
    LasUnmarkLocked(t);
    for (size_t i = 0; i < g_lasLocks.size(); ++i)
        if (g_lasLocks[i].obj == t) {
            g_lasLocks[i] = g_lasLocks.back();
            g_lasLocks.pop_back();
            --i;
        }
    if (g_lasHooked) return;
    g_lasHooked = true;
    HookVtbl(t, 19, (PFN_TexLock)H_TexLock, o_TexLock, "Texture::LockRect");
    HookVtbl(t, 20, (PFN_TexUnlock)H_TexUnlock, o_TexUnlock, "Texture::UnlockRect");
    IDirect3DSurface9* s = nullptr;
    if (SUCCEEDED(t->GetSurfaceLevel(0, &s)) && s) {
        HookVtbl(s, 13, (PFN_SurfLock)H_SurfLock, o_SurfLock, "Surface::LockRect");
        HookVtbl(s, 14, (PFN_SurfUnlock)H_SurfUnlock, o_SurfUnlock, "Surface::UnlockRect");
        s->Release();
    }
    Log("lasery: hacky nahrani textur nainstalovany (tabulka %u otisku, LaserFix=%d, mlha castic PartMist=%d)",
        (unsigned)(sizeof kLaserTex / sizeof kLaserTex[0]), g_cfg.laserFix, MistOn() ? g_cfg.partMist : 0);
}

// Otisk urovne zdroje kopie v systemove pameti (vlastni zamek jen pro cteni)
static int LasHashSurfaceRO(IDirect3DSurface9* s, const D3DSURFACE_DESC& sd, uint64_t* hash) {
    D3DLOCKED_RECT lr = {};
    ++t_lasGuard;
    const bool ok = SUCCEEDED(s->LockRect(&lr, nullptr, D3DLOCK_READONLY)) && lr.pBits;
    if (ok) {
        *hash = LasHash((const uint8_t*)lr.pBits, lr.Pitch, (uint32_t)sd.Format, sd.Width, sd.Height);
        s->UnlockRect();
    }
    --t_lasGuard;
    return ok;
}

// UpdateTexture: oznaceny zdroj -> oznacit cil; jinak otisk urovni zdroje v systemove pameti
static void LasOnUpdateTexture(IDirect3DBaseTexture9* src, IDirect3DBaseTexture9* dst) {
    if (!TexIdOn() || !src || !dst || src->GetType() != D3DRTYPE_TEXTURE || dst->GetType() != D3DRTYPE_TEXTURE)
        return;
    IDirect3DTexture9* st = (IDirect3DTexture9*)src;
    IDirect3DTexture9* dt = (IDirect3DTexture9*)dst;
    ++g_lasSt.upd;
    const int e = LasFindEntry(st);
    if (e >= 0) {
        LasMark(dt, e, "UpdateTexture z oznacene textury");
        return;
    }
    const DWORD n = st->GetLevelCount();
    for (DWORD lv = 0; lv < n; ++lv) {
        D3DSURFACE_DESC sd = {};
        if (FAILED(st->GetLevelDesc(lv, &sd)) || sd.Pool == D3DPOOL_DEFAULT) return;
        if (!LasCandidate((uint32_t)sd.Format, sd.Width, sd.Height)) continue;
        IDirect3DSurface9* s = nullptr;
        if (FAILED(st->GetSurfaceLevel(lv, &s)) || !s) return;
        uint64_t h = 0;
        const bool ok = LasHashSurfaceRO(s, sd, &h);
        s->Release();
        if (!ok) return;
        ++g_lasSt.hashed;
        const int m = LasMatch((uint32_t)sd.Format, sd.Width, sd.Height, h);
        if (m >= 0) {
            ++g_lasSt.matched;
            LasMark(dt, m, "UpdateTexture (otisk zdroje)");
        } else if (lv == 0) {
            std::lock_guard<std::mutex> lk(g_lasMx);
            LasUnmarkLocked(dt);
        }
        return;  // rozhoduje nejvetsi uroven kandidata
    }
}

// Obdelnik UpdateSurface pouzitelny pro otisk: uvnitr zdroje i cile, stejny format, zarovnany na bloky DXT 4x4
static bool LasRectOk(const RECT& r, const POINT& pt, const D3DSURFACE_DESC& ss, const D3DSURFACE_DESC& ds) {
    const LONG rw = r.right - r.left, rh = r.bottom - r.top;
    if (ss.Format != ds.Format || rw <= 0 || rh <= 0 || r.left < 0 || r.top < 0 || r.right > (LONG)ss.Width ||
        r.bottom > (LONG)ss.Height || pt.x < 0 || pt.y < 0 || pt.x + rw > (LONG)ds.Width || pt.y + rh > (LONG)ds.Height)
        return false;
    if ((r.left | r.top | pt.x | pt.y) & 3) return false;
    // sirka / vyska neni nasobek 4 jen u okraje (male mipmapy)
    if ((rw & 3) && pt.x + rw != (LONG)ds.Width) return false;
    if ((rh & 3) && pt.y + rh != (LONG)ds.Height) return false;
    return true;
}

// Bloky DXT obdelniku zdroje (systemova pamet, vlastni zamek jen pro cteni) -> out (radky bloku bez vyplne). Cela uroven
// (whole), ktera podle stredu v tabulce neni, se nekopiruje a out zustane prazdny.
static bool LasReadRect(IDirect3DSurface9* s, const D3DSURFACE_DESC& ss, const RECT& r, bool whole, std::vector<uint8_t>* out,
                        UINT* rowBytes, UINT* rows) {
    const UINT bb = (uint32_t)ss.Format == kLasDxt1 ? 8u : 16u;
    const UINT bw = (UINT)(r.right - r.left + 3) / 4, bh = (UINT)(r.bottom - r.top + 3) / 4;
    *rowBytes = bw * bb;
    *rows = bh;
    D3DLOCKED_RECT lr = {};
    ++t_lasGuard;
    const bool ok = SUCCEEDED(s->LockRect(&lr, nullptr, D3DLOCK_READONLY)) && lr.pBits;
    if (ok) {
        const uint8_t* b = (const uint8_t*)lr.pBits + (size_t)(r.top / 4) * (size_t)lr.Pitch + (size_t)(r.left / 4) * bb;
        const bool known = !whole || LasMidKnown(b, lr.Pitch, (uint32_t)ss.Format, (UINT)(r.right - r.left), (UINT)(r.bottom - r.top));
        if (known) out->resize((size_t)*rowBytes * bh);
        for (UINT y = 0; known && y < bh; ++y) memcpy(out->data() + (size_t)y * *rowBytes, b + (size_t)y * (size_t)lr.Pitch, *rowBytes);
        s->UnlockRect();
    }
    --t_lasGuard;
    return ok;
}

// UpdateSurface (cele povrchy, obdelnik zdroje i bod cile): uroven oznacene textury -> oznacit texturu cile; jinak
// otisk dat zdroje v systemove pameti (obdelnik jen pres celou uroven cile; nahrani po castech se jen pocita)
static void LasOnUpdateSurface(IDirect3DSurface9* src, const RECT* sr, IDirect3DSurface9* dst, const POINT* dp) {
    if (!TexIdOn() || !src || !dst) return;
    ++g_lasSt.upd;
    D3DSURFACE_DESC ss = {}, ds = {};
    if (FAILED(src->GetDesc(&ss)) || FAILED(dst->GetDesc(&ds))) return;
    const RECT r = sr ? *sr : RECT{0, 0, (LONG)ss.Width, (LONG)ss.Height};
    const POINT pt = dp ? *dp : POINT{0, 0};
    const bool rect = sr || dp;
    const bool cand = LasCandidate((uint32_t)ds.Format, ds.Width, ds.Height);
    if (rect && cand) ++g_lasSt.updRect;
    const LONG rw = r.right - r.left, rh = r.bottom - r.top;
    const bool whole = pt.x == 0 && pt.y == 0 && rw == (LONG)ds.Width && rh == (LONG)ds.Height;  // cela uroven cile
    const bool wholeSrc = whole && r.left == 0 && r.top == 0 && rw == (LONG)ss.Width && rh == (LONG)ss.Height;
    IDirect3DTexture9* dt = nullptr;
    ++t_lasGuard;
    const int dlv = LasSurfLevel(dst, &dt);
    --t_lasGuard;
    if (!dt) return;
    IDirect3DTexture9* stex = nullptr;
    ++t_lasGuard;
    LasSurfLevel(src, &stex);
    --t_lasGuard;
    if (rect && cand && g_lasRectLines.fetch_add(1) < 8)  // diagnostika: jak hra nahrava urovne kandidatu
        Log("lasery: UpdateSurface s obdelnikem - zdroj %ux%u %s pool %d (%s), obdelnik %ld,%ld-%ld,%ld, bod %ld,%ld, cil "
            "%ux%u uroven %d (urovni %u, pool %d)", ss.Width, ss.Height,
            (uint32_t)ss.Format == kLasDxt1 ? "DXT1" : (uint32_t)ss.Format == kLasDxt5 ? "DXT5" : "jiny format",
            (int)ss.Pool, stex ? "uroven textury" : "samostatny povrch", (long)r.left, (long)r.top, (long)r.right,
            (long)r.bottom, (long)pt.x, (long)pt.y, ds.Width, ds.Height, dlv, (unsigned)dt->GetLevelCount(), (int)ds.Pool);
    int e = stex && wholeSrc ? LasFindEntry(stex) : -1;
    if (stex) stex->Release();
    if (e >= 0) {
        LasMark(dt, e, "UpdateSurface z oznacene textury");
    } else if (cand && ss.Pool != D3DPOOL_DEFAULT) {
        std::vector<uint8_t> blk;
        UINT rowBytes = 0, rows = 0;
        if (!LasRectOk(r, pt, ss, ds) || !LasReadRect(src, ss, r, whole, &blk, &rowBytes, &rows)) {
            if (rect) ++g_lasSt.rectBad;
        } else if (whole) {
            if (rect) ++g_lasSt.rectWhole;
            LasOnHashed(dt, dlv, blk.empty() ? 0 : LasHash(blk.data(), (int)rowBytes, (uint32_t)ds.Format, ds.Width, ds.Height),
                        (uint32_t)ds.Format, ds.Width, ds.Height,
                        rect ? "UpdateSurface s obdelnikem (otisk zdroje)" : "UpdateSurface (otisk zdroje)");
        } else {  // jen cast: otisk celku neni, znacka z drivejsiho obsahu neplati (mensi mipmapa ji nerusi, viz LasOnHashed)
            ++g_lasSt.rectPart;
            if (dlv == 0) {
                std::lock_guard<std::mutex> lk(g_lasMx);
                LasUnmarkLocked(dt);
            }
        }
    }
    dt->Release();
}

// Draw: polozka tabulky otisku pro texturu ve stage 0 (a ukazatel stale patri teze texture), nullptr = neni v ni
static const LaserTexEntry* LasStage(int st);
static inline const LaserTexEntry* LasStage0() { return LasStage(0); }
// Totez pro texturu ve stage st (0 - 3): normala shaderu Refract (sada 9)
static const LaserTexEntry* LasStage(int st) {
    void* t0 = st >= 0 && st < 4 ? g_tex4[st] : nullptr;
    if (!t0 || !g_lasCount.load(std::memory_order_relaxed)) return nullptr;
    const int hi = g_lasHi.load(std::memory_order_acquire);
    int i = 0;
    while (i < hi && g_lasSlot[i].tex.load(std::memory_order_acquire) != t0) ++i;
    if (i >= hi) return nullptr;
    IDirect3DBaseTexture9* b = (IDirect3DBaseTexture9*)t0;
    D3DSURFACE_DESC sd = {};
    if (b->GetType() != D3DRTYPE_TEXTURE || FAILED(((IDirect3DTexture9*)b)->GetLevelDesc(0, &sd))) return nullptr;
    if ((uint32_t)sd.Format != g_lasSlot[i].fmt || sd.Width != g_lasSlot[i].w || sd.Height != g_lasSlot[i].h) return nullptr;
    return &kLaserTex[g_lasSlot[i].entry];
}

// Draw: textura stage 0 (e = LasStage0) je oznaceny laser, paprsek nebo vyboj (mlha, kour, televize a pletivo ne)
static bool LasBound(const LaserTexEntry* e) {
    if (!e || LasMist(*e) || LasTv(*e) || LasMesh(*e) || LasWater(*e) || LasNotWater(*e)) return false;
    g_lasArcBound = LasArc(*e);
    g_lasSprBound = LasSpr(*e);
    g_lasEnBound = LasEn(*e);
    return true;
}

// Draw castice: textura stage 0 je mlha nebo kour (polozka tabulky), jinak nullptr
static inline const LaserTexEntry* MistBound() {
    const LaserTexEntry* e = MistOn() ? LasStage0() : nullptr;
    return e && LasMist(*e) ? e : nullptr;
}

// Draw paprsku podle shaderu je aditivni (bezne michani, cil += zdroj) a neni to obtisk
static inline bool BeamAdditive(IDirect3DDevice9* d) {
    DWORD v = 0;
    d->GetRenderState(D3DRS_BLENDOP, &v);
    if (v != D3DBLENDOP_ADD) return false;
    d->GetRenderState(D3DRS_DESTBLEND, &v);
    if (v != D3DBLEND_ONE) return false;
    d->GetRenderState(D3DRS_SRCBLEND, &v);
    if (v == D3DBLEND_ZERO) return false;
    DWORD b0 = 0, b1 = 0;
    d->GetRenderState(D3DRS_DEPTHBIAS, &b0);
    d->GetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, &b1);
    return !b0 && !b1;
}

// Hodnota laseru v masce: 224/255 (FSR reactive ~0.88), od hodnoty hladiny aspon 3 kroky 8 bitu (zuzeni hladiny
// bere +-1,5 kroku jako hladinu)
static inline float LasValue() {
    const float wv = floorf(WtrValue() * 255.0f + 0.5f);
    return (fabsf(wv - 224.0f) < 3.0f ? 214.0f : 224.0f) / 255.0f;
}

// ps_2_0: def c0, v, v, v, v; mov oC0, c0 (v = LasValue)
static IDirect3DPixelShader9* LasConstPs(IDirect3DDevice9* d) {
    if (g_lasConstPs) return g_lasConstPs;
    DWORD w;
    const float f = LasValue();
    memcpy(&w, &f, sizeof w);
    const DWORD code[] = {0xFFFF0200, 0x05000051, 0xA00F0000, w, w, w, w, 0x02000001, 0x800F0800, 0xA0E40000, 0x0000FFFF};
    if (FAILED(o_CreatePS ? o_CreatePS(d, code, &g_lasConstPs) : d->CreatePixelShader(code, &g_lasConstPs)))
        g_lasConstPs = nullptr;
    return g_lasConstPs;
}

// Elektricky vyboj s FSR: vlastni hodnota 248/255 (mv.comp bit 8) - helper da pixelu MV mimo obraz a FSR vezme jen aktualni snimek;
// samotna reactive (max 0.9) nechavala vyboje slabe a pretrhane
static IDirect3DPixelShader9* LasArcPs(IDirect3DDevice9* d) {
    if (g_lasArcPs) return g_lasArcPs;
    DWORD o;
    const float f = 248.0f / 255.0f;
    memcpy(&o, &f, sizeof o);
    const DWORD code[] = {0xFFFF0200, 0x05000051, 0xA00F0000, o, o, o, o, 0x02000001, 0x800F0800, 0xA0E40000, 0x0000FFFF};
    if (FAILED(o_CreatePS ? o_CreatePS(d, code, &g_lasArcPs) : d->CreatePixelShader(code, &g_lasArcPs))) g_lasArcPs = nullptr;
    return g_lasArcPs;
}

// Posouvana textura s FSR ([upscale] ScrollReactive pod 1): vlastni hodnota, kterou helper prepocte na silu ScrollReactive.
// S DLSS, pro televizi, pro zbran v ruce a s ScrollReactive=1 zustava hodnota laseru.
static IDirect3DPixelShader9* ScrlCodePs(IDirect3DDevice9* d) {
    if (g_scrlCodePs) return g_scrlCodePs;
    DWORD o;
    const float f = BMSD_MASK_SCROLL;
    memcpy(&o, &f, sizeof o);
    const DWORD code[] = {0xFFFF0200, 0x05000051, 0xA00F0000, o, o, o, o, 0x02000001, 0x800F0800, 0xA0E40000, 0x0000FFFF};
    if (FAILED(o_CreatePS ? o_CreatePS(d, code, &g_scrlCodePs) : d->CreatePixelShader(code, &g_scrlCodePs))) g_scrlCodePs = nullptr;
    return g_scrlCodePs;
}

// Maska laseru podle textury paprsku ([upscale] LaserMaskMin > 0): jen kdyz je zname, ze vystup VS TEXCOORD0.xy nese
// souradnice textury ve stage 0 - paprsek shaderem Sprite (VS Sprite: oT0.xy = souradnice vrcholu) nebo VS se zjistenym
// vystupem zakladni textury (ShaderBaseUvOut: TEXCOORD0.xy). Jinak cely pas jako drive.
static IDirect3DPixelShader9* LasTexPs(IDirect3DDevice9* d) {
    if (g_lasTexPs || g_lasTexBroken) return g_lasTexPs;
    const HRESULT hr = o_CreatePS ? o_CreatePS(d, (const DWORD*)kLasTexPs, &g_lasTexPs)
                                  : d->CreatePixelShader((const DWORD*)kLasTexPs, &g_lasTexPs);
    if (FAILED(hr) || !g_lasTexPs) {
        g_lasTexPs = nullptr;
        g_lasTexBroken = true;
        Log("WARN: lasery: pixel shader masky podle textury nejde vytvorit (hr 0x%08lX) - cely pas paprsku", (unsigned long)hr);
    }
    return g_lasTexPs;
}
// Energeticky paprsek, ktery jde v tomto snimku do masky jako vyboj (FSR, DLSS presety K a M)
static inline bool LasEnStrong() { return g_lasEnBound && g_lasEnFrame; }
static bool LasTexWanted() {
    if ((g_cfg.laserMaskMin <= 0.0f && !g_lasSprBound && !LasEnStrong()) || !g_tex4[0]) return false;
    if (g_lasArcBound && g_lasArcFrame) return false;  // elektricky vyboj s FSR / K: cely pas
    const ShaderInfo* si = g_curInfo;
    return g_beamBound || (si && si->uvOut == 0 && si->uvComp == 0);
}

// Nove hlavni zarizeni: textury stareho uz neplati
static void LasOnNewDevice() {
    std::lock_guard<std::mutex> lk(g_lasMx);
    const int hi = g_lasHi.load(std::memory_order_relaxed);
    for (int i = 0; i < hi; ++i) g_lasSlot[i].tex.store(nullptr, std::memory_order_relaxed);
    g_lasCount.store(0);
    g_lasLocks.clear();
}

// Posouvane textury ([upscale] ScrollFix): dopravniky, reky z modelu, obrazovky s posouvanym obrazem.
// Geometrie stoji a hra posouva jen souradnice textury (proxy materialu TextureScroll / TextureTransform -> konstanta
// VS s transformaci textury, v CTAB napr. cBaseTexCoordTransform, cBaseTextureTransform, cDetailTexCoordTransform),
// takze MV = 0 a DLSS / FSR texturu z vice snimku rozmazou. Draw, jehoz transformace textury se meni snimek po snimku,
// se proto zopakuje do masky jako laser (s DLSS stejna hodnota, s FSR vlastni hodnota BMSD_MASK_SCROLL; helper ho bere
// jako hladinu: DLSS s WaterDlss bez historie, FSR reactive se silou ScrollReactive), ale s vlastni hloubkou hladiny a pruchodem zakryti na konci sceny (WtrResolve) - dopravnik a reka
// jsou nepruhledny svet kresleny brzy a pozdeji je zakryji predmety a postavy.
// Poznani bez seznamu mist: klic draw = VS + textura stage 0 + VB proudu 0 + IB. Pro klic se pamatuji hodnoty
// transformace (vsechny registry z ShaderInfo::xf*) z minuleho snimku (nejvys 4 ruzne; vic = nejasny klic, nikdy se
// neznaci). Zmena = klic byl kreslen i v minulem snimku, jeho hodnota mezi tehdejsimi neni, posun je aspon
// kScrlMinTexel texelu textury stage 0 za snimek a zmeneny rozsah hra zapsala tesne pred timto draw (g_vsWrDraw).
// Posun se potvrdi az 2 snimky po sobe se zmenou; pak se klic znaci kScrlHoldMs po posledni zmene (hystereze - pauza
// hry, snimek se stejnym casem). Klic se dvema materialy (jeden posouvany, druhy staticky se stejnou texturou) znaci jen
// draw s novou hodnotou. Transformace jednotkove (vetsina draw) se nesleduji vubec. Kdyz se v jednom snimku meni prilis
// mnoho klicu (kScrlMaxKeys - transformace zavisla na kamere?), dalsi snimek se nic neznaci. Voda (PS vody, WtrNotePs),
// stin vrzeny na svet (cTextureJitter) a cBlendMaskTexCoordTransform (hra v c14..15 nechava matici kamery) se vynechavaji.
// Michane vrstvy (silova pole a stity na Xenu) se od 1.4.1 neznaci (RmClassify).
static const int kScrlSlots = 2048;           // mista tabulky klicu (mocnina 2)
static const int kScrlVals = 4;               // ruznych hodnot transformace na klic a snimek
static const int kScrlMaxF = 32;              // floatu transformace (8 registru)
static float g_scrlDt60 = 0.25f;                // delka snimku v 1/60 s
static const ULONGLONG kScrlHoldMs = 300;     // znacit jeste tak dlouho po posledni zmene
static const float kScrlMinTexel = 0.02f;     // mensi posun za snimek historie nerozmaze (pomale mraky apod.)
static const unsigned kScrlMaxKeys = 160;     // vic menicich se klicu v jednom snimku = podezrele, nic neznacit
struct ScrlVal {
    uint64_t h;
    float f[kScrlMaxF];
};
struct ScrlSlot {
    uintptr_t vs, tex, vb, ib;  // vs == 0: volne misto
    uint64_t curFrame, prevFrame, markFrame;
    ULONGLONG holdUntil, mixedUntil;
    float lastTexel;            // posledni zmena: texelu za snimek (log)
    uint16_t texDim;            // vetsi strana urovne 0 textury stage 0 (256, kdyz neni 2D textura)
    uint8_t nCur, nPrev, nf, streak, lastReg;
    uint8_t owned;              // bity rozsahu, ktere hra pro tento klic nekdy zapsala (jen ty se porovnavaji)
    bool bad, curNew, curRep, logged;
    ScrlVal cur[kScrlVals], prev[kScrlVals];
};
static ScrlSlot* g_scrl;              // kScrlSlots mist, alokuje prvni draw (~2,3 MB)
static bool g_scrlAllocFailed;
static int g_scrlUsed;                // obsazenych mist
static bool g_scrlFrame;              // tento snimek se posouvane textury sleduji (maska nebo MV, RmOnZClear)
static bool g_scrlMaskFrame;          // ... a do masky kresli (FSR, DLSS s WaterDlss)
static bool g_scrlMvFrame;            // ... a s DLSS jdou jako skutecne MV do OBJMV (ScrollFix=2, ObjectMV)
// ScrollFix=2: posun souradnic zakladni textury pro posledni znaceny draw (ScrlDraw): d = (D * (uv, 1)), radky
// (D00, D01, n0, 0), (D10, D11, n1, 0); D = I - T_prev * T_cur^-1, n = T_prev * T_cur^-1 * t_cur - t_prev
static bool g_scrlMvOk;
static float g_scrlMvC[8];
// Cil SCRMV (A16B16G16R16F velikosti sceny): RG = posun textury v pixelech, A = 1 platny (src/shaders/scrollmv.hlsl).
// Kresli se s vlastni hloubkou hladiny (g_wtrZ), na konci sceny se slozi do OBJMV (ScrlMvComposite z OmDraw).
static IDirect3DTexture9* g_smvTex;
static IDirect3DSurface9* g_smvRT;
static UINT g_smvW, g_smvH;
static bool g_smvBroken;              // cil nebo shadery nejdou vytvorit: do Resetu jen maska
static bool g_smvCleared;             // SCRMV v tomto snimku smazany (od mazani hloubky sceny)
static unsigned g_smvDraws;           // draw do SCRMV v tomto snimku
static IDirect3DPixelShader9* g_smvPs[8][2];  // PSScrlMv pro TEXCOORD0..7, .xy / .zw
static IDirect3DPixelShader9* g_smvCompPs;
static IDirect3DVertexShader9* g_smvQuadVs;   // kWaterEdgeVs (ctyruhelnik v prostoru orezu)
static bool g_smvLogged, g_smvCompLogged;
// Dve vrstvy tez geometrie s ruznym posunem (reka bm_c1a4e: spodni vrstva c49 -0,0014 / snimek, horni s alfa testem
// -0,0020): MV muze mit jen jedna, alfa test PS hry replay nezna. Druha vrstva s jinym posunem proto pixely geometrie
// v SCRMV zneplatni (A = 0, jen MV kamery) a jde do masky, pokud se maska kresli.
struct SmvGeo {
    uintptr_t vb, ib;
    uint64_t geo;
    float c[8];
};
static SmvGeo g_smvGeo[32];
static int g_smvGeoN;
static struct {
    unsigned draws, comp, conflict, overlay, toMask, skipped, fail;
} g_smvSt;
static void ScrlMvReleaseTarget();
static void ScrlMvReleaseShaders();
// Konec sceny (OmBatch): je co skladat do OBJMV
static bool ScrlMvPending() { return g_smvDraws > 0 && g_smvRT != nullptr; }
static uint64_t g_scrlFrameNo = ~0ull;
static ULONGLONG g_scrlNow;           // GetTickCount64 na zacatku snimku
static unsigned g_scrlNewKeys;        // klicu se zmenou v tomto snimku
static unsigned g_scrlMarkKeys;       // klicu znacenych v tomto snimku
static bool g_scrlSupp;               // tento snimek nic neznacit (minuly mel prilis mnoho zmen)
static bool g_scrlLogged, g_scrlSuppLogged;
static int g_scrlLogLines;
static unsigned g_scrlLastDraw = ~0u;  // posledni znaceny draw (g_mainDrawsTotal) a jeho textura stage 0
static uintptr_t g_scrlLastTex;
static struct {
    unsigned tracked, suppFrames, wipes, full, bad, maxKeys, inherit, prunes, anim, tv, mesh;
    unsigned water, waterRefr, waterSkip;  // posouvana kresleni poznana jako voda, z toho Refract, s DLSS bez masky
} g_scrlSt;
// Animovana a zaroven posouvana textura (slizova hladina !greenslime_beneath, residue_water_movingplane): kazdy snimek
// animace je jina textura D3D9, tedy jiny klic, a novy klic by se potvrzoval znovu (maska by pri kazdem kroku animace
// 2 snimky chybela). Posledni znaceny draw pro VS + VB + IB si proto pamatuje hodnotu transformace; novy klic (nebo klic
// po mezere) se stejnym VS / VB / IB, jinou texturou a navazujici hodnotou (posun do 4 texelu + 3x posledni zmena)
// prevezme jeho potvrzeni. Staticky material se stejnym VB (svet) ma jednotkovou nebo jinou transformaci - neprevezme.
struct ScrlAnim {
    uintptr_t vs, vb, ib, tex;
    uint64_t frame;
    ULONGLONG holdUntil;
    float lastTexel;
    uint8_t nf;
    float f[kScrlMaxF];
};
static ScrlAnim g_scrlAnim[256];

static void ScrlWipe() {
    if (g_scrl) memset(g_scrl, 0, sizeof(ScrlSlot) * kScrlSlots);
    memset(g_scrlAnim, 0, sizeof g_scrlAnim);
    g_scrlUsed = 0;
    g_scrlLastDraw = ~0u;
}

static inline ScrlAnim& ScrlAnimAt(uintptr_t vs, uintptr_t vb, uintptr_t ib) {
    uint32_t h = (uint32_t)vs * 0x9E3779B1u ^ (uint32_t)vb * 0xC2B2AE35u ^ (uint32_t)ib * 0x27D4EB2Fu;
    h ^= h >> 13;
    return g_scrlAnim[h & 255u];
}

// Uklid plne tabulky: ponechat klice kreslene v poslednich 300 snimcich (znovu vlozit - otevrene adresovani bez
// nahrobku); kdyz to nestaci, vymazat vse
static void ScrlPrune() {
    const uint64_t F = g_frame;
    std::vector<ScrlSlot> keep;
    keep.reserve((size_t)g_scrlUsed);
    for (int i = 0; i < kScrlSlots; ++i)
        if (g_scrl[i].vs && g_scrl[i].curFrame + 300 >= F) keep.push_back(g_scrl[i]);
    ScrlWipe();
    if (keep.size() > (size_t)kScrlSlots / 2) {
        if (++g_scrlSt.wipes <= 3) Log("posouvane textury: tabulka klicu plna (%d mist) - vymazana", kScrlSlots);
        return;
    }
    for (const ScrlSlot& k : keep) {
        uint32_t kh = (uint32_t)k.vs * 0x9E3779B1u ^ (uint32_t)k.tex * 0x85EBCA6Bu ^ (uint32_t)k.vb * 0xC2B2AE35u ^
                      (uint32_t)k.ib * 0x27D4EB2Fu;
        kh ^= kh >> 15;
        for (int i = 0; i < 64; ++i) {
            ScrlSlot* c = &g_scrl[(kh + (uint32_t)i) & (kScrlSlots - 1)];
            if (!c->vs) {
                *c = k;
                ++g_scrlUsed;
                break;
            }
        }
    }
    ++g_scrlSt.prunes;
}

// Novy snimek (prvni sledovany draw): pocitadla, potlaceni, uklid plne tabulky
static void ScrlNewFrame() {
    g_scrlFrameNo = g_frame;
    g_scrlNow = GetTickCount64();
    {   // delka snimku v 1/60 s (vyhlazena), prahy posunu tak nezavisi na FPS
        static LARGE_INTEGER s_q, s_f;
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        if (!s_f.QuadPart) QueryPerformanceFrequency(&s_f);
        const float dt = g_cfg.testDtMs > 0.0f ? g_cfg.testDtMs * 0.06f : (float)((double)(q.QuadPart - s_q.QuadPart) * 60.0 / (double)s_f.QuadPart);
        s_q = q;
        if (dt > 0.05f && dt < 12.0f) g_scrlDt60 += (dt - g_scrlDt60) * (g_cfg.testDtMs > 0.0f ? 1.0f : 0.1f);
    }
    g_scrlSupp = g_scrlNewKeys > kScrlMaxKeys;
    if (g_scrlSupp) {
        ++g_scrlSt.suppFrames;
        if (!g_scrlSuppLogged) {
            g_scrlSuppLogged = true;
            Log("posouvane textury: v jednom snimku se zmenila transformace textury u %u klicu draw (mez %u) - "
                "neznaci se (transformace zavisla na kamere?)", g_scrlNewKeys, kScrlMaxKeys);
        }
    }
    if (g_scrlMarkKeys > g_scrlSt.maxKeys) g_scrlSt.maxKeys = g_scrlMarkKeys;
    g_scrlNewKeys = g_scrlMarkKeys = 0;
    if (g_scrlUsed > kScrlSlots * 3 / 4) ScrlPrune();
}

// ScrollFix=2: posun zakladni transformace textury tohoto draw proti minulemu snimku -> g_scrlMvC. Navazujici hodnota
// minuleho snimku = ta, ktera se od teto lisi nejmene (bez posunu zakladni transformace). false = MV nejde a draw jde do
// masky: zmenily se i jine vlastni rozsahy (druha vrstva, detail, bump), zmena linearni casti mimo 2x2 nebo
// singularni transformace.
static bool ScrlMvDelta(const ShaderInfo* si, const float* f, const ScrlSlot* s, int nf) {
    int off = 0;
    for (int k = 0; k < si->xfBase; ++k) off += si->xfCnt[k] * 4;
    if (off + 8 > nf) return false;
    int bj = -1;
    float be = 3.4e38f;
    for (int j = 0; j < s->nPrev; ++j) {
        const float* p = s->prev[j].f;
        float e = 0.0f;
        int at = 0;
        for (uint8_t k = 0; k < si->nXf && at < nf; ++k) {
            const int n = std::min(nf - at, si->xfCnt[k] * 4);
            if (s->owned & (1u << k))
                for (int i = 0; i < n; ++i) {
                    // posuny (slozka w radku) se smi lisit ve vsech rozsazich: pas posouva i bump (c50..51),
                    // linearni cast musi sedet
                    if ((i & 3) == 3) continue;
                    const float a = f[at + i], b = p[at + i];
                    const float r = fabsf(a - b) / std::max(1.0f, fabsf(a));
                    e = r == r ? std::max(e, r) : 3.4e38f;
                }
            at += si->xfCnt[k] * 4;
        }
        if (e < be) {
            be = e;
            bj = j;
        }
    }
    if (bj < 0 || be > 1e-6f) return false;
    const float* c = f + off;
    const float* p = s->prev[bj].f + off;
    // Zaklad stoji a hybe se jina vrstva (druha textura, bump): MV zakladu by byl 0 a DLSS by ji rozmazal -> do masky.
    // Pomaly detail (do 0,3 texelu za 1/60 s) nechat byt, historie mu nevadi. Druha vrstva jen do 1 texelu (sliz): rychlejsi jsou
    // radkovani a prejezdy obrazovek s pevnym textem, ktery by bez historie prisel o vyhlazeni.
    if ((g_cfg.surfFix & 16) && fabsf(c[3] - p[3]) + fabsf(c[7] - p[7]) < 1e-7f) {
        int at = 0;
        for (uint8_t k = 0; k < si->nXf && at < nf; at += si->xfCnt[k] * 4, ++k) {
            if (k == si->xfBase || !(s->owned & (1u << k))) continue;
            float m = 0.0f;
            for (int r = 0; r < si->xfCnt[k] && at + r * 4 + 3 < nf; ++r)
                m = std::max(m, fabsf(f[at + r * 4 + 3] - s->prev[bj].f[at + r * 4 + 3]));
            const float t60 = m * (float)s->texDim / g_scrlDt60;
            if (k == si->xfDetail ? t60 >= 0.3f : t60 >= kScrlMinTexel && t60 <= 1.0f) return false;
        }
    }
    const double a0 = c[0], a1 = c[1], a2 = c[4], a3 = c[5];
    const double det = a0 * a3 - a1 * a2;
    if (!(fabs(det) > 1e-12)) return false;
    const double i0 = a3 / det, i1 = -a1 / det, i2 = -a2 / det, i3 = a0 / det;
    // M = A_prev * A_cur^-1; souradnice minuleho snimku uvPrev = M * uv - n, n = M * t_cur - t_prev; d = uv - uvPrev
    const double m0 = p[0] * i0 + p[1] * i2, m1 = p[0] * i1 + p[1] * i3;
    const double m2 = p[4] * i0 + p[5] * i2, m3 = p[4] * i1 + p[5] * i3;
    const double n0 = m0 * c[3] + m1 * c[7] - p[3], n1 = m2 * c[3] + m3 * c[7] - p[7];
    const float v[8] = {(float)(1.0 - m0), (float)-m1, (float)n0, 0.0f, (float)-m2, (float)(1.0 - m3), (float)n1, 0.0f};
    for (float x : v)
        if (!(fabsf(x) < 1.0e6f)) return false;
    memcpy(g_scrlMvC, v, sizeof v);
    return true;
}

// Sledovat draw (volat pro kazdy draw hlavniho pohledu, ktery prosel branami RmClassify); true = znacit do masky.
// Zmena se pocita jen v rozsahu, ktery hra zapsala od minuleho draw (g_vsWrDraw): hodnota je urcena pro tento draw.
// Registry, ktere CTAB uvadi, ale material je nenastavuje (detail bez detailni textury), drzi zbytky jinych draw
// (nahodna data, meritka detailu jinych materialu) a meni se podle poradi kresleni - ty se za posun nepovazuji.
static bool ScrlDraw() {
    const ShaderInfo* si = g_curInfo;
    if (!si || !si->nXf || si->xfNo || !g_curVS) return false;
    const unsigned now = g_mainDrawsTotal;
    float f[kScrlMaxF];
    uint8_t regOf[kScrlMaxF / 4];
    uint8_t rangeOf[kScrlMaxF / 4];
    bool freshOf[kScrlMaxF / 4];
    int nf = 0;
    uint8_t freshMask = 0;
    bool ident = true, anyFresh = false;
    for (uint8_t k = 0; k < si->nXf; ++k) {
        bool fresh = false;  // rozsah zapsany od minuleho draw
        for (uint8_t r = 0; r < si->xfCnt[k]; ++r)
            if (g_vsWrDraw[si->xfReg[k] + r] == now - 1) fresh = true;
        for (uint8_t r = 0; r < si->xfCnt[k] && nf + 4 <= kScrlMaxF; ++r) {
            const float* v = &g_vsConst[(si->xfReg[k] + r) * 4];
            for (int c = 0; c < 4; ++c) {
                f[nf + c] = v[c];
                if (v[c] != (c == r ? 1.0f : 0.0f)) ident = false;
            }
            regOf[nf / 4] = (uint8_t)(si->xfReg[k] + r);
            rangeOf[nf / 4] = k;
            freshOf[nf / 4] = fresh;
            if (fresh) freshMask |= (uint8_t)(1u << k);
            anyFresh |= fresh;
            nf += 4;
        }
    }
    if (ident || !nf) return false;  // jednotkova transformace: textura se neposouva
    if (!g_scrl) {
        if (g_scrlAllocFailed) return false;
        g_scrl = (ScrlSlot*)calloc(kScrlSlots, sizeof(ScrlSlot));
        if (!g_scrl) {
            g_scrlAllocFailed = true;
            Log("WARN: posouvane textury: tabulka klicu nejde alokovat - vypnuto");
            return false;
        }
    }
    if (g_scrlFrameNo != g_frame) ScrlNewFrame();
    const uint64_t F = g_frame;
    const uintptr_t kvs = (uintptr_t)g_curVS, ktex = (uintptr_t)g_tex4[0], kvb = (uintptr_t)g_curVB0,
                    kib = (uintptr_t)g_curIB;
    uint32_t kh = (uint32_t)kvs * 0x9E3779B1u ^ (uint32_t)ktex * 0x85EBCA6Bu ^ (uint32_t)kvb * 0xC2B2AE35u ^
                  (uint32_t)kib * 0x27D4EB2Fu;
    kh ^= kh >> 15;
    ScrlSlot* s = nullptr;
    bool created = false;
    for (int i = 0; i < 64; ++i) {
        ScrlSlot* c = &g_scrl[(kh + (uint32_t)i) & (kScrlSlots - 1)];
        if (!c->vs) {
            created = true;
            memset(c, 0, sizeof *c);
            c->vs = kvs;
            c->tex = ktex;
            c->vb = kvb;
            c->ib = kib;
            c->nf = (uint8_t)nf;
            c->curFrame = F;
            c->prevFrame = ~0ull;
            c->texDim = 256;
            IDirect3DBaseTexture9* t0 = g_tex4[0];
            D3DSURFACE_DESC sd = {};
            if (t0 && t0->GetType() == D3DRTYPE_TEXTURE && SUCCEEDED(((IDirect3DTexture9*)t0)->GetLevelDesc(0, &sd)))
                c->texDim = (uint16_t)std::min<UINT>(65535u, std::max<UINT>(1u, std::max(sd.Width, sd.Height)));
            ++g_scrlUsed;
            ++g_scrlSt.tracked;
            s = c;
            break;
        }
        if (c->vs == kvs && c->tex == ktex && c->vb == kvb && c->ib == kib) {
            s = c;
            break;
        }
    }
    if (!s) {
        ++g_scrlSt.full;
        return false;
    }
    if (s->nf != nf) {  // jiny pocet registru na tomtez klici (nemelo by nastat): klic nejasny
        if (!s->bad) ++g_scrlSt.bad;
        s->bad = true;
        return false;
    }
    // Rozsahy, ktere material klice nikdy nezapsal (zbytky jinych draw), se neporovnavaji ani neukladaji; novy
    // vlastni rozsah = dosavadni hodnoty klice nesrovnatelne
    if (freshMask & ~s->owned) {
        s->owned |= freshMask;
        s->nCur = s->nPrev = 0;
        s->streak = 0;
        s->curNew = s->curRep = false;
    }
    for (int i = 0; i < nf; ++i)
        if (!(s->owned & (1u << rangeOf[i / 4]))) f[i] = 0.0f;
    uint64_t h = 1469598103934665603ull;  // FNV-1a 64 floatu transformace (jen vlastni rozsahy)
    {
        const uint8_t* b = (const uint8_t*)f;
        for (int i = 0; i < nf * 4; ++i) {
            h ^= b[i];
            h *= 1099511628211ull;
        }
    }
    const bool gap = created || (s->curFrame != F && s->curFrame + 1 != F);  // klic nebyl v minulem snimku
    if (s->curFrame != F) {  // prvni draw klice v tomto snimku: minuly snimek se stane "predchozim"
        if (s->curFrame + 1 == F) {
            s->streak = s->curNew ? (uint8_t)std::min(250, s->streak + 1) : (uint8_t)0;
            // potvrzeni: zmena 2 snimky po sobe; potvrzeny klic prodluzuje kazda dalsi zmena
            if (s->curNew && (s->streak >= 2 || g_scrlNow <= s->holdUntil)) {
                s->holdUntil = g_scrlNow + kScrlHoldMs;
                if (!s->logged) {  // jednou na druh (VS, registr, rozmer textury, michani): jedna vlna ma desitky klicu
                    s->logged = true;
                    static struct { uintptr_t vs; unsigned reg, dim; BOOL blend; } s_k[32];
                    int k = 0;
                    while (k < g_scrlLogLines && !(s_k[k].vs == kvs && s_k[k].reg == s->lastReg && s_k[k].dim == s->texDim && s_k[k].blend == (BOOL)g_rsAlphaBlend)) ++k;
                    if (k == g_scrlLogLines && k < 32) {
                        s_k[k] = {kvs, s->lastReg, (unsigned)s->texDim, (BOOL)g_rsAlphaBlend};
                        ++g_scrlLogLines;
                        Log("posouvane textury: posun textury rozpoznan - VS %p%s, textura stage 0 %p (%u px), VB %p, IB %p, "
                            "zmena c%u o %.3f texelu / snimek (%.4f sirky)%s%s; %.180s", (void*)kvs, si->wind ? ", vitr" : "", (void*)ktex,
                            (unsigned)s->texDim, (void*)kvb, (void*)kib, (unsigned)s->lastReg, s->lastTexel, s->lastTexel / std::max(1.0f, (float)s->texDim),
                            s->curRep ? " (klic ma i staticky material)" : "", g_rsAlphaBlend ? " (michana, neznaci se)" : "", si->text.c_str());
                    }
                }
            }
            if (s->curNew && s->curRep) s->mixedUntil = g_scrlNow + kScrlHoldMs;
        } else {
            s->streak = 0;
        }
        memcpy(s->prev, s->cur, sizeof s->prev);
        s->nPrev = s->nCur;
        s->prevFrame = s->curFrame;
        s->nCur = 0;
        s->curNew = s->curRep = false;
        s->curFrame = F;
    }
    // dalsi snimek animace posouvane textury: prevzit potvrzeni od klice se stejnym VS / VB / IB (viz ScrlAnim)
    if (gap && anyFresh && !s->bad) {
        const ScrlAnim& a = ScrlAnimAt(kvs, kvb, kib);
        if (a.vs == kvs && a.vb == kvb && a.ib == kib && a.tex != ktex && a.nf == nf && a.frame + 1 >= F &&
            g_scrlNow <= a.holdUntil) {
            float m = 0.0f;
            for (int i = 0; i < nf; ++i)
                if (freshOf[i / 4]) {
                    const float dd = fabsf(f[i] - a.f[i]);
                    m = dd == dd ? std::max(m, dd) : 3.4e38f;
                }
            if (m * (float)s->texDim <= 4.0f + 3.0f * a.lastTexel) {
                if (a.holdUntil > s->holdUntil) s->holdUntil = a.holdUntil;
                if (s->streak < 2) s->streak = 2;
                ++g_scrlSt.anim;
            }
        }
    }
    bool exact = false;
    if (s->prevFrame + 1 == F && s->nPrev) {
        float best = 3.4e38f;  // nejmensi zmena proti hodnotam minuleho snimku (jen rozsahy zapsane pro tento draw)
        int bestI = 0;
        for (int j = 0; j < s->nPrev; ++j) {
            if (s->prev[j].h == h) {
                exact = true;
                break;
            }
            float m = 0.0f;
            int mi = 0;
            for (int i = 0; i < nf; ++i) {
                if (!freshOf[i / 4]) continue;
                // Posun samotne detailni textury neni duvod ke znacce ([debug] SurfFix 256): zaklad stoji a pomalemu detailu
                // historie nevadi (maso v Xenu se jinak znacilo cele a traslo se). Otaceni a meritko detailu (linearni cast)
                // se porovnava dal.
                if ((g_cfg.surfFix & 256) && (i & 3) == 3 && (int)rangeOf[i / 4] == (int)si->xfDetail) continue;
                const float dd = fabsf(f[i] - s->prev[j].f[i]);
                if (!(dd <= m)) {  // vetsi, nebo NaN (nepouzitelna hodnota = velka zmena)
                    m = dd == dd ? dd : 3.4e38f;
                    mi = i;
                }
            }
            if (m < best) {
                best = m;
                bestI = mi;
            }
        }
        if (exact) {
            s->curRep = true;
        } else if (anyFresh) {
            const float texel = best * (float)s->texDim;
            if (texel >= kScrlMinTexel && texel < 1.0e6f) {  // obri skok = nahodna data / jina velicina, ne posun
                if (!s->curNew) ++g_scrlNewKeys;
                s->curNew = true;
                s->lastTexel = texel;
                s->lastReg = regOf[bestI / 4];
            }
        }
    }
    {
        int j = 0;
        while (j < s->nCur && s->cur[j].h != h) ++j;
        if (j == s->nCur) {
            if (s->nCur < kScrlVals) {
                s->cur[j].h = h;
                memcpy(s->cur[j].f, f, sizeof(float) * (size_t)nf);
                ++s->nCur;
            } else if (!s->bad) {
                s->bad = true;  // vic ruznych hodnot v jednom snimku: klic sdili mnoho materialu, nerozhodnutelne
                ++g_scrlSt.bad;
            }
        }
    }
    bool mark = !s->bad && !g_scrlSupp && g_scrlNow <= s->holdUntil && !(exact && g_scrlNow <= s->mixedUntil);
    // Tentyz material hned za znacenym draw (dalsi kus dopravniku jine entity): hra transformaci nezapsala, protoze se
    // nezmenila - prevezme se rozhodnuti predchoziho draw (jen se stejnou texturou stage 0)
    if (mark) {  // pro dalsi snimek animace (ScrlAnim)
        ScrlAnim& a = ScrlAnimAt(kvs, kvb, kib);
        a.vs = kvs;
        a.vb = kvb;
        a.ib = kib;
        a.tex = ktex;
        a.frame = F;
        a.holdUntil = s->holdUntil;
        a.lastTexel = s->lastTexel;
        a.nf = (uint8_t)nf;
        memcpy(a.f, f, sizeof(float) * (size_t)nf);
    }
    if (!mark && !s->bad && !g_scrlSupp && !anyFresh && ktex && g_scrlLastDraw == now - 1 && g_scrlLastTex == ktex) {
        mark = true;
        ++g_scrlSt.inherit;
    }
    if (!mark) return false;
    // ScrollFix=2: posun zakladni textury proti minulemu snimku pro MV (prevzaty draw si necha hodnotu predchoziho -
    // hra nic nezapsala, transformace je tataz)
    if (g_scrlMvFrame && !(g_scrlLastDraw == now - 1 && !anyFresh))
        g_scrlMvOk = si->xfBase >= 0 && si->uvOut >= 0 && s->prevFrame + 1 == F && s->nPrev &&
                     (s->owned & (1u << si->xfBase)) && ScrlMvDelta(si, f, s, nf);
    g_scrlLastDraw = now;
    g_scrlLastTex = ktex;
    if (s->markFrame != F) {
        s->markFrame = F;
        ++g_scrlMarkKeys;
    }
    return true;
}

// Maska se kresli a posila: maska reaktivity, zive obrazovky, vodni hladina, lasery nebo posouvane textury
static inline bool RmWanted() { return g_cfg.reactiveMask || g_cfg.liveScreens || WtrOn() || g_cfg.laserFix || g_cfg.scrollFix || MeshOn(); }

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
    ScrlMvReleaseTarget();
    MeshZRelease();
    g_rmArmed = g_rmCleared = g_rmDirty = false;
    g_rmDraws = g_rmArcDraws = g_rmScreenDraws = 0;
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
    g_rmDraws = g_rmArcDraws = g_rmScreenDraws = 0;
    g_wtrZCleared = g_meshZCleared = false;
    g_wtrZDraws = g_meshZDraws = 0;
    {
        const int up = Interop_ActiveUpscaler(nullptr);
        g_wtrFrame = up == BMSD_UPSCALER_FSR ? g_cfg.waterReactive > 0.0f : up == BMSD_UPSCALER_DLSS && g_cfg.waterDlss;
        g_wtrTopOnly = up == BMSD_UPSCALER_DLSS && g_cfg.waterDlss == 2;
        g_wtrBaseSkip = up == BMSD_UPSCALER_DLSS && (g_cfg.surfFix & 1024) != 0;
        g_lasArcFsr = up == BMSD_UPSCALER_FSR;
        g_lasArcFrame = up == BMSD_UPSCALER_FSR || (up == BMSD_UPSCALER_DLSS && g_cfg.waterDlss && PresetIsK());
        g_lasEnFrame = g_lasArcFrame || (up == BMSD_UPSCALER_DLSS && g_cfg.waterDlss && g_preset == 13);  // 13 = M
        g_lasSprFrame = g_lasArcFsr || (g_lasArcFrame && g_cfg.arcSpriteDlss);
        // lasery: FSR vzdy (reactive), DLSS jen s WaterDlss (helper oznaci pixely MV mimo obraz podle teze volby)
        g_lasFrame = g_cfg.laserFix && (up == BMSD_UPSCALER_FSR || (up == BMSD_UPSCALER_DLSS && g_cfg.waterDlss));
        // posouvane textury: do masky totez; ScrollFix=2 s DLSS skutecne MV pres OBJMV (MV objektu musi bezet,
        // vlastni hloubka hladiny), co do MV nejde, jde do masky jen s WaterDlss
        g_scrlMaskFrame = g_cfg.scrollFix && (up == BMSD_UPSCALER_FSR || (up == BMSD_UPSCALER_DLSS && g_cfg.waterDlss));
        g_scrlMvFrame = g_cfg.scrollFix >= 2 && up == BMSD_UPSCALER_DLSS && g_omActive && g_cfg.waterOccl &&
                        !g_smvBroken && !g_wtrZBroken && g_sceneW == g_bbW && g_sceneH == g_bbH;  // OBJMV = backbuffer
        g_scrlFrame = g_scrlMaskFrame || g_scrlMvFrame;
        // [upscale] ScrollWaterDlss: hladina kreslena shaderem Refract s DLSS do masky nejde (bez historie se v dalce
        // mihota); vektor posunu nedostane nikdy, zustava ji pohyb kamery a historie. 0 = do masky jako v 1.4.5.
        g_scrlWaterSkip = up == BMSD_UPSCALER_DLSS && g_cfg.scrollWaterDlss > 0;
        g_scrlAlgaeSkip = up == BMSD_UPSCALER_DLSS && (g_cfg.surfFix & 512) != 0;
        g_smvCleared = false;
        g_smvDraws = 0;
        g_smvGeoN = 0;
    }
    if (!g_rmLoggedArm) {
        g_rmLoggedArm = true;
        Log("maska reaktivity: prvni nabiti (mazani hloubky sceny %p, draw %u snimku)", (void*)sds, g_drawSeq);
    }
}

enum { RM_NONE = 0, RM_ADD = 1, RM_ALPHA = 2, RM_CLEAR = 3, RM_SCREEN = 4, RM_WATER = 5, RM_LASER = 6, RM_SCROLL = 7 };

static inline DWORD RmGetRS(IDirect3DDevice9* d, D3DRENDERSTATETYPE st) {
    DWORD v = 0;
    d->GetRenderState(st, &v);
    return v;
}

// Pruhledne draw do masky ([upscale] ReactiveMask = 1 vzdy, ParticleFix = 2 jen s FSR: s DLSS by castice pred vodou zrusila jeji znacku)
static inline bool RmParticles() { return g_cfg.reactiveMask == 1 || (g_cfg.reactiveMask == 2 && g_lasArcFsr); }

// Vertex shader castic (spritecard): cProj nebo ViewportTransformScaled
static inline bool RmIsParticle() {
    if (!g_curInfo) return false;
    if (g_curInfo->vpScaledReg >= 0) return true;
    for (uint8_t i = 0; i < g_curInfo->nClip; ++i)
        if (g_curInfo->clipKind[i] == CK_PROJ) return true;
    return false;
}

// Pruhledne castice (trist vodopadu, mraky; mlha a kour ze sady 4 se nepocitaji) stoji ~5 us GPU za kazdy draw: opakovane kresleni + 2 prepnuti cile. Kdyz
// jich je ve snimku moc (background18: 200 mraku = 1,1 ms), neznaci se zadna - cast snimku by delala viditelnou hranici.
// Zpatky az po 60 snimcich pod dolni mezi, at to na hranici nepreskakuje. Svitici (aditivni) castice se znaci vzdy.
static unsigned g_rmAlphaCand;   // pruhlednych draw castic v tomto snimku (i vynechanych)
static bool g_rmAlphaMany;
static unsigned g_rmAlphaCalm;   // snimku v rade pod dolni mezi
static const unsigned kRmAlphaMax = 64, kRmAlphaMin = 48;
static inline void RmAlphaFrameEnd() {
    if (g_rmAlphaCand > kRmAlphaMax) {
        g_rmAlphaMany = true;
        g_rmAlphaCalm = 0;
    } else if (g_rmAlphaMany && (g_rmAlphaCalm = g_rmAlphaCand < kRmAlphaMin ? g_rmAlphaCalm + 1 : 0) >= 60) {
        g_rmAlphaMany = false;
    }
    g_rmAlphaCand = 0;
}

// Co s draw udelat (volat jen pro hlavni zarizeni po PreDraw, ktery draw pustil dal)
// Posouvane kresleni (RM_SCROLL): 0 = neni voda, 1 = hladina kreslena shaderem Refract, 2 = textura vody ze sady 8,
// 3 = plovouci rasa ze sady 8 (bazina v Blue Shiftu).
// Refract s normalou ze sady 9 (oranzova reka, reky gasworks) voda neni. Jednotky az desitky volani na snimek.
static int ScrlWaterKind(IDirect3DDevice9* d) {
    if (!ScrlWaterOn()) return 0;
    const LaserTexEntry* e = LasStage(0);
    if (e && LasWater(*e)) {
        static bool s_said[sizeof kLaserTexName / sizeof kLaserTexName[0]];
        if (!s_said[e->name]) {
            s_said[e->name] = true;
            Log("posouvane textury: voda poznana - textura %s (sada 8)", kLaserTexName[e->name]);
        }
        return strcmp(kLaserTexName[e->name], "xen/xen_water_debris_transparent_prop") ? 2 : 3;
    }
    IDirect3DPixelShader9* ps = nullptr;
    if (FAILED(d->GetPixelShader(&ps)) || !ps) return 0;
    ps->Release();  // jen identita
    int st = -1;
    uint8_t said = 0;
    {
        std::lock_guard<std::mutex> lk(g_scrlRefrMx);
        const auto it = g_scrlRefrPs.find(ps);
        if (it == g_scrlRefrPs.end()) return 0;
        st = it->second.st;
        said = it->second.said;
    }
    const LaserTexEntry* n = LasStage(st);
    const bool river = n && LasNotWater(*n);
    const uint8_t bit = river ? 2 : 1;
    if (!(said & bit)) {  // kazdy text shaderu jednou do logu (nejvys 16): co vsechno se bere za vodu
        std::lock_guard<std::mutex> lk(g_scrlRefrMx);
        const auto it = g_scrlRefrPs.find(ps);
        if (it != g_scrlRefrPs.end()) {
            it->second.said |= bit;
            if (g_scrlRefrLoggedTxt.size() < 16 && g_scrlRefrLoggedTxt.insert((river ? "-" : "+") + it->second.txt).second) {
                if (river)
                    Log("posouvane textury: Refract neni voda - normala %s (sada 9), stage %d, PS %p %s",
                        kLaserTexName[n->name], st, (void*)ps, it->second.txt.c_str());
                else
                    Log("posouvane textury: voda poznana - shader Refract (PS %p, normala stage %d) %s", (void*)ps, st,
                        it->second.txt.c_str());
            }
        }
    }
    return river ? 0 : 1;
}

static inline int RmClassify(IDirect3DDevice9* d) {
    if (!g_rmArmed || d != g_main || OmGuarded() || g_sceneEndDone || !g_rmPersp || !g_sceneRT || g_rt0 != g_sceneRT ||
        !(g_rsColorWrite & 7))
        return RM_NONE;
    // Otevreny okluzni dotaz hry: replay do masky by mu pricetl vzorky podruhe
    if (g_nOcclOpen > 0) return RM_NONE;
    // vodni hladina (nepruhledna i michana); s DLSS a WaterDlss=2 jen horni strana, zespodu jako bez masky (historie)
    // Barevna vrstva (pena, povlak) se s DLSS neznaci: bez historie se jeji drobna kresba v dalce chveje
    if (g_wtrBound && g_wtrFrame && (g_wtrBoundTop || !g_wtrTopOnly) && !(g_wtrBoundBase && g_wtrBaseSkip)) return RM_WATER;
    const bool tvFrame = g_lasArcFsr && TvOn();
    const LaserTexEntry* t0e = g_lasFrame || tvFrame ? LasStage0() : nullptr;
    if (t0e && tvFrame && LasTv(*t0e) && !g_rsAlphaBlend) {
        ++g_scrlSt.tv;
        g_scrlCode = false;  // zrneni televize zustava na hodnote laseru
        g_scrlWater = 0;
        return RM_SCROLL;
    }
    // laserovy paprsek (textura laseru ve stage 0) - pred rozdelenim podle michani: core_beam1 kresli shader Modulate
    if (g_lasFrame) {
        g_lasArcBound = g_lasSprBound = g_lasEnBound = false;
        if (g_lasCount.load(std::memory_order_relaxed)) {
            if (LasBound(t0e)) {
                if (g_lasSprBound) {
                    if (g_lasSprFrame) {
                        if (LasTexWanted() && LasTexPs(d)) return RM_LASER;
                        ++g_rmSt.arcSprNoUv;  // neznamy vystup souradnic textury: radsi bez znacky nez cely ctverec
                    }
                } else {
                    // elektricky vyboj s DLSS L / M nebo energeticky paprsek s L a LaserFix=1 se neznaci
                    bool arcOff = ((g_lasArcBound && !g_lasArcFrame) || (g_lasEnBound && !g_lasEnFrame)) && g_cfg.laserFix < 2;
                    // Energeticka textura na nesviticim povrchu (spalena stopa gluonu na stene drzi 5 s) paprsek neni. Neznamy
                    // vystup souradnic: cely tvar jen u pasu, ne u ctvercu castic. Lasery (sada 1) kresli i shader Modulate.
                    if (g_lasEnBound && !arcOff)
                        arcOff = !g_rsAlphaBlend || !BeamAdditive(d) || (g_rmPrim != D3DPT_TRIANGLESTRIP && !(LasTexWanted() && LasTexPs(d)));
                    if (!arcOff) return RM_LASER;
                }
            }
        }
    }
    // posouvana textura (dopravnik, reka) - pred rozdelenim podle michani; ne voda (PS vody
    // i s vypnutou opravou vody) a ne ziva obrazovka (ta ma silnejsi znacku)
    // Michana vrstva (silove pole, stit) se neznaci: je skrz ni videt a znacka by vzala
    // historii i vecem za ni (Interloper bm_c4a3b: trubky a mriz za cervenym polem se trpytily, FSR i DLSS). Proto bez
    // znacky, jako ve verzi 1.3.0. Pruhledne vrstvy s alpha testem (vlny na slizove rece) se znaci dal.
    // Ani jen vrstvy michane podle alfy (SRCALPHA / INVSRCALPHA): zmereno, vode to nepomuze a svitici trubky a kabely
    // na Xenu se rozblikaji.
    if (g_scrlFrame && !g_wtrBound && ScrlDraw() && !g_rsAlphaBlend && !(g_cfg.liveScreens && ScrIsLiveDraw(d))) {
        // Vlastni hodnotu (silu ScrollReactive) dostane s FSR jen voda; dopravniky, sliz, obrazovky a ostatni posouvane
        // plochy zustavaji na hodnote laseru jako v 1.4.5.
        // displeje zbrani v ruce (viewport Z 0..0.1) zustavaji na hodnote laseru: nahodne skakajici obraz jako zrneni televize
        g_scrlWater = ScrlWaterKind(d);
        if (g_scrlWater) {
            ++g_scrlSt.water;
            if (g_scrlWater == 1) ++g_scrlSt.waterRefr;
        }
        g_scrlCode = g_lasArcFsr && g_cfg.scrollReactive < 1.0f && g_vpMaxZ >= 1.0f && g_scrlWater;
        return RM_SCROLL;
    }
    if (!g_rsAlphaBlend) {
        if (g_cfg.liveScreens && ScrIsLiveDraw(d)) return RM_SCREEN;
        // Jen zive obrazovky (bez masky reaktivity): nulovat jen zbrani v ruce (viewport Z 0..0.1). Nulovani kazdym
        // nepruhlednym draw po obrazovce stalo ~15-20 % FPS (119 prepnuti cile na snimek); svet pred monitorem
        // kresleny az po nem je vzacny a ztrati jen historii v prekryvu. Totez pro castice s ParticleFix.
        if (g_cfg.reactiveMask != 1 && g_vpMaxZ >= 1.0f) return RM_NONE;
        return g_rmDirty ? RM_CLEAR : RM_NONE;
    }
    if (!RmParticles()) return RM_NONE;  // jen zive obrazovky: pruhledne a aditivni draw se do masky nekresli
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
    // aditivni castice (kapky vodopadu, jiskry) ano, aditivni plochy (silova pole, zare lamp) jen s ReactiveMask=1:
    // je skrz ne videt a znacka by rozblikala, co je za nimi
    if (db == D3DBLEND_ONE && sb != D3DBLEND_ZERO) {
        if (g_cfg.reactiveMask == 1) return RM_ADD;
        if (RmIsParticle()) {
            // smoke1 kresli svitive i plamen na vezich Xenu a prach od turbin (smoke1b_additive, dust_motes): znaci se dal
            const LaserTexEntry* m = MistBound();
            if (!m || !strcmp(kLaserTexName[m->name], "particle/smoke1/smoke1")) return RM_ADD;
            ++g_rmSt.mist;
            return RM_NONE;
        }
        ++g_rmSt.addFlat;
        return RM_NONE;
    }
    if (db == D3DBLEND_INVSRCALPHA && (sb == D3DBLEND_SRCALPHA || sb == D3DBLEND_ONE)) {
        // Pruhledne castice (kour, prach, ohen) maji VS s cProj nebo ViewportTransformScaled (spritecard). Ostatni
        // pruhledne draw (sklo oken a aut, pruhledne modely) stoji ve svete a historie jim pomaha: jen s
        // [upscale] ReactiveGlass=1.
        if (!RmIsParticle() && !(g_cfg.reactiveGlass && g_cfg.reactiveMask == 1)) {
            ++g_rmSt.glass;
            if (!g_rmLoggedGlass && g_curInfo) {
                g_rmLoggedGlass = true;
                Log("maska reaktivity: pruhledny draw bez castic (sklo apod.) se vynechava, napr. VS %s",
                    g_curInfo->text.c_str());
            }
            return RM_NONE;
        }
        if (MistBound()) {
            ++g_rmSt.mist;
            return RM_NONE;
        }
        ++g_rmAlphaCand;
        if (g_cfg.reactiveMask == 2 && g_cfg.particleFix < 2 && g_rmAlphaMany) {
            ++g_rmSt.alphaOff;
            return RM_NONE;
        }
        return RM_ALPHA;
    }
    ++g_rmSt.modulate;
    return RM_NONE;
}

// Michane pletivo: po draw hry tentyz draw jeste jednou, jen do hloubky a jen tam, kde je drat (alfa textury od 96).
// Hloubku (na konci sceny, MeshZMerge) pak dostane MV kamery, ThinMotion i generator snimku jako u plotu s alfa testem. Zbran (MaxZ 0.1), okluzni dotazy,
// mizejici pletiva (maji alfa test hry zapnuty) a jine cile nez barva sceny se nechaji byt.
static inline const LaserTexEntry* MeshZWanted(IDirect3DDevice9* d) {
    if (!MeshOn() || !g_rsAlphaBlend || g_rsZWrite || d != g_main || !g_rmArmed || OmGuarded() || g_sceneEndDone || !g_rmPersp || !g_ds ||
        !g_sceneRT || g_rt0 != g_sceneRT || g_vpMaxZ < 1.0f || g_nOcclOpen > 0 || !(g_rsColorWrite & 7))
        return nullptr;
    const LaserTexEntry* e = LasStage0();
    return e && LasMesh(*e) ? e : nullptr;
}
// Kazda textura pletiva jednou do logu: dopsana, nebo proc ne
static void MeshZSay(IDirect3DDevice9* d, const LaserTexEntry& e, const char* why) {
    static bool said[2][sizeof kLaserTexName / sizeof kLaserTexName[0]];
    bool& s = said[why ? 1 : 0][e.name];
    if (s) return;
    s = true;
    Log("pletivo: %s%s (textura %s, alfa test %s, prah %lu, michani %lu / %lu)",
        why ? "hloubka se nedopisuje - " : "dopisuje se hloubka", why ? why : "", kLaserTexName[e.name],
        RmGetRS(d, D3DRS_ALPHATESTENABLE) ? "zapnuty" : "vypnuty", RmGetRS(d, D3DRS_ALPHAREF), RmGetRS(d, D3DRS_SRCBLEND),
        RmGetRS(d, D3DRS_DESTBLEND));
}
template <class F>
static void MeshZDraw(IDirect3DDevice9* d, const LaserTexEntry& e, F draw) {
    if (RmGetRS(d, D3DRS_ALPHATESTENABLE) || !RmGetRS(d, D3DRS_ZENABLE) || RmGetRS(d, D3DRS_SRCBLEND) != D3DBLEND_SRCALPHA ||
        RmGetRS(d, D3DRS_DESTBLEND) != D3DBLEND_INVSRCALPHA || RmGetRS(d, D3DRS_BLENDOP) != D3DBLENDOP_ADD) {
        MeshZSay(d, e, "jiny zpusob kresleni");
        return;
    }
    IDirect3DSurface9* rt1 = nullptr;
    if (SUCCEEDED(d->GetRenderTarget(1, &rt1)) && rt1) {
        rt1->Release();
        MeshZSay(d, e, "vic cilu kresleni");
        return;
    }
    if (g_ds != g_sceneDS || !MeshZEnsure(d, g_sceneW, g_sceneH) || FAILED(o_SetDS(d, g_meshZ))) {
        o_SetDS(d, g_ds);
        MeshZSay(d, e, "vlastni hloubka nejde nastavit");
        return;
    }
    if (!g_meshZCleared) {
        g_meshZCleared = true;
        D3DVIEWPORT9 vp;
        const bool haveVP = SUCCEEDED(d->GetViewport(&vp));
        const D3DVIEWPORT9 full = {0, 0, g_sceneW, g_sceneH, 0.0f, 1.0f};
        const DWORD sc = RmGetRS(d, D3DRS_SCISSORTESTENABLE);
        o_SetViewport(d, &full);
        o_SetRenderState(d, D3DRS_SCISSORTESTENABLE, FALSE);
        o_Clear(d, 0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
        o_SetRenderState(d, D3DRS_SCISSORTESTENABLE, sc);
        if (haveVP) o_SetViewport(d, &vp);
    }
    // stencil hry ve vlastni hloubce neni
    const struct {
        D3DRENDERSTATETYPE st;
        DWORD v;
    } kSet[] = {{D3DRS_STENCILENABLE, FALSE},  {D3DRS_COLORWRITEENABLE, 0},
                {D3DRS_ZWRITEENABLE, TRUE},    {D3DRS_ALPHATESTENABLE, TRUE},
                {D3DRS_ALPHAFUNC, D3DCMP_GREATEREQUAL}, {D3DRS_ALPHAREF, (DWORD)g_cfg.meshAlpha}};
    const int n = (int)(sizeof kSet / sizeof kSet[0]);
    DWORD old[sizeof kSet / sizeof kSet[0]];
    for (int i = 0; i < n; ++i) {
        old[i] = RmGetRS(d, kSet[i].st);
        o_SetRenderState(d, kSet[i].st, kSet[i].v);
    }
    draw();
    for (int i = 0; i < n; ++i) o_SetRenderState(d, kSet[i].st, old[i]);
    o_SetDS(d, g_ds);
    ++g_meshZDraws;
    ++g_scrlSt.mesh;
    MeshZSay(d, e, nullptr);
}

// Prepnout zarizeni na cil MASKA (a po draw zpet). Vraci false = replay se nedela (MRT, chyba).
struct RmSaved {
    D3DVIEWPORT9 vp;
    RECT sc;
    DWORD cw, zw, ab, sb, db, bop, sep, sba, dba, bopa, sp, sf, szf, ccwp, ccwf, ccwzf;
    bool wz;                      // RM_WATER, RM_SCROLL: kresli se s vlastni hloubkou hladiny
    DWORD se;                     // RM_WATER s vlastni hloubkou: STENCILENABLE hry
    DWORD srgb;                   // RM_WATER: SRGBWRITEENABLE hry
    IDirect3DSurface9* ds;        // RM_WATER s vlastni hloubkou: hloubka hry (jen ukazatel)
    DWORD fog, at;                // RM_SCREEN, RM_WATER
    IDirect3DPixelShader9* ps;    // RM_SCREEN, RM_WATER: pixel shader hry (drzena reference do RmEnd)
    bool lasTex;                  // RM_LASER: maska podle textury paprsku (konstanta PS c0 hry ulozena v pc0)
    float pc0[4];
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
    if ((kind == RM_LASER || kind == RM_SCROLL) && !LasConstPs(d)) return false;
    if (kind == RM_SCROLL && g_scrlCode && !ScrlCodePs(d)) g_scrlCode = false;  // shader nejde vytvorit: hodnota laseru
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
    // posouvana textura (nepruhledny svet kresleny brzy) jako hladina: vlastni hloubka + pruchod zakryti na konci sceny
    if ((kind == RM_WATER || kind == RM_SCROLL) && g_cfg.waterOccl && g_ds && WtrEnsureZ(d, g_sceneW, g_sceneH)) {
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
    } else if (kind == RM_WATER || kind == RM_LASER || kind == RM_SCROLL) {
        // draw hladiny s vlastnim PS: RGBA = WaterReactive, bez michani (hodnota se nescita s tim, co uz v masce je);
        // laser stejne s hodnotou LasValue, vzdy s hloubkou sceny (s.wz jen pro hladinu a posouvanou texturu);
        // posouvana textura s hodnotou laseru, s FSR a ScrollReactive pod 1 s vlastni hodnotou BMSD_MASK_SCROLL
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
        s.lasTex = kind == RM_LASER && LasTexWanted() && LasTexPs(d);
        if (s.lasTex) {
            // prah v linearnim jasu, kdyz hra cte texturu se sRGB prevodem
            DWORD srgbTex = 0;
            d->GetSamplerState(0, D3DSAMP_SRGBTEXTURE, &srgbTex);
            const bool arc = g_lasSprBound || LasEnStrong();
            const float lim = arc ? g_cfg.arcMaskMin : g_cfg.laserMaskMin;
            const float thr = srgbTex ? powf(lim, 2.2f) : lim;
            d->GetPixelShaderConstantF(0, s.pc0, 1);
            const float c0[4] = {arc ? 248.0f / 255.0f : LasValue(), thr, 0.0f, 0.0f};
            d->SetPixelShaderConstantF(0, c0, 1);
            ++g_rmSt.laserTex;
        }
        ScrSetPs(d, kind == RM_WATER ? g_wtrConstPs : s.lasTex ? g_lasTexPs
                    : kind == RM_SCROLL && g_scrlCode ? g_scrlCodePs
                    : kind == RM_LASER && (g_lasArcBound || g_lasEnBound) && g_lasArcFsr && LasArcPs(d) ? g_lasArcPs : g_lasConstPs);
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
    } else if (kind == RM_WATER || kind == RM_LASER || kind == RM_SCROLL) {
        o_SetRenderState(d, D3DRS_SRGBWRITEENABLE, s.srgb);
        o_SetRenderState(d, D3DRS_ALPHABLENDENABLE, s.ab);
        o_SetRenderState(d, D3DRS_FOGENABLE, s.fog);
        o_SetRenderState(d, D3DRS_ALPHATESTENABLE, s.at);
        if (kind == RM_LASER && s.lasTex) d->SetPixelShaderConstantF(0, s.pc0, 1);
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

// ---------------------------------------------------------------------------
// Posouvane textury jako skutecne MV ([upscale] ScrollFix=2, s DLSS)
// ---------------------------------------------------------------------------
// Draw s rozpoznanym posunem zakladni textury (ScrlDraw + ScrlMvDelta) se zopakuje s VS hry a vlastnim PS
// (src/shaders/scrollmv.hlsl) do cile SCRMV: posun obsahu textury v pixelech z derivaci souradnic textury podle obrazovky
// (J^-1 * posun souradnic). Vlastni hloubka hladiny (INTZ) drzi hloubku plochy. Na konci sceny (OmDraw, davka MV
// objektu) ScrlMvComposite slozi MV kamery + posun do OBJMV s hloubkou plochy - helper je vezme jako MV objektu jen tam,
// kde hloubka sedi s hloubkou sceny (co plochu pozdeji zakrylo, ma MV kamery / objektu). Pixely v masce helper prepise
// MV mimo obraz az po MV objektu, proto se MV draw do masky nekresli.
#include "scrlmv_ps_0xy.h"  // kScrlMvPs<n><Xy|Zw>: build.ps1 (fxc ze src\shaders\scrollmv.hlsl)
#include "scrlmv_ps_0zw.h"
#include "scrlmv_ps_1xy.h"
#include "scrlmv_ps_1zw.h"
#include "scrlmv_ps_2xy.h"
#include "scrlmv_ps_2zw.h"
#include "scrlmv_ps_3xy.h"
#include "scrlmv_ps_3zw.h"
#include "scrlmv_ps_4xy.h"
#include "scrlmv_ps_4zw.h"
#include "scrlmv_ps_5xy.h"
#include "scrlmv_ps_5zw.h"
#include "scrlmv_ps_6xy.h"
#include "scrlmv_ps_6zw.h"
#include "scrlmv_ps_7xy.h"
#include "scrlmv_ps_7zw.h"
#include "scrlmv_comp_ps.h"  // kScrlMvCompPs
static const BYTE* const kScrlMvPsCode[8][2] = {
    {kScrlMvPs0Xy, kScrlMvPs0Zw}, {kScrlMvPs1Xy, kScrlMvPs1Zw}, {kScrlMvPs2Xy, kScrlMvPs2Zw},
    {kScrlMvPs3Xy, kScrlMvPs3Zw}, {kScrlMvPs4Xy, kScrlMvPs4Zw}, {kScrlMvPs5Xy, kScrlMvPs5Zw},
    {kScrlMvPs6Xy, kScrlMvPs6Zw}, {kScrlMvPs7Xy, kScrlMvPs7Zw}};
static const float kSmvMaxPx = 64.0f;  // vetsi posun textury za snimek = neplatny (sikmy pohled, skoro singularni J)
static IDirect3DPixelShader9* g_smvZeroPs;  // RGBA = 0: zneplatneni pixelu (konflikt vrstev)

static void ScrlMvReleaseTarget() {
    if (g_smvRT) g_smvRT->Release();
    if (g_smvTex) g_smvTex->Release();
    g_smvRT = nullptr;
    g_smvTex = nullptr;
    g_smvW = g_smvH = 0;
    g_smvCleared = false;
    g_smvDraws = 0;
}

static void ScrlMvReleaseShaders() {
    for (auto& row : g_smvPs)
        for (IDirect3DPixelShader9*& p : row) {
            if (p) p->Release();
            p = nullptr;
        }
    if (g_smvCompPs) g_smvCompPs->Release();
    if (g_smvZeroPs) g_smvZeroPs->Release();
    if (g_smvQuadVs) g_smvQuadVs->Release();
    g_smvCompPs = g_smvZeroPs = nullptr;
    g_smvQuadVs = nullptr;
}

static void ScrlMvBroken(const char* what, HRESULT hr) {
    g_smvBroken = true;
    ++g_smvSt.fail;
    Log("WARN: posouvane textury: %s nejde vytvorit (0x%08X) - do Resetu zarizeni jen maska (jako ScrollFix=1)", what,
        (unsigned)hr);
}

static bool ScrlMvEnsure(IDirect3DDevice9* d, UINT w, UINT h) {
    if (g_smvBroken || !w || !h) return false;
    if (g_smvRT && (g_smvW != w || g_smvH != h)) ScrlMvReleaseTarget();
    if (g_smvRT) return true;
    HRESULT hr = d->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A16B16G16R16F, D3DPOOL_DEFAULT, &g_smvTex, nullptr);
    if (SUCCEEDED(hr) && g_smvTex) hr = g_smvTex->GetSurfaceLevel(0, &g_smvRT);
    if (FAILED(hr) || !g_smvRT) {
        ScrlMvReleaseTarget();
        ScrlMvBroken("cil MV A16B16G16R16F", hr);
        return false;
    }
    g_smvW = w;
    g_smvH = h;
    Log("posouvane textury: cil MV %ux%u A16B16G16R16F vytvoren", w, h);
    return true;
}

static IDirect3DPixelShader9* ScrlMvMakePs(IDirect3DDevice9* d, const DWORD* code, const char* what) {
    IDirect3DPixelShader9* ps = nullptr;
    const HRESULT hr = o_CreatePS ? o_CreatePS(d, code, &ps) : d->CreatePixelShader(code, &ps);
    if (FAILED(hr) || !ps) {
        ScrlMvBroken(what, hr);
        return nullptr;
    }
    return ps;
}

static IDirect3DPixelShader9* ScrlMvPs(IDirect3DDevice9* d, int tc, int zw) {
    IDirect3DPixelShader9*& ps = g_smvPs[tc & 7][zw & 1];
    if (!ps && !g_smvBroken) ps = ScrlMvMakePs(d, (const DWORD*)kScrlMvPsCode[tc & 7][zw & 1], "pixel shader posunu");
    return ps;
}

static IDirect3DPixelShader9* ScrlMvZeroPs(IDirect3DDevice9* d) {
    // ps_2_0: def c0, 0, 0, 0, 0; mov oC0, c0
    static const DWORD code[] = {0xFFFF0200, 0x05000051, 0xA00F0000, 0, 0, 0, 0, 0x02000001, 0x800F0800, 0xA0E40000,
                                 0x0000FFFF};
    if (!g_smvZeroPs && !g_smvBroken) g_smvZeroPs = ScrlMvMakePs(d, code, "pixel shader zneplatneni");
    return g_smvZeroPs;
}

// Replay draw hry do SCRMV s vlastni hloubkou hladiny a PS ps (mv: konstanty posunu c0..c2). Stav hry se vraci.
template <class F>
static bool ScrlMvReplayCore(IDirect3DDevice9* d, IDirect3DPixelShader9* ps, bool mv, F draw) {
    IDirect3DSurface9* rt1 = nullptr;
    if (SUCCEEDED(d->GetRenderTarget(1, &rt1)) && rt1) {
        rt1->Release();
        ++g_rmSt.mrt;
        return false;
    }
    D3DVIEWPORT9 vp = {};
    if (FAILED(d->GetViewport(&vp))) return false;
    RECT sc = {};
    d->GetScissorRect(&sc);
    const DWORD cw = RmGetRS(d, D3DRS_COLORWRITEENABLE), zw = RmGetRS(d, D3DRS_ZWRITEENABLE),
                ab = RmGetRS(d, D3DRS_ALPHABLENDENABLE), fog = RmGetRS(d, D3DRS_FOGENABLE),
                at = RmGetRS(d, D3DRS_ALPHATESTENABLE), srgb = RmGetRS(d, D3DRS_SRGBWRITEENABLE),
                se = RmGetRS(d, D3DRS_STENCILENABLE);
    float pc[12] = {};
    if (mv) d->GetPixelShaderConstantF(0, pc, 3);
    IDirect3DSurface9* ds = g_ds;
    if (FAILED(o_SetRT(d, 0, g_smvRT))) {
        ++g_smvSt.fail;
        o_SetRT(d, 0, g_sceneRT);
        o_SetViewport(d, &vp);
        d->SetScissorRect(&sc);
        return false;
    }
    if (FAILED(o_SetDS(d, g_wtrZ))) {
        ++g_smvSt.fail;
        o_SetRT(d, 0, g_sceneRT);
        o_SetDS(d, ds);
        o_SetViewport(d, &vp);
        d->SetScissorRect(&sc);
        return false;
    }
    if (!g_smvCleared) {  // SetRenderTarget nastavil viewport na cely cil -> Clear smaze cely SCRMV
        o_Clear(d, 0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
        g_smvCleared = true;
    }
    if (!g_wtrZCleared) {
        o_Clear(d, 0, nullptr, D3DCLEAR_ZBUFFER, 0, 1.0f, 0);
        g_wtrZCleared = true;
    }
    o_SetViewport(d, &vp);
    d->SetScissorRect(&sc);
    IDirect3DPixelShader9* gps = nullptr;
    d->GetPixelShader(&gps);
    o_SetRenderState(d, D3DRS_COLORWRITEENABLE, 0xF);
    o_SetRenderState(d, D3DRS_ZWRITEENABLE, mv ? TRUE : FALSE);  // zneplatneni hloubku nepise (pruhledne / prekryv)
    o_SetRenderState(d, D3DRS_ALPHABLENDENABLE, FALSE);
    o_SetRenderState(d, D3DRS_FOGENABLE, FALSE);
    o_SetRenderState(d, D3DRS_ALPHATESTENABLE, FALSE);
    o_SetRenderState(d, D3DRS_SRGBWRITEENABLE, FALSE);
    o_SetRenderState(d, D3DRS_STENCILENABLE, FALSE);  // stencil vlastni hloubky nema obsah hry
    ScrSetPs(d, ps);
    if (mv) {
        const float c[12] = {g_scrlMvC[0], g_scrlMvC[1], g_scrlMvC[2], 0.0f, g_scrlMvC[4], g_scrlMvC[5], g_scrlMvC[6], 0.0f,
                             kSmvMaxPx * kSmvMaxPx, 0.0f, 0.0f, 0.0f};
        d->SetPixelShaderConstantF(0, c, 3);
    }
    draw();
    if (mv) d->SetPixelShaderConstantF(0, pc, 3);
    ScrSetPs(d, gps);
    if (gps) gps->Release();
    o_SetRT(d, 0, g_sceneRT);
    o_SetDS(d, ds);
    o_SetViewport(d, &vp);
    d->SetScissorRect(&sc);
    o_SetRenderState(d, D3DRS_COLORWRITEENABLE, cw);
    o_SetRenderState(d, D3DRS_ZWRITEENABLE, zw);
    o_SetRenderState(d, D3DRS_ALPHABLENDENABLE, ab);
    o_SetRenderState(d, D3DRS_FOGENABLE, fog);
    o_SetRenderState(d, D3DRS_ALPHATESTENABLE, at);
    o_SetRenderState(d, D3DRS_SRGBWRITEENABLE, srgb);
    o_SetRenderState(d, D3DRS_STENCILENABLE, se);
    return true;
}

// Draw posouvane textury v snimku s MV (RmReplay, RM_SCROLL). 1 = MV v SCRMV (do masky ne), 0 = MV nejde (do masky,
// kdyz se kresli), -1 = jina vrstva tez geometrie s jinym posunem nebo prekryv (alpha test): pixely draw
// v SCRMV zneplatneny (do masky ano)
template <class F>
static int ScrlMvDraw(IDirect3DDevice9* d, F draw) {
    const ShaderInfo* si = g_curInfo;
    const uintptr_t vb = (uintptr_t)g_curVB0, ib = (uintptr_t)g_curIB;
    // Prekryv (alpha test; michane vrstvy sem od 1.4.1 nejdou, RmClassify): ktere pixely zakryje, rozhoduje alfa
    // textury, kterou replay MV nema (reka
    // bm_c1a4e: nepruhledna reka + vlny s alpha testem, jiny VB a jina rychlost posunu). Pixely jeho geometrie v SCRMV
    // se zneplatni (MV jen kamery, draw jde do masky jako s ScrollFix=1). Prekryv nakresleny pred spodni vrstvou
    // se nepozna (Source kresli alpha test a pruhledne az po nepruhlednych).
    if (RmGetRS(d, D3DRS_ALPHATESTENABLE)) {
        if (g_smvDraws) {
            IDirect3DPixelShader9* z = ScrlMvZeroPs(d);
            if (z && WtrEnsureZ(d, g_sceneW, g_sceneH) && ScrlMvEnsure(d, g_sceneW, g_sceneH) &&
                ScrlMvReplayCore(d, z, false, draw))
                ++g_smvSt.overlay;
        }
        static bool s_ovLogged;
        if (!s_ovLogged) {
            s_ovLogged = true;
            Log("posouvane textury: posouvany prekryv (alpha test, VS %p) - pixely pod nim bez MV posunu, prekryv do masky",
                (void*)g_curVS);
        }
        return -1;
    }
    const bool ok = g_scrlMvOk && si && si->uvOut >= 0 && si->uvOut <= 7 && g_ds;
    SmvGeo* e = nullptr;
    for (int i = 0; i < g_smvGeoN && !e; ++i)
        if (g_smvGeo[i].vb == vb && g_smvGeo[i].ib == ib && g_smvGeo[i].geo == g_rmGeo) e = &g_smvGeo[i];
    if (!e) {
        if (g_smvGeoN < (int)(sizeof g_smvGeo / sizeof g_smvGeo[0])) {
            e = &g_smvGeo[g_smvGeoN++];
            e->vb = vb;
            e->ib = ib;
            e->geo = g_rmGeo;
            memcpy(e->c, g_scrlMvC, sizeof e->c);
            e->c[3] = ok ? 0.0f : 1.0f;  // c[3] (jinak vzdy 0): 1 = tato geometrie ma vrstvu bez MV, 2 = zneplatneno
        }
        if (!ok) return 0;
    } else {
        bool same = ok && e->c[3] == 0.0f;
        for (int i = 0; i < 8 && same; ++i)
            same = fabsf(e->c[i] - g_scrlMvC[i]) <= 1e-6f * std::max(1.0f, fabsf(g_scrlMvC[i]));
        if (!same) {  // konflikt vrstev (nebo vrstva bez MV po vrstve s MV): MV teto geometrie neplati
            const bool first = e->c[3] != 2.0f;
            e->c[3] = 2.0f;
            if (!first || !g_smvDraws) return 0;  // uz zneplatneno, nebo v SCRMV zatim nic neni
            IDirect3DPixelShader9* z = ScrlMvZeroPs(d);
            if (z && WtrEnsureZ(d, g_sceneW, g_sceneH) && ScrlMvEnsure(d, g_sceneW, g_sceneH) &&
                ScrlMvReplayCore(d, z, false, draw))
                ++g_smvSt.conflict;
            static bool s_logged;
            if (!s_logged) {
                s_logged = true;
                Log("posouvane textury: dve vrstvy tez geometrie s ruznym posunem (VB %p, IB %p, VS %p) - MV jen kamery "
                    "(zneplatneno), vrstva do masky", (void*)vb, (void*)ib, (void*)g_curVS);
            }
            return -1;
        }
    }
    if (!WtrEnsureZ(d, g_sceneW, g_sceneH) || !ScrlMvEnsure(d, g_sceneW, g_sceneH)) return 0;
    IDirect3DPixelShader9* ps = ScrlMvPs(d, si->uvOut, si->uvComp ? 1 : 0);
    if (!ps || !ScrlMvReplayCore(d, ps, true, draw)) return 0;
    ++g_smvDraws;
    ++g_smvSt.draws;
    if (!g_smvLogged) {
        g_smvLogged = true;
        Log("posouvane textury: prvni draw do MV (VS %p, TEXCOORD%d.%s, posun souradnic za snimek %.6f %.6f, linearni "
            "cast %.6f %.6f %.6f %.6f, cil %ux%u)", (void*)g_curVS, (int)si->uvOut, si->uvComp ? "zw" : "xy",
            g_scrlMvC[2], g_scrlMvC[6], g_scrlMvC[0], g_scrlMvC[1], g_scrlMvC[4], g_scrlMvC[5], g_smvW, g_smvH);
    }
    return 1;
}

// Reprojekce clip -> clip minuleho snimku prevCam * inverse(cam) v double (jako helper BuildReprojection)
static bool ScrlMvReproj(const float* cam, const float* prevCam, float* out) {
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 8; ++c) a[r][c] = c < 4 ? (double)cam[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
    for (int col = 0; col < 4; ++col) {
        int piv = col;
        for (int r = col + 1; r < 4; ++r)
            if (fabs(a[r][col]) > fabs(a[piv][col])) piv = r;
        if (fabs(a[piv][col]) < 1e-300) return false;
        if (piv != col)
            for (int c = 0; c < 8; ++c) std::swap(a[col][c], a[piv][c]);
        const double inv = 1.0 / a[col][col];
        for (int c = 0; c < 8; ++c) a[col][c] *= inv;
        for (int r = 0; r < 4; ++r) {
            if (r == col || a[r][col] == 0.0) continue;
            const double f = a[r][col];
            for (int c = 0; c < 8; ++c) a[r][c] -= f * a[col][c];
        }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            double s = 0.0;
            for (int k = 0; k < 4; ++k) s += (double)prevCam[r * 4 + k] * a[k][c + 4];
            out[r * 4 + c] = (float)s;
        }
    return true;
}

// Konec sceny (OmDraw: cil OBJMV a jeho D24S8 nastavene, pohyblive objekty uz nakreslene, stav hry ulozeny, hooky
// vlakna davky jen propousteji): SCRMV + vlastni hloubka -> OBJMV (MV kamery + posun textury, B = hloubka, A = 1).
// Vraci 1 = slozeno. w, h = velikost OBJMV.
static unsigned ScrlMvComposite(IDirect3DDevice9* d, UINT w, UINT h) {
    if (!g_smvDraws || !g_smvRT || !g_smvTex || !g_wtrZTex || g_smvW != w || g_smvH != h || !g_camSet ||
        !g_prevCamValid)
        return 0;
    float rows[16];
    if (!ScrlMvReproj(g_cam, g_prevCam, rows)) return 0;
    if (!g_smvCompPs && !g_smvBroken) g_smvCompPs = ScrlMvMakePs(d, (const DWORD*)kScrlMvCompPs, "pixel shader slozeni MV");
    if (!g_smvQuadVs && !g_smvBroken) {
        const HRESULT hr = o_CreateVS ? o_CreateVS(d, (const DWORD*)kWaterEdgeVs, &g_smvQuadVs)
                                      : d->CreateVertexShader((const DWORD*)kWaterEdgeVs, &g_smvQuadVs);
        if (FAILED(hr) || !g_smvQuadVs) {
            g_smvQuadVs = nullptr;
            ScrlMvBroken("vertex shader slozeni MV", hr);
        }
    }
    if (!g_smvCompPs || !g_smvQuadVs) return 0;
    static const DWORD rs[][2] = {
        {D3DRS_ZENABLE, D3DZB_TRUE}, {D3DRS_ZFUNC, D3DCMP_LESSEQUAL}, {D3DRS_ZWRITEENABLE, TRUE},
        {D3DRS_ALPHABLENDENABLE, FALSE}, {D3DRS_ALPHATESTENABLE, FALSE}, {D3DRS_STENCILENABLE, FALSE},
        {D3DRS_CULLMODE, D3DCULL_NONE}, {D3DRS_FOGENABLE, FALSE}, {D3DRS_COLORWRITEENABLE, 0xF},
        {D3DRS_SCISSORTESTENABLE, FALSE}, {D3DRS_CLIPPLANEENABLE, 0}, {D3DRS_SRGBWRITEENABLE, FALSE},
        {D3DRS_FILLMODE, D3DFILL_SOLID}, {D3DRS_DEPTHBIAS, 0}, {D3DRS_SLOPESCALEDEPTHBIAS, 0}};
    for (const auto& r : rs) o_SetRenderState(d, (D3DRENDERSTATETYPE)r[0], r[1]);
    const D3DVIEWPORT9 vp = {0, 0, w, h, 0.0f, 1.0f};
    o_SetViewport(d, &vp);
    o_SetTexture(d, 0, g_smvTex);
    o_SetTexture(d, 1, g_wtrZTex);
    for (DWORD s = 0; s < 2; ++s) {
        o_SetSamplerState(d, s, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        o_SetSamplerState(d, s, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
        o_SetSamplerState(d, s, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        o_SetSamplerState(d, s, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        o_SetSamplerState(d, s, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        o_SetSamplerState(d, s, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    o_SetVS(d, g_smvQuadVs);
    d->SetFVF(D3DFVF_XYZW | D3DFVF_TEX1);
    ScrSetPs(d, g_smvCompPs);
    const float jx = g_jitterActive ? g_jitterPxX : 0.0f, jy = g_jitterActive ? g_jitterPxY : 0.0f;
    float c[24];
    memcpy(c, rows, sizeof rows);
    const float c4[8] = {(float)w, (float)h, jx, jy, 0.25f * (float)w * (float)w, 0.0f, 0.0f, 0.0f};
    memcpy(c + 16, c4, sizeof c4);
    d->SetPixelShaderConstantF(0, c, 6);
    // ctyruhelnik v prostoru orezu posunuty o pul pixelu: stred pixelu i cte texel i (D3D9), uv = (i + 0.5) / sirka
    const float iw = 1.0f / (float)w, ih = 1.0f / (float)h;
    const float x0 = -1.0f - iw, x1 = 1.0f - iw, y0 = 1.0f + ih, y1 = -1.0f + ih;
    const float q[4][6] = {{x0, y0, 0.5f, 1.0f, 0.0f, 0.0f}, {x1, y0, 0.5f, 1.0f, 1.0f, 0.0f},
                           {x0, y1, 0.5f, 1.0f, 0.0f, 1.0f}, {x1, y1, 0.5f, 1.0f, 1.0f, 1.0f}};
    o_DrawPrimUP(d, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]);
    ++g_smvSt.comp;
    if (!g_smvCompLogged) {
        g_smvCompLogged = true;
        Log("posouvane textury: prvni slozeni MV do OBJMV (draw do MV %u, %ux%u, jitter %.3f %.3f px)", g_smvDraws, w, h,
            jx, jy);
    }
    return 1;
}

// Replay draw do masky (volat z H_Draw* po PreDraw, pred puvodnim draw). draw = volani originalni funkce draw.
template <class F>
static inline void RmReplay(IDirect3DDevice9* d, F draw) {
    if (!g_rmArmed) return;  // rychla cesta: maska vypnuta / snimek bez sceny
    const int kind = RmClassify(d);
    if (kind == RM_NONE) return;
    // [upscale] ScrollWaterDlss: hladina Refract s DLSS do masky nejde (plocha bez historie se v dalce mihota). Vektor
    // posunu ji dat nejde (nema transformaci zakladni textury), proto konec uz tady, pred ScrlMvDraw.
    // Plovouci rasa (listky s alpha testem, posun setiny texelu za snimek): bez historie se jeji drobna kresba chveje.
    if (kind == RM_SCROLL && ((g_scrlWaterSkip && g_scrlWater == 1) || (g_scrlAlgaeSkip && g_scrlWater == 3))) {
        ++g_scrlSt.waterSkip;
        return;
    }
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    int smvR = 1;
    if (kind == RM_SCROLL && g_scrlMvFrame) {  // ScrollFix=2 s DLSS: skutecne MV posunu textury (do masky ne)
        smvR = ScrlMvDraw(d, draw);
        if (smvR <= 0) ++(g_scrlMaskFrame ? g_smvSt.toMask : g_smvSt.skipped);
        if (smvR == 1 || !g_scrlMaskFrame) {
            QueryPerformanceCounter(&t1);
            g_rmSt.qpc += (uint64_t)(t1.QuadPart - t0.QuadPart);
            return;
        }
    }
    RmSaved s;
    if (RmBegin(d, kind, s)) {
        draw();
        RmEnd(d, kind, s);
        if (kind == RM_CLEAR) {
            ++g_rmSt.clear;
        } else {
            // hladinu s vlastni hloubkou zakryje pruchod na konci sceny (i zbrani v ruce): nulovani kvuli ni netreba
            if (!((kind == RM_WATER || kind == RM_SCROLL) && s.wz)) g_rmDirty = true;
            ++g_rmDraws;
            if (kind == RM_LASER && (g_lasArcBound || (g_lasEnBound && !s.lasTex)) && g_lasArcFsr && g_lasArcPs) ++g_rmArcDraws;
            if (kind == RM_LASER && s.lasTex && LasEnStrong()) ++g_rmArcDraws;
            if (kind == RM_SCREEN) ++g_rmScreenDraws;
            if (kind == RM_LASER && g_lasSprBound) {
                ++g_rmArcDraws;
                ++g_rmSt.arcSpr;
            }
            ++(kind == RM_ADD ? g_rmSt.add : kind == RM_SCREEN ? g_rmSt.screen : kind == RM_WATER ? g_rmSt.water
               : kind == RM_LASER ? g_rmSt.laser : kind == RM_SCROLL ? g_rmSt.scroll : g_rmSt.alpha);
            if (kind == RM_SCROLL && !g_scrlLogged) {
                g_scrlLogged = true;
                Log("posouvane textury: prvni draw do masky (hodnota %.4f, michani hry %d, viewport %u,%u %ux%u, %s)",
                    g_scrlCode ? BMSD_MASK_SCROLL : LasValue(), (int)(s.ab != 0), (unsigned)s.vp.X, (unsigned)s.vp.Y, (unsigned)s.vp.Width,
                    (unsigned)s.vp.Height, s.wz ? "vlastni hloubka + zakryti" : "hloubka sceny v okamziku draw");
            }
            if (kind == RM_SCROLL && g_scrlCode && !g_scrlCodeLogged) {
                g_scrlCodeLogged = true;
                Log("posouvane textury: prvni draw do masky s vlastni hodnotou pro FSR (%.4f, ScrollReactive %g)",
                    BMSD_MASK_SCROLL, g_cfg.scrollReactive);
            }
            if (kind == RM_LASER && !g_lasLogged) {
                g_lasLogged = true;
                Log("lasery: prvni draw paprsku do masky (textura %p, hodnota %.4f, michani hry %d, viewport %u,%u %ux%u)",
                    (void*)g_tex4[0], LasValue(), (int)(s.ab != 0), (unsigned)s.vp.X, (unsigned)s.vp.Y,
                    (unsigned)s.vp.Width, (unsigned)s.vp.Height);
            }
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
            if (kind != RM_SCREEN && kind != RM_WATER && kind != RM_LASER && kind != RM_SCROLL && !g_rmLoggedFirst) {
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

// Pruchod pres cely obraz na konci sceny (zakryti hladiny, slouceni hloubky pletiv): cil a hloubka podle volajiciho, test
// hloubky GREATER bez zapisu; stav zarizeni vrati RmPassEnd (pri chybe uz RmPassBegin).
struct RmPass {
    IDirect3DStateBlock9* sb = nullptr;
    IDirect3DSurface9* rt[4] = {};
    IDirect3DSurface9* ds = nullptr;
    D3DVIEWPORT9 vp = {};
    RECT sc = {};
    bool haveVP = false, haveSc = false;
};

static void RmPassEnd(IDirect3DDevice9* d, RmPass& p) {
    if (p.rt[0]) o_SetRT(d, 0, p.rt[0]);
    for (DWORD i = 1; i < 4; ++i)
        if (p.rt[i]) o_SetRT(d, i, p.rt[i]);
    o_SetDS(d, p.ds);
    p.sb->Apply();
    p.sb->Release();
    if (p.haveVP) o_SetViewport(d, &p.vp);
    if (p.haveSc) d->SetScissorRect(&p.sc);
    g_omGuardThread = 0;
    for (IDirect3DSurface9*& s : p.rt)
        if (s) s->Release();
    if (p.ds) p.ds->Release();
}

static bool RmPassBegin(IDirect3DDevice9* d, RmPass& p, IDirect3DSurface9* rt, IDirect3DSurface9* ds) {
    g_omGuardThread = GetCurrentThreadId();
    if (FAILED(d->CreateStateBlock(D3DSBT_ALL, &p.sb)) || !p.sb) {
        g_omGuardThread = 0;
        ++g_rmSt.fail;
        return false;
    }
    for (DWORD i = 0; i < 4; ++i)
        if (FAILED(d->GetRenderTarget(i, &p.rt[i]))) p.rt[i] = nullptr;
    if (FAILED(d->GetDepthStencilSurface(&p.ds))) p.ds = nullptr;
    p.haveVP = SUCCEEDED(d->GetViewport(&p.vp));
    p.haveSc = SUCCEEDED(d->GetScissorRect(&p.sc));
    bool ok = p.rt[0] != nullptr;
    if (ok) {
        for (DWORD i = 3; i >= 1; --i)
            if (p.rt[i]) o_SetRT(d, i, nullptr);
        ok = SUCCEEDED(o_SetRT(d, 0, rt)) && SUCCEEDED(o_SetDS(d, ds));
    }
    if (!ok) {
        ++g_rmSt.fail;
        RmPassEnd(d, p);
        return false;
    }
    static const DWORD rs[][2] = {
        {D3DRS_ZENABLE, D3DZB_TRUE}, {D3DRS_ZFUNC, D3DCMP_GREATER}, {D3DRS_ZWRITEENABLE, FALSE},
        {D3DRS_ALPHABLENDENABLE, FALSE}, {D3DRS_ALPHATESTENABLE, FALSE}, {D3DRS_STENCILENABLE, FALSE},
        {D3DRS_CULLMODE, D3DCULL_NONE}, {D3DRS_FOGENABLE, FALSE}, {D3DRS_COLORWRITEENABLE, 0xF},
        {D3DRS_SCISSORTESTENABLE, FALSE}, {D3DRS_CLIPPLANEENABLE, 0}, {D3DRS_SRGBWRITEENABLE, FALSE},
        {D3DRS_FILLMODE, D3DFILL_SOLID}, {D3DRS_DEPTHBIAS, 0}, {D3DRS_SLOPESCALEDEPTHBIAS, 0}};
    for (const auto& r : rs) d->SetRenderState((D3DRENDERSTATETYPE)r[0], r[1]);
    return true;
}

// Vlastni hloubka (INTZ) jako textura 0
static void RmPassDepthTex(IDirect3DDevice9* d, IDirect3DTexture9* t) {
    d->SetTexture(0, t);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    d->SetVertexShader(nullptr);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
}

static void RmPassQuad(IDirect3DDevice9* d, UINT cw, UINT ch) {
    const float w = (float)cw - 0.5f, h = (float)ch - 0.5f;
    const float v[4][6] = {{-0.5f, -0.5f, 0.5f, 1.0f, 0.0f, 0.0f}, {w, -0.5f, 0.5f, 1.0f, 1.0f, 0.0f},
                           {-0.5f, h, 0.5f, 1.0f, 0.0f, 1.0f},     {w, h, 0.5f, 1.0f, 1.0f, 1.0f}};
    o_DrawPrimUP(d, D3DPT_TRIANGLESTRIP, 2, v, sizeof v[0]);
}

static IDirect3DPixelShader9* WtrKillPs(IDirect3DDevice9* d) {
    if (!g_wtrKillPs && FAILED(o_CreatePS ? o_CreatePS(d, (const DWORD*)kWaterKillPs, &g_wtrKillPs)
                                          : d->CreatePixelShader((const DWORD*)kWaterKillPs, &g_wtrKillPs)))
        g_wtrKillPs = nullptr;
    return g_wtrKillPs;
}

// Konec sceny (ScenePrep, pred davkou MV objektu a pred WtrResolve): hloubka dratu z vlastni hloubky pletiv do hloubky
// sceny tam, kde je drat bliz. PSKill s nulovym odstupem vypise hloubku beze zmeny a prazdne pixely zahodi.
static void MeshZMerge(IDirect3DDevice9* d) {
    if (!g_meshZDraws || !g_meshZTex || !g_sceneRT || !g_sceneDS || g_meshZW != g_sceneW || g_meshZH != g_sceneH) return;
    g_meshZDraws = 0;
    static bool logged;
    const bool first = !logged;
    logged = true;
    if (!WtrKillPs(d)) {
        if (first) Log("WARN: pletivo: shader slouceni hloubky nejde vytvorit - draty bez hloubky");
        return;
    }
    RmPass p;
    if (!RmPassBegin(d, p, g_sceneRT, g_sceneDS)) return;
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0);
    d->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    d->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    const D3DVIEWPORT9 full = {0, 0, g_sceneW, g_sceneH, 0.0f, 1.0f};
    o_SetViewport(d, &full);
    RmPassDepthTex(d, g_meshZTex);
    ScrSetPs(d, g_wtrKillPs);
    const float c0[4] = {};
    d->SetPixelShaderConstantF(0, c0, 1);
    RmPassQuad(d, g_sceneW, g_sceneH);
    RmPassEnd(d, p);
    if (first) Log("pletivo: prvni slouceni hloubky dratu do hloubky sceny (%ux%u)", g_sceneW, g_sceneH);
}

// Konec sceny (ScenePrep): vynulovat masku tam, kde hladinu zakryva neco blizsiho v hotove hloubce sceny. Stav hry se
// uklada a vraci jako u davky MV objektu (state block + cile, viewport, scissor; hooky behem toho jen propousteji).
static void WtrResolve(IDirect3DDevice9* d) {
    if (!g_wtrZDraws || !g_rmRT || !g_rmCleared || !g_wtrZTex || !g_sceneDS) return;
    if (!WtrKillPs(d)) {
        if (!g_wtrResolveLogged) {
            g_wtrResolveLogged = true;
            Log("WARN: vodni hladina: shader pruchodu zakryti nejde vytvorit - hladina v masce bez zakryti");
        }
        return;
    }
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    RmPass p;
    if (RmPassBegin(d, p, g_rmRT, g_sceneDS)) {
        RmPassDepthTex(d, g_wtrZTex);
        const float iw = 1.0f / (float)g_rmW, ih = 1.0f / (float)g_rmH;
        // hodnota hladiny tak, jak ji cil A8R8G8B8 ulozil (8 bitu)
        const float c1[4] = {iw, ih, floorf(WtrValue() * 255.0f + 0.5f) / 255.0f, 0.0f};
        const bool copy = WtrEdgeEnsure(d) && SUCCEEDED(o_StretchRect(d, g_rmRT, nullptr, g_wtrEdgeSurf, nullptr, D3DTEXF_POINT));
        if (copy && !g_wtrKillKeepPs &&
            FAILED(o_CreatePS ? o_CreatePS(d, (const DWORD*)kWaterKillKeepPs, &g_wtrKillKeepPs)
                              : d->CreatePixelShader((const DWORD*)kWaterKillKeepPs, &g_wtrKillKeepPs)))
            g_wtrKillKeepPs = nullptr;
        if (copy) {
            d->SetTexture(1, g_wtrEdgeTex);
            d->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_POINT);
            d->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
            d->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            d->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            d->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            d->SetSamplerState(1, D3DSAMP_SRGBTEXTURE, FALSE);
            d->SetPixelShaderConstantF(1, c1, 1);
        }
        ScrSetPs(d, copy && g_wtrKillKeepPs && g_cfg.waterKeep ? g_wtrKillKeepPs : g_wtrKillPs);
        // odstup 4 kroky D24: hloubka hladiny prectena z textury a znovu zapsana se smi lisit o zaokrouhleni
        const float c0[4] = {4.0f / 16777215.0f, floorf(LasValue() * 255.0f + 0.5f) / 255.0f, 0.0f, 0.0f};
        d->SetPixelShaderConstantF(0, c0, 1);
        RmPassQuad(d, g_rmW, g_rmH);
        ++g_rmSt.resolve;
        if (!g_wtrResolveLogged) {
            g_wtrResolveLogged = true;
            Log("vodni hladina: prvni pruchod zakryti na konci sceny (maska %ux%u, draw hladiny %u)", g_rmW, g_rmH,
                g_wtrZDraws);
        }
        // Zuzeni hladiny u toho, co ji zakryva (WaterEdge px): kopie masky po zakryti, pak pruchod, ktery pixel hladiny
        // s pixelem bez masky v okoli vynuluje (cil je dal maska, bez testu hloubky)
        if (g_cfg.waterEdge > 0 && copy &&
            SUCCEEDED(o_StretchRect(d, g_rmRT, nullptr, g_wtrEdgeSurf, nullptr, D3DTEXF_POINT))) {
            d->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
            d->SetVertexShader(g_wtrEdgeVs);
            d->SetFVF(D3DFVF_XYZW | D3DFVF_TEX1);
            ScrSetPs(d, g_wtrEdgePs);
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
        RmPassEnd(d, p);
    }
    g_wtrZDraws = 0;
    QueryPerformanceCounter(&t1);
    g_rmSt.qpc += (uint64_t)(t1.QuadPart - t0.QuadPart);
}

// Nejnizsi hodnota, kterou maji plochy znacene do vsech slozek masky stejne (voda; laser a posouvana textura).
// Vlastni hodnota posouvane textury s FSR (BMSD_MASK_SCROLL) je vzdy nad ni.
static float RmMarkMin() { return g_cfg.waterReactive > 0.0f ? std::min(g_cfg.waterReactive, LasValue()) : LasValue(); }

// Most (SceneBridge): cil masky pro tento snimek, nullptr = bez masky
static IDirect3DSurface9* RmForBridge(uint32_t* draws, uint32_t* arcDraws) {
    *draws = *arcDraws = 0;
    if (!RmWanted() || !g_rmRT || !g_rmCleared || !g_rmDraws || g_rmW != g_sceneW || g_rmH != g_sceneH) return nullptr;
    *draws = g_rmDraws;
    *arcDraws = g_rmArcDraws;
    ++g_rmSt.masked;
    return g_rmRT;
}

static void RmFrameEnd() {
    if (RmWanted()) ++g_rmSt.frames;
    if (g_sceneDS) g_rmLastDS = g_sceneDS;
    g_rmArmed = g_rmCleared = g_rmDirty = false;
    g_rmDraws = g_rmArcDraws = g_rmScreenDraws = 0;
    g_wtrZCleared = g_meshZCleared = false;
    g_wtrZDraws = g_meshZDraws = 0;
    g_rmPersp = false;
    RmAlphaFrameEnd();
}

static void RmBeforeReset() {
    RmReleaseTargets();
    g_rmLastDS = nullptr;
    g_rmBroken = false;
    if (g_scrWhitePs) g_scrWhitePs->Release();
    g_scrWhitePs = nullptr;
    if (g_wtrConstPs) g_wtrConstPs->Release();
    g_wtrConstPs = nullptr;
    if (g_lasArcPs) g_lasArcPs->Release();
    g_lasArcPs = nullptr;
    if (g_lasConstPs) g_lasConstPs->Release();
    g_lasConstPs = nullptr;
    if (g_scrlCodePs) g_scrlCodePs->Release();
    g_scrlCodePs = nullptr;
    if (g_lasTexPs) g_lasTexPs->Release();
    g_lasTexPs = nullptr;
    g_lasTexBroken = false;
    if (g_wtrKillPs) g_wtrKillPs->Release();
    g_wtrKillPs = nullptr;
    if (g_wtrKillKeepPs) g_wtrKillKeepPs->Release();
    g_wtrKillKeepPs = nullptr;
    if (g_wtrEdgeVs) g_wtrEdgeVs->Release();
    if (g_wtrEdgePs) g_wtrEdgePs->Release();
    g_wtrEdgeVs = nullptr;
    g_wtrEdgePs = nullptr;
    g_wtrEdgeBroken = false;
    g_wtrZBroken = g_meshZBroken = false;
    g_wtrBound = false;
    ScrlMvReleaseShaders();  // posouvane textury jako MV: shadery a cil (RmReleaseTargets) znovu po Resetu
    g_smvBroken = false;
    ScrlWipe();  // posouvane textury: ukazatele klicu (textury, VB, IB) po Resetu neplati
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
                 "%.1f mlha %.1f pruhl. castice %.1f sklo %.1f adit. plochy %.1f blend %.1f MRT %u chyb %u), CPU %.3f ms",
                 100.0 * g_rmSt.masked / fr, g_rmSt.add / fr, g_rmSt.alpha / fr, g_rmSt.screen / fr, g_rmSt.water / fr, g_rmSt.resolve / fr, g_rmSt.edge / fr,
                 g_rmSt.clear / fr,
                 g_rmSt.decal / fr,
                 g_rmSt.mist / fr, g_rmSt.alphaOff / fr, g_rmSt.glass / fr, g_rmSt.addFlat / fr, g_rmSt.modulate / fr, g_rmSt.mrt, g_rmSt.fail,
                 1000.0 * (double)g_rmSt.qpc / (double)f.QuadPart / fr);
        if (TexIdOn()) {
            const size_t k = strlen(buf);
            if (k < n)
                snprintf(buf + k, n - k,
                         " | lasery: draw %.2f / snimek (z toho maska podle textury %.2f), textur %d (nove DXT %u, zamky textura %u povrch %u, Update %u, "
                         "otisky %u (%.0f ms), shody %u, zruseno %u, zamek kandidata jen casti %u, UpdateSurface kandidata s obdelnikem %u: "
                         "cela uroven %u, casti %u, nepouzitelne %u)",
                         g_rmSt.laser / fr, g_rmSt.laserTex / fr,
                         g_lasCount.load(), g_lasSt.created.load(), g_lasSt.lockTex.load(),
                         g_lasSt.lockSurf.load(), g_lasSt.upd.load(), g_lasSt.hashed.load(), 1000.0 * (double)g_lasHashQpc.load() / (double)f.QuadPart, g_lasSt.matched.load(),
                         g_lasSt.unmarked.load(), g_lasSt.partial.load(), g_lasSt.updRect.load(), g_lasSt.rectWhole.load(),
                         g_lasSt.rectPart.load(), g_lasSt.rectBad.load());
        }
        if (g_cfg.laserFix || g_cfg.scrollFix) {
            const size_t k = strlen(buf);
            if (k < n)
                snprintf(buf + k, n - k, " | vyboje z castic: draw %.2f / snimek (bez souradnic %.2f)",
                         g_rmSt.arcSpr / fr, g_rmSt.arcSprNoUv / fr);
        }
        if (MeshOn()) {
            const size_t k = strlen(buf);
            if (k < n)
                snprintf(buf + k, n - k, " | dopsana hloubka: pletiva %.2f / snimek", g_scrlSt.mesh / fr);
            g_scrlSt.mesh = 0;
        }
        if (g_cfg.scrollFix) {
            const size_t k = strlen(buf);
            if (k < n)
                snprintf(buf + k, n - k,
                         " | posun textur: do masky draw %.2f / snimek, klicu nejvys %u / snimek (sledovano novych %u, obsazeno %d, "
                         "nejasnych %u, prevzato od predchoziho draw %u, od snimku animace %u, potlaceno snimku %u, tabulka plna %u, "
                         "uklid %u, vymazana %u, televize %.2f, voda %.2f (z toho Refract %.2f), "
                         "voda s DLSS bez masky %.2f)",
                         g_rmSt.scroll / fr, g_scrlSt.maxKeys, g_scrlSt.tracked, g_scrlUsed, g_scrlSt.bad,
                         g_scrlSt.inherit, g_scrlSt.anim, g_scrlSt.suppFrames, g_scrlSt.full, g_scrlSt.prunes,
                         g_scrlSt.wipes, g_scrlSt.tv / fr, g_scrlSt.water / fr, g_scrlSt.waterRefr / fr,
                         g_scrlSt.waterSkip / fr);
            if (g_cfg.scrollFix >= 2) {
                const size_t k2 = strlen(buf);
                if (k2 < n)
                    snprintf(buf + k2, n - k2,
                             " | posun textur MV: draw %.2f / snimek, slozeno do OBJMV %u snimku, dve vrstvy (zneplatneno) %u, "
                             "prekryvy (zneplatneno) %u, nejde MV -> maska %u, nejde MV bez masky %u, chyby %u%s",
                             g_smvSt.draws / fr, g_smvSt.comp, g_smvSt.conflict, g_smvSt.overlay, g_smvSt.toMask,
                             g_smvSt.skipped,
                             g_smvSt.fail, g_smvBroken ? " (MV vypnuto do Resetu)" : "");
                memset(&g_smvSt, 0, sizeof g_smvSt);
            }
            g_scrlSt.maxKeys = g_scrlSt.tracked = g_scrlSt.suppFrames = g_scrlSt.full = g_scrlSt.bad = 0;
            g_scrlSt.inherit = g_scrlSt.anim = g_scrlSt.tv = 0;
            g_scrlSt.water = g_scrlSt.waterRefr = g_scrlSt.waterSkip = 0;
        }
    }
    memset(&g_rmSt, 0, sizeof g_rmSt);
}
