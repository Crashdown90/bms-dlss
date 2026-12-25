// bms-dlss: 64bitovy pomocny proces.
//
// Spousti ho proxy d3d9.dll ze hry: bms_dlss_helper.exe <pid hry>
// Importuje sdilene obrazy a timeline semafory z Vulkan zarizeni DXVK a kazdy
// snimek zpracuje COLOR_IN -> COLOR_OUT podle rezimu (BMSD_MODE_*):
//   DLAA       - compute shader spocita motion vektory z hloubky a kamer (mv.comp),
//                NVIDIA NGX DLSS v nativnim rozliseni (DLAA) zapise do vlastniho RGBA8 obrazu,
//                blit (prevod RGBA -> BGRA) do COLOR_OUT
//                Vstup DLSS (BmsdShared::inputMode, Alt+Insert): 0 = LDR (barva sceny primo), 1 az 3 = linearni
//                HDR (linearize.comp sRGB -> RGBA16F, DLSS do RGBA16F, alpha.comp HDR_IN zpet do sRGB RGBA8
//                pred RCAS), 1 s pevnou expozici 1.0, 2 s auto expozici DLSS, 3 navic s inverznim tone
//                mappingem (presne invertovatelny jasovy Reinhard, [dlaa] ITMStrength) a auto expozici
//                Hloubka DLSS (BmsdShared::depthMode, Alt+F5): 0 = DEPTH_IN primo, 1 = depthmin.comp R32F minimum
//                okoli 3x3, 2 = R32F konstantni 1.0 (diagnostika); MV vzdy z puvodni hloubky
//                Supersampling (BmsdShared::outScale, [upscale] OutputScale, Alt+F3): S > 1 = vstup W x H (beze
//                zmeny), vystup DLSS round(W*S) x round(H*S) v rezimu podle pomeru (Quality, Balanced, ... - overeno
//                NGX_DLSS_GET_OPTIMAL_SETTINGS), downsample.comp zmensi zpet na W x H (Lanczos-2, u HDR vcetne prevodu
//                do sRGB, alfa z COLOR_IN), pak RCAS. Kdyz S nejde, bezi DLAA (S = 1) a duvod je v logu.
//                Velikosti: g_w x g_h = sdilene obrazy = finalni obraz; g_inW x g_inH = vlastni vstupni obrazy
//                (MV, linearni barva, hloubka R32F; vzdy = g_w x g_h); g_rW x g_rH = render = skutecny vstup DLSS
//                (cast A = g_w x g_h); g_outW x g_outH = vystup DLSS. Obrazy velikosti vystupu vznikaji v CreateDlss.
//                Cast B (od verze 10, BmsdShared::renderWidth/Height): hra kresli scenu mensi (mat_viewportscale)
//                do leveho horniho rohu plnych cilu. Platny vstup je jen sub-rect g_rW x g_rH sdilenych obrazu:
//                mv.comp a linearize.comp pocitaji jen v nem, DLSS dostane InRenderSubrectDimensions a rezim podle
//                pomeru (Quality / Balanced / Performance), vystup je primo g_w x g_h (bez zmenseni; alfa a RCAS
//                jako u DLAA, alfa se cte z COLOR_IN v meritku sub-rectu). Kdyz DLSS pro dany vstup nejde, neni to
//                trvale selhani: helperRenderOk = 0, proxy most nespousti a obraz roztahne engine. Bez DLSS
//                (kopie, selhane vyhodnoceni) helper sub-rect roztahne blitem (LINEAR), ladeni MV NEAREST.
//   ladeni MV  - misto obrazu vizualizace motion vektoru (stejny shader)
//   kopie, zrcadleni - test cesty tam a zpet (krok 3b)
// Kdyz NGX/DLSS nejde pouzit, rezim DLAA jen kopiruje (hra bezi dal) a duvod je v logu
// a v helperMsg. Nastaveni cte z bms_dlss.ini vedle exe (sekce [dlaa]).

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include <windows.h>
#include <softpub.h>
#include <tlhelp32.h>
#include <wintrust.h>
#include <winver.h>
#include <vulkan/vulkan.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_helpers_dlssg_vk.h>  // DLSS Frame Generation (src/helper/fg.inl)
// AMD FSR pres ffx API (FidelityFX SDK 2.4, Kits\FidelityFX; jen hlavicky, DLL se nacitaji za behu - LoadFfx)
#include "api/include/ffx_api.h"
#include "api/include/vk/ffx_api_vk.h"
#include "upscalers/include/ffx_upscale.h"
#include "framegeneration/include/ffx_framegeneration.h"  // FSR Frame Generation (src/helper/fg.inl)
#include "afg/afg.h"  // adaptivni FSR FG: vlastni FSR 3.1.4 s libovolnym t (build\x64\afg.lib, src/helper/afg)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <share.h>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <mutex>
#include <string>
#include <vector>

#include "../bmsd_shared.h"
#include "../res/version.h"
#include "mv_comp.h"     // SPIR-V z src/helper/mv.comp (generuje build.ps1 pres glslang)
#include "alpha_comp.h"  // SPIR-V z src/helper/alpha.comp
#include "sharpen_comp.h"  // SPIR-V z src/helper/sharpen.comp (RCAS)
#include "fgsharp_comp.h"  // SPIR-V z src/helper/fgsharp.comp (RCAS generovanych snimku FG)
#include "fgvmdil_comp.h"  // SPIR-V z src/helper/fgvmdil.comp (okraj zbrane pro DLSS-G)
#include "uialpha_comp.h"  // SPIR-V z src/helper/uialpha.comp (maska UI pro DLSS-G, v25u)
#include "alpha_hdr_comp.h"  // SPIR-V z src/helper/alpha.comp s -DHDR_IN (linearni HDR -> sRGB + alfa)
#include "linearize_comp.h"  // SPIR-V z src/helper/linearize.comp (sRGB -> linearni RGBA16F)
#include "depthmin_weapon_comp.h"  // depthmin.comp WEAPON: min 3x3 bez pixelu zbrane v ruce ([dlaa] WeaponTrailFix)
#include "depthmin_comp.h"   // SPIR-V z src/helper/depthmin.comp (hloubka pro DLSS: min 3x3 / konstanta)
#include "reactive_comp.h"   // SPIR-V z src/helper/reactive.comp (maska reaktivity pro FSR / DLSS)
#include "light_comp.h"      // SPIR-V z src/helper/light.comp (zmena osvetleni -> bez historie DLSS)
#include "light2_comp.h"     // SPIR-V z src/helper/light2.comp (vystup DLSS zaostava za vstupem -> bez historie)
#include "weapontrail_comp.h"  // kWeaponTrailCompSpv (src\helper\weapontrail.comp)
#include "light2_sc_comp.h"
#include "demod_comp.h"     // SPIR-V z src/helper/demod.comp ([dlaa] LightDemod)
#include "demod_out_comp.h" // ... varianta DEM_OUT (vystup DLSS * L)
#include "linearize_dem_comp.h"     // linearize.comp DEM: vstup DLSS rovnou / L ([dlaa] LightDemod)
#include "linearize_sc_dem_comp.h"  // ... SC_IN + DEM
#include "alpha_hdr_dem_comp.h"     // alpha.comp HDR_IN + DEM: vystup DLSS rovnou * L
#include "alpha_hdr_sc_dem_comp.h"  // ... HDR_IN + SC_OUT + DEM
#include "downsample_comp.h"      // SPIR-V z src/helper/downsample.comp (vystup DLSS S > 1 -> W x H)
#include "downsample_hdr_comp.h"  // totez s -DHDR_IN (zdroj linearni RGBA16F, prevod do sRGB pro kazdy tap)
// [bridge] HighPrecision (sdilene obrazy barvy R16G16B16A16_SFLOAT, linearni hodnoty): varianty SC_IN / SC_OUT
#include "linearize_sc_comp.h"
#include "alpha_hdr_sc_comp.h"
#include "sharpen_sc_comp.h"
#include "downsample_hdr_sc_comp.h"
#include "downsample_hdr_s_sc_comp.h"
#include "downsample_s_comp.h"      // obe varianty s -DMAX_SRC=26: mensi dlazdice pro S <= 2.18 (vyssi obsazenost)
#include "downsample_hdr_s_comp.h"

// Deklarace z nvsdk_ngx.h (ta hlavicka tahne D3D zavislosti).
extern "C" const wchar_t* NVSDK_CONV GetNGXResultAsString(NVSDK_NGX_Result InNGXResult);

// ---------------------------------------------------------------------------
// Log, chyby
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Mereni hlavniho vlakna behem tvorby na pozadi (AsyncJob): kde hlavni vlakno stoji, kdyz pracovni vlakno tvori DLSS
// feature / FSR kontext. Zapina AsyncStart, vypisuje AsyncCollect (radek "hlavni vlakno behem tvorby"). Meri se jen
// na hlavnim vlakne (jine vlakno g_msOn necte); zamky pres try_lock - bez cekani se nic nemeri a nic nestoji.
// ---------------------------------------------------------------------------
enum { MS_ITER, MS_EVAL, MS_DLSSG, MS_FFXFG, MS_QLOCK, MS_SUBMIT, MS_LOG, MS_LOCK, MS_FENCE, MS_SETTLE, MS_COUNT };
static const char* const kMsNames[MS_COUNT] = {
    "iterace",       "evaluate DLSS/FSR",    "DLSS-G",        "FSR FG / AFG",      "cekani na zamek fronty",
    "vkQueueSubmit", "cekani na zamek logu", "ostatni zamky", "fence / GPU",       "cekani na dokonceni tvorby"};
struct MsAcc {
    double max = 0.0, sum = 0.0;
    unsigned n = 0;
};
static MsAcc g_ms[MS_COUNT];
static bool g_msOn;           // mereni bezi (jen hlavni vlakno ho meni i cte)
static unsigned g_msFrames;   // snimku mostu behem mereni
static LONGLONG g_msT0, g_msIterMaxAt;  // start mereni, kdy zacala nejdelsi iterace (QPC)
static double g_msK;          // ms na tik QPC (wWinMain)
static DWORD g_mainTid;       // hlavni vlakno helperu

static inline LONGLONG MsNow() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}
static inline bool MsOn() { return GetCurrentThreadId() == g_mainTid && g_msOn; }
static void MsAdd(int k, LONGLONG t0) {
    if (!MsOn()) return;
    const LONGLONG now = MsNow();
    const double ms = (now - t0) * g_msK;
    MsAcc& a = g_ms[k];
    if (ms > a.max) {
        a.max = ms;
        if (k == MS_ITER) g_msIterMaxAt = t0;
    }
    a.sum += ms;
    ++a.n;
}
// Zamek s merenim cekani (volajici pak lock_guard s std::adopt_lock)
static void MsLock(std::mutex& m, int k) {
    if (m.try_lock()) return;
    const LONGLONG t0 = MsNow();
    m.lock();
    MsAdd(k, t0);
}
// Cekani na fence s merenim (MS_FENCE)
static VkResult MsWaitFence(PFN_vkWaitForFences wait, VkDevice dev, VkFence f, uint64_t ns) {
    const LONGLONG t0 = MsNow();
    const VkResult r = wait(dev, 1, &f, VK_TRUE, ns);
    MsAdd(MS_FENCE, t0);
    return r;
}
// Cela iterace hlavni smycky (od probuzeni po dalsi cekani)
struct MsIterScope {
    LONGLONG t0 = MsNow();
    ~MsIterScope() { MsAdd(MS_ITER, t0); }
};

static FILE* g_log;
static std::mutex g_logMx;  // NGX muze logovat z jinych vlaken

static void LogV(const char* fmt, va_list ap) {
    MsLock(g_logMx, MS_LOG);
    std::lock_guard<std::mutex> lk(g_logMx, std::adopt_lock);
    if (!g_log) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(g_log, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    vfprintf(g_log, fmt, ap);
    fputc('\n', g_log);
    fflush(g_log);
}

static void Log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    LogV(fmt, ap);
    va_end(ap);
}

// ---- Zaznam padu helperu (neosetrena vyjimka: v nasem kodu, NGX / DLSS-G, FidelityFX nebo ovladaci) ----
static LPTOP_LEVEL_EXCEPTION_FILTER g_prevUef;
static volatile LONG g_crashBusy;
static void CrashModuleOf(uintptr_t a, char* out, size_t n) {
    HMODULE m = nullptr;
    if (a > 0x10000 && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                          (LPCWSTR)a, &m) && m) {
        wchar_t path[MAX_PATH] = L"";
        GetModuleFileNameW(m, path, MAX_PATH);
        const wchar_t* b = wcsrchr(path, L'\\');
        snprintf(out, n, "%ls+0x%llX", b ? b + 1 : path, (unsigned long long)(a - (uintptr_t)m));
    } else {
        snprintf(out, n, "%p", (void*)a);
    }
}
static LONG WINAPI CrashUef(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord && ep->ContextRecord && !InterlockedExchange(&g_crashBusy, 1)) {
        static char line[1400];
        char where[200];
        CrashModuleOf((uintptr_t)ep->ExceptionRecord->ExceptionAddress, where, sizeof where);
        int n = snprintf(line, sizeof line, "PAD: neosetrena vyjimka 0x%08lX na %s, vlakno %lu",
                         (unsigned long)ep->ExceptionRecord->ExceptionCode, where, GetCurrentThreadId());
        const EXCEPTION_RECORD* er = ep->ExceptionRecord;
        if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2 && n > 0)
            n += snprintf(line + n, sizeof line - n, ", %s adresy %p",
                          er->ExceptionInformation[0] == 0 ? "cteni" : er->ExceptionInformation[0] == 8 ? "spusteni"
                                                                                                         : "zapis",
                          (void*)er->ExceptionInformation[1]);
        // adresy kodu na zasobniku (navratove adresy; muze obsahovat i stare hodnoty), nejvys 10
        const NT_TIB* tib = (const NT_TIB*)NtCurrentTeb();
        const uintptr_t lo = (uintptr_t)tib->StackLimit, hi = (uintptr_t)tib->StackBase;
        uintptr_t sp = (uintptr_t)ep->ContextRecord->Rsp;
        if (n > 0 && n < (int)sizeof line - 32) n += snprintf(line + n, sizeof line - n, " | zasobnik:");
        int k = 0;
        if (sp >= lo && sp < hi)
            for (uintptr_t q = sp & ~(uintptr_t)7; q + 8 <= hi && q < sp + 8192 && k < 10; q += 8) {
                const uintptr_t v = *(const uintptr_t*)q;
                HMODULE m = nullptr;
                if (v < 0x10000 || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                                       (LPCWSTR)v, &m))
                    continue;
                MEMORY_BASIC_INFORMATION mi = {};
                if (!VirtualQuery((void*)v, &mi, sizeof mi) ||
                    !(mi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)))
                    continue;
                CrashModuleOf(v, where, sizeof where);
                if (n > 0 && n < (int)sizeof line - 220) n += snprintf(line + n, sizeof line - n, " %s", where);
                ++k;
            }
        // zamek logu muze drzet prave padajici vlakno: zkusit, jinak zapsat bez nej
        const bool locked = g_logMx.try_lock();
        if (g_log) {
            SYSTEMTIME st;
            GetLocalTime(&st);
            fprintf(g_log, "[%02d:%02d:%02d.%03d] %s\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, line);
            fflush(g_log);
        }
        if (locked) g_logMx.unlock();
    }
    return g_prevUef ? g_prevUef(ep) : EXCEPTION_CONTINUE_SEARCH;
}

static BmsdShared* g_sh;

static void SetHelperMsg(const char* msg) {
    if (!g_sh) return;
    strncpy(g_sh->helperMsg, msg, sizeof g_sh->helperMsg - 1);
    g_sh->helperMsg[sizeof g_sh->helperMsg - 1] = 0;
}

// Fatalni chyba: proxy most vypne.
static void Error(const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    Log("CHYBA: %s", buf);
    if (g_sh) {
        SetHelperMsg(buf);
        MemoryBarrier();
        g_sh->helperError = 1;
    }
}

// DLAA nejde pouzit: rezim DLAA bude jen kopirovat, most bezi dal.
static bool g_dlaaBroken;
// NGX / DLSS na tomto systemu neni (InitNgx selhal: GPU bez DLSS, stary ovladac, chybi DLL). Pro menu proxy
// (BmsdShared::helperDlssBroken = 1 -> volba DLSS sede "jen NVIDIA RTX"; 2 = jine trvale selhani DLSS).
static bool g_ngxUnsupported;
static void DlaaFail(const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    Log("DLAA NEDOSTUPNE: %s - rezim DLAA bude jen kopirovat", buf);
    g_dlaaBroken = true;
    if (g_sh) {
        SetHelperMsg(buf);
        g_sh->helperDlssBroken = g_ngxUnsupported ? 1 : 2;
        MemoryBarrier();
        g_sh->dlaaStatus = -1;
    }
}

static std::string Narrow(const wchar_t* w) {
    std::string s;
    for (; w && *w; ++w) s.push_back(*w < 128 ? (char)*w : '?');
    return s;
}

static std::string NgxStr(NVSDK_NGX_Result r) {
    char buf[32];
    snprintf(buf, sizeof buf, "0x%08X ", (unsigned)r);
    return buf + Narrow(GetNGXResultAsString(r));
}

// ---------------------------------------------------------------------------
// Nastaveni z bms_dlss.ini (stejna slozka jako exe)
// ---------------------------------------------------------------------------
static std::wstring g_dir;

// ---------------------------------------------------------------------------
// Verze skutecne nactene knihovny NGX pro menu ("DLSS 310.9.16", "DLSS-G 310.9.16"). NGX muze misto DLL vedle helperu
// nacist novejsi z NVIDIA App / OTA (ProgramData/NVIDIA/NGX/models/<slozka>/versions/.../files/*.bin), proto se
// hleda mezi moduly nactenymi v tomto procesu: jmeno souboru = dllName, nebo cesta obsahuje /models/<modelDir>/.
// Vic nalezu (NGX si DLL vedle helperu nacte kvuli verzi a pouzije novejsi) = nejvyssi verze. Nic nenalezeno = verze
// souboru vedle helperu. "" = nezjisteno. Volat az po vytvoreni feature (knihovna je urcite nactena).
// ---------------------------------------------------------------------------
static bool FileVersion(const std::wstring& path, uint64_t* ver) {
    DWORD dummy = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (!size) return false;
    std::vector<uint8_t> buf(size);
    VS_FIXEDFILEINFO* fi = nullptr;
    UINT len = 0;
    if (!GetFileVersionInfoW(path.c_str(), 0, size, buf.data()) ||
        !VerQueryValueW(buf.data(), L"\\", (void**)&fi, &len) || !fi || len < sizeof *fi)
        return false;
    *ver = ((uint64_t)fi->dwFileVersionMS << 32) | fi->dwFileVersionLS;
    return true;
}

static std::string VersionStr(uint64_t v) {
    const unsigned a = (unsigned)(v >> 48), b = (unsigned)(v >> 32) & 0xFFFF, c = (unsigned)(v >> 16) & 0xFFFF,
                   d = (unsigned)v & 0xFFFF;
    char buf[48];
    if (d) snprintf(buf, sizeof buf, "%u.%u.%u.%u", a, b, c, d);
    else snprintf(buf, sizeof buf, "%u.%u.%u", a, b, c);
    return buf;
}

static std::string LoadedNgxVersion(const wchar_t* dllName, const wchar_t* modelDir, const char* what) {
    uint64_t best = 0;
    HANDLE snap = INVALID_HANDLE_VALUE;
    for (int i = 0; i < 8 && snap == INVALID_HANDLE_VALUE; ++i) {  // ERROR_BAD_LENGTH = seznam modulu se prave meni
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
        if (snap == INVALID_HANDLE_VALUE && GetLastError() != ERROR_BAD_LENGTH) break;
    }
    if (snap != INVALID_HANDLE_VALUE) {
        std::wstring pat = std::wstring(L"\\models\\") + modelDir + L"\\";
        MODULEENTRY32W me = {sizeof me};
        for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) {
            std::wstring low = me.szExePath;
            for (wchar_t& c : low) c = (wchar_t)towlower(c);
            if (_wcsicmp(me.szModule, dllName) != 0 && low.find(pat) == std::wstring::npos) continue;
            uint64_t v = 0;
            const bool have = FileVersion(me.szExePath, &v);
            Log("%s: nacteny modul %s (verze %s)", what, Narrow(me.szExePath).c_str(),
                have ? VersionStr(v).c_str() : "nezjistena");
            if (have && v > best) best = v;
        }
        CloseHandle(snap);
    }
    if (!best && FileVersion(g_dir + L"\\" + dllName, &best))
        Log("%s: modul v procesu nenalezen - verze souboru %s vedle helperu: %s", what, Narrow(dllName).c_str(),
            VersionStr(best).c_str());
    return best ? VersionStr(best) : std::string();
}

static struct {
    float jitterSignX = 1.0f, jitterSignY = 1.0f;  // znamenko jitteru predavaneho DLSS
    float mvScaleX = 1.0f, mvScaleY = 1.0f;        // InMVScale pro DLSS
    float mvDebugRange = 16.0f;                    // ladeni MV: pixely pohybu pro plnou barvu
    float viewmodelDepth = 0.1f;                   // hloubka <= tato = zbran v ruce (MV 0); 0 = vypnuto
    int vmCheck = 0;                               // [dlaa] ViewmodelCheck: mereni MV zbrane (pokryti, fotometrie)
    float cutDistance = 128.0f;                    // strih kamery: posun oka za snimek (jednotky Source)
    float cutAngle = 45.0f;                        // strih kamery: otoceni smeru pohledu za snimek (stupne)
    // Preset ([dlaa] Preset, Ctrl+F7) cte proxy a predava ho ve sdilene pameti (BmsdShared::preset).
    int ngxLog = 0;                                // 0 vypnuto, 1 zapnuto, 2 podrobne
    float itmStrength = 0.95f;                     // InputMode 3: sila inverzniho tone mappingu k (0..0.99)
    // [upscale] (OutputScale cte proxy a predava ho ve sdilene pameti, BmsdShared::outScale)
    // Filtr zmenseni (BMSD_DOWN_*): 0 Lanczos-2, 1 Catmull-Rom, 2 Mitchell (B = C = 1/3), 3 box. Od v8 ho proxy
    // posila kazdy snimek (z ini, za behu Alt+F1); tady jen do logu a jako zaloha.
    uint32_t downsampleFilter = 1;
    bool downsampleLinear = false;                 // filtrovat v linearnim svetle misto hodnot sRGB
    // FSR ([upscale] Upscaler cte proxy a predava ho ve sdilene pameti, BmsdShared::upscaler)
    std::string fsrVersion;                        // [upscale] FsrVersion: cast nazvu verze ("3.1"); "" = vybere ffx API
    bool fsrSignatureCheck = true;                 // [upscale] FsrSignatureCheck: DLL AMD jen s platnym podpisem AMD
    float fsrShadingChange = 0.3f;                 // [upscale] FsrShadingChange: citlivost FSR 3.1.4+ na zmenu stinovani (1 = vychozi AMD)
    bool fsrDebug = false;                         // [upscale] FsrDebug: FFX_UPSCALE_ENABLE_DEBUG_CHECKING (hlaseni do logu)
    bool fsrLinear = false;                        // [upscale] FsrInput: 0 = LDR sRGB (vychozi), 1 = linearni (pokus)
    bool fsrNonLinear = true;                      // [upscale] FsrNonLinear: LDR vstup FSR oznacit jako sRGB (S4)
    // Maska reaktivity (od verze 14; zapina ji proxy - [upscale] ReactiveMask, helper ji dostava jen pri maskDraws > 0)
    float reactiveScale = 1.0f;                    // [upscale] ReactiveScale: nasobek masky (max(RGB, A) * scale)
    float reactiveMax = 0.9f;                      // [upscale] ReactiveMax: strop hodnoty masky
    float particleReactive = 2.0f;               // [upscale] ParticleReactive: nasobek toho, co do masky pridaly castice
    bool reactiveFsr = true;                       // [upscale] ReactiveFsr: maska do FSR (reactive)
    bool reactiveTC = false;                       // [upscale] ReactiveTC: tataz maska i jako transparencyAndComposition
    bool reactiveDlss = false;                     // [upscale] ReactiveDlss: maska do DLSS (Bias Current Color Mask)
    bool liveScreens = true;                       // [upscale] LiveScreens (vychozi 1): obrazovky z masky proxy bez historie
    // Vodni hladina v masce proxy (RGBA = stejna hodnota 0.05-0.9; src/reactive.inl). FSR ji dostava jako reactive
    // ([upscale] WaterReactive cte proxy). [upscale] WaterDlss (vychozi 1): s DLSS dostanou pixely hladiny MV mimo obraz
    // (jako zive obrazovky) - DLSS na ne nepouzije historii a animovana hladina se neprumeruje. 0 = jako 1.2.5.
    bool waterDlss = true;
    // [dlaa] LightHistoryFix: s DLSS dostanou pixely, kde se meni osvetleni (svitilna pri otaceni), MV mimo obraz
    // (light.comp). 0 = vypnuto, 1 = jen pokles svetla (stopa za kuzelem), 2 = i narust (tmavsi okraj pred kuzelem).
    // V ini: -1 = auto (vychozi, jen s presetem K), 0 = vypnuto, 1 / 2 = vzdy; smer urcuje LightHistoryRising.
    int lightFix = 2;
    bool lightAuto = true;                         // LightHistoryFix=-1: oprava (vcetne LightDemod) jen s presetem K
    float lightThresh = 0.15f;                     // [dlaa] LightHistoryThreshold: prah log2 rozdilu jasu
    float lightAlpha = 0.2f;                       // [dlaa] LightHistoryAlpha: vaha snimku ve stinove historii
    float lightMinMotion = 0.5f;                   // [dlaa] LightHistoryMinMotion: min. pohyb bloku v px / snimek
    float lightMaxArea = 30.0f;                    // [dlaa] LightHistoryMaxArea: % bloku v pohybu, nad tim nic
    // [dlaa] LightHistoryMethod: 2 (vychozi) = obe, 1 = vystup DLSS proti vstupu (light2.comp), 0 = stinova historie
    // (light.comp)
    int lightMethod = 2;
    bool lightMeasure = false;                     // [dlaa] LightHistoryMeasure: mereni light2.comp i bez opravy (log)
    int lightHoldMs = 1000;                        // [dlaa] LightHistoryHoldMs: metoda 1 bezi jeste tolik ms po pohybu
    float lightLatchMs = 0.0f;                     // [dlaa] LightHistoryLatchMs: drzeni oznaceni bloku (metoda 1)
    bool lightDilate = false;                      // [dlaa] LightHistoryDilate: oznaceni i ze sousednich bloku (metoda 1)
    int lightNbr = 0;                              // [dlaa] LightHistoryNeighborhood: 1 = okoli vstupu 3 x 3, 0 = tentyz blok
    bool lightOldHold = true;                      // [dlaa] LightHistoryOldHold: stara metoda i ve snimcich bez pohybu (HoldMs)
    bool lightDemod = true;                        // [dlaa] LightDemod: demodulace osvetleni (vstup / L, vystup * L)
    int demodRadius = 3;                           // [dlaa] LightDemodRadius: polomer rozmazani L v blocich 8 px
    float demodStrength = 1.0f;                    // [dlaa] LightDemodStrength: exponent s (I / L^s), 0..1
    bool demodLinMean = true;                      // [dlaa] LightDemodMean: 1 = log2 prumeru jasu bloku, 0 = prumer log2
    int demodWide = 0;                             // [dlaa] LightDemodWide: L / L sirokeho okoli (polomer v blocich), 0 = ne
    float demodGlobal = 1.0f;                      // [dlaa] LightDemodGlobal: X = I * Lsceny^g / L (g 0..1, 0 = vypnuto)
    float demodGlobalMs = 1000.0f;                 // [dlaa] LightDemodGlobalMs: casova konstanta vyhlazeni Lsceny (0 = zadne)
    bool demodMotionOnly = false;                  // [dlaa] LightDemodMotionOnly: jen pri pohybu kamery (+ HoldMs), ve stoji ne
    int demodWeapon = 2;                           // [dlaa] LightDemodWeapon: 0 = jako 1.2.8, 1 = zbran v ruce nemeni L sceny
                                                   // kolem sebe (jinak lem kolem zbrane pri otaceni), 2 = a uvnitr zbrane L = uroven sceny
                                                   // (vychozi 0: prechod meni jas i ostrost DLSS na ~1-2 s, test sg7h)
    // [dlaa] WeaponTrailFix: pozadi, ktere se odkrylo zpod zbrane v ruce, dostane s DLSS MV mimo obraz (weapontrail.comp;
    // otisky zbrane na zdi pri otaceni s presetem K). 0 = vypnuto, 1..4 = o kolik px masku zbrane rozsirit. Se zapnutou
    // opravou se zbran nerozsiruje do pozadi ani v hloubce pro DLSS (DepthMode=1, depthmin.comp WEAPON).
    int weaponTrail = 4;
    bool weaponTrailAuto = true;                   // WeaponTrailFix=-1 (vychozi): 4 px, jen s presetem K
    int weaponTrailEdge = 3;                       // [dlaa] WeaponTrailEdge: pas 0..4 px kolem zbrane bez oznaceni (obrys)
    bool weaponTrailEdgeVm = true;                 // [dlaa] WeaponTrailEdgeMode: 1 = pas dostane MV zbrane, 0 = MV pozadi
    int mvDilate = 3;                              // [dlaa] ThinMotion: MV pro DLSS u hran a tenkych dratu, 0 = ne
    bool mvDilateAuto = true;                      // ... ThinMotion=-1: jen s presetem K
    float dlssDtMs = 0.0f;                         // [debug] DlssFrameTimeMs (test): cas snimku pro DLSS / FSR, 0 = skutecny
    int reactiveDump = 0;                        // [upscale] ReactiveDump (ladeni): ulozit tolik trojic vstup / vystup / maska
    int reactiveDumpAfter = 300;                   // ... az po tolika snimcich s maskou od proxy (-1 = po souboru rmdump.go)
    int reactiveDumpEvery = 1;                     // ... kazdy N-ty takovy snimek
    bool autoPresetK = true;                       // [dlaa] AutoPresetK: Preset=0 = K pro vsechny rezimy (SDK by dal M / L)
    uint32_t inputEncK = 2;                        // [debug] InputEncK: kodovani vstupu K s LightDemod (1 = orez na 1.0, 2 = bez)
    // Tvorba DLSS feature / FSR kontextu pri zmene za behu na pracovnim vlakne (AsyncStart): bit 1 DLSS, bit 2 FSR
    int asyncCreate = 3;                           // [debug] AsyncCreate; 0 = vse na hlavnim vlakne jako 1.2.0
    int featureDelayMs = 0;                        // [debug] FeatureDelayMs (test): umele prodlouzeni kazde tvorby
    bool featureDelayStart = false;                // [debug] FeatureDelayStart: prodlouzit i prvni tvorbu po startu
    int featureDelayMode = 0;                      // [debug] FeatureDelayMode: 0 = spanek pred tvorbou, 1 = uvnitr NGX / ffx
    int createSkipEval = 1;                        // [debug] CreateSkipEval: behem tvorby uvnitr NGX (bit 1) / ffx
                                                   // (bit 2) misto vyhodnoceni roztazeny vstup (0 = jako v121c)
} g_cfg;

static const char* FilterName(uint32_t f) {
    static const char* names[BMSD_DOWN_COUNT] = {"Lanczos-2", "Catmull-Rom", "Mitchell", "box"};
    return f < BMSD_DOWN_COUNT ? names[f] : "?";
}

static std::wstring IniStr(const wchar_t* sec, const wchar_t* key, const wchar_t* def) {
    wchar_t buf[64];
    GetPrivateProfileStringW(sec, key, def, buf, 64, (g_dir + L"\\bms_dlss.ini").c_str());
    return buf;
}

// Desetinne cislo z [dlaa]: tecka i carka ("0,9"; _wtof by carku tise usekl), mezery nevadi - stejne jako proxy.
// Prazdne = def; neni cislo -> WARN a def; znaky za cislem -> WARN (cislo plati).
static float IniFloat(const wchar_t* key, float def, const wchar_t* sec = L"dlaa") {
    const std::wstring raw = IniStr(sec, key, L"");
    std::wstring t;
    for (wchar_t c : raw)
        if (!iswspace(c)) t.push_back(c == L',' ? L'.' : c);
    if (t.empty()) return def;
    wchar_t* end = nullptr;
    const double v = wcstod(t.c_str(), &end);
    if (end == t.c_str() || !std::isfinite(v)) {
        Log("WARN: [%s] %s=%s neni cislo - pouzivam %g", Narrow(sec).c_str(), Narrow(key).c_str(),
            Narrow(raw.c_str()).c_str(), def);
        return def;
    }
    if (*end)
        Log("WARN: [%s] %s=%s - znaky '%s' za cislem ignoruji (pouzivam %g)", Narrow(sec).c_str(),
            Narrow(key).c_str(), Narrow(raw.c_str()).c_str(), Narrow(end).c_str(), v);
    return (float)v;
}

static void LoadConfig() {
    g_cfg.jitterSignX = IniFloat(L"JitterSignX", 1.0f) < 0 ? -1.0f : 1.0f;
    g_cfg.jitterSignY = IniFloat(L"JitterSignY", 1.0f) < 0 ? -1.0f : 1.0f;
    g_cfg.mvScaleX = IniFloat(L"MVScaleX", 1.0f);
    g_cfg.mvScaleY = IniFloat(L"MVScaleY", 1.0f);
    if (g_cfg.mvScaleX == 0.0f) g_cfg.mvScaleX = 1.0f;  // DLSS: nikdy 0
    if (g_cfg.mvScaleY == 0.0f) g_cfg.mvScaleY = 1.0f;
    g_cfg.mvDebugRange = IniFloat(L"MVDebugRange", 16.0f);
    if (g_cfg.mvDebugRange <= 0.0f) g_cfg.mvDebugRange = 16.0f;
    // Zbran v ruce: hra ji kresli s viewportem MinZ = 0, MaxZ = 0.1 a hybe se s kamerou -> MV = 0
    g_cfg.viewmodelDepth = IniFloat(L"ViewmodelDepth", 0.1f);
    if (g_cfg.viewmodelDepth < 0.0f) g_cfg.viewmodelDepth = 0.0f;
    // Mereni MV zbrane v ruce (v25a): pokryti pixelu zbrane MV objektu a fotometricka chyba predchoziho snimku
    // posunuteho o MV (s MV objektu proti MV = 0). Jen diagnostika, 2 obrazy R32F velikosti vstupu.
    g_cfg.vmCheck = (int)wcstol(IniStr(L"dlaa", L"ViewmodelCheck", L"0").c_str(), nullptr, 0);
    // Strih kamery (teleport, kamera cutsceny, respawn): reset historie DLSS. 0 = kriterium vypnuto.
    // 128 jednotek za snimek je i pri 30 FPS vic nez padani maximalni rychlosti; 45 st za snimek je
    // rychlejsi nez bezne trhnuti mysi.
    g_cfg.cutDistance = IniFloat(L"CutDistance", 128.0f);
    g_cfg.cutAngle = IniFloat(L"CutAngle", 45.0f);
    g_cfg.ngxLog = (int)wcstol(IniStr(L"dlaa", L"NgxLog", L"0").c_str(), nullptr, 0);
    {  // [debug] NgxLog = totez jako [dlaa] NgxLog (ma prednost, kdyz je uvedeny)
        const std::wstring dl = IniStr(L"debug", L"NgxLog", L"");
        if (!dl.empty()) g_cfg.ngxLog = (int)wcstol(dl.c_str(), nullptr, 0);
    }
    g_cfg.autoPresetK = wcstol(IniStr(L"dlaa", L"AutoPresetK", L"1").c_str(), nullptr, 0) != 0;
    g_cfg.inputEncK = wcstol(IniStr(L"debug", L"InputEncK", L"2").c_str(), nullptr, 0) == 1 ? 1u : 2u;
    // Inverzni tone mapping (InputMode 3): k < 1, jinak by rozsireni pro bilou slo do nekonecna
    g_cfg.itmStrength = std::min(0.99f, std::max(0.0f, IniFloat(L"ITMStrength", 0.95f)));
    Log("config [dlaa]: JitterSign=%+.0f,%+.0f MVScale=%g,%g ViewmodelDepth=%g CutDistance=%g CutAngle=%g "
        "MVDebugRange=%g NgxLog=%d ITMStrength=%.2f",
        g_cfg.jitterSignX, g_cfg.jitterSignY, g_cfg.mvScaleX, g_cfg.mvScaleY, g_cfg.viewmodelDepth,
        g_cfg.cutDistance, g_cfg.cutAngle, g_cfg.mvDebugRange, g_cfg.ngxLog, g_cfg.itmStrength);
    g_cfg.downsampleFilter = (uint32_t)wcstoul(IniStr(L"upscale", L"DownsampleFilter", L"1").c_str(), nullptr, 0);
    if (g_cfg.downsampleFilter >= BMSD_DOWN_COUNT) {
        Log("WARN: [upscale] DownsampleFilter=%u neni 0 az 3 - pouzivam 1 (Catmull-Rom)", g_cfg.downsampleFilter);
        g_cfg.downsampleFilter = 1;
    }
    g_cfg.downsampleLinear = wcstol(IniStr(L"upscale", L"DownsampleLinear", L"0").c_str(), nullptr, 0) != 0;
    Log("config [upscale]: DownsampleFilter=%u (%s) DownsampleLinear=%d (%s)", g_cfg.downsampleFilter,
        FilterName(g_cfg.downsampleFilter), (int)g_cfg.downsampleLinear,
        g_cfg.downsampleLinear ? "linearni svetlo" : "sRGB");
    g_cfg.fsrVersion = Narrow(IniStr(L"upscale", L"FsrVersion", L"").c_str());
    while (!g_cfg.fsrVersion.empty() && g_cfg.fsrVersion.back() == ' ') g_cfg.fsrVersion.pop_back();
    g_cfg.fsrSignatureCheck = wcstol(IniStr(L"upscale", L"FsrSignatureCheck", L"1").c_str(), nullptr, 0) != 0;
    g_cfg.fsrDebug = wcstol(IniStr(L"upscale", L"FsrDebug", L"0").c_str(), nullptr, 0) != 0;
    g_cfg.fsrShadingChange = std::min(1.0f, std::max(0.0f, IniFloat(L"FsrShadingChange", 0.3f, L"upscale")));
    g_cfg.fsrLinear = wcstol(IniStr(L"upscale", L"FsrInput", L"0").c_str(), nullptr, 0) == 1;
    g_cfg.fsrNonLinear = wcstol(IniStr(L"upscale", L"FsrNonLinear", L"1").c_str(), nullptr, 0) != 0;
    Log("config [upscale] FSR: FsrVersion=%s FsrSignatureCheck=%d FsrDebug=%d FsrInput=%d (%s) FsrNonLinear=%d",
        g_cfg.fsrVersion.empty() ? "(vybere ffx API)" : g_cfg.fsrVersion.c_str(), (int)g_cfg.fsrSignatureCheck,
        (int)g_cfg.fsrDebug, (int)g_cfg.fsrLinear, g_cfg.fsrLinear ? "linearni" : "LDR sRGB",
        (int)g_cfg.fsrNonLinear);
    g_cfg.reactiveScale = std::max(0.0f, IniFloat(L"ReactiveScale", 1.0f, L"upscale"));
    g_cfg.particleReactive = std::max(0.0f, IniFloat(L"ParticleReactive", 2.0f, L"upscale"));
    g_cfg.reactiveMax = std::min(1.0f, std::max(0.0f, IniFloat(L"ReactiveMax", 0.9f, L"upscale")));
    g_cfg.reactiveFsr = wcstol(IniStr(L"upscale", L"ReactiveFsr", L"1").c_str(), nullptr, 0) != 0;
    g_cfg.reactiveTC = wcstol(IniStr(L"upscale", L"ReactiveTC", L"0").c_str(), nullptr, 0) != 0;
    g_cfg.reactiveDlss = wcstol(IniStr(L"upscale", L"ReactiveDlss", L"0").c_str(), nullptr, 0) != 0;
    g_cfg.liveScreens = wcstol(IniStr(L"upscale", L"LiveScreens", L"1").c_str(), nullptr, 0) != 0;
    if (g_cfg.liveScreens) Log("config [upscale] LiveScreens=1: obrazovky s zivym obrazem kamery dostanou MV mimo obraz");
    g_cfg.waterDlss = wcstol(IniStr(L"upscale", L"WaterDlss", L"1").c_str(), nullptr, 0) != 0;
    Log("config [upscale] WaterDlss=%d (%s)", (int)g_cfg.waterDlss,
        g_cfg.waterDlss ? "vodni hladina z masky proxy: s DLSS MV mimo obraz" : "vypnuto, hladina s DLSS jako v 1.2.5");
    {
        int v = (int)wcstol(IniStr(L"dlaa", L"LightHistoryFix", L"-1").c_str(), nullptr, 0);
        if (v < -1 || v > 2) {
            Log("WARN: [dlaa] LightHistoryFix=%d neni -1 az 2 - pouzivam -1 (auto)", v);
            v = -1;
        }
        // LightHistoryRising=0 (ladeni): jen pokles svetla (drivejsi LightHistoryFix=1); 1 a 2 jsou ted totez (zapnuto)
        const bool rising = wcstol(IniStr(L"dlaa", L"LightHistoryRising", L"1").c_str(), nullptr, 0) != 0;
        g_cfg.lightAuto = v == -1;
        g_cfg.lightFix = v == 0 ? 0 : rising ? 2 : 1;
    }
    g_cfg.lightThresh = std::min(4.0f, std::max(0.02f, IniFloat(L"LightHistoryThreshold", 0.15f)));
    g_cfg.lightAlpha = std::min(1.0f, std::max(0.02f, IniFloat(L"LightHistoryAlpha", 0.2f)));
    g_cfg.lightMinMotion = std::max(0.0f, IniFloat(L"LightHistoryMinMotion", 0.5f));
    g_cfg.lightMaxArea = std::min(100.0f, std::max(1.0f, IniFloat(L"LightHistoryMaxArea", 30.0f)));
    Log("config [dlaa] LightHistoryFix=%d%s (%s) LightHistoryThreshold=%.3f LightHistoryAlpha=%.2f "
        "LightHistoryMinMotion=%.2f px LightHistoryMaxArea=%.0f %%",
        g_cfg.lightFix, g_cfg.lightAuto && g_cfg.lightFix ? " auto - jen s presetem K" : "",
        g_cfg.lightFix == 0   ? "vypnuto"
        : g_cfg.lightFix == 1 ? "DLSS bez historie, kde svetlo ubylo (stopa za kuzelem svitilny)"
                              : "DLSS bez historie, kde svetlo ubylo i pribylo",
        g_cfg.lightThresh, g_cfg.lightAlpha, g_cfg.lightMinMotion, g_cfg.lightMaxArea);
    g_cfg.lightMethod = std::min(2, std::max(0, (int)wcstol(IniStr(L"dlaa", L"LightHistoryMethod", L"2").c_str(), nullptr, 0)));
    g_cfg.lightOldHold = wcstol(IniStr(L"dlaa", L"LightHistoryOldHold", L"1").c_str(), nullptr, 0) != 0;
    g_cfg.lightDemod = wcstol(IniStr(L"dlaa", L"LightDemod", L"1").c_str(), nullptr, 0) != 0;
    g_cfg.demodRadius = std::min(40, std::max(1, (int)(IniFloat(L"LightDemodRadius", 24.0f) / 8.0f + 0.5f)));
    g_cfg.demodStrength = std::min(1.0f, std::max(0.0f, IniFloat(L"LightDemodStrength", 1.0f)));
    g_cfg.demodLinMean = wcstol(IniStr(L"dlaa", L"LightDemodMean", L"1").c_str(), nullptr, 0) != 0;
    g_cfg.demodGlobal = std::min(1.0f, std::max(0.0f, IniFloat(L"LightDemodGlobal", 1.0f)));
    g_cfg.demodGlobalMs = std::min(10000.0f, std::max(0.0f, IniFloat(L"LightDemodGlobalMs", 1000.0f)));
    g_cfg.demodMotionOnly = wcstol(IniStr(L"dlaa", L"LightDemodMotionOnly", L"0").c_str(), nullptr, 0) != 0;
    g_cfg.demodWeapon = wcstol(IniStr(L"dlaa", L"LightDemodWeapon", L"2").c_str(), nullptr, 0);
    g_cfg.demodWeapon = std::min(2, std::max(0, g_cfg.demodWeapon));
    {
        const float wpx = IniFloat(L"LightDemodWide", 0.0f);
        g_cfg.demodWide = wpx <= 0.0f ? 0 : std::min(80, std::max(g_cfg.demodRadius + 1, (int)(wpx / 8.0f + 0.5f)));
    }
    g_cfg.lightMeasure = wcstol(IniStr(L"dlaa", L"LightHistoryMeasure", L"0").c_str(), nullptr, 0) != 0;
    g_cfg.lightHoldMs = std::min(60000, std::max(0, (int)IniFloat(L"LightHistoryHoldMs", 1000.0f)));
    g_cfg.lightLatchMs = std::min(1000.0f, std::max(0.0f, IniFloat(L"LightHistoryLatchMs", 0.0f)));
    g_cfg.lightDilate = wcstol(IniStr(L"dlaa", L"LightHistoryDilate", L"0").c_str(), nullptr, 0) != 0;
    g_cfg.lightNbr = wcstol(IniStr(L"dlaa", L"LightHistoryNeighborhood", L"0").c_str(), nullptr, 0) != 0 ? 1 : 0;
    g_cfg.dlssDtMs = std::min(1000.0f, std::max(0.0f, IniFloat(L"DlssFrameTimeMs", 0.0f, L"debug")));
    Log("config [dlaa] LightHistoryMethod=%d (%s) LightHistoryMeasure=%d LightHistoryHoldMs=%d LightHistoryLatchMs=%.0f LightHistoryDilate=%d LightHistoryNeighborhood=%d LightHistoryOldHold=%d",
        g_cfg.lightMethod,
        g_cfg.lightMethod == 2 ? "oboji: stinova historie + vystup DLSS proti vstupu" : g_cfg.lightMethod ? "vystup DLSS proti okoli vstupu" : "stinova historie (EMA po snimcich)",
        (int)g_cfg.lightMeasure, g_cfg.lightHoldMs, g_cfg.lightLatchMs, (int)g_cfg.lightDilate, g_cfg.lightNbr, (int)g_cfg.lightOldHold);
    if (g_cfg.lightDemod && g_cfg.lightFix)
        Log("config [dlaa] LightDemod=1 LightDemodRadius=%d px LightDemodStrength=%.2f LightDemodMean=%d LightDemodWide=%d px LightDemodGlobal=%.2f LightDemodGlobalMs=%.0f LightDemodMotionOnly=%d LightDemodWeapon=%d (demodulace osvetleni pro DLSS s LightHistoryFix; vstup HDR - InputMode 1 / 2, s K i LDR)",
            g_cfg.demodRadius * 8, g_cfg.demodStrength, (int)g_cfg.demodLinMean, g_cfg.demodWide * 8, g_cfg.demodGlobal, g_cfg.demodGlobalMs,
            (int)g_cfg.demodMotionOnly, g_cfg.demodWeapon);
    {
        const int v = (int)wcstol(IniStr(L"dlaa", L"WeaponTrailFix", L"-1").c_str(), nullptr, 0);
        g_cfg.weaponTrailAuto = v < 0;
        g_cfg.weaponTrail = v < 0 ? 4 : std::min(4, v);
    }
    if (g_cfg.weaponTrail && g_cfg.viewmodelDepth <= 0.0f) {
        Log("%s[dlaa] WeaponTrailFix potrebuje ViewmodelDepth > 0 - nepobezi", g_cfg.weaponTrailAuto ? "" : "WARN: ");
        g_cfg.weaponTrail = 0;
    }
    g_cfg.weaponTrailEdge = std::min(4, std::max(0, (int)wcstol(IniStr(L"dlaa", L"WeaponTrailEdge", L"3").c_str(), nullptr, 0)));
    // co zustane v pasu spatne, musi oznacit dalsi snimek: rozsireni aspon o 1 px vetsi nez pas
    if (g_cfg.weaponTrail) g_cfg.weaponTrail = std::max(g_cfg.weaponTrail, std::min(4, g_cfg.weaponTrailEdge + 1));
    g_cfg.weaponTrailEdgeVm = wcstol(IniStr(L"dlaa", L"WeaponTrailEdgeMode", L"1").c_str(), nullptr, 0) != 0;
    if (g_cfg.weaponTrail)
        Log("config [dlaa] WeaponTrailFix=%d px%s (s DLSS pozadi odkryte zpod zbrane v ruce bez historie) WeaponTrailEdge=%d px "
            "WeaponTrailEdgeMode=%d (%s)",
            g_cfg.weaponTrail, g_cfg.weaponTrailAuto ? " auto - jen s presetem K" : "", g_cfg.weaponTrailEdge, (int)g_cfg.weaponTrailEdgeVm,
            !g_cfg.weaponTrailEdge    ? "bez pasu u obrysu"
            : g_cfg.weaponTrailEdgeVm ? "pas u obrysu s MV zbrane"
                                      : "pas u obrysu beze zmeny");
    else
        Log("config [dlaa] WeaponTrailFix=0 (vypnuto)");
    {
        const int v = (int)wcstol(IniStr(L"dlaa", L"ThinMotion", L"-1").c_str(), nullptr, 0);
        g_cfg.mvDilateAuto = v < 0;
        g_cfg.mvDilate = v < 0 || v == 1 ? 3 : v == 2 ? 1 : v == 3 ? 2 : 0;  // 2 a 3 (test): vsude 3x3 / 5x5
        Log("config [dlaa] ThinMotion=%d (%s)", v, v < 0 ? "auto: jen s presetem K" : v == 1 ? "se vsemi presety" : g_cfg.mvDilate ? "test: pevne okoli 3x3 / 5x5" : "vypnuto");
    }
    if (g_cfg.dlssDtMs > 0.0f)
        Log("config [debug] DlssFrameTimeMs=%.3f: DLSS / FSR dostava pevny cas snimku (test)", g_cfg.dlssDtMs);
    g_cfg.reactiveDump = std::max(0, std::min(200, (int)wcstol(IniStr(L"upscale", L"ReactiveDump", L"0").c_str(), nullptr, 0)));
    g_cfg.reactiveDumpAfter = std::max(-1, (int)wcstol(IniStr(L"upscale", L"ReactiveDumpAfter", L"300").c_str(), nullptr, 0));
    g_cfg.reactiveDumpEvery = std::max(1, (int)wcstol(IniStr(L"upscale", L"ReactiveDumpEvery", L"1").c_str(), nullptr, 0));
    if (g_cfg.reactiveDump)
        Log("config [upscale] ladeni masky: ReactiveDump=%d ReactiveDumpAfter=%d ReactiveDumpEvery=%d (rmdump_NN_*.bmp)",
            g_cfg.reactiveDump, g_cfg.reactiveDumpAfter, g_cfg.reactiveDumpEvery);
    Log("config [upscale] maska reaktivity: ReactiveScale=%g ReactiveMax=%g ReactiveFsr=%d ReactiveTC=%d "
        "ReactiveDlss=%d ParticleReactive=%g (zapina proxy: ParticleFix, ReactiveMask)",
        g_cfg.reactiveScale, g_cfg.reactiveMax, (int)g_cfg.reactiveFsr, (int)g_cfg.reactiveTC, (int)g_cfg.reactiveDlss, g_cfg.particleReactive);
    g_cfg.asyncCreate = (int)wcstol(IniStr(L"debug", L"AsyncCreate", L"3").c_str(), nullptr, 0) & 3;
    g_cfg.featureDelayMs =
        std::max(0, std::min(600000, (int)wcstol(IniStr(L"debug", L"FeatureDelayMs", L"0").c_str(), nullptr, 0)));
    g_cfg.featureDelayStart = wcstol(IniStr(L"debug", L"FeatureDelayStart", L"0").c_str(), nullptr, 0) != 0;
    g_cfg.featureDelayMode = wcstol(IniStr(L"debug", L"FeatureDelayMode", L"0").c_str(), nullptr, 0) == 1 ? 1 : 0;
    // vychozi 1 = jen NGX: ze ffxDispatch upscaleru ceka na ffxCreateContext, zatim prokazane neni (bit 2 to zapne)
    g_cfg.createSkipEval = (int)wcstol(IniStr(L"debug", L"CreateSkipEval", L"1").c_str(), nullptr, 0) & 3;
    static const char* const kAsyncNames[4] = {"vse na hlavnim vlakne (jako 1.2.0)", "DLSS na pracovnim vlakne, FSR na hlavnim",
                                               "FSR na pracovnim vlakne, DLSS na hlavnim", "DLSS i FSR na pracovnim vlakne"};
    Log("config [debug]: AsyncCreate=%d (tvorba feature pri zmene za behu: %s) CreateSkipEval=%d (%s) FeatureDelayMs=%d "
        "FeatureDelayStart=%d FeatureDelayMode=%d%s NgxLog=%d (%s)",
        g_cfg.asyncCreate, kAsyncNames[g_cfg.asyncCreate], g_cfg.createSkipEval,
        g_cfg.createSkipEval == 3   ? "behem tvorby uvnitr NGX i ffx roztazeny vstup misto vyhodnoceni DLSS i FSR"
        : g_cfg.createSkipEval == 1 ? "behem tvorby uvnitr NGX roztazeny vstup misto vyhodnoceni DLSS"
        : g_cfg.createSkipEval == 2 ? "behem tvorby uvnitr ffx roztazeny vstup misto vyhodnoceni FSR"
                                    : "vyhodnocovat i behem tvorby",
        g_cfg.featureDelayMs, (int)g_cfg.featureDelayStart,
        g_cfg.featureDelayMode,
        !g_cfg.featureDelayMs ? ""
        : g_cfg.featureDelayMode ? (g_cfg.featureDelayStart ? " - TEST: kazda tvorba DLSS feature / FSR kontextu se "
                                                              "umele prodlouzi uvnitr NGX / ffx"
                                                            : " - TEST: kazda tvorba DLSS feature / FSR kontextu krome "
                                                              "prvni se umele prodlouzi uvnitr NGX / ffx")
        : g_cfg.featureDelayStart ? " - TEST: kazda tvorba DLSS feature / FSR kontextu se umele prodlouzi"
                                  : " - TEST: kazda tvorba DLSS feature / FSR kontextu krome prvni se umele prodlouzi",
        g_cfg.ngxLog,
        g_cfg.ngxLog >= 2 ? "NGX podrobne: callback do tohoto logu + soubory nvngx*.log vedle helperu"
        : g_cfg.ngxLog == 1 ? "NGX zapnuto: callback do tohoto logu + soubory nvngx*.log vedle helperu"
                            : "NGX log vypnut");
}

// Upscaler (BMSD_UPSCALER_*), stejne nazvy jako v ini a menu
static const char* UpscalerName(uint32_t u) {
    static const char* names[BMSD_UPSCALER_COUNT] = {"vypnuto", "DLSS", "FSR", "XeSS", "auto"};
    return u < BMSD_UPSCALER_COUNT ? names[u] : "?";
}

// Vstup DLSS (BMSD_INPUT_*), stejne nazvy jako v logu proxy; u InputMode 3 i sila k
static const char* InputName(uint32_t m) {
    static const char* names[BMSD_INPUT_COUNT] = {"LDR", "linearni HDR", "linearni HDR + auto expozice", nullptr};
    static char itm[64];
    if (m == BMSD_INPUT_HDR_ITM) {
        snprintf(itm, sizeof itm, "linearni HDR + inverzni tone mapping (k=%.2f)", g_cfg.itmStrength);
        return itm;
    }
    return m < BMSD_INPUT_COUNT ? names[m] : "?";
}

// 0 = vychozi SDK (pro DLAA K), jinak pismeno presetu (K = 11, L = 12, M = 13)
static std::string PresetName(uint32_t p) {
    if (p == 0) return "vychozi";
    if (p <= 26) return std::string(1, (char)('A' + p - 1));
    return std::to_string(p);
}

// ---------------------------------------------------------------------------
// Vulkan
// ---------------------------------------------------------------------------
#define VK_INST_FUNCS(X)                                                                                    \
    X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties2) X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceMemoryProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr)                         \
    X(vkGetPhysicalDeviceFeatures2) X(vkEnumerateDeviceExtensionProperties)                                  \
    X(vkGetPhysicalDeviceFormatProperties) X(vkGetPhysicalDeviceMemoryProperties2)

#define VK_DEV_FUNCS(X)                                                                                     \
    X(vkGetDeviceQueue) X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) \
    X(vkFreeMemory) X(vkBindImageMemory) X(vkCreateSemaphore) X(vkImportSemaphoreWin32HandleKHR)             \
    X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer)         \
    X(vkResetCommandBuffer) X(vkCmdPipelineBarrier) X(vkCmdCopyImage) X(vkCmdBlitImage) X(vkQueueSubmit)     \
    X(vkCreateFence) X(vkWaitForFences) X(vkResetFences) X(vkDeviceWaitIdle) X(vkCreateImageView)            \
    X(vkDestroyImageView) X(vkCreateSampler) X(vkCreateDescriptorSetLayout) X(vkCreatePipelineLayout)        \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateComputePipelines) X(vkCreateDescriptorPool)   \
    X(vkDestroyPipeline) X(vkDestroyDescriptorPool) X(vkDestroyPipelineLayout) X(vkDestroyDescriptorSetLayout) \
    X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets)    \
    X(vkCmdPushConstants) X(vkCmdDispatch) X(vkCmdClearColorImage) X(vkCreateQueryPool)                    \
    X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp) X(vkGetQueryPoolResults) X(vkCreateBuffer)                \
    X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory)

static struct {
    PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;
    PFN_vkCreateInstance vkCreateInstance;
    PFN_vkEnumerateInstanceExtensionProperties vkEnumerateInstanceExtensionProperties;
#define DECL(n) PFN_##n n;
    VK_INST_FUNCS(DECL)
    VK_DEV_FUNCS(DECL)
#undef DECL
} vk;

static VkInstance g_inst;
static VkPhysicalDevice g_pd;
static VkDevice g_dev;
static VkQueue g_queue;
static uint32_t g_qf = UINT32_MAX;
static VkSemaphore g_semP, g_semH;
// Prezentace v hlavnim helperu a Frame Generation (od verze 12, BmsdShared::fgPresenter; src/helper/fg.inl). Bez
// fgPresenter se nic z toho nepouzije (zarizeni, rozsireni i fronty jsou presne jako ve verzi 11).
static bool g_fgPresenter;             // proxy chce prezentaci v tomto helperu
static VkQueue g_presQueue;            // fronta vlakna presentu; = g_queue, kdyz GPU druhou frontu nema
static std::mutex g_queueMx;           // g_queue: odeslani (hlavni vlakno; pri sdilene fronte i vlakno presentu)
static std::mutex g_presQOwnMx;
static std::mutex* g_presQMx = &g_presQOwnMx;  // zamek fronty presentu (sdilena fronta: &g_queueMx)
static void FgOnBridgeReimport();
static void FgSnapshot(VkCommandBuffer cmd, uint64_t B, bool camOk, bool reset);
struct OwnImg;
static void FgMvTarget(uint64_t B, OwnImg** img, VkDescriptorSet* set);
static bool BridgeMessage();           // jedna zprava mostu (definice pred wWinMain)
static HANDLE g_evBridge, g_evDone;    // udalosti mostu (proxy -> helper: zprava, helper -> proxy: prevzato)
static uint64_t g_framesDone;          // zpracovanych snimku mostu
static bool g_bridgeFatal;             // zprava mostu zpracovana z FgOnPresentMsg selhala: helper konci
// vkDeviceWaitIdle potrebuje vsechny fronty v klidu (zadne soubezne odeslani / present z vlakna presentu)
static void DeviceWaitIdleLocked();
static bool g_ptTimingExt;    // VK_EXT_present_timing + VK_KHR_present_id2 zapnuto ([fg] PresentTiming=1, jen mereni)
static bool g_ptCalibExt;     // VK_KHR_calibrated_timestamps zapnuto (prevod casu present_timing na QPC)
static bool g_ptCaps2Ext;     // VK_KHR_get_surface_capabilities2 na instanci (podpora present_timing povrchem)
static bool g_memBudget;      // VK_EXT_memory_budget zapnuto (log VRAM helperu po vytvoreni feature)
static float g_tsPeriod;      // ns na tik casovych razitek; 0 = fronta je neumi (bez mereni)

struct Img {
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageAspectFlags aspect = 0;
    uint32_t w = 0, h = 0;  // velikost z importu (proxy dava nepouzite vstupy jen 1x1)
};
static Img g_img[BMSD_IMG_COUNT];
static uint32_t g_w, g_h;
// Sdileny vstup ma plnou velikost (proxy posila OBJMV_IN / MASK_IN 1x1, kdyz je funkce vypnuta; s daty v nich prijde
// vzdy plny - tohle je jen pojistka proti cteni mimo obraz)
static bool FullInput(int i) { return g_img[i].w >= g_w && g_img[i].h >= g_h; }
static int32_t g_gen;

const int kSlots = 3;
static VkCommandPool g_pool;
static VkCommandBuffer g_cmd[kSlots], g_initCmd;
static VkFence g_fence[kSlots], g_initFence;
static bool g_fenceUsed[kSlots];
static int g_slot;

// Mereni GPU casu (casova razitka, BOTTOM_OF_PIPE = "po vsem predchozim"): na slot az 7 dotazu (kTs*). Vysledky se
// ctou po cekani na fence slotu, prumer jde do logu kazdych ~5 s a pred zmenou feature. Od v24x (profil GPU): krome
// DLSS a zmenseni i predzpracovani (MV, linearizace, hloubka, maska), dozpracovani (doostreni, alfa), snapshot FG a
// zaverecna kopie; zapsane znacky v g_tsMask (useky mezi po sobe jdoucimi zapsanymi znackami).
enum : uint32_t { kTsStart, kTsPre, kTsDlss, kTsDown, kTsPost, kTsSnap, kTsEnd, kTsPerSlot };
static VkQueryPool g_qpool;
static uint32_t g_tsMask[kSlots];  // ktera razitka slot v poslednim cmd bufferu zapsal (bit = kTs*)
static double g_tsDlssMs, g_tsDownMs;
static unsigned g_tsN, g_tsNDown;
// Profil (v24x): soucty useku [0] predzpracovani, [1] DLSS/FSR, [2] zmenseni, [3] dozpracovani, [4] snapshot FG,
// [5] zaverecna kopie, [6] celkem (start -> konec); g_profN = pocet snimku s celkem
static double g_profMs[7], g_profMax;
static unsigned g_profN;
static LARGE_INTEGER g_tsLastLog;
// CPU cas helperu na snimek (do stejneho logu kazdych ~5 s): zpozdeni probuzeni (SetEvent v proxy -> probuzeni,
// z BmsdShared::postQpc) a zpracovani (probuzeni -> vkQueueSubmit hotov). V synchronnim rezimu proxy ceka soucet obou.
static double g_cpuWakeSum, g_cpuWakeMax, g_cpuProcSum, g_cpuProcMax;
static unsigned g_cpuWakeN, g_cpuProcN;

// Compute shader motion vektoru
static bool g_computeOk;
static VkSampler g_sampler;
static VkDescriptorSetLayout g_dsl;
// Set 1 (od v24y): jen vystup MV mv.comp. g_mvSet = g_mvImg; s FG pise mv.comp primo do obrazu MV snapshotu
// (FgSnap::mvSet) a snapshot pak MV nekopiruje (profil v24x: ~0,13 ms ve 4K). g_mvCur = obraz MV tohoto snimku.
static VkDescriptorSetLayout g_dslMv;
static VkDescriptorSet g_mvSet;
static VkPipelineLayout g_pipeLayout;
static VkPipeline g_pipe;       // mv.comp
static VkPipeline g_alphaPipe;  // alpha.comp
static VkPipeline g_sharpPipe;  // sharpen.comp (RCAS + alfa)
static VkPipeline g_linPipe;       // linearize.comp (vstup HDR)
static VkPipeline g_alphaHdrPipe;  // alpha.comp HDR_IN (vystup HDR -> sRGB + alfa)
static bool g_hdrFmtOk;            // GPU umi RGBA16F storage+sampled a R16F sampled (vstup HDR)
static VkPipeline g_depthPipe;     // depthmin.comp (hloubka pro DLSS, DepthMode 1 a 2)
static bool g_depthFmtOk;          // GPU umi R32F storage+sampled a pipeline existuje
static VkPipeline g_reactPipe;     // reactive.comp (maska reaktivity pro FSR / DLSS)
static bool g_reactFmtOk;          // GPU umi R8 storage+sampled a pipeline existuje
// downsample.comp (vystup DLSS velikosti vystupu -> W x H): [0] mala dlazdice (MAX_SRC=26, S <= kDownSmallMax),
// [1] velka (S <= 3). HDR_IN varianty (RGBA16F -> sRGB) jen s g_hdrFmtOk.
static VkPipeline g_downPipe[2];
static VkPipeline g_downHdrPipe[2];
// [bridge] HighPrecision: proxy vytvorila COLOR_IN / COLOR_OUT v R16G16B16A16_SFLOAT s linearnimi hodnotami (barva
// sceny povysena DXVK s upgradem formatu). Upscaler bezi se stejnym nastavenim vstupu jako s B8G8R8A8 (LDR = hodnoty
// sRGB, HDR = linearni), jen vsechny obrazy cesty jsou RGBA16F: vstup upscaleru vzdy g_linImg, vystup g_hdrOutImg,
// finalni obrazy (g_outImg, g_sharpImg) RGBA16F s linearnimi hodnotami. Pruchody pouzivaji varianty SC shaderu
// (vznikaji az pri prvnim takovem importu).
static bool g_scIn;
static VkPipeline g_linScPipe, g_alphaHdrScPipe, g_sharpScPipe, g_downHdrScPipe[2];
static int g_scPipes;  // 0 = nezkouseno, 1 = pipeline SC existuji, -1 = nejdou vytvorit
const float kDownSmallMax = (26.0f - 2.0f) / 11.0f;  // nejvetsi pomer pro MAX_SRC=26 (11*S + 2 texelu dlazdice)
static bool g_upOk;                // supersampling jde (pipeline zmenseni existuje); jinak vzdy S = 1
static VkDescriptorPool g_descPool;
static VkDescriptorSet g_descSet;

// Vlastni obrazy helperu (podle rozliseni) a pohledy na sdilene vstupy
struct OwnImg {
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t w = 0, h = 0;
};
static OwnImg* g_mvCur;  // obraz MV tohoto snimku (g_mvImg nebo MV snapshotu FG, viz g_dslMv)
static OwnImg g_mvImg;   // motion vektory RG32F, velikost vstupu DLSS (budouci MV objektu: dalsi obraz teze velikosti)
static OwnImg g_outImg;  // finalni obraz W x H, RGBA8 storage: vystup DLSS pri S = 1 / zmenseni pri S > 1 / ladeni MV
static OwnImg g_sharpImg;  // vystup doostreni (RCAS), RGBA8 storage, W x H
// Vystup DLSS pri S > 1 a vstupu LDR: RGBA8 velikosti vystupu (binding 8), cte ho downsample.comp. Vznika v CreateDlss
// (EnsureBig), rusi se pri S = 1, vstupu HDR (tam je vystupem g_hdrOutImg), reimportu a konci.
static OwnImg g_bigImg;
static VkImageView g_colorInView, g_depthInView;
static VkImageView g_objInView;  // OBJMV_IN (RGBA32F, MV pohyblivych objektu z proxy), binding 9, layout GENERAL
static bool g_ownOk;
const VkFormat kMvFormat = VK_FORMAT_R32G32_SFLOAT;
const VkFormat kOutFormat = VK_FORMAT_R8G8B8A8_UNORM;
// Vstup DLSS v linearnim HDR (InputMode 1, 2, 3): vytvari se az pri prvnim pouziti (EnsureHdr), rusi se pri
// reimportu, navratu na LDR a konci (DestroyHdr).
static OwnImg g_linImg;     // vstup DLSS: COLOR_IN prevedeny do linearniho RGBA16F (binding 5), velikost vstupu
static OwnImg g_hdrOutImg;  // vystup DLSS v linearnim RGBA16F (binding 6), velikost vystupu DLSS
static OwnImg g_expImg;     // expozice 1x1 R16F = 1.0 (Guide 3.9), trvale v SHADER_READ_ONLY_OPTIMAL
static bool g_hdrImgOk;
const VkFormat kHdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
const VkFormat kExpFormat = VK_FORMAT_R16_SFLOAT;  // Guide 3.9: cte se jen prvni kanal, doporuceno R16F
// Hloubka pro DLSS (DepthMode 1, 2): vytvari se v CreateSized (kdyz GPU umi R32F), rusi v DestroySized
// (reimport, zmena rozliseni, konec). Kazdy snimek z UNDEFINED -> GENERAL (zapis) -> SHADER_READ_ONLY (DLSS).
static OwnImg g_depthImg;  // R32F (binding 7)
static bool g_depthImgOk;
// Mereni MV zbrane (ViewmodelCheck): jas minuleho snimku (R32F, stridave 0 / 1; vazby 13 cteni, 14 zapis)
static OwnImg g_vmPrev[2];
static bool g_vmPrevOk, g_vmPrevPending, g_vmPrevValid, g_vmPrevInit;
static uint32_t g_vmParity, g_vmPrevW, g_vmPrevH;
static float g_vmPrevJit[2];
static bool g_depthPending, g_reactPending;  // obraz se vytvori az pri prvnim pouziti (EnsureDepthImg / EnsureReactImg)
// Maska reaktivity (od verze 14): R8 velikosti vstupu (binding 12) z MASK_IN (binding 11, layout GENERAL). Vytvari se
// v CreateSized, rusi v DestroySized; kazdy snimek s maskou UNDEFINED -> GENERAL (reactive.comp) -> SHADER_READ_ONLY.
static OwnImg g_reactImg;
static bool g_reactImgOk;
static VkImageView g_maskInView;
const VkFormat kReactFormat = VK_FORMAT_R8_UNORM;
const VkFormat kDepthFormat = VK_FORMAT_R32_SFLOAT;
// Format sdileneho DEPTH_IN (hloubka sceny tak, jak ji vytvoril DXVK): D24_UNORM_S8_UINT na NVIDIA a Intelu,
// D32_SFLOAT_S8_UINT na AMD. Bere se z BmsdImage::format pri importu; vsechny pohledy, NGX, FSR a snapshot hloubky FG
// pouzivaji tento format (aspekt hloubky, shadery ctou 0 = near, 1 = far v obou).
static VkFormat g_depthFmt = VK_FORMAT_D24_UNORM_S8_UINT;

static bool IsBridgeDepthFormat(VkFormat f) {
    return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

// NGX
static const char kProjectId[] = "6b3f0d2a-9c41-4e8b-a7d5-2f1e8c6b0a93";  // vlastni GUID projektu bms-dlss
static const char kEngineVersion[] = "1.0";
static NVSDK_NGX_FeatureCommonInfo g_ngxCommon;
static const wchar_t* g_ngxPaths[1];
static bool g_ngxInit;                   // NVSDK_NGX_VULKAN_Init uspelo
static NVSDK_NGX_Parameter* g_ngxParams;
static NVSDK_NGX_Parameter* g_ngxCaps;   // parametry z GetCapabilityParameters (callback pro NGX_DLSS_GET_OPTIMAL_SETTINGS)
static NVSDK_NGX_Handle* g_dlss;
// Supersampling: pozadavek proxy (BmsdShared::outScale, naposledy zpracovany - potvrzeni) a skutecny stav feature
static float g_outScaleReq = 1.0f;       // pozadavek tak, jak prisel (potvrzuje se presne tato hodnota)
static float g_outScale = 1.0f;          // S, se kterym feature bezi (1 = DLAA nebo fallback)
static uint32_t g_inW, g_inH;            // vlastni vstupni obrazy (MV, linearni barva, hloubka R32F) = g_w x g_h
static uint32_t g_rW, g_rH;              // render = skutecny vstup DLSS: sub-rect od (0, 0); cast A = g_w x g_h
static uint32_t g_rReqW, g_rReqH;        // pozadavek proxy tak, jak prisel (potvrzuje se presne tato hodnota)
static bool g_subFailPending;            // cast B: vyhodnoceni selhalo, po snimku feature uvolnit (helperRenderOk = 0)
static bool g_subScaleLogged;            // cast B: pozadovane S > 1 se nepouziva (zalogovano jednou)
static bool g_blitLinearOk;              // BGRA8 jde blitovat s LINEAR (roztazeni sub-rectu bez DLSS v casti B)
// Nahrada vyhodnoceni behem tvorby na pozadi (CreateSkipEval): vstup upscaleru blitem do jeho vystupniho obrazu
// ([0] LDR: BGRA8 COLOR_IN -> RGBA8, [1] HDR: RGBA16F -> RGBA16F). Bez podpory blitu se nenahrazuje (jako v121c).
static bool g_skipBlitOk[2], g_skipLinear[2];
// Okno "pracovni vlakno je uvnitr tvorby" ([0] NGX CreateFeature, [1] ffxCreateContext upscaleru) proti vyhodnoceni
// na hlavnim vlakne (EVALUATE_DLSS / ffxDispatch). EVALUATE_DLSS ceka na zamek NGX po celou dobu, co CreateFeature
// nahrava kernely (namereno v121c, FeatureDelayMode=1: 6 s). Dekker se seq_cst atomiky: pracovni vlakno nastavi
// g_upCreating = 1 a ceka, az hlavni neni uvnitr vyhodnoceni (g_upInEval = 0); hlavni nastavi g_upInEval = 1 a kdyz
// vidi g_upCreating = 1, vyhodnoceni vynecha. Oba nikdy nejsou uvnitr soucasne.
static std::atomic<int> g_upCreating[2];
static std::atomic<int> g_upInEval[2];
static bool g_evalSkipped;               // minuly snimek byl nahrazen roztazenim: pristi vyhodnoceni s resetem historie
static struct {
    bool on = false;
    unsigned n = 0;
    LONGLONG t0 = 0, last = 0;           // zacatek, posledni nahrazeny snimek (QPC)
    const char* name = "";
} g_skipRun;                             // probihajici nahrazovani (log zacatek / konec)
static unsigned g_msSkipped;             // nahrazenych snimku behem mereni (MsReport)

// Konec nahrazovani do logu (jen hlavni vlakno): prvni skutecne vyhodnoceni, nebo kdyz dalsi nepride (snimek bez
// upscaleru, tvorba skoncila bez dalsiho snimku, konec helperu) - why = proc.
static void SkipRunEnd(const char* why) {
    if (!g_skipRun.on) return;
    g_skipRun.on = false;
    Log("%s docasne nahrazeno roztazenim: %u snimku, %.0f ms - nova feature se tvori%s%s%s", g_skipRun.name, g_skipRun.n,
        (MsNow() - g_skipRun.t0) * g_msK, why ? " (konec: " : "", why ? why : "", why ? ")" : "");
}
// Hlavni smycka: tvorba uz neni uvnitr NGX / ffx a po nahrazenem snimku dlouho neprisel dalsi (most stoji: menu,
// nacitani) - konec zalogovat ted, ne az s dalsim snimkem
static void SkipRunIdleCheck() {
    if (!g_skipRun.on || g_upCreating[0].load() || g_upCreating[1].load()) return;
    if ((MsNow() - g_skipRun.last) * g_msK > 250.0) SkipRunEnd("tvorba skoncila, dalsi snimek mostu zatim neprisel");
}
static uint32_t g_outW, g_outH;          // vystup DLSS; = g_w x g_h pri S = 1 (cast A i B)
static int32_t g_perfQuality = -1;       // NVSDK_NGX_PerfQuality_Value feature, -1 = zadna
static bool g_upFailPending;             // vyhodnoceni pri S > 1 selhalo: po snimku spadnout na S = 1
static uint32_t g_dlssPreset;            // preset, se kterym byla vytvorena (nebo naposledy pozadovana) feature
static uint32_t g_dlssInputMode;         // inputMode od proxy, naposledy zpracovany (potvrzeni pro proxy)
// [dlaa] LightHistoryFix (vcetne LightDemod) v tomto snimku: -1 (auto) jen s presetem K (i Preset=0 s AutoPresetK),
// ostatni hodnoty bez ohledu na preset. Preset se meni za behu z menu, proto po snimcich.
static bool DlssPresetIsK() {
    return g_dlssPreset == (uint32_t)NVSDK_NGX_DLSS_Hint_Render_Preset_K || (g_dlssPreset == 0 && g_cfg.autoPresetK);
}
static bool LightFixActive() {
    if (!g_cfg.lightFix) return false;
    if (!g_cfg.lightAuto) return true;
    return DlssPresetIsK();
}
// Vstup DLSS podle presetu posila proxy (K ma vychozi LDR, [dlaa] InputModeK: v linearnim HDR prevazi jasne pozadi nad
// dratem tencim nez pixel a ploty jsou s K pruhledne). S barvou sceny RGBA16F (g_scIn) dostane K misto LDR linearni HDR
// jako do 1.2.9: LightDemod v jejich shaderech deli a nasobi az za prevodem na sRGB, s LDR by nesel.
static uint32_t ResolveInput(uint32_t im, uint32_t preset) {
    const bool k = preset == (uint32_t)NVSDK_NGX_DLSS_Hint_Render_Preset_K || (preset == 0 && g_cfg.autoPresetK);
    return im == BMSD_INPUT_LDR && k && g_scIn && g_cfg.lightFix && g_cfg.lightDemod ? (uint32_t)BMSD_INPUT_HDR : im;
}
// Feature K se vstupem LDR, ale cestou pres obrazy RGBA16F: LightDemod deli a nasobi v linearnim svetle, DLSS mezi tim
// dostane hodnoty v krivce sRGB (pc.enc v linearize.comp / alpha.comp). Jen S = 1, cast A; jinak obycejny vstup LDR.
static bool g_encPath;
static int g_lightFixLogged = -1;        // posledni zalogovany stav LightFixActive (auto: zmena presetu)
static uint32_t g_hdrMode;               // vstup, se kterym feature skutecne bezi (BMSD_INPUT_*; LDR pri fallbacku)
static bool g_dlssFresh;                 // prvni vyhodnoceni po vytvoreni -> reset
static uint32_t g_lastMode = BMSD_MODE_OFF;
static LARGE_INTEGER g_lastEvalTime, g_qpf;
static unsigned g_dlaaFrames;
static unsigned g_cuts;                  // pocet detekovanych strihu kamery
static float g_loggedSharpness = -1.0f, g_loggedSignX, g_loggedSignY;  // naposledy zalogovane hodnoty
static uint32_t g_loggedDepthMode = UINT32_MAX;  // naposledy zalogovany depthMode od proxy
static int g_loggedMask;  // naposledy zalogovany stav masky reaktivity (0 = zatim nic)
static uint32_t g_lastDepthMode;                 // hloubka DLSS v minulem snimku (zmena -> reset historie)
static uint32_t g_loggedDownFilter = UINT32_MAX; // naposledy zalogovany filtr zmenseni od proxy (Alt+F1)
static uint32_t g_lastPhases, g_lastPhasesAuto;  // fazi jitteru v minulem snimku (zmena -> log a reset historie)
static bool g_fatal;                             // GPU nedobehla / ztracena: helper konci (proxy most vypne)
// Volba upscaleru (od verze 11, BmsdShared::upscaler). Pozadavek se potvrzuje presne tak, jak prisel (g_upReqRaw);
// bez upscalerValid (proxy volbu nezna) plati DLSS. g_upActive = co skutecne bezi (DLSS feature / FSR kontext).
static uint32_t g_upReqRaw, g_upReqValid;        // posledni zpracovany pozadavek proxy (upscaler, upscalerValid)
static uint32_t g_upActive = BMSD_UPSCALER_OFF;  // upscaler, se kterym bezi feature / kontext
static uint32_t g_loggedUpReq = UINT32_MAX;      // naposledy zalogovany pozadavek (log jen pri zmene)
// FSR (AMD ffx API, podepsane DLL z FidelityFX SDK 2.4 vedle helperu). DLL se nacitaji az pri prvnim pozadavku na
// FSR (LoadFfx); pri chybe (chybi DLL, podpis, zadna verze) je FSR trvale nedostupne a helper pouzije DLSS / kopii.
static HMODULE g_ffxDll;
static PfnFfxCreateContext g_ffxCreate;
static PfnFfxDestroyContext g_ffxDestroy;
static PfnFfxQuery g_ffxQuery;
static PfnFfxDispatch g_ffxDispatch;
static PfnFfxConfigure g_ffxConfigure;   // frame generation (fg.inl) a FsrShadingChange (DispatchFsr); nullptr = loader ji nema
static bool g_ffxTried;                  // nacteni ffx API pro upscaler uz probehlo (uspech = g_ffxUpOk)
static bool g_ffxUpOk;                   // loader nacten a ffx API nabizi aspon jednu verzi upscaleru
static bool g_fsrBroken;                 // FSR trvale nedostupne (duvod v logu)
static bool g_fsrFailPending;            // vyhodnoceni FSR selhalo (S = 1, cast A): po snimku uvolnit, prejit na DLSS
// Selhani vyhodnoceni FSR neni hned trvale (S5): FSR se vynecha jen do dalsi zmeny od proxy (upscaler / preset /
// vstup / S / render, RecreateDlss); trvale (g_fsrBroken) az po kFsrMaxEvalFails selhanich bez uspesneho snimku mezi.
static const int kFsrMaxEvalFails = 3;
static int g_fsrEvalFails;               // selhani vyhodnoceni FSR za sebou (uspesny snimek FSR nuluje)
static bool g_fsrSuspended;              // FSR docasne vynechano (do dalsi zmeny od proxy)
static bool g_fsrNonLinFlags;            // kontext FSR ma vstup oznaceny jako sRGB (NON_LINEAR_COLORSPACE, S4)
static bool g_dlssFailPending;           // vyhodnoceni DLSS selhalo (S = 1, cast A): po snimku uvolnit, zkusit FSR (D1)
static ffxContext g_fsr;                 // FSR kontext (nullptr = zadny)
static uint64_t g_fsrVersionId;          // ffxOverrideVersion ([upscale] FsrVersion), 0 = vyber ffx API
static uint64_t g_fsr31Id;               // nejnovejsi verze "3.1.x" z nabidky ffx API (zaloha, kdyz vychozi nejde)
static std::string g_fsr31Name;
static std::string g_fsrVersionName;     // verze, kterou ffx API pro kontext vybralo (log, helperUpscalerName)
static std::string g_dlssVersion;        // verze skutecne nactene nvngx_dlss ("310.9.16"; "" = zatim nezjistena)
static bool g_dlssVersionTried;
static float g_fsrLoggedNear = -1.0f, g_fsrLoggedFar, g_fsrLoggedFov;  // parametry kamery pro FSR (log pri zmene)
// MV pohyblivych objektu (od verze 9): pocitadla mv.comp v mapovanem bufferu (binding 10), na slot kObjStatPerSlot
// hodnot uint = 6 poli po 64 kosich (prijato, odmitnuto hloubkou, validace pocet / soucet / maximum v 1/256 px,
// validace odmitnuto hloubkou). Ctou se se zpozdenim, az dobehne fence slotu (CollectObjStats; v prikazech je bariera
// SHADER_WRITE -> HOST_READ); prumery jdou do logu kazdych ~5 s, do sdilene pameti vse krome odmitnutych statickych.
const uint32_t kObjStatBuckets = 64;
// + (v25a) zbran v ruce: pixelu, s MV objektu, soucet |MV| (1/256 px), fotometricka chyba s MV / s MV = 0 (1/1024)
// + [dlaa] LightHistoryFix (light.comp): pole 11 = pixely s MV mimo obraz, pole 12 = bloky v pohybu s platnou historii,
//   pole 13: [0] bloky v pohybu s poklesem nad prahem, [1] bloky v pohybu, [2] s narustem nad prahem (celkem za snimek;
//   pruchod pixelu podle nich pozna plosnou zmenu svetla)
const uint32_t kObjStatPerSlot = 14 * kObjStatBuckets;
static VkBuffer g_objStatBuf;
static VkDeviceMemory g_objStatMem;
static uint32_t* g_objStatPtr;
static bool g_objSlotUsed[kSlots];               // slot ma v pocitadlech data snimku s MV objektu
static uint64_t g_objAcc, g_objRej, g_objValN, g_objValSum, g_objValRej;
static uint32_t g_objValMax, g_objFrames;
static uint64_t g_vmPx, g_vmAcc, g_vmMv, g_vmE1, g_vmE0;
static float g_objTolLogged;
static uint32_t g_loggedObjMode = UINT32_MAX;    // naposledy zalogovany objMvMode od proxy
// [dlaa] LightHistoryFix: stav bloku 8 x 8 px (RGBA16F, light.comp) stridave 0 / 1, vazby 15 (cteni) a 16 (zapis);
// jas bloku tohoto snimku (pruchod 1a -> 1b) ve vazbe 17. Vytvari se az pri prvnim pouziti (EnsureLightImg), rusi
// v DestroySized. Pocitadla ve stejnem bufferu jako MV objektu.
static VkPipeline g_lightPipe;
static bool g_lightPipeOk;
static OwnImg g_lightImg[2], g_lightBlkImg;
static bool g_lightOk, g_lightPending, g_lightValid, g_lightInit;
static uint32_t g_lightPar;                      // do ktereho obrazu se zapisuje tento snimek
static float g_lightPrevJit[2];
static uint64_t g_lightStillMs;                  // od kdy kamera stoji (0 = v pohybu)
static bool g_lightSlotUsed[kSlots];
static uint64_t g_lightPx, g_lightBlk, g_lightPxTotal, g_lightBlkTotal;
static uint32_t g_lightFrames, g_lightFramesMarked, g_lightPxMax, g_lightPxMaxTotal, g_lightNew, g_lightOverArea;
static uint32_t g_lightSlotPx[kSlots], g_lightSlotBlk[kSlots];  // velikost renderu a mrizky bloku snimku ve slotu
// [dlaa] LightHistoryMethod=1 (light2.comp): stav bloku 2x (vazby 18 cteni / 19 zapis), bloky snimku (vazba 20).
// Pocty mezi snimky (plosna zmena) za pocitadly slotu: kLight2Tail = 2 x 4 uint podle parity (CPU je nenuluje).
// Statistika slotu v poli 13: [4] platne bloky, [5] / [6] vystup jasnejsi / tmavsi nez okoli vstupu nad prahem,
// [7] / [8] soucet log2 rozdilu * 1024, [9] pixely s MV mimo obraz.
const uint32_t kLight2Tail = 8;
struct Light2Push {  // push konstanty light2.comp
    float rows[16];
    float size[2], jitter[2], prevJitter[2];
    float thresh, latchStep, vmDepth;
    uint32_t flags, statBase, tailBase;
    float maxArea;
};
static_assert(sizeof(Light2Push) <= 116, "Light2Push");
static VkPipeline g_light2Pipe, g_light2ScPipe;
// [dlaa] WeaponTrailFix (weapontrail.comp): vzdalenost pixelu od zbrane v ruce, R8 velikosti vstupu, stridave 0 / 1
// (vazba 23). Bez volby se nevytvari nic (ani vazba a pipeline). Statistika slotu: pole 13, [10] = oznacene pixely,
// [11] = pixely pasu u zbrane s MV zbrane.
static VkPipeline g_wtPipe;
static VkPipeline g_depthWtPipe;  // depthmin.comp WEAPON: min 3x3 bez pixelu zbrane v ruce (DepthMode=1 se zapnutou opravou)
// WeaponTrailFix v tomto snimku: -1 (auto) jen s presetem K, stejne jako LightFixActive
static bool WeaponTrailActive() { return g_cfg.weaponTrail && (!g_cfg.weaponTrailAuto || DlssPresetIsK()); }
static int g_wtLogged = -1;       // posledni zalogovany stav WeaponTrailActive (auto: zmena presetu)
static bool g_wtPipeOk, g_wtPending, g_wtOk, g_wtValid, g_wtInit;
static OwnImg g_wtImg[2];
static uint32_t g_wtPar;  // do ktereho obrazu se zapisuje tento snimek
static float g_wtPrevJit[2];
static bool g_wtSlotUsed[kSlots];
static uint64_t g_wtPx, g_wtEdge;
static uint32_t g_wtFrames, g_wtFramesMarked, g_wtPxMax;
// [dlaa] LightDemod (demod.comp): mrizka bloku 8 x 8 px velikosti vstupu, RGBA16F (vazby 21 a 22)
static VkPipeline g_demPipe, g_demOutPipe;
static VkPipeline g_linDemPipe, g_linScDemPipe, g_alphaHdrDemPipe, g_alphaHdrScDemPipe;  // varianty DEM
static bool g_demPipeOk, g_demPending, g_demOk, g_demInit;
static bool g_light2PipeOk;
static OwnImg g_light2Img[2], g_light2BlkImg;
static OwnImg g_demImg[2];
struct DemPush {  // demod.comp
    uint32_t flags;
    int32_t gw, gh, radius, rw, rh, ow, oh;
    float pw;  // sila s (exponent L)
    int32_t radiusWide;  // polomer sirokeho okoli v blocich (LightDemodWide), 0 = vypnuto
    float ga;            // pruchod 256: vaha noveho prumeru sceny (1 = bez vyhlazeni)
    float gb;            // pruchod 256: podil urovne sceny v log2 (LightDemodGlobal)
    float vmDepth;       // pruchod 1 s bitem 512: hloubka <= vmDepth = zbran v ruce (LightDemodWeapon)
};
static_assert(sizeof(DemPush) <= 116, "DemPush");
static bool g_light2Ok, g_light2Pending, g_light2Valid, g_light2Init;
static uint32_t g_light2Par;
static float g_light2PrevJit[2];
static uint64_t g_light2MoveMs;                  // posledni snimek s pohybem kamery (GetTickCount64)
static LARGE_INTEGER g_light2Qpc;                // cas minuleho snimku s pruchody (drzeni oznaceni)
static bool g_light2SlotUsed[kSlots], g_light2SlotMark[kSlots];
static uint32_t g_light2SlotPx[kSlots];
static uint64_t g_l2Blk, g_l2Exc, g_l2Dfc, g_l2SumE, g_l2SumD, g_l2Px, g_l2PxTotal;
static uint32_t g_l2Frames, g_l2FramesMarked, g_l2MarkFrames, g_l2PxMax, g_l2PxMaxTotal, g_l2OverArea, g_l2ExcMaxPm;
// Limit cekani na vlastni GPU praci: snimek trva milisekundy, ale na pomalem PC (strankovani VRAM pri nacitani mapy,
// karta se 4-6 GB) muze GPU stat i sekundy. Skutecne zaseknuti GPU konci pres TDR ztratou zarizeni
// (VK_ERROR_DEVICE_LOST), takze dlouhy limit je jen pojistka. Pri ztracenem zarizeni hry by semafor od proxy nemusel
// prijit nikdy - helper pak skonci s chybou misto nekonecneho cekani (proxy most vypne). Strazce proxy ceka dele
// (30 s, interop.cpp), aby chybu nahlasil helper sam.
static const uint64_t kGpuTimeoutNs = 20000000000ull;
static const uint64_t kGpuStepNs = 2000000000ull;  // po tomto kroku se cekani zaloguje (WARN) a pokracuje

// Dlouha prace hlavniho vlakna helperu (blokuje potvrzovani snimku mostu: vytvoreni DLSS / FSR / generatoru FG,
// import, zalozni prechody, konec prezentace): proxy ji po tu dobu nebere jako selhani helperu. helperBusyTick se
// obnovuje kazdych 0,5 s z vlastniho vlakna (proxy bere za busy tick mladsi nez 30 s), takze pomale PC nema pevny
// strop - jen pojistku kBusyBeatMaxMs na jednu praci (zaseknuti), pak tick starne a proxy rozhodne podle svych limitu.
static std::mutex g_busyMx;
static int g_busyDepth;
static ULONGLONG g_busySince;
static const ULONGLONG kBusyBeatMaxMs = 180000;
static DWORD WINAPI BusyBeatProc(void*) {
    for (;;) {
        Sleep(500);
        std::lock_guard<std::mutex> lk(g_busyMx);
        if (g_busyDepth > 0 && g_sh && GetTickCount64() - g_busySince < kBusyBeatMaxMs) {
            g_sh->helperBusyTick = GetTickCount() | 1u;
            MemoryBarrier();
        }
    }
}
struct BusyScope {
    const char* what;
    explicit BusyScope(const char* w = nullptr) : what(w) {
        MsLock(g_busyMx, MS_LOCK);
        std::lock_guard<std::mutex> lk(g_busyMx, std::adopt_lock);
        if (g_busyDepth++ == 0) {
            static bool s_thread;
            if (!s_thread) {
                s_thread = true;
                HANDLE h = CreateThread(nullptr, 0, BusyBeatProc, nullptr, 0, nullptr);
                if (h) CloseHandle(h);
            }
            g_busySince = GetTickCount64();
            if (g_sh) g_sh->helperBusyTick = GetTickCount() | 1u;
        }
        MemoryBarrier();
    }
    ~BusyScope() {
        MemoryBarrier();
        MsLock(g_busyMx, MS_LOCK);
        std::lock_guard<std::mutex> lk(g_busyMx, std::adopt_lock);
        if (--g_busyDepth == 0) {
            if (g_sh) g_sh->helperBusyTick = 0;
            const ULONGLONG ms = GetTickCount64() - g_busySince;
            if (ms >= 5000) Log("WARN: dlouha prace hlavniho vlakna%s%s trvala %.1f s (pomale PC / nacitani?)",
                                what ? " " : "", what ? what : "", ms / 1000.0);
        }
    }
};

// Cekani na fence po krocich s logem (do limitNs). VK_TIMEOUT az po celem limitu.
static VkResult WaitFenceLong(VkFence f, uint64_t limitNs, const char* what) {
    VkResult r = MsWaitFence(vk.vkWaitForFences, g_dev, f, kGpuStepNs < limitNs ? kGpuStepNs : limitNs);
    if (r != VK_TIMEOUT || limitNs <= kGpuStepNs) return r;
    const ULONGLONG t0 = GetTickCount64() - kGpuStepNs / 1000000ull;
    BusyScope busy;  // pomale GPU: proxy to po dobu cekani nebere jako selhani helperu (limit hlida tato funkce)
    Log("WARN: %s: GPU zatim nedobehla (%.0f s) - cekam dal, nejvys %.0f s (pomale GPU / nacitani?)", what,
        kGpuStepNs / 1e9, limitNs / 1e9);
    while (r == VK_TIMEOUT && (GetTickCount64() - t0) * 1000000ull < limitNs)
        r = vk.vkWaitForFences(g_dev, 1, &f, VK_TRUE, kGpuStepNs);
    Log("%s: GPU %s po %.1f s (VkResult %d)", what, r == VK_SUCCESS ? "dobehla" : "NEDOBEHLA",
        (GetTickCount64() - t0) / 1000.0, (int)r);
    return r;
}

// Hloubka DLSS (BMSD_DEPTH_*), stejne nazvy jako v logu proxy
static const char* DepthName(uint32_t m) {
    static const char* names[BMSD_DEPTH_COUNT] = {"puvodni", "min 3x3", "konstantni (test)"};
    return m < BMSD_DEPTH_COUNT ? names[m] : "?";
}

// Rezim DLSS (NVSDK_NGX_PerfQuality_Value), stejne nazvy jako v logu proxy
static const char* PerfName(int32_t v) {
    static const char* names[] = {"Performance", "Balanced", "Quality", "Ultra Performance", "Ultra Quality", "DLAA"};
    return v >= 0 && v < 6 ? names[v] : "?";
}

// Vychozi preset SDK 310 podle rezimu (nvsdk_ngx_defs.h): K pro DLAA/Quality/Balanced, M Performance, L Ultra Perf
static const char* DefaultPresetFor(int32_t v) {
    switch (v) {
    case NVSDK_NGX_PerfQuality_Value_MaxPerf: return "M";
    case NVSDK_NGX_PerfQuality_Value_UltraPerformance: return "L";
    case NVSDK_NGX_PerfQuality_Value_UltraQuality: return "?";
    default: return "K";
    }
}

// S do logu: 1.0, 1.33, 1.5, 1.72, 2.0, 3.0
static std::string ScaleStr(float s) {
    char b[32];
    snprintf(b, sizeof b, "%.2f", s);
    std::string r = b;
    while (r.size() > 3 && r.back() == '0') r.pop_back();
    return r;
}

// Pozadavek proxy na S: 1 .. 3 (vic DLSS ani nase zmenseni s kMaxTaps neumi), jinak 1
static float SanitizeScale(float s) { return s >= 1.0001f && s <= 3.0001f ? s : 1.0f; }

static void NVSDK_CONV NgxLogCallback(const char* message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature) {
    std::string m = message ? message : "";
    while (!m.empty() && (m.back() == '\n' || m.back() == '\r')) m.pop_back();
    Log("NGX: %s", m.c_str());
}

static NVSDK_NGX_FeatureDiscoveryInfo NgxDiscoveryInfo() {
    NVSDK_NGX_FeatureDiscoveryInfo di = {};
    di.SDKVersion = NVSDK_NGX_Version_API;
    di.FeatureID = NVSDK_NGX_Feature_SuperSampling;
    di.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
    di.Identifier.v.ProjectDesc.ProjectId = kProjectId;
    di.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
    di.Identifier.v.ProjectDesc.EngineVersion = kEngineVersion;
    di.ApplicationDataPath = g_dir.c_str();
    di.FeatureInfo = &g_ngxCommon;
    return di;
}

static void SetupNgxCommon() {
    g_ngxPaths[0] = g_dir.c_str();  // nvngx_dlss.dll lezi vedle helperu
    g_ngxCommon = {};
    g_ngxCommon.PathListInfo.Path = g_ngxPaths;
    g_ngxCommon.PathListInfo.Length = 1;
    g_ngxCommon.LoggingInfo.LoggingCallback = NgxLogCallback;
    g_ngxCommon.LoggingInfo.MinimumLoggingLevel = g_cfg.ngxLog >= 2   ? NVSDK_NGX_LOGGING_LEVEL_VERBOSE
                                                  : g_cfg.ngxLog == 1 ? NVSDK_NGX_LOGGING_LEVEL_ON
                                                                      : NVSDK_NGX_LOGGING_LEVEL_OFF;
    g_ngxCommon.LoggingInfo.DisableOtherLoggingSinks = false;
}

static void AddName(std::vector<std::string>& list, const char* name) {
    for (const std::string& s : list)
        if (s == name) return;
    list.push_back(name);
}

// Ze seznamu pozadovanych rozsireni vybere dostupna, chybejici zaloguje.
static std::vector<const char*> FilterExts(const std::vector<std::string>& want,
                                           const std::vector<VkExtensionProperties>& avail, const char* what) {
    std::vector<const char*> out;
    for (const std::string& w : want) {
        bool ok = false;
        for (const VkExtensionProperties& a : avail) ok = ok || w == a.extensionName;
        if (ok)
            out.push_back(w.c_str());
        else
            Log("WARN: %s rozsireni %s neni dostupne", what, w.c_str());
    }
    return out;
}

static bool InitVulkan() {
    // Jen ze System32 (zavadec Vulkanu instaluje ovladac GPU), ne ze slozky hry / helperu
    HMODULE dll = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return Error("vulkan-1.dll (64-bit) not found in System32 - GPU driver without Vulkan?"), false;
    vk.vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)GetProcAddress(dll, "vkGetInstanceProcAddr");
    vk.vkCreateInstance = (PFN_vkCreateInstance)vk.vkGetInstanceProcAddr(nullptr, "vkCreateInstance");
    vk.vkEnumerateInstanceExtensionProperties = (PFN_vkEnumerateInstanceExtensionProperties)vk.vkGetInstanceProcAddr(
        nullptr, "vkEnumerateInstanceExtensionProperties");
    if (!vk.vkCreateInstance || !vk.vkEnumerateInstanceExtensionProperties)
        return Error("vulkan-1.dll bez zakladnich funkci"), false;

    // Rozsireni instance, ktera chce NGX (dotaz jde i pred NVSDK_NGX_VULKAN_Init)
    NVSDK_NGX_FeatureDiscoveryInfo di = NgxDiscoveryInfo();
    std::vector<std::string> instWant;
    {
        uint32_t n = 0;
        VkExtensionProperties* props = nullptr;
        NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&di, &n, &props);
        if (NVSDK_NGX_FAILED(r))
            Log("WARN: NGX nevratilo rozsireni instance: %s", NgxStr(r).c_str());
        for (uint32_t i = 0; props && i < n; ++i) AddName(instWant, props[i].extensionName);
        std::string list;
        for (const std::string& s : instWant) list += " " + s;
        Log("NGX chce rozsireni instance:%s", list.empty() ? " (zadna)" : list.c_str());
    }
    NVSDK_NGX_FeatureDiscoveryInfo diFg = di;  // Frame Generation (jen s fgPresenter)
    diFg.FeatureID = NVSDK_NGX_Feature_FrameGeneration;
    if (g_fgPresenter) {
        // Prezentace v helperu: surface + swapchain; rozsireni, ktera chce NGX pro DLSS-G
        AddName(instWant, VK_KHR_SURFACE_EXTENSION_NAME);
        AddName(instWant, VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
        uint32_t m = 0;
        VkExtensionProperties* props = nullptr;
        NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&diFg, &m, &props);
        if (NVSDK_NGX_FAILED(r)) Log("WARN: NGX nevratilo rozsireni instance pro DLSS-G: %s", NgxStr(r).c_str());
        for (uint32_t i = 0; props && i < m; ++i) AddName(instWant, props[i].extensionName);
    }
    uint32_t n = 0;
    vk.vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> instAvail(n);
    vk.vkEnumerateInstanceExtensionProperties(nullptr, &n, instAvail.data());
    instAvail.resize(n);
    if (g_fgPresenter && wcstol(IniStr(L"fg", L"PresentTiming", L"0").c_str(), nullptr, 0) != 0)
        AddName(instWant, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);  // [fg] PresentTiming=1 (jen mereni)
    std::vector<const char*> instExts = FilterExts(instWant, instAvail, "instance");
    for (const char* e : instExts) g_ptCaps2Ext = g_ptCaps2Ext || !strcmp(e, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME);

    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "bms_dlss_helper", 1, "bms-dlss", 1,
                             VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app};
    ici.enabledExtensionCount = (uint32_t)instExts.size();
    ici.ppEnabledExtensionNames = instExts.data();
    VkResult r = vk.vkCreateInstance(&ici, nullptr, &g_inst);
    if (r != VK_SUCCESS) return Error("vkCreateInstance selhal %d", r), false;
#define LOADI(n)                                                   \
    vk.n = (PFN_##n)vk.vkGetInstanceProcAddr(g_inst, #n);          \
    if (!vk.n) return Error("chybi funkce %s", #n), false;
    VK_INST_FUNCS(LOADI)
#undef LOADI

    uint32_t count = 0;
    vk.vkEnumeratePhysicalDevices(g_inst, &count, nullptr);
    VkPhysicalDevice pds[16];
    count = count > 16 ? 16 : count;
    vk.vkEnumeratePhysicalDevices(g_inst, &count, pds);
    uint32_t apiVersion = 0;
    // Vsechna GPU do logu (hybridni notebooky: DXVK a tedy i helper muze bezet na integrovane grafice)
    static const char* const kType[] = {"jine", "integrovana", "diskretni", "virtualni", "CPU"};
    VkPhysicalDeviceType myType = VK_PHYSICAL_DEVICE_TYPE_OTHER;
    uint32_t myVendor = 0;
    char myName[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE] = "";
    bool otherDiscrete = false, otherNvidia = false;
    char otherName[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE] = "";
    for (uint32_t i = 0; i < count; ++i) {
        VkPhysicalDeviceIDProperties idp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &idp};
        vk.vkGetPhysicalDeviceProperties2(pds[i], &p2);
        const VkPhysicalDeviceProperties& pp = p2.properties;
        const bool match = !g_pd && !memcmp(idp.deviceUUID, g_sh->deviceUUID, 16);
        const unsigned char* u = idp.deviceUUID;
        const unsigned char* l = idp.deviceLUID;
        Log("GPU %u: %s (%s, vendor 0x%04X), UUID %02x%02x%02x%02x..., LUID %s%02x%02x%02x%02x%02x%02x%02x%02x%s", i,
            pp.deviceName, pp.deviceType <= 4 ? kType[pp.deviceType] : "?", pp.vendorID, u[0], u[1], u[2], u[3],
            idp.deviceLUIDValid ? "" : "(neplatne) ", l[7], l[6], l[5], l[4], l[3], l[2], l[1], l[0],
            match ? " <- DXVK" : "");
        if (match) {
            g_pd = pds[i];
            apiVersion = pp.apiVersion;
            myType = pp.deviceType;
            myVendor = pp.vendorID;
            snprintf(myName, sizeof myName, "%s", pp.deviceName);
            Log("GPU: %s (shoda UUID s DXVK), Vulkan %u.%u, ovladac 0x%X", pp.deviceName,
                VK_API_VERSION_MAJOR(apiVersion), VK_API_VERSION_MINOR(apiVersion), pp.driverVersion);
        } else if (memcmp(idp.deviceUUID, g_sh->deviceUUID, 16)) {
            if (pp.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU || pp.vendorID == 0x10DE) {
                if (!otherName[0] || pp.vendorID == 0x10DE) snprintf(otherName, sizeof otherName, "%s", pp.deviceName);
            }
            otherDiscrete = otherDiscrete || pp.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
            otherNvidia = otherNvidia || pp.vendorID == 0x10DE;
        }
    }
    if (!g_pd) return Error("GPU se shodnym UUID jako DXVK nenalezena (seznam GPU vyse)"), false;
    // Hra (DXVK) bezi na integrovane grafice nebo na GPU bez DLSS, prestoze je v systemu vykonnejsi / NVIDIA karta:
    // vysvetleni do logu, helperMsg a menu (nastaveni Windows: Grafika -> bms.exe -> Vysoky vykon)
    int gpuHint = 0;
    if (myType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU && otherDiscrete) gpuHint = 1;
    else if (myVendor != 0x10DE && otherNvidia) gpuHint = 2;
    {  // test hlasky bez hybridniho notebooku: BMS_DLSS_TEST_GPUHINT=1|2
        wchar_t t[8] = L"";
        if (GetEnvironmentVariableW(L"BMS_DLSS_TEST_GPUHINT", t, 8) && (t[0] == L'1' || t[0] == L'2')) {
            gpuHint = t[0] - L'0';
            if (!otherName[0]) snprintf(otherName, sizeof otherName, "%s", "(test)");
            Log("test: BMS_DLSS_TEST_GPUHINT=%d", gpuHint);
        }
    }
    g_sh->helperGpuHint = gpuHint;
    if (gpuHint) {
        Log("POZOR: hra bezi na %s (%s), v systemu je i %s. DLSS%s jen na vykonne karte: ve Windows Nastaveni -> "
            "System -> Obrazovka -> Grafika nastav bms.exe na Vysoky vykon (pripadne v ovladaci NVIDIA / AMD) a "
            "hru restartuj.",
            myName, gpuHint == 1 ? "integrovana grafika" : "GPU bez DLSS", otherName,
            gpuHint == 1 ? ", DLSS-G a rychle FSR" : " a DLSS-G");
        snprintf(g_sh->helperMsg, sizeof g_sh->helperMsg,
                 "hra bezi na %s (%s) - nastav bms.exe na vykonnou GPU (Windows: Nastaveni -> Grafika)", myName,
                 gpuHint == 1 ? "integrovana grafika" : "bez DLSS");
    }

    uint32_t qfCount = 0;
    vk.vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &qfCount, nullptr);
    VkQueueFamilyProperties qfp[32];
    qfCount = qfCount > 32 ? 32 : qfCount;
    vk.vkGetPhysicalDeviceQueueFamilyProperties(g_pd, &qfCount, qfp);
    for (uint32_t i = 0; i < qfCount && g_qf == UINT32_MAX; ++i)
        if (qfp[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) g_qf = i;  // graphics family umi i compute
    if (g_qf != UINT32_MAX && qfp[g_qf].timestampValidBits) {
        VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        vk.vkGetPhysicalDeviceProperties2(g_pd, &p2);
        g_tsPeriod = p2.properties.limits.timestampPeriod;
    }

    // Rozsireni zarizeni: nase (sdileni s DXVK) + ta, ktera chce NGX
    // VK_EXT_memory_budget jen pro log VRAM helperu (nepovinne)
    std::vector<std::string> devWant = {VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME,
                                        VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME,
                                        VK_EXT_MEMORY_BUDGET_EXTENSION_NAME};
    {
        uint32_t m = 0;
        VkExtensionProperties* props = nullptr;
        NVSDK_NGX_Result nr = NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(g_inst, g_pd, &di, &m, &props);
        if (NVSDK_NGX_FAILED(nr))
            Log("WARN: NGX nevratilo rozsireni zarizeni: %s", NgxStr(nr).c_str());
        std::string list;
        for (uint32_t i = 0; props && i < m; ++i) {
            AddName(devWant, props[i].extensionName);
            list += std::string(" ") + props[i].extensionName;
        }
        Log("NGX chce rozsireni zarizeni:%s", list.empty() ? " (zadna)" : list.c_str());
    }
    const bool wantPt = g_fgPresenter && wcstol(IniStr(L"fg", L"PresentTiming", L"0").c_str(), nullptr, 0) != 0;
    if (g_fgPresenter) {
        AddName(devWant, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        uint32_t m = 0;
        VkExtensionProperties* props = nullptr;
        NVSDK_NGX_Result nr = NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(g_inst, g_pd, &diFg, &m, &props);
        if (NVSDK_NGX_FAILED(nr)) Log("WARN: NGX nevratilo rozsireni zarizeni pro DLSS-G: %s", NgxStr(nr).c_str());
        std::string list;
        for (uint32_t i = 0; props && i < m; ++i) {
            AddName(devWant, props[i].extensionName);
            list += std::string(" ") + props[i].extensionName;
        }
        Log("NGX chce rozsireni zarizeni pro DLSS-G:%s", list.empty() ? " (zadna)" : list.c_str());
        // FSR Frame Generation: 3 z 18 shaderu deklaruji SPIR-V ComputeDerivativeGroupLinearKHR (spike
        // tools/spike_ffg: NVIDIA to nevynucuje, vzorovy framework AMD rozsireni zapina). Zapnout, kdyz ho GPU ma.
        AddName(devWant, VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME);
        // [fg] PresentTiming=1 (jen mereni skutecneho zobrazeni, vychozi vyp): VK_EXT_present_timing + present_id2
        if (wantPt) {
            AddName(devWant, VK_KHR_PRESENT_ID_2_EXTENSION_NAME);
            AddName(devWant, VK_EXT_PRESENT_TIMING_EXTENSION_NAME);
            AddName(devWant, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
        }
    }
    // [fg] HelperQueuePriority (ladeni, vychozi 0): globalni priorita front helperu 1 = HIGH, 2 = REALTIME (kopie pro
    // zobrazeni v procesu hry nema na GPU cekat za renderem hry)
    const int qPrio = (int)wcstol(IniStr(L"fg", L"HelperQueuePriority", L"0").c_str(), nullptr, 0);
    if (qPrio > 0) AddName(devWant, "VK_KHR_global_priority");
    n = 0;
    vk.vkEnumerateDeviceExtensionProperties(g_pd, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> devAvail(n);
    vk.vkEnumerateDeviceExtensionProperties(g_pd, nullptr, &n, devAvail.data());
    devAvail.resize(n);
    std::vector<const char*> devExts = FilterExts(devWant, devAvail, "zarizeni");
    for (const char* e : devExts) g_memBudget = g_memBudget || !strcmp(e, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);

    // Vlastnosti: zapneme vse, co GPU umi (NGX a shader s rg32f storage obrazem), krome robustnosti
    // (ta jen zpomaluje).
    const bool has13 = apiVersion >= VK_API_VERSION_1_3;
    VkPhysicalDeviceVulkan13Features f13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
                                            has13 ? &f13 : nullptr};
    VkPhysicalDeviceVulkan11Features f11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12};
    VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f11};
    vk.vkGetPhysicalDeviceFeatures2(g_pd, &f2);
    if (!f12.timelineSemaphore) return Error("GPU neumi timeline semafory"), false;
    // [fg] HelperRobust=1 (ladeni, vychozi 0): robustnost bufferu a obrazu podle GPU nechat zapnutou - hledani pristupu
    // mimo rozsah (TDR "MMU Fault" pri startu s FG, docs/kontrolni-seznam.md)
    if (wcstol(IniStr(L"fg", L"HelperRobust", L"0").c_str(), nullptr, 0) != 0) {
        Log("ladeni: robustnost zarizeni helperu zapnuta (robustBufferAccess %u, robustImageAccess %u)",
            f2.features.robustBufferAccess, f13.robustImageAccess);
    } else {
        f2.features.robustBufferAccess = VK_FALSE;
        f13.robustImageAccess = VK_FALSE;
    }
    // VK_EXT_buffer_device_address se nesmi kombinovat s jadrovym bufferDeviceAddress (Vulkan 1.2):
    // kdyby ho NGX chtelo, zapne se jeho vlastni struktura misto jadrove.
    VkPhysicalDeviceBufferDeviceAddressFeaturesEXT bdaExt = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_EXT};
    // VK_KHR_compute_shader_derivatives (jen s fgPresenter, viz vyse): vlastnosti podle GPU
    VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR csd = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR};
    for (const char* e : devExts)
        if (!strcmp(e, VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME)) {
            VkPhysicalDeviceFeatures2 q2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &csd};
            vk.vkGetPhysicalDeviceFeatures2(g_pd, &q2);
            csd.pNext = nullptr;
            (has13 ? (VkBaseOutStructure*)&f13 : (VkBaseOutStructure*)&f12)->pNext = (VkBaseOutStructure*)&csd;
            Log("VK_KHR_compute_shader_derivatives: computeDerivativeGroupQuads=%u, computeDerivativeGroupLinear=%u",
                csd.computeDerivativeGroupQuads, csd.computeDerivativeGroupLinear);
        }
    // FSR FG 2x (DLL AMD) ma 3 shadery s ComputeDerivativeGroupLinearKHR. Bez nej se nevypina (ovladace to casto
    // nevynucuji a vypnuti by FSR 2x vzalo i tam, kde funguje) - jen varovani pro diagnostiku; FSR adaptivni ho nepouziva.
    if (g_fgPresenter && !csd.computeDerivativeGroupLinear)
        Log("POZOR: GPU nema computeDerivativeGroupLinear (VK_KHR_compute_shader_derivatives) - FSR 2x muze selhat; "
            "pri potizich pouzij FSR adaptivni nebo FG vypni");
    void* chain = &f2;
    for (const char* e : devExts)
        if (!strcmp(e, VK_EXT_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME)) {
            bdaExt.bufferDeviceAddress = f12.bufferDeviceAddress;
            f12.bufferDeviceAddress = f12.bufferDeviceAddressCaptureReplay = f12.bufferDeviceAddressMultiDevice =
                VK_FALSE;
            bdaExt.pNext = &f2;
            chain = &bdaExt;
        }
    // present_timing (jen s [fg] PresentTiming=1): obe rozsireni a vlastnosti presentTiming + presentId2
    VkPhysicalDevicePresentTimingFeaturesEXT ptf = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT};
    VkPhysicalDevicePresentId2FeaturesKHR pid2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR, &ptf};
    {
        bool hasPt = false, hasId2 = false, hasCal = false;
        for (const char* e : devExts) {
            hasPt = hasPt || !strcmp(e, VK_EXT_PRESENT_TIMING_EXTENSION_NAME);
            hasId2 = hasId2 || !strcmp(e, VK_KHR_PRESENT_ID_2_EXTENSION_NAME);
            hasCal = hasCal || !strcmp(e, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
        }
        if (hasPt || hasId2) {
            VkPhysicalDeviceFeatures2 q2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &pid2};
            vk.vkGetPhysicalDeviceFeatures2(g_pd, &q2);
            const bool ok = hasPt && hasId2 && ptf.presentTiming && pid2.presentId2;
            Log("present_timing: rozsireni %d, present_id2 %d, vlastnosti presentTiming %u (absolutni %u, relativni %u), "
                "presentId2 %u, calibrated_timestamps %d -> %s",
                hasPt, hasId2, ptf.presentTiming, ptf.presentAtAbsoluteTime, ptf.presentAtRelativeTime, pid2.presentId2,
                hasCal, ok ? "zapnuto (jen mereni)" : "NE");
            if (ok) {
                ptf.presentAtAbsoluteTime = ptf.presentAtRelativeTime = VK_FALSE;  // jen zpetna vazba casu
                ptf.pNext = chain;
                chain = &pid2;
                g_ptTimingExt = true;
                g_ptCalibExt = hasCal;
            } else {
                // rozsireni bez vlastnosti se nesmi zapnout bez struktury: vyradit ze seznamu
                devExts.erase(std::remove_if(devExts.begin(), devExts.end(),
                                             [](const char* e) {
                                                 return !strcmp(e, VK_EXT_PRESENT_TIMING_EXTENSION_NAME) ||
                                                        !strcmp(e, VK_KHR_PRESENT_ID_2_EXTENSION_NAME);
                                             }),
                              devExts.end());
            }
        } else if (wantPt) {
            Log("present_timing: ovladac rozsireni VK_EXT_present_timing / VK_KHR_present_id2 nenabizi - bez mereni");
        }
        if (hasCal && !g_ptTimingExt)
            devExts.erase(std::remove_if(devExts.begin(), devExts.end(),
                                         [](const char* e) { return !strcmp(e, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME); }),
                          devExts.end());
    }
    std::string extList;
    for (const char* e : devExts) extList += std::string(" ") + e;
    Log("rozsireni zarizeni:%s", extList.c_str());

    // Druha fronta teze family pro vlakno presentu (blit + vkQueuePresentKHR, ktery muze blokovat omezovac FPS
    // ovladace): odeslani mostu pak na present neceka. Jen s fgPresenter; [fg] SeparateQueue=0 = sdilena pod zamkem.
    const bool twoQueues = g_fgPresenter && qfp[g_qf].queueCount >= 2 &&
                           wcstol(IniStr(L"fg", L"SeparateQueue", L"1").c_str(), nullptr, 0) != 0;
    const float prios[2] = {1.0f, 1.0f};
    VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, g_qf, twoQueues ? 2u : 1u,
                                   prios};
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, chain};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = (uint32_t)devExts.size();
    dci.ppEnabledExtensionNames = devExts.data();
    VkDeviceQueueGlobalPriorityCreateInfoKHR gpri = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR};
    bool hasPrio = false;
    for (const char* e : devExts) hasPrio = hasPrio || !strcmp(e, "VK_KHR_global_priority");
    if (qPrio > 0 && hasPrio) {
        gpri.globalPriority = qPrio >= 2 ? VK_QUEUE_GLOBAL_PRIORITY_REALTIME_KHR : VK_QUEUE_GLOBAL_PRIORITY_HIGH_KHR;
        qci.pNext = &gpri;
    }
    r = vk.vkCreateDevice(g_pd, &dci, nullptr, &g_dev);
    if (qci.pNext && r != VK_SUCCESS) {
        Log("ladeni: vkCreateDevice s globalni prioritou front %d selhal (%d) - bez ni", qPrio, r);
        qci.pNext = nullptr;
        r = vk.vkCreateDevice(g_pd, &dci, nullptr, &g_dev);
    } else if (qPrio > 0) {
        Log("ladeni: globalni priorita front helperu %s %s", qPrio >= 2 ? "REALTIME" : "HIGH",
            qci.pNext ? "zapnuta" : "NEJDE (rozsireni neni)");
    }
    if (r != VK_SUCCESS) return Error("vkCreateDevice selhal %d", r), false;
#define LOADD(n)                                                   \
    vk.n = (PFN_##n)vk.vkGetDeviceProcAddr(g_dev, #n);             \
    if (!vk.n) return Error("chybi funkce %s", #n), false;
    VK_DEV_FUNCS(LOADD)
#undef LOADD
    vk.vkGetDeviceQueue(g_dev, g_qf, 0, &g_queue);
    g_presQueue = g_queue;
    if (twoQueues) vk.vkGetDeviceQueue(g_dev, g_qf, 1, &g_presQueue);

    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                   VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, g_qf};
    if (vk.vkCreateCommandPool(g_dev, &pci, nullptr, &g_pool) != VK_SUCCESS)
        return Error("vkCreateCommandPool selhal"), false;
    VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, g_pool,
                                       VK_COMMAND_BUFFER_LEVEL_PRIMARY, kSlots};
    if (vk.vkAllocateCommandBuffers(g_dev, &cai, g_cmd) != VK_SUCCESS) return Error("alokace cmd bufferu"), false;
    cai.commandBufferCount = 1;
    if (vk.vkAllocateCommandBuffers(g_dev, &cai, &g_initCmd) != VK_SUCCESS) return Error("alokace cmd bufferu"), false;
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    for (int i = 0; i < kSlots; ++i)
        if (vk.vkCreateFence(g_dev, &fci, nullptr, &g_fence[i]) != VK_SUCCESS) return Error("vkCreateFence"), false;
    if (vk.vkCreateFence(g_dev, &fci, nullptr, &g_initFence) != VK_SUCCESS) return Error("vkCreateFence"), false;
    if (g_tsPeriod > 0.0f) {  // nefatalni: bez nich jen chybi mereni casu DLSS a zmenseni
        VkQueryPoolCreateInfo qpci = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0, VK_QUERY_TYPE_TIMESTAMP,
                                      kSlots * kTsPerSlot};
        if (vk.vkCreateQueryPool(g_dev, &qpci, nullptr, &g_qpool) != VK_SUCCESS) g_qpool = VK_NULL_HANDLE;
    }
    if (!g_qpool) Log("WARN: casova razitka nejdou - bez mereni casu DLSS a zmenseni");
    Log("Vulkan zarizeni vytvoreno (fronta family %u, %u rozsireni)", g_qf, (uint32_t)devExts.size());
    return true;
}

static uint32_t DeviceLocalType(uint32_t bits) {
    VkPhysicalDeviceMemoryProperties mp = {};
    vk.vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    for (uint32_t t = 0; t < mp.memoryTypeCount; ++t)
        if ((bits & (1u << t)) && (mp.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) return t;
    return UINT32_MAX;
}

// Pamet viditelna z CPU (pocitadla MV objektu); koherentni = bez vkFlush/vkInvalidate
static uint32_t HostVisibleType(uint32_t bits) {
    const VkMemoryPropertyFlags need = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkPhysicalDeviceMemoryProperties mp = {};
    vk.vkGetPhysicalDeviceMemoryProperties(g_pd, &mp);
    for (uint32_t t = 0; t < mp.memoryTypeCount; ++t)
        if ((bits & (1u << t)) && (mp.memoryTypes[t].propertyFlags & need) == need) return t;
    return UINT32_MAX;
}

static bool FormatHas(VkFormat f, VkFormatFeatureFlags need) {
    VkFormatProperties fp = {};
    vk.vkGetPhysicalDeviceFormatProperties(g_pd, f, &fp);
    return (fp.optimalTilingFeatures & need) == need;
}

// Compute pipeline pro motion vektory. Pri selhani nejde DLAA ani ladeni MV (most bezi dal).
static bool InitCompute() {
    if (!FormatHas(kMvFormat, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) ||
        !FormatHas(kOutFormat, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT) ||
        !(FormatHas(VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) ||
          FormatHas(VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) ||
        !FormatHas(VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT) ||
        !FormatHas(VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {
        Log("CHYBA: GPU nepodporuje potrebne formaty (RG32F/RGBA8 storage, D24S8 nebo D32S8 a RGBA32F sampled)");
        return false;
    }
    g_blitLinearOk = FormatHas(VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                                             VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
    {  // nahrada vyhodnoceni behem tvorby na pozadi (CreateSkipEval): blit vstupu do vystupu upscaleru
        const VkFormatFeatureFlags SRC = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT,
                                   DST = VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        g_skipBlitOk[0] = FormatHas(VK_FORMAT_B8G8R8A8_UNORM, SRC) && FormatHas(kOutFormat, DST);
        g_skipBlitOk[1] = FormatHas(kHdrFormat, SRC | DST);
        g_skipLinear[0] = g_blitLinearOk;
        g_skipLinear[1] = FormatHas(kHdrFormat, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
        if (!g_skipBlitOk[0] || !g_skipBlitOk[1])
            Log("WARN: blit BGRA8 -> RGBA8 (%s) / RGBA16F (%s) nejde - behem tvorby na pozadi se DLSS / FSR nenahrazuje "
                "(vyhodnoceni muze cekat na tvorbu)",
                g_skipBlitOk[0] ? "ano" : "ne", g_skipBlitOk[1] ? "ano" : "ne");
    }
    VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 0.0f;
    if (vk.vkCreateSampler(g_dev, &sci, nullptr, &g_sampler) != VK_SUCCESS) return false;

    // Vazby 5 a 6 (RGBA16F pro vstup HDR) se zapisuji az v EnsureHdr; shadery mv/alpha/sharpen je
    // nepouzivaji, takze nezapsane (nebo po DestroyHdr neplatne) vazby jim nevadi. Totez vazba 7 (R32F hloubka
    // pro DLSS, zapisuje CreateSized jen pri podpore R32F; cte ji jen depthmin.comp) a vazba 8 (vystup DLSS RGBA8
    // velikosti vystupu pri S > 1, zapisuje EnsureBig; cte ji jen downsample.comp bez HDR_IN).
    // Vazby 9 (OBJMV_IN, zapisuje CreateSized) a 10 (pocitadla MV objektu, zapsana niz) cte jen mv.comp.
    // Vazby 11 (MASK_IN) a 12 (maska R8) zapisuje CreateSized, cte / pise jen reactive.comp.
    // Vazby 13 a 14 (pole 2, jas minuleho snimku pro ViewmodelCheck) zapisuje EnsureVmPrev, pouziva jen mv.comp.
    // Vazby 15 a 16 (pole 2, stav bloku pro LightHistoryFix) a 17 (jas bloku) zapisuje EnsureLightImg, pouziva jen
    // light.comp.
    // Vazba 23 (pole 2, WeaponTrailFix) jen se zapnutou volbou: zapisuje EnsureWeaponTrailImg, pouziva weapontrail.comp.
    VkDescriptorSetLayoutBinding b[24] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, &g_sampler},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, &g_sampler},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {5, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {6, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {7, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {8, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {9, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, &g_sampler},
        {10, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {11, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, &g_sampler},
        {12, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {13, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {14, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {15, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {16, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {17, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {18, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {19, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {20, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {21, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {22, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {23, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo dlci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0,
                                            g_cfg.weaponTrail ? 24u : 23u, b};
    if (vk.vkCreateDescriptorSetLayout(g_dev, &dlci, nullptr, &g_dsl) != VK_SUCCESS) return false;
    const VkDescriptorSetLayoutBinding bMv = {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    const VkDescriptorSetLayoutCreateInfo dlciMv = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1,
                                                    &bMv};
    if (vk.vkCreateDescriptorSetLayout(g_dev, &dlciMv, nullptr, &g_dslMv) != VK_SUCCESS) return false;
    const VkDescriptorSetLayout dsls[2] = {g_dsl, g_dslMv};

    VkPushConstantRange pcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 116};  // sizeof(MvPush) (static_assert u MvPush)
    VkPipelineLayoutCreateInfo plci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 2, dsls, 1, &pcr};
    if (vk.vkCreatePipelineLayout(g_dev, &plci, nullptr, &g_pipeLayout) != VK_SUCCESS) return false;

    // Vsechny shadery sdileji layout (kazdy pouziva jen cast vazeb a push konstant).
    auto makePipe = [](const uint32_t* code, size_t size, VkPipeline* out) {
        VkShaderModuleCreateInfo smci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, size, code};
        VkShaderModule sm = VK_NULL_HANDLE;
        if (vk.vkCreateShaderModule(g_dev, &smci, nullptr, &sm) != VK_SUCCESS) return false;
        VkComputePipelineCreateInfo cpci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                      sm, "main"};
        cpci.layout = g_pipeLayout;
        VkResult r = vk.vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpci, nullptr, out);
        vk.vkDestroyShaderModule(g_dev, sm, nullptr);
        return r == VK_SUCCESS;
    };
    if (!makePipe(kMvCompSpv, sizeof kMvCompSpv, &g_pipe)) return false;
    if (!makePipe(kAlphaCompSpv, sizeof kAlphaCompSpv, &g_alphaPipe)) return false;
    if (!makePipe(kSharpenCompSpv, sizeof kSharpenCompSpv, &g_sharpPipe)) return false;

    // Vstup DLSS v linearnim HDR (InputMode 1, 2, 3): bez podpory formatu nebo shaderu jen LDR.
    g_hdrFmtOk = FormatHas(kHdrFormat, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) &&
                 FormatHas(kExpFormat, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT);
    if (!g_hdrFmtOk) {
        Log("WARN: GPU nepodporuje RGBA16F storage/sampled nebo R16F sampled - vstup DLSS HDR (InputMode 1, 2, 3) "
            "pobezi jako 0 (LDR)");
    } else if (!makePipe(kLinearizeCompSpv, sizeof kLinearizeCompSpv, &g_linPipe) ||
               !makePipe(kAlphaHdrCompSpv, sizeof kAlphaHdrCompSpv, &g_alphaHdrPipe)) {
        g_hdrFmtOk = false;
        Log("WARN: shadery pro vstup HDR nejdou vytvorit - InputMode 1, 2, 3 pobezi jako 0 (LDR)");
    }

    // Hloubka pro DLSS (DepthMode 1, 2): bez podpory R32F storage+sampled nebo shaderu jen puvodni hloubka.
    g_depthFmtOk = FormatHas(kDepthFormat, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
    if (!g_depthFmtOk) {
        Log("WARN: GPU nepodporuje R32F storage/sampled - hloubka DLSS (DepthMode 1, 2) pobezi jako 0 (puvodni)");
    } else if (!makePipe(kDepthMinCompSpv, sizeof kDepthMinCompSpv, &g_depthPipe)) {
        g_depthFmtOk = false;
        Log("WARN: shader depthmin.comp nejde vytvorit - DepthMode 1, 2 pobezi jako 0 (puvodni)");
    }

    // Maska reaktivity: bez podpory R8 storage+sampled nebo shaderu bez masky (FSR / DLSS jako ve verzi 13)
    g_reactFmtOk = FormatHas(kReactFormat, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
    if (!g_reactFmtOk) {
        Log("WARN: GPU nepodporuje R8 storage/sampled - maska reaktivity nepujde");
    } else if (!makePipe(kReactiveCompSpv, sizeof kReactiveCompSpv, &g_reactPipe)) {
        g_reactFmtOk = false;
        Log("WARN: shader reactive.comp nejde vytvorit - maska reaktivity nepujde");
    }

    // Supersampling (S > 1): bez pipeline zmenseni jen DLAA. Varianta HDR_IN jen kdyz jde vstup HDR (jinak by
    // vstup HDR stejne bezel jako LDR).
    g_upOk = makePipe(kDownsampleSmallCompSpv, sizeof kDownsampleSmallCompSpv, &g_downPipe[0]) &&
             makePipe(kDownsampleCompSpv, sizeof kDownsampleCompSpv, &g_downPipe[1]);
    if (g_upOk && g_hdrFmtOk &&
        (!makePipe(kDownsampleSmallHdrCompSpv, sizeof kDownsampleSmallHdrCompSpv, &g_downHdrPipe[0]) ||
         !makePipe(kDownsampleHdrCompSpv, sizeof kDownsampleHdrCompSpv, &g_downHdrPipe[1])))
        g_upOk = false;
    if (!g_upOk) Log("WARN: shader downsample.comp nejde vytvorit - OutputScale > 1 pobezi jako 1 (DLAA)");

    // [dlaa] LightHistoryFix: stav bloku RGBA16F storage + sampled; bez podpory nebo shaderu volba nepobezi
    g_lightPipeOk = FormatHas(kHdrFormat, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) &&
                    makePipe(kLightCompSpv, sizeof kLightCompSpv, &g_lightPipe);
    if (!g_lightPipeOk && g_cfg.lightFix && g_cfg.lightMethod != 1)
        Log("WARN: shader light.comp nebo obraz RGBA16F nejde - LightHistoryFix nepobezi");
    g_light2PipeOk = FormatHas(kHdrFormat, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) &&
                     makePipe(kLight2CompSpv, sizeof kLight2CompSpv, &g_light2Pipe) &&
                     makePipe(kLight2ScCompSpv, sizeof kLight2ScCompSpv, &g_light2ScPipe);
    if (!g_light2PipeOk && ((g_cfg.lightFix && g_cfg.lightMethod != 0) || g_cfg.lightMeasure))
        Log("WARN: shader light2.comp nebo obraz RGBA16F nejde - LightHistoryFix (metoda 1) nepobezi");
    g_demPipeOk = FormatHas(kHdrFormat, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) &&
                  makePipe(kDemodCompSpv, sizeof kDemodCompSpv, &g_demPipe) &&
                  makePipe(kDemodOutCompSpv, sizeof kDemodOutCompSpv, &g_demOutPipe) &&
                  makePipe(kLinearizeDemCompSpv, sizeof kLinearizeDemCompSpv, &g_linDemPipe) &&
                  makePipe(kLinearizeScDemCompSpv, sizeof kLinearizeScDemCompSpv, &g_linScDemPipe) &&
                  makePipe(kAlphaHdrDemCompSpv, sizeof kAlphaHdrDemCompSpv, &g_alphaHdrDemPipe) &&
                  makePipe(kAlphaHdrScDemCompSpv, sizeof kAlphaHdrScDemCompSpv, &g_alphaHdrScDemPipe);
    if (!g_demPipeOk && g_cfg.lightDemod && g_cfg.lightFix) Log("WARN: shader demod.comp nebo obraz RGBA16F nejde - LightDemod nepobezi");

    // [dlaa] WeaponTrailFix: jen se zapnutou volbou
    if (g_cfg.weaponTrail) {
        g_wtPipeOk = FormatHas(kReactFormat, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) &&
                     makePipe(kWeaponTrailCompSpv, sizeof kWeaponTrailCompSpv, &g_wtPipe);
        if (!g_wtPipeOk) Log("WARN: shader weapontrail.comp nebo obraz R8 nejde - WeaponTrailFix nepobezi");
        else if (g_depthFmtOk && !makePipe(kDepthMinWeaponCompSpv, sizeof kDepthMinWeaponCompSpv, &g_depthWtPipe)) {
            g_depthWtPipe = VK_NULL_HANDLE;
            Log("WARN: shader depthmin.comp (bez zbrane) nejde vytvorit - DepthMode=1 rozsiri do pozadi i zbran");
        }
    }

    // (+ 2 a 2 + 1: vazby 15, 16 a 17, LightHistoryFix; + 2 a 2 + 1: vazby 18, 19 a 20, metoda 1)
    VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 + 2 + 2 + 2},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8 + 4 + 2 + 2 + 1 + 2 + 1 + 2 + (g_cfg.weaponTrail ? 2u : 0u)},
                                  {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    // 1 hlavni set + set 1 (MV) pro g_mvImg a 3 snapshoty FG
    VkDescriptorPoolCreateInfo dpci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 5, 3, ps};
    if (vk.vkCreateDescriptorPool(g_dev, &dpci, nullptr, &g_descPool) != VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo dsai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, g_descPool, 1, &g_dsl};
    if (vk.vkAllocateDescriptorSets(g_dev, &dsai, &g_descSet) != VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo dsaiMv = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, g_descPool, 1, &g_dslMv};
    if (vk.vkAllocateDescriptorSets(g_dev, &dsaiMv, &g_mvSet) != VK_SUCCESS) return false;

    // Pocitadla MV objektu (mv.comp, vazba 10): maly buffer mapovany do pameti, cast pro kazdy slot
    {
        // (+ kLight2Tail: pocty light2.comp mezi snimky)
        const VkDeviceSize size = ((VkDeviceSize)kSlots * kObjStatPerSlot + kLight2Tail) * sizeof(uint32_t);
        VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, size,
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
        if (vk.vkCreateBuffer(g_dev, &bci, nullptr, &g_objStatBuf) != VK_SUCCESS) return false;
        VkMemoryRequirements req = {};
        vk.vkGetBufferMemoryRequirements(g_dev, g_objStatBuf, &req);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                                   HostVisibleType(req.memoryTypeBits)};
        void* ptr = nullptr;
        if (ai.memoryTypeIndex == UINT32_MAX || vk.vkAllocateMemory(g_dev, &ai, nullptr, &g_objStatMem) != VK_SUCCESS ||
            vk.vkBindBufferMemory(g_dev, g_objStatBuf, g_objStatMem, 0) != VK_SUCCESS ||
            vk.vkMapMemory(g_dev, g_objStatMem, 0, VK_WHOLE_SIZE, 0, &ptr) != VK_SUCCESS || !ptr) {
            Log("CHYBA: buffer pocitadel MV objektu nejde vytvorit");
            return false;
        }
        g_objStatPtr = (uint32_t*)ptr;
        memset(g_objStatPtr, 0, (size_t)size);
        VkDescriptorBufferInfo dbi = {g_objStatBuf, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet bw = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 10, 0, 1,
                                   VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &dbi};
        vk.vkUpdateDescriptorSets(g_dev, 1, &bw, 0, nullptr);
    }
    Log("compute shadery pripraveny (motion vektory %u B, alfa %u B, RCAS %u B SPIR-V; vstup HDR RGBA16F: %s; "
        "hloubka DLSS R32F: %s; supersampling: %s)",
        (unsigned)sizeof kMvCompSpv, (unsigned)sizeof kAlphaCompSpv, (unsigned)sizeof kSharpenCompSpv,
        g_hdrFmtOk ? "ano" : "ne", g_depthFmtOk ? "ano" : "ne", g_upOk ? "ano" : "ne");
    return true;
}

// ---------------------------------------------------------------------------
// [debug] FeatureDelayMode=1 (test): zdrzeni tvorby DLSS feature / FSR kontextu UVNITR NGX / ffx. NGX dostane
// v NVSDK_NGX_VULKAN_Init nase vkGetInstanceProcAddr / vkGetDeviceProcAddr a ffx nase vkDeviceProcAddr
// (VkDeviceContext); vybrane funkce Vulkan, ktere pri tvorbe volaji (kernely VK_NVX_binary_import, pamet, buffery,
// obrazy, pipeline), dostanou zabalene. Prvni zabalene volani z vlakna, ktere prave tvori (FeatureDelayBegin), pred
// predanim ovladaci spi FeatureDelayMs: NGX / ffx je v tu chvili uprostred tvorby se vsim, co si pri ni drzi (vlastni
// zamky). Zamek uvnitr ovladace to nenapodobi (spanek je pred volanim ovladace). Ktere funkce si NGX / ffx pres nas
// vyzadaly a ktere pri tvorbe volaly, jde do logu. Bez FeatureDelayMode=1 se nic nebali (puvodni ukazatele).
// ---------------------------------------------------------------------------
static volatile LONG g_ngxDelayArmed;  // 1 = prvni zabalene volani z g_ngxDelayTid pozdrzi tvorbu
static volatile LONG g_ngxDelayHit;    // zdrzeni v teto tvorbe uz probehlo
static volatile DWORD g_ngxDelayTid;
enum { NH_CUMODULE, NH_CUFUNCTION, NH_ALLOCMEM, NH_BUFFER, NH_IMAGE, NH_VIEW, NH_PIPES, NH_SHADER, NH_DPOOL, NH_DSL,
       NH_PLAYOUT, NH_COUNT };
static const char* const kNhNames[NH_COUNT] = {
    "vkCreateCuModuleNVX", "vkCreateCuFunctionNVX", "vkAllocateMemory",         "vkCreateBuffer",
    "vkCreateImage",       "vkCreateImageView",     "vkCreateComputePipelines", "vkCreateShaderModule",
    "vkCreateDescriptorPool", "vkCreateDescriptorSetLayout", "vkCreatePipelineLayout"};
static PFN_vkVoidFunction g_nhReal[NH_COUNT];  // skutecne funkce zarizeni helperu (NhSetup)
static volatile LONG g_nhAsked[NH_COUNT];      // kolikrat si NGX / ffx funkci pres nas vyzadaly
static volatile LONG g_nhCalls[NH_COUNT];      // volani z tvoriciho vlakna behem natazeneho zdrzeni

static void NgxDelayHit(int i) {
    if (!g_ngxDelayArmed || GetCurrentThreadId() != g_ngxDelayTid) return;
    InterlockedIncrement(&g_nhCalls[i]);
    if (InterlockedExchange(&g_ngxDelayHit, 1)) return;  // spi se jen pri prvnim volani
    Log("TEST: [debug] FeatureDelayMode=1 - tvorba pozdrzena o %d ms uvnitr NGX / ffx (ve volani %s)",
        g_cfg.featureDelayMs, kNhNames[i]);
    Sleep((DWORD)g_cfg.featureDelayMs);
}
template <typename T> static T NhReal(int i) { return reinterpret_cast<T>(g_nhReal[i]); }
static VkResult VKAPI_PTR NhCreateCuModule(VkDevice d, const VkCuModuleCreateInfoNVX* c, const VkAllocationCallbacks* a,
                                           VkCuModuleNVX* o) {
    NgxDelayHit(NH_CUMODULE);
    return NhReal<PFN_vkCreateCuModuleNVX>(NH_CUMODULE)(d, c, a, o);
}
static VkResult VKAPI_PTR NhCreateCuFunction(VkDevice d, const VkCuFunctionCreateInfoNVX* c,
                                             const VkAllocationCallbacks* a, VkCuFunctionNVX* o) {
    NgxDelayHit(NH_CUFUNCTION);
    return NhReal<PFN_vkCreateCuFunctionNVX>(NH_CUFUNCTION)(d, c, a, o);
}
static VkResult VKAPI_PTR NhAllocateMemory(VkDevice d, const VkMemoryAllocateInfo* c, const VkAllocationCallbacks* a,
                                           VkDeviceMemory* o) {
    NgxDelayHit(NH_ALLOCMEM);
    return NhReal<PFN_vkAllocateMemory>(NH_ALLOCMEM)(d, c, a, o);
}
static VkResult VKAPI_PTR NhCreateBuffer(VkDevice d, const VkBufferCreateInfo* c, const VkAllocationCallbacks* a,
                                         VkBuffer* o) {
    NgxDelayHit(NH_BUFFER);
    return NhReal<PFN_vkCreateBuffer>(NH_BUFFER)(d, c, a, o);
}
static VkResult VKAPI_PTR NhCreateImage(VkDevice d, const VkImageCreateInfo* c, const VkAllocationCallbacks* a,
                                        VkImage* o) {
    NgxDelayHit(NH_IMAGE);
    return NhReal<PFN_vkCreateImage>(NH_IMAGE)(d, c, a, o);
}
static VkResult VKAPI_PTR NhCreateImageView(VkDevice d, const VkImageViewCreateInfo* c, const VkAllocationCallbacks* a,
                                            VkImageView* o) {
    NgxDelayHit(NH_VIEW);
    return NhReal<PFN_vkCreateImageView>(NH_VIEW)(d, c, a, o);
}
static VkResult VKAPI_PTR NhCreateComputePipelines(VkDevice d, VkPipelineCache pc, uint32_t n,
                                                   const VkComputePipelineCreateInfo* c, const VkAllocationCallbacks* a,
                                                   VkPipeline* o) {
    NgxDelayHit(NH_PIPES);
    return NhReal<PFN_vkCreateComputePipelines>(NH_PIPES)(d, pc, n, c, a, o);
}
static VkResult VKAPI_PTR NhCreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo* c,
                                               const VkAllocationCallbacks* a, VkShaderModule* o) {
    NgxDelayHit(NH_SHADER);
    return NhReal<PFN_vkCreateShaderModule>(NH_SHADER)(d, c, a, o);
}
static VkResult VKAPI_PTR NhCreateDescriptorPool(VkDevice d, const VkDescriptorPoolCreateInfo* c,
                                                 const VkAllocationCallbacks* a, VkDescriptorPool* o) {
    NgxDelayHit(NH_DPOOL);
    return NhReal<PFN_vkCreateDescriptorPool>(NH_DPOOL)(d, c, a, o);
}
static VkResult VKAPI_PTR NhCreateDescriptorSetLayout(VkDevice d, const VkDescriptorSetLayoutCreateInfo* c,
                                                      const VkAllocationCallbacks* a, VkDescriptorSetLayout* o) {
    NgxDelayHit(NH_DSL);
    return NhReal<PFN_vkCreateDescriptorSetLayout>(NH_DSL)(d, c, a, o);
}
static VkResult VKAPI_PTR NhCreatePipelineLayout(VkDevice d, const VkPipelineLayoutCreateInfo* c,
                                                 const VkAllocationCallbacks* a, VkPipelineLayout* o) {
    NgxDelayHit(NH_PLAYOUT);
    return NhReal<PFN_vkCreatePipelineLayout>(NH_PLAYOUT)(d, c, a, o);
}
static const PFN_vkVoidFunction kNhHooks[NH_COUNT] = {
    (PFN_vkVoidFunction)NhCreateCuModule,       (PFN_vkVoidFunction)NhCreateCuFunction,
    (PFN_vkVoidFunction)NhAllocateMemory,       (PFN_vkVoidFunction)NhCreateBuffer,
    (PFN_vkVoidFunction)NhCreateImage,          (PFN_vkVoidFunction)NhCreateImageView,
    (PFN_vkVoidFunction)NhCreateComputePipelines, (PFN_vkVoidFunction)NhCreateShaderModule,
    (PFN_vkVoidFunction)NhCreateDescriptorPool, (PFN_vkVoidFunction)NhCreateDescriptorSetLayout,
    (PFN_vkVoidFunction)NhCreatePipelineLayout};
static int NhIndex(const char* name) {
    for (int i = 0; name && i < NH_COUNT; ++i)
        if (!strcmp(name, kNhNames[i])) return i;
    return -1;
}
static PFN_vkVoidFunction VKAPI_PTR NhGetDeviceProcAddr(VkDevice d, const char* name) {
    if (name && !strcmp(name, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)NhGetDeviceProcAddr;
    const int i = NhIndex(name);
    if (i >= 0 && g_nhReal[i] && d == g_dev) {
        InterlockedIncrement(&g_nhAsked[i]);
        return kNhHooks[i];
    }
    return vk.vkGetDeviceProcAddr(d, name);
}
static PFN_vkVoidFunction VKAPI_PTR NhGetInstanceProcAddr(VkInstance inst, const char* name) {
    if (name && !strcmp(name, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)NhGetDeviceProcAddr;
    if (name && !strcmp(name, "vkGetInstanceProcAddr")) return (PFN_vkVoidFunction)NhGetInstanceProcAddr;
    const int i = NhIndex(name);
    if (i >= 0 && g_nhReal[i] && inst == g_inst) {  // (funkce zarizeni pres instanci: NGX pouziva jen nase zarizeni)
        InterlockedIncrement(&g_nhAsked[i]);
        return kNhHooks[i];
    }
    return vk.vkGetInstanceProcAddr(inst, name);
}
static bool NhOn() { return g_cfg.featureDelayMode == 1 && g_cfg.featureDelayMs > 0; }
// Jednou pred InitNgx (g_dev zname): skutecne funkce zarizeni pro obaly
static void NhSetup() {
    static bool s_done;
    if (!NhOn() || s_done) return;
    s_done = true;
    for (int i = 0; i < NH_COUNT; ++i) g_nhReal[i] = vk.vkGetDeviceProcAddr(g_dev, kNhNames[i]);
    Log("TEST: [debug] FeatureDelayMode=1 - NGX a ffx dostavaji zabalene vkGetInstanceProcAddr / vkGetDeviceProcAddr");
}
// Ktere zabalene funkce si NGX / ffx vyzadaly (log; po InitNgx a pri tvorbe)
static std::string NhList(volatile LONG* cnt) {
    std::string s;
    for (int i = 0; i < NH_COUNT; ++i)
        if (cnt[i]) {
            char b[64];
            snprintf(b, sizeof b, "%s%s %ldx", s.empty() ? "" : ", ", kNhNames[i], (long)cnt[i]);
            s += b;
        }
    return s.empty() ? std::string("zadna") : s;
}

// NGX + kontrola dostupnosti DLSS. Pri selhani je DLAA nedostupne (most bezi dal).
static bool InitNgx() {
    NhSetup();
    NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init_with_ProjectID(
        kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, kEngineVersion, g_dir.c_str(), g_inst, g_pd, g_dev,
        NhOn() ? NhGetInstanceProcAddr : vk.vkGetInstanceProcAddr, NhOn() ? NhGetDeviceProcAddr : vk.vkGetDeviceProcAddr,
        &g_ngxCommon, NVSDK_NGX_Version_API);
    if (NhOn()) Log("TEST: FeatureDelayMode=1 - po NVSDK_NGX_VULKAN_Init si NGX pres nas vyzadalo zabalene: %s",
                    NhList(g_nhAsked).c_str());
    if (NVSDK_NGX_FAILED(r)) return DlaaFail("NVSDK_NGX_VULKAN_Init selhal: %s", NgxStr(r).c_str()), false;
    g_ngxInit = true;

    NVSDK_NGX_Parameter* caps = nullptr;
    r = NVSDK_NGX_VULKAN_GetCapabilityParameters(&caps);
    if (NVSDK_NGX_FAILED(r) || !caps)
        return DlaaFail("NGX GetCapabilityParameters selhal: %s (stary ovladac?)", NgxStr(r).c_str()), false;
    int needsDriver = 0, available = 0, initResult = 0;
    unsigned drvMajor = 0, drvMinor = 0;
    NVSDK_NGX_Result rNeeds = NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver,
                                                       &needsDriver);
    NVSDK_NGX_Parameter_GetUI(caps, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &drvMajor);
    NVSDK_NGX_Parameter_GetUI(caps, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &drvMinor);
    NVSDK_NGX_Result rAvail = NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_SuperSampling_Available, &available);
    NVSDK_NGX_Result rInit = NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult,
                                                      &initResult);
    g_ngxCaps = caps;  // zustava (callback optimalnich rozmeru pro S > 1), uvolni se na konci
    Log("NGX: DLSS available=%d (%s), needsUpdatedDriver=%d (min %u.%u), featureInitResult=0x%X (%s)", available,
        NVSDK_NGX_SUCCEED(rAvail) ? "ok" : "nelze zjistit", needsDriver, drvMajor, drvMinor, (unsigned)initResult,
        NVSDK_NGX_SUCCEED(rInit) ? "ok" : "nelze zjistit");
    if (NVSDK_NGX_SUCCEED(rNeeds) && needsDriver)
        return DlaaFail("DLSS vyzaduje novejsi ovladac (min %u.%u)", drvMajor, drvMinor), false;
    // FeatureInitResult je NVSDK_NGX_Result: chybovy kod = DLSS se nenacetlo nebo je pro aplikaci zamitnuto
    const bool initFailed = NVSDK_NGX_SUCCEED(rInit) && NVSDK_NGX_FAILED((NVSDK_NGX_Result)initResult);
    if (NVSDK_NGX_FAILED(rAvail) || !available || initFailed) {
        if (initFailed)
            return DlaaFail("DLSS neni dostupne: %s", NgxStr((NVSDK_NGX_Result)initResult).c_str()), false;
        return DlaaFail("DLSS neni dostupne (chybi nvngx_dlss.dll vedle helperu?)"), false;
    }

    r = NVSDK_NGX_VULKAN_AllocateParameters(&g_ngxParams);
    if (NVSDK_NGX_FAILED(r) || !g_ngxParams)
        return DlaaFail("NGX AllocateParameters selhal: %s", NgxStr(r).c_str()), false;
    Log("NGX inicializovano, DLSS dostupne");
    return true;
}

static bool ImportSemaphore(uint64_t handle, VkSemaphore* out) {
    VkSemaphoreTypeCreateInfo sti = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, nullptr,
                                     VK_SEMAPHORE_TYPE_TIMELINE, 0};
    VkSemaphoreCreateInfo sci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &sti};
    if (vk.vkCreateSemaphore(g_dev, &sci, nullptr, out) != VK_SUCCESS) return false;
    VkImportSemaphoreWin32HandleInfoKHR ii = {VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
    ii.semaphore = *out;
    ii.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    ii.handle = (HANDLE)(uintptr_t)handle;
    VkResult r = vk.vkImportSemaphoreWin32HandleKHR(g_dev, &ii);
    CloseHandle(ii.handle);  // NT handle: import nepreviazi vlastnictvi
    return r == VK_SUCCESS;
}

// Volat jen kdyz GPU nic nezpracovava (feature nesmi byt v rozpracovanem cmd bufferu).
static void ReleaseDlss() {
    if (!g_dlss) return;
    NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_ReleaseFeature(g_dlss);
    Log("DLSS feature uvolnena (%s)", NgxStr(r).c_str());
    g_dlss = nullptr;
}

// Volat jen kdyz GPU nic nezpracovava (kontext nesmi byt v rozpracovanem cmd bufferu; jeho obrazy a pohledy zanikaji).
static void ReleaseFsr() {
    if (!g_fsr) return;
    const ffxReturnCode_t r = g_ffxDestroy(&g_fsr, nullptr);
    Log("FSR kontext uvolnen (kod %u)", (unsigned)r);
    g_fsr = nullptr;
}

static void DestroyOwn(OwnImg& o) {
    if (o.view) vk.vkDestroyImageView(g_dev, o.view, nullptr);
    if (o.img) vk.vkDestroyImage(g_dev, o.img, nullptr);
    if (o.mem) vk.vkFreeMemory(g_dev, o.mem, nullptr);
    o = OwnImg();
}

// Obrazy pro vstup HDR. Volat jen kdyz GPU nic nezpracovava. Vazby 5 a 6 descriptor setu pak ukazuji
// na zrusene pohledy; pouzivaji je jen pruchody HDR, a ty bez g_hdrImgOk nebezi.
static void DestroyHdr() {
    for (OwnImg* o : {&g_linImg, &g_hdrOutImg, &g_expImg}) DestroyOwn(*o);
    g_hdrImgOk = false;
}

// Vystup DLSS RGBA8 velikosti vystupu (S > 1, LDR). Volat jen kdyz GPU nic nezpracovava; vazba 8 pak ukazuje
// na zruseny pohled, cte ji jen downsample.comp (LDR), a ten bez g_bigImg.img nebezi.
static void DestroyBig() { DestroyOwn(g_bigImg); }

// Jednorazove prikazy nedobehly (SubmitInitCmd -> VK_TIMEOUT): GPU obrazy mozna jeste pouziva - neuvolnit, jen
// zapomenout (zustanou alokovane do konce helperu; nastava jen po minute stojici GPU).
static void ForgetHdr() {
    for (OwnImg* o : {&g_linImg, &g_hdrOutImg, &g_expImg}) *o = OwnImg();
    g_hdrImgOk = false;
}
static ULONGLONG g_dlssRetryAt;  // DLSS feature nedobehla na GPU (pomale PC): novy pokus (BridgeMessage), 0 = zadny

// Obrazy a pohledy zavisle na rozliseni + DLSS feature. Volat jen kdyz GPU nic nezpracovava.
// Poradi: nejdriv feature (muze odkazovat na pameti obrazu jen behem vyhodnoceni, ale uvolnit ji pred nimi),
// pak obrazy velikosti vystupu (HDR, RGBA8), pak obrazy velikosti vstupu a finalniho obrazu, nakonec pohledy
// na sdilene obrazy (ty rusi volajici az po DestroySized).
static void StabViewsGone();  // stabilizator: sady ukazuji na rusene pohledy (niz)
static void DestroySized() {
    ReleaseDlss();
    ReleaseFsr();
    DestroyHdr();
    DestroyBig();
    for (OwnImg* o : {&g_mvImg, &g_outImg, &g_sharpImg, &g_depthImg, &g_reactImg, &g_vmPrev[0], &g_vmPrev[1],
                      &g_lightImg[0], &g_lightImg[1], &g_lightBlkImg, &g_light2Img[0], &g_light2Img[1], &g_light2BlkImg,
                      &g_demImg[0], &g_demImg[1], &g_wtImg[0], &g_wtImg[1]})
        DestroyOwn(*o);
    if (g_demOk) g_demPending = true;  // vazby 21 a 22: obrazy znovu pri dalsim pouziti (nova velikost)
    g_demOk = false;
    g_vmPrevOk = g_vmPrevValid = false;  // vazby 13 a 14 ted ukazuji na zrusene pohledy
    g_lightOk = g_lightValid = false;    // vazby 15 az 17 taky
    g_light2Ok = g_light2Valid = false;  // vazby 18 az 20 taky
    g_wtOk = g_wtValid = false;          // vazba 23 taky
    StabViewsGone();
    g_depthImgOk = false;  // vazba 7 ted ukazuje na zruseny pohled; depthmin.comp bez g_depthImgOk nebezi
    g_reactImgOk = false;  // vazby 11 a 12 taky
    if (g_maskInView) vk.vkDestroyImageView(g_dev, g_maskInView, nullptr);
    g_maskInView = VK_NULL_HANDLE;
    if (g_colorInView) vk.vkDestroyImageView(g_dev, g_colorInView, nullptr);
    if (g_depthInView) vk.vkDestroyImageView(g_dev, g_depthInView, nullptr);
    if (g_objInView) vk.vkDestroyImageView(g_dev, g_objInView, nullptr);
    g_colorInView = g_depthInView = g_objInView = VK_NULL_HANDLE;
    g_ownOk = false;
}

static VkImageView MakeView(VkImage img, VkFormat fmt, VkImageAspectFlags aspect) {
    VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = img;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = fmt;
    vci.subresourceRange = {aspect, 0, 1, 0, 1};
    VkImageView v = VK_NULL_HANDLE;
    return vk.vkCreateImageView(g_dev, &vci, nullptr, &v) == VK_SUCCESS ? v : VK_NULL_HANDLE;
}

static bool MakeOwnImage(OwnImg& o, VkFormat fmt, VkImageUsageFlags usage, uint32_t w, uint32_t h) {
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = fmt;
    ci.extent = {w, h, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vk.vkCreateImage(g_dev, &ci, nullptr, &o.img) != VK_SUCCESS) return false;
    VkMemoryRequirements req = {};
    vk.vkGetImageMemoryRequirements(g_dev, o.img, &req);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                               DeviceLocalType(req.memoryTypeBits)};
    if (ai.memoryTypeIndex == UINT32_MAX || vk.vkAllocateMemory(g_dev, &ai, nullptr, &o.mem) != VK_SUCCESS)
        return false;
    if (vk.vkBindImageMemory(g_dev, o.img, o.mem, 0) != VK_SUCCESS) return false;
    o.view = MakeView(o.img, fmt, VK_IMAGE_ASPECT_COLOR_BIT);
    o.w = w;
    o.h = h;
    return o.view != VK_NULL_HANDLE;
}

// Cesta upscaleru pres obrazy RGBA16F (g_linImg, g_hdrOutImg): linearni vstup, nebo sdilene obrazy barvy v RGBA16F
static bool FpPath(uint32_t inputMode) { return inputMode != BMSD_INPUT_LDR || g_scIn; }

static bool MakeComputePipe(const uint32_t* code, size_t size, VkPipeline* out) {
    VkShaderModuleCreateInfo smci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, size, code};
    VkShaderModule sm = VK_NULL_HANDLE;
    if (vk.vkCreateShaderModule(g_dev, &smci, nullptr, &sm) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo cpci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, sm, "main"};
    cpci.layout = g_pipeLayout;
    const VkResult r = vk.vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpci, nullptr, out);
    vk.vkDestroyShaderModule(g_dev, sm, nullptr);
    return r == VK_SUCCESS;
}

// Pipeline variant SC (jen se sdilenymi obrazy barvy v RGBA16F, jednou). false = nejdou: snimky pak jdou jako kopie.
static bool EnsureScPipes() {
    if (g_scPipes) return g_scPipes > 0;
    const bool ok = g_hdrFmtOk && FormatHas(kHdrFormat, VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT) &&
                    MakeComputePipe(kLinearizeScCompSpv, sizeof kLinearizeScCompSpv, &g_linScPipe) &&
                    MakeComputePipe(kAlphaHdrScCompSpv, sizeof kAlphaHdrScCompSpv, &g_alphaHdrScPipe) &&
                    MakeComputePipe(kSharpenScCompSpv, sizeof kSharpenScCompSpv, &g_sharpScPipe) &&
                    (!g_upOk ||
                     (MakeComputePipe(kDownsampleSmallHdrScCompSpv, sizeof kDownsampleSmallHdrScCompSpv, &g_downHdrScPipe[0]) &&
                      MakeComputePipe(kDownsampleHdrScCompSpv, sizeof kDownsampleHdrScCompSpv, &g_downHdrScPipe[1])));
    g_scPipes = ok ? 1 : -1;
    Log(ok ? "barva sceny RGBA16F: shadery pro linearni hodnoty v RGBA16F pripraveny"
           : "WARN: barva sceny RGBA16F: shadery nejdou vytvorit - snimky pujdou bez upscaleru (kopie)");
    return ok;
}

// Obrazy velikosti vstupu DLSS (MV, hloubka R32F) a finalniho obrazu (vystup, RCAS). Obrazy velikosti vystupu DLSS
// (S > 1) vytvari az CreateDlss, protoze S muze spadnout na 1.
static bool CreateSized() {
    if (!g_computeOk) return false;
    if (!FormatHas(g_depthFmt, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
        return Log("CHYBA: GPU neumi cist hloubku sceny ve formatu %d", (int)g_depthFmt), false;
    // [bridge] HighPrecision: COLOR_IN je RGBA16F (linearni hodnoty), finalni obrazy helperu taky
    if (g_scIn) EnsureScPipes();
    const VkFormat outFmt = g_scIn ? kHdrFormat : kOutFormat;
    g_colorInView = MakeView(g_img[BMSD_IMG_COLOR_IN].img, g_scIn ? kHdrFormat : VK_FORMAT_B8G8R8A8_UNORM,
                             VK_IMAGE_ASPECT_COLOR_BIT);
    g_depthInView = MakeView(g_img[BMSD_IMG_DEPTH_IN].img, g_depthFmt, VK_IMAGE_ASPECT_DEPTH_BIT);
    g_objInView = MakeView(g_img[BMSD_IMG_OBJMV_IN].img, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT);
    if (!g_colorInView || !g_depthInView || !g_objInView)
        return Log("CHYBA: pohledy na sdilene vstupy nejdou vytvorit"), false;
    if (!MakeOwnImage(g_mvImg, kMvFormat, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, g_inW, g_inH) ||
        !MakeOwnImage(g_outImg, outFmt,
                      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                          (g_skipBlitOk[0] ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0u),  // nahrada vyhodnoceni (blit)
                      g_w, g_h) ||
        !MakeOwnImage(g_sharpImg, outFmt, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, g_w, g_h))
        return Log("CHYBA: vlastni obrazy helperu nejdou vytvorit"), false;

    VkDescriptorImageInfo ii[5] = {{g_sampler, g_depthInView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                   {g_sampler, g_colorInView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                   {VK_NULL_HANDLE, g_mvImg.view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, g_outImg.view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, g_sharpImg.view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet wr[5];
    for (uint32_t i = 0; i < 5; ++i) {
        wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, i, 0, 1,
                 i < 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[i]};
    }
    vk.vkUpdateDescriptorSets(g_dev, 5, wr, 0, nullptr);
    {
        VkWriteDescriptorSet mw = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_mvSet, 0, 0, 1,
                                   VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[2]};
        vk.vkUpdateDescriptorSets(g_dev, 1, &mw, 0, nullptr);
    }
    // OBJMV_IN zustava po cely snimek v GENERAL (prevzeti od DXVK), mv.comp ho cte jen pri objMvCount > 0
    VkDescriptorImageInfo oi = {g_sampler, g_objInView, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet ow = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 9, 0, 1,
                               VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &oi};
    vk.vkUpdateDescriptorSets(g_dev, 1, &ow, 0, nullptr);
    g_ownOk = true;

    // Hloubka pro DLSS (DepthMode 1, 2) a maska reaktivity: az pri prvnim pouziti (EnsureDepthImg / EnsureReactImg
    // v ProcessFrame) - vychozi nastaveni je nepouziva (1440p: ~18 MB VRAM)
    g_depthPending = g_depthFmtOk;
    g_reactPending = g_reactFmtOk;
    g_vmPrevPending = g_depthFmtOk && g_cfg.vmCheck != 0;
    g_lightPending = g_lightPipeOk && g_cfg.lightFix != 0 && g_cfg.lightMethod != 1;
    g_light2Pending = g_light2PipeOk && ((g_cfg.lightFix != 0 && g_cfg.lightMethod != 0) || g_cfg.lightMeasure);
    g_demPending = g_demPipeOk && g_cfg.lightDemod && g_cfg.lightFix != 0;
    g_wtPending = g_wtPipeOk && g_cfg.weaponTrail != 0;
    return true;
}

// [dlaa] WeaponTrailFix: 2 obrazy R8 velikosti vstupu (vzdalenost od zbrane v ruce, tento / minuly snimek). GPU v klidu.
static void EnsureWeaponTrailImg() {
    g_wtPending = false;
    if (!MakeOwnImage(g_wtImg[0], kReactFormat, VK_IMAGE_USAGE_STORAGE_BIT, g_inW, g_inH) ||
        !MakeOwnImage(g_wtImg[1], kReactFormat, VK_IMAGE_USAGE_STORAGE_BIT, g_inW, g_inH)) {
        for (OwnImg& o : g_wtImg) DestroyOwn(o);
        Log("WARN: obrazy pro WeaponTrailFix nejdou vytvorit - volba nepobezi");
        return;
    }
    const VkDescriptorImageInfo wi[2] = {{VK_NULL_HANDLE, g_wtImg[0].view, VK_IMAGE_LAYOUT_GENERAL},
                                         {VK_NULL_HANDLE, g_wtImg[1].view, VK_IMAGE_LAYOUT_GENERAL}};
    const VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 23, 0, 2,
                                    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, wi};
    vk.vkUpdateDescriptorSets(g_dev, 1, &w, 0, nullptr);
    g_wtOk = true;
    g_wtValid = false;
    g_wtInit = true;
    Log("WeaponTrailFix: 2 obrazy R8 %ux%u vytvoreny", g_inW, g_inH);
}

// [dlaa] LightDemod: 2 obrazy RGBA16F po bloku 8 x 8 px velikosti vstupu (mrizka L a mezivysledek rozmazani).
// GPU v klidu.
static void EnsureDemImg() {
    g_demPending = false;
    const uint32_t gw = (g_inW + 7) / 8, gh = (g_inH + 7) / 8;
    bool ok = true;
    // + 1 sloupec: uB(gw, 0) drzi casove vyhlazeny prumer sceny (LightDemodGlobal) mezi snimky
    for (OwnImg& o : g_demImg) ok = ok && MakeOwnImage(o, kHdrFormat, VK_IMAGE_USAGE_STORAGE_BIT, gw + 1, gh);
    if (!ok) {
        for (OwnImg& o : g_demImg) DestroyOwn(o);
        Log("WARN: obrazy pro LightDemod nejdou vytvorit - volba nepobezi");
        return;
    }
    const VkDescriptorImageInfo di[2] = {{VK_NULL_HANDLE, g_demImg[0].view, VK_IMAGE_LAYOUT_GENERAL},
                                         {VK_NULL_HANDLE, g_demImg[1].view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 21, 0, 1,
                                  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &di[0]},
                                 {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 22, 0, 1,
                                  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &di[1]}};
    vk.vkUpdateDescriptorSets(g_dev, 2, w, 0, nullptr);
    g_demOk = true;
    g_demInit = true;
    Log("LightDemod: 2 obrazy RGBA16F %ux%u (bloky 8x8 px) vytvoreny, polomer rozmazani %d px", gw, gh,
        g_cfg.demodRadius * 8);
}

// [dlaa] LightHistoryMethod=1: 3 obrazy RGBA16F po bloku 8 x 8 px velikosti vstupu (2x stav light2.comp, bloky
// snimku). GPU v klidu.
static void EnsureLight2Img() {
    g_light2Pending = false;
    const uint32_t gw = (g_inW + 7) / 8, gh = (g_inH + 7) / 8;
    bool ok = true;
    for (OwnImg& o : g_light2Img)
        ok = ok && MakeOwnImage(o, kHdrFormat, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, gw, gh);
    ok = ok && MakeOwnImage(g_light2BlkImg, kHdrFormat, VK_IMAGE_USAGE_STORAGE_BIT, gw, gh);
    if (!ok) {
        for (OwnImg* o : {&g_light2Img[0], &g_light2Img[1], &g_light2BlkImg}) DestroyOwn(*o);
        Log("WARN: obrazy pro LightHistoryFix (metoda 1) nejdou vytvorit - volba nepobezi");
        return;
    }
    VkDescriptorImageInfo si[2] = {{g_sampler, g_light2Img[0].view, VK_IMAGE_LAYOUT_GENERAL},
                                   {g_sampler, g_light2Img[1].view, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorImageInfo wi[2] = {{VK_NULL_HANDLE, g_light2Img[0].view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, g_light2Img[1].view, VK_IMAGE_LAYOUT_GENERAL}};
    const VkDescriptorImageInfo bi = {VK_NULL_HANDLE, g_light2BlkImg.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[3] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 18, 0, 2,
                                  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, si},
                                 {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 19, 0, 2,
                                  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, wi},
                                 {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 20, 0, 1,
                                  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &bi}};
    vk.vkUpdateDescriptorSets(g_dev, 3, w, 0, nullptr);
    g_light2Ok = true;
    g_light2Valid = false;
    g_light2Init = true;
    Log("LightHistoryFix (metoda 1): 3 obrazy RGBA16F %ux%u (bloky 8x8 px: 2x stav, bloky snimku) vytvoreny", gw, gh);
}

// [dlaa] LightHistoryFix: 3 obrazy RGBA16F po bloku 8 x 8 px velikosti vstupu (2x stav light.comp, jas bloku
// snimku). GPU v klidu.
static void EnsureLightImg() {
    g_lightPending = false;
    const uint32_t gw = (g_inW + 7) / 8, gh = (g_inH + 7) / 8;
    bool ok = true;
    for (OwnImg& o : g_lightImg)
        ok = ok && MakeOwnImage(o, kHdrFormat, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, gw, gh);
    ok = ok && MakeOwnImage(g_lightBlkImg, kHdrFormat, VK_IMAGE_USAGE_STORAGE_BIT, gw, gh);
    if (!ok) {
        for (OwnImg* o : {&g_lightImg[0], &g_lightImg[1], &g_lightBlkImg}) DestroyOwn(*o);
        Log("WARN: obrazy pro LightHistoryFix nejdou vytvorit - volba nepobezi");
        return;
    }
    VkDescriptorImageInfo si[2] = {{g_sampler, g_lightImg[0].view, VK_IMAGE_LAYOUT_GENERAL},
                                   {g_sampler, g_lightImg[1].view, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorImageInfo wi[2] = {{VK_NULL_HANDLE, g_lightImg[0].view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, g_lightImg[1].view, VK_IMAGE_LAYOUT_GENERAL}};
    const VkDescriptorImageInfo bi = {VK_NULL_HANDLE, g_lightBlkImg.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[3] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 15, 0, 2,
                                  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, si},
                                 {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 16, 0, 2,
                                  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, wi},
                                 {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 17, 0, 1,
                                  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &bi}};
    vk.vkUpdateDescriptorSets(g_dev, 3, w, 0, nullptr);
    g_lightOk = true;
    g_lightValid = false;
    g_lightInit = true;  // prvni snimek: prechod z UNDEFINED
    Log("LightHistoryFix: 3 obrazy RGBA16F %ux%u (bloky 8x8 px: 2x stav, jas bloku) vytvoreny", gw, gh);
}

// Mereni MV zbrane (ViewmodelCheck): 2 obrazy R32F velikosti vstupu (jas minuleho snimku). GPU v klidu.
static void EnsureVmPrev() {
    g_vmPrevPending = false;
    bool ok = true;
    for (OwnImg& o : g_vmPrev)
        ok = ok && MakeOwnImage(o, kDepthFormat, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, g_inW, g_inH);
    if (!ok) {
        for (OwnImg& o : g_vmPrev) DestroyOwn(o);
        Log("WARN: obrazy pro mereni MV zbrane nejdou vytvorit - ViewmodelCheck nepobezi");
        return;
    }
    VkDescriptorImageInfo si[2] = {{g_sampler, g_vmPrev[0].view, VK_IMAGE_LAYOUT_GENERAL},
                                   {g_sampler, g_vmPrev[1].view, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorImageInfo wi[2] = {{VK_NULL_HANDLE, g_vmPrev[0].view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, g_vmPrev[1].view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 13, 0, 2,
                                  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, si},
                                 {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 14, 0, 2,
                                  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, wi}};
    vk.vkUpdateDescriptorSets(g_dev, 2, w, 0, nullptr);
    g_vmPrevOk = true;
    g_vmPrevValid = false;
    g_vmPrevInit = true;  // prvni snimek: prechod z UNDEFINED
    Log("mereni MV zbrane (ViewmodelCheck): 2 obrazy R32F %ux%u vytvoreny", g_inW, g_inH);
}

// Hloubka pro DLSS (DepthMode 1, 2), R32F velikosti vstupu; nefatalni - bez ni jen DepthMode 0. Volat jen s GPU
// v klidu (meni descriptor set).
static void EnsureDepthImg() {
    g_depthPending = false;
    if (MakeOwnImage(g_depthImg, kDepthFormat, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, g_inW, g_inH)) {
        VkDescriptorImageInfo di = {VK_NULL_HANDLE, g_depthImg.view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet dw = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 7, 0, 1,
                                   VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &di};
        vk.vkUpdateDescriptorSets(g_dev, 1, &dw, 0, nullptr);
        g_depthImgOk = true;
        Log("obraz R32F pro hloubku DLSS vytvoren (%ux%u)", g_inW, g_inH);
    } else {
        DestroyOwn(g_depthImg);
        Log("WARN: obraz R32F pro hloubku DLSS nejde vytvorit - DepthMode 1, 2 pobezi jako 0 (puvodni)");
    }
}

// Maska reaktivity (R8 velikosti vstupu + pohled na MASK_IN); nefatalni - bez ni FSR / DLSS bez masky. GPU v klidu.
static void EnsureReactImg() {
    g_reactPending = false;
    g_maskInView = MakeView(g_img[BMSD_IMG_MASK_IN].img, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);
    if (g_maskInView && MakeOwnImage(g_reactImg, kReactFormat, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                     g_inW, g_inH)) {
        VkDescriptorImageInfo mi[2] = {{g_sampler, g_maskInView, VK_IMAGE_LAYOUT_GENERAL},
                                       {VK_NULL_HANDLE, g_reactImg.view, VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet mw[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 11, 0, 1,
                                       VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &mi[0]},
                                      {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 12, 0, 1,
                                       VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &mi[1]}};
        vk.vkUpdateDescriptorSets(g_dev, 2, mw, 0, nullptr);
        g_reactImgOk = true;
        Log("obraz R8 pro masku reaktivity vytvoren (%ux%u)", g_inW, g_inH);
    } else {
        DestroyOwn(g_reactImg);
        if (g_maskInView) vk.vkDestroyImageView(g_dev, g_maskInView, nullptr);
        g_maskInView = VK_NULL_HANDLE;
        Log("WARN: obraz R8 pro masku reaktivity nejde vytvorit - maska nepujde");
    }
}

// Jednorazove prikazy v g_initCmd (vytvoreni DLSS, priprava obrazu): odeslat a pockat (po krocich s logem, do 60 s:
// na pomalem PC pri nacitani muze GPU stat dlouho, skutecne zaseknuti konci ztratou zarizeni). VK_TIMEOUT = GPU
// prikazy mozna jeste zpracovava: g_initCmd a g_initFence se uz nikdy znovu nepouziji (reset bufferu v behu je
// neplatne pouziti Vulkanu) - nahradi je nove a stare zustanou alokovane do konce helperu. Volajici pak nesmi rusit
// nic, na co prikazy odkazuji (SubmitInitAbandoned), a selhani neni trvale.
static VkResult SubmitInitCmd() {
    BusyScope busy("(odeslani jednorazovych prikazu)");
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &g_initCmd;
    vk.vkResetFences(g_dev, 1, &g_initFence);
    VkResult vr;
    {
        MsLock(g_queueMx, MS_QLOCK);
        std::lock_guard<std::mutex> lk(g_queueMx, std::adopt_lock);
        const LONGLONG s0 = MsNow();
        vr = vk.vkQueueSubmit(g_queue, 1, &si, g_initFence);
        MsAdd(MS_SUBMIT, s0);
    }
    if (vr == VK_SUCCESS) vr = WaitFenceLong(g_initFence, 60000000000ull, "jednorazove prikazy (vytvoreni DLSS / obrazy)");
    if (vr == VK_TIMEOUT) {
        VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, g_pool,
                                           VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkCommandBuffer nc = VK_NULL_HANDLE;
        VkFence nf = VK_NULL_HANDLE;
        const bool ok = vk.vkAllocateCommandBuffers(g_dev, &cai, &nc) == VK_SUCCESS &&
                        vk.vkCreateFence(g_dev, &fci, nullptr, &nf) == VK_SUCCESS;
        // Stary buffer a fence se nikdy neuvolni ani nepouziji (GPU je mozna jeste zpracovava)
        if (ok) {
            g_initCmd = nc;
            g_initFence = nf;
            Log("WARN: jednorazove prikazy nedobehly do 60 s - prikazovy buffer se uz nepouzije (novy pripraven)");
        } else {  // nedostatek pameti po minute stojici GPU: skutecna chyba, helper skonci (stary buffer nepouzit)
            g_fatal = true;
            Error("jednorazove prikazy nedobehly do 60 s a novy prikazovy buffer nejde vytvorit");
        }
    }
    return vr;
}

static void BeginInitCmd() {
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                   VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vk.vkResetCommandBuffer(g_initCmd, 0);
    vk.vkBeginCommandBuffer(g_initCmd, &bi);
}

// Obrazy pro vstup DLSS v linearnim HDR (InputMode 1, 2, 3): vstup velikosti vstupu DLSS, vystup outW x outH.
// Pri jine velikosti vystupu (zmena S) se vytvori znovu. Volat jen kdyz GPU nic nezpracovava (meni descriptor set).
// false = HDR nejde, volajici pouzije LDR.
static bool EnsureHdr(uint32_t outW, uint32_t outH) {
    if (g_hdrImgOk && g_hdrOutImg.w == outW && g_hdrOutImg.h == outH && g_linImg.w == g_inW && g_linImg.h == g_inH)
        return true;
    DestroyHdr();
    if (!g_hdrFmtOk) return Log("vstup HDR: GPU nepodporuje RGBA16F storage nebo R16F (viz vyse)"), false;
    // RGBA16F: vstup DLSS musi byt sampled, vystup storage (Guide 3.4); pruchody HDR je ctou/pisou jako storage.
    const VkImageUsageFlags hdrUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    // nahrada vyhodnoceni behem tvorby na pozadi: vstup -> vystup blitem (CreateSkipEval)
    const VkImageUsageFlags skipSrc = g_skipBlitOk[1] ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u;
    const VkImageUsageFlags skipDst = g_skipBlitOk[1] ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0u;
    // (vstup i DST: v casti B se pred blitem kopiruje okraj sub-rectu o texel dal)
    if (!MakeOwnImage(g_linImg, kHdrFormat, hdrUsage | skipSrc | skipDst, g_inW, g_inH) ||
        !MakeOwnImage(g_hdrOutImg, kHdrFormat, hdrUsage | skipDst, outW, outH) ||
        !MakeOwnImage(g_expImg, kExpFormat, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, 1, 1)) {
        DestroyHdr();
        return Log("vstup HDR: obrazy RGBA16F nejdou vytvorit"), false;
    }

    // Expozice 1x1 = 1.0: jednou vymazat a nechat trvale ve stavu pro cteni (Guide 3.4: vstupy DLSS
    // v "sampled" stavu; NGX je po vyhodnoceni vraci do puvodniho stavu). Bariera se 2. rozsahem
    // ALL_COMMANDS plati i pro dalsi odeslani do stejne fronty.
    BeginInitCmd();
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = 0;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = g_expImg.img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk.vkCmdPipelineBarrier(g_initCmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                            nullptr, 0, nullptr, 1, &b);
    VkClearColorValue one = {};
    one.float32[0] = 1.0f;
    vk.vkCmdClearColorImage(g_initCmd, g_expImg.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &one, 1,
                            &b.subresourceRange);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vk.vkCmdPipelineBarrier(g_initCmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                            nullptr, 0, nullptr, 1, &b);
    vk.vkEndCommandBuffer(g_initCmd);
    VkResult vr = SubmitInitCmd();
    if (vr != VK_SUCCESS) {
        if (vr == VK_TIMEOUT) ForgetHdr();  // GPU je mozna jeste pouziva
        else DestroyHdr();
        return Log("vstup HDR: priprava obrazu expozice selhala (%d)", vr), false;
    }

    VkDescriptorImageInfo ii[2] = {{VK_NULL_HANDLE, g_linImg.view, VK_IMAGE_LAYOUT_GENERAL},
                                   {VK_NULL_HANDLE, g_hdrOutImg.view, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet wr[2];
    for (uint32_t i = 0; i < 2; ++i)
        wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 5 + i, 0, 1,
                 VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[i]};
    vk.vkUpdateDescriptorSets(g_dev, 2, wr, 0, nullptr);
    g_hdrImgOk = true;
    if (outW == g_inW && outH == g_inH)
        Log("vstup HDR: obrazy RGBA16F %ux%u a expozice 1x1 R16F = 1.0 pripraveny", g_inW, g_inH);
    else
        Log("vstup HDR: obrazy RGBA16F %ux%u (vstup) a %ux%u (vystup DLSS), expozice 1x1 R16F = 1.0 pripraveny",
            g_inW, g_inH, outW, outH);
    return true;
}

// Vystup DLSS RGBA8 outW x outH pro S > 1 se vstupem LDR (vazba 8). Volat jen kdyz GPU nic nezpracovava.
static bool EnsureBig(uint32_t outW, uint32_t outH) {
    if (g_bigImg.img && g_bigImg.w == outW && g_bigImg.h == outH) return true;
    DestroyBig();
    // DLSS do nej pise jako do storage obrazu, downsample.comp ho cte pres imageLoad (layout GENERAL)
    if (!MakeOwnImage(g_bigImg, kOutFormat,
                      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                          (g_skipBlitOk[0] ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0u),  // nahrada vyhodnoceni (blit)
                      outW, outH)) {
        DestroyBig();
        return Log("vystup DLSS: obraz RGBA8 %ux%u nejde vytvorit", outW, outH), false;
    }
    VkDescriptorImageInfo ii = {VK_NULL_HANDLE, g_bigImg.view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet wr = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_descSet, 8, 0, 1,
                               VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii};
    vk.vkUpdateDescriptorSets(g_dev, 1, &wr, 0, nullptr);
    return true;
}

// VRAM procesu helperu (VK_EXT_memory_budget; na Windows usage = tento proces, vcetne alokaci NGX) do logu
static void LogVram(const char* when) {
    if (!g_memBudget) return;
    VkPhysicalDeviceMemoryBudgetPropertiesEXT mb = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 mp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, &mb};
    vk.vkGetPhysicalDeviceMemoryProperties2(g_pd, &mp);
    double used = 0.0;
    for (uint32_t i = 0; i < mp.memoryProperties.memoryHeapCount; ++i)
        if (mp.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) used += (double)mb.heapUsage[i];
    Log("VRAM helperu: %.0f MB (%s)", used / (1024.0 * 1024.0), when);
}

// ---------------------------------------------------------------------------
// Mereni GPU casu (casova razitka)
// ---------------------------------------------------------------------------
// Precte vysledky slotu s (volat az kdyz je jeho fence signalizovana).
static void TlAdd(char t, uint64_t id, uint64_t a, uint64_t b);  // fg.inl (ladici casova osa GPU)
static void CollectTimestamps(int s) {
    const uint32_t m = g_tsMask[s];
    g_tsMask[s] = 0;
    if (!g_qpool || !m) return;
    uint64_t t[kTsPerSlot] = {};
    for (uint32_t i = 0; i < kTsPerSlot; ++i)
        if ((m >> i) & 1u)
            if (vk.vkGetQueryPoolResults(g_dev, g_qpool, s * kTsPerSlot + i, 1, sizeof(uint64_t), &t[i],
                                         sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
                return;
    const double toMs = g_tsPeriod * 1e-6;
    auto has = [&](uint32_t i) { return ((m >> i) & 1u) != 0; };
    auto seg = [&](uint32_t a, uint32_t b) { return t[b] >= t[a] ? (double)(t[b] - t[a]) * toMs : 0.0; };
    if (has(kTsPre) && has(kTsDlss)) {
        g_tsDlssMs += seg(kTsPre, kTsDlss);
        ++g_tsN;
    }
    if (has(kTsDlss) && has(kTsDown)) {
        g_tsDownMs += seg(kTsDlss, kTsDown);
        ++g_tsNDown;
    }
    if (has(kTsStart) && has(kTsEnd)) {
        // useky mezi po sobe jdoucimi zapsanymi znackami; chybejici znacka = usek se pricte k dalsimu
        static const int slotOf[kTsPerSlot] = {-1, 0, 1, 2, 3, 4, 5};
        uint32_t prev = kTsStart;
        for (uint32_t i = kTsPre; i < kTsPerSlot; ++i)
            if (has(i)) {
                g_profMs[slotOf[i]] += seg(prev, i);
                prev = i;
            }
        const double tot = seg(kTsStart, kTsEnd);
        TlAdd('S', 0, t[kTsStart], t[kTsEnd]);
        g_profMs[6] += tot;
        g_profMax = std::max(g_profMax, tot);
        ++g_profN;
    }
}

// Pocitadla MV objektu slotu s (volat az kdyz je jeho fence signalizovana): secist kose a pridat k intervalu.
static void CollectObjStats(int s) {
    if (!g_objSlotUsed[s] || !g_objStatPtr) return;
    g_objSlotUsed[s] = false;
    const uint32_t* v = g_objStatPtr + (size_t)s * kObjStatPerSlot;
    for (uint32_t i = 0; i < kObjStatBuckets; ++i) {
        g_objAcc += v[i];
        g_objRej += v[kObjStatBuckets + i];
        g_objValN += v[2 * kObjStatBuckets + i];
        g_objValSum += v[3 * kObjStatBuckets + i];
        g_objValMax = std::max(g_objValMax, v[4 * kObjStatBuckets + i]);
        g_objValRej += v[5 * kObjStatBuckets + i];
        g_vmPx += v[6 * kObjStatBuckets + i];
        g_vmAcc += v[7 * kObjStatBuckets + i];
        g_vmMv += v[8 * kObjStatBuckets + i];
        g_vmE1 += v[9 * kObjStatBuckets + i];
        g_vmE0 += v[10 * kObjStatBuckets + i];
    }
    ++g_objFrames;
}

// Pocitadla LightHistoryFix slotu s (fence signalizovana): pixely s MV mimo obraz a bloky v pohybu.
static void CollectLightStats(int s) {
    if (!g_lightSlotUsed[s] || !g_objStatPtr) return;
    g_lightSlotUsed[s] = false;
    const uint32_t* v = g_objStatPtr + (size_t)s * kObjStatPerSlot;
    uint32_t px = 0, blk = 0;
    for (uint32_t i = 0; i < kObjStatBuckets; ++i) {
        px += v[11 * kObjStatBuckets + i];
        blk += v[12 * kObjStatBuckets + i];
    }
    // stejne pravidlo jako pruchod pixelu v light.comp: pokles nebo narust nad prahem ve vic nez LightHistoryMaxArea %
    // bloku v pohybu (pocita se i smer, ktery volba neoznacuje)
    const uint32_t dec = v[13 * kObjStatBuckets], tot = v[13 * kObjStatBuckets + 1], inc = v[13 * kObjStatBuckets + 2];
    const float lim = g_cfg.lightMaxArea * 0.01f * (float)tot;
    if (tot && ((float)dec > lim || (float)inc > lim)) ++g_lightOverArea;
    g_lightPx += px;
    g_lightBlk += blk;
    g_lightPxTotal += g_lightSlotPx[s];
    g_lightBlkTotal += g_lightSlotBlk[s];
    if (px) ++g_lightFramesMarked;
    if (px > g_lightPxMax) {
        g_lightPxMax = px;
        g_lightPxMaxTotal = g_lightSlotPx[s];
    }
    ++g_lightFrames;
}

// Statistika LightHistoryFix za interval do logu (kazdych ~5 s), pak vynulovat.
static void LightStatsFlush() {
    if (g_lightFrames || g_lightNew)
        Log("svetlo v historii DLSS (LightHistoryFix=%d): snimku %u, bloky v pohybu %.1f %%, MV mimo obraz prumer %.2f %% "
            "pixelu, max %.2f %%, snimku s oznacenim %.1f %%, plosna zmena (nic) %u snimku, novy stav %ux",
            g_cfg.lightFix, g_lightFrames,
            g_lightBlkTotal ? 100.0 * (double)g_lightBlk / (double)g_lightBlkTotal : 0.0,
            g_lightPxTotal ? 100.0 * (double)g_lightPx / (double)g_lightPxTotal : 0.0,
            g_lightPxMaxTotal ? 100.0 * (double)g_lightPxMax / (double)g_lightPxMaxTotal : 0.0,
            g_lightFrames ? 100.0 * (double)g_lightFramesMarked / (double)g_lightFrames : 0.0, g_lightOverArea,
            g_lightNew);
    g_lightPx = g_lightBlk = g_lightPxTotal = g_lightBlkTotal = 0;
    g_lightFrames = g_lightFramesMarked = g_lightPxMax = g_lightPxMaxTotal = g_lightNew = g_lightOverArea = 0;
}

// Pocitadla light2.comp slotu s (fence signalizovana): mereni vystupu proti vstupu a oznacene pixely.
static void CollectLight2Stats(int s) {
    if (!g_light2SlotUsed[s] || !g_objStatPtr) return;
    g_light2SlotUsed[s] = false;
    const uint32_t* v = g_objStatPtr + (size_t)s * kObjStatPerSlot + 13 * kObjStatBuckets;
    const uint32_t nv = v[4], ne = v[5], nd = v[6];
    g_l2Blk += nv;
    g_l2Exc += ne;
    g_l2Dfc += nd;
    g_l2SumE += v[7];
    g_l2SumD += v[8];
    if (nv) {
        const uint32_t pm = (uint32_t)((uint64_t)ne * 1000 / nv);
        if (pm > g_l2ExcMaxPm) g_l2ExcMaxPm = pm;
        const float lim = g_cfg.lightMaxArea * 0.01f * (float)nv;
        if ((float)ne > lim || (float)nd > lim) ++g_l2OverArea;
    }
    ++g_l2Frames;
    if (g_light2SlotMark[s]) {
        const uint32_t px = v[9];
        ++g_l2MarkFrames;
        g_l2Px += px;
        g_l2PxTotal += g_light2SlotPx[s];
        if (px) ++g_l2FramesMarked;
        if (px > g_l2PxMax) {
            g_l2PxMax = px;
            g_l2PxMaxTotal = g_light2SlotPx[s];
        }
    }
}

// Statistika light2.comp za interval (~5 s): zastaralost vystupu DLSS (i bez opravy s LightHistoryMeasure=1).
static void Light2StatsFlush() {
    if (g_l2Frames)
        Log("zastarala historie (LightHistoryFix=%d, metoda %d): snimku %u, vystup jasnejsi nez okoli vstupu %.2f %% bloku "
            "(max snimku %.1f %%), prumer +%.4f log2, tmavsi %.2f %% bloku, prumer -%.4f log2; oznaceno snimku %u, MV mimo "
            "obraz prumer %.2f %% pixelu, max %.2f %%, snimku s oznacenim %.1f %%, plosna zmena %u snimku",
            g_cfg.lightFix, g_cfg.lightMethod, g_l2Frames, g_l2Blk ? 100.0 * (double)g_l2Exc / (double)g_l2Blk : 0.0,
            g_l2ExcMaxPm * 0.1, g_l2Blk ? (double)g_l2SumE / 1024.0 / (double)g_l2Blk : 0.0,
            g_l2Blk ? 100.0 * (double)g_l2Dfc / (double)g_l2Blk : 0.0,
            g_l2Blk ? (double)g_l2SumD / 1024.0 / (double)g_l2Blk : 0.0, g_l2MarkFrames,
            g_l2PxTotal ? 100.0 * (double)g_l2Px / (double)g_l2PxTotal : 0.0,
            g_l2PxMaxTotal ? 100.0 * (double)g_l2PxMax / (double)g_l2PxMaxTotal : 0.0,
            g_l2MarkFrames ? 100.0 * (double)g_l2FramesMarked / (double)g_l2MarkFrames : 0.0, g_l2OverArea);
    g_l2Blk = g_l2Exc = g_l2Dfc = g_l2SumE = g_l2SumD = g_l2Px = g_l2PxTotal = 0;
    g_l2Frames = g_l2FramesMarked = g_l2MarkFrames = g_l2PxMax = g_l2PxMaxTotal = g_l2OverArea = g_l2ExcMaxPm = 0;
}

// Pocitadlo WeaponTrailFix slotu s (fence signalizovana)
static void CollectWeaponTrailStats(int s) {
    if (!g_wtSlotUsed[s] || !g_objStatPtr) return;
    g_wtSlotUsed[s] = false;
    const uint32_t px = g_objStatPtr[(size_t)s * kObjStatPerSlot + 13 * kObjStatBuckets + 10];
    ++g_wtFrames;
    g_wtPx += px;
    g_wtEdge += g_objStatPtr[(size_t)s * kObjStatPerSlot + 13 * kObjStatBuckets + 11];
    if (px) ++g_wtFramesMarked;
    g_wtPxMax = std::max(g_wtPxMax, px);
}

static void WeaponTrailStatsFlush() {
    if (g_wtFrames)
        Log("odkryto zpod zbrane (WeaponTrailFix=%d): snimku %u, bez historie DLSS prumer %.0f px, max %u px, snimku "
            "s oznacenim %.1f %%, okraj %d px s MV zbrane prumer %.0f px",
            g_cfg.weaponTrail, g_wtFrames, (double)g_wtPx / (double)g_wtFrames, g_wtPxMax,
            100.0 * (double)g_wtFramesMarked / (double)g_wtFrames, g_cfg.weaponTrailEdge,
            (double)g_wtEdge / (double)g_wtFrames);
    g_wtPx = g_wtEdge = 0;
    g_wtFrames = g_wtFramesMarked = g_wtPxMax = 0;
}

// Statistika MV objektu za interval do logu a do sdilene pameti (proxy ji pripise do radku "vykon"); pak vynulovat.
static void ObjStatsFlush() {
    if (g_objFrames) {
        const double f = (double)g_objFrames;
        const double mean = g_objValN ? (double)g_objValSum / 256.0 / (double)g_objValN : 0.0;
        const double mx = (double)g_objValMax / 256.0;
        char val[320] = "";
        // Odmitnute hloubkou u statickych objektu: zakryti necim neprehranym (alfa-test, lana, prusvitne) a hrany;
        // chyba jitteru nebo rasterizace replaye by podil zvedla (MV hladkeho pole by jinak prumer neukazal)
        const uint64_t valAll = g_objValN + g_objValRej;
        if (g_objValN)
            snprintf(val, sizeof val,
                     "; validace statickych objektu: %.0f px/snimek, |MV objektu - MV kamery| prumer %.4f px, max "
                     "%.2f px -> %s; odmitnuto hloubkou %.0f px/snimek (%.2f %% pixelu statickych objektu)",
                     (double)g_objValN / f, mean, mx, mean < 0.05 ? "OK (< 0.05 px)" : "CHYBA (cil < 0.05 px)",
                     (double)g_objValRej / f, 100.0 * (double)g_objValRej / (double)valAll);
        else if (g_objValRej)
            snprintf(val, sizeof val,
                     "; validace: zadny prijaty pixel statickeho objektu, odmitnuto hloubkou %.0f px/snimek (100 %%)",
                     (double)g_objValRej / f);
        else if (g_sh->objMvMode & BMSD_OBJMV_VALIDATE)
            snprintf(val, sizeof val, "; validace: zadny pixel statickeho objektu");
        Log("MV objektu: snimku %u, prijato %.0f px/snimek, odmitnuto hloubkou %.0f px/snimek (tolerance %g)%s",
            g_objFrames, (double)g_objAcc / f, (double)g_objRej / f, g_objTolLogged, val);
        g_sh->objMvStatFrames = g_objFrames;
        g_sh->objMvStatAccepted = (float)((double)g_objAcc / f);
        g_sh->objMvStatRejected = (float)((double)g_objRej / f);
        g_sh->objMvStatValPixels = (float)((double)g_objValN / f);
        g_sh->objMvStatValMean = (float)mean;
        g_sh->objMvStatValMax = (float)mx;
        MemoryBarrier();
        ++g_sh->objMvStatSeq;
    }
    if (g_objFrames && g_vmPx) {
        const double f = (double)g_objFrames;
        char ph[160] = "";
        if (g_vmPrevOk && g_vmAcc)
            snprintf(ph, sizeof ph, "; fotometricka chyba minuleho snimku: s MV zbrane %.4f, s MV 0 %.4f (pomer %.2f)",
                     (double)g_vmE1 / 1024.0 / (double)g_vmAcc, (double)g_vmE0 / 1024.0 / (double)g_vmAcc,
                     g_vmE0 ? (double)g_vmE1 / (double)g_vmE0 : 0.0);
        Log("MV zbrane: %.0f px/snimek, z toho s MV objektu %.1f %%, |MV| prumer %.3f px%s", (double)g_vmPx / f,
            100.0 * (double)g_vmAcc / (double)g_vmPx, g_vmAcc ? (double)g_vmMv / 256.0 / (double)g_vmAcc : 0.0, ph);
    }
    g_vmPx = g_vmAcc = g_vmMv = g_vmE1 = g_vmE0 = 0;
    g_objAcc = g_objRej = g_objValN = g_objValSum = g_objValRej = 0;
    g_objValMax = g_objFrames = 0;
}

// Prumerne casy do logu (kazdych ~5 s, pri force hned - pred zmenou feature) a vynulovat.
static void TimingFlush(bool force) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (!g_tsLastLog.QuadPart) g_tsLastLog = now;
    if (!force && (now.QuadPart - g_tsLastLog.QuadPart) < 5 * g_qpf.QuadPart) return;
    g_tsLastLog = now;
    if (g_tsN) {
        char down[48] = "-";
        if (g_tsNDown) snprintf(down, sizeof down, "%.2f ms", g_tsDownMs / g_tsNDown);
        if (g_rW != g_w || g_rH != g_h)
            Log("%s: %.2f ms, downsample: %s, S=%s (cast B: vstup %ux%u -> vystup %ux%u, %s, snimku %u)",
                g_upActive == BMSD_UPSCALER_FSR ? "fsr" : "dlss", g_tsDlssMs / g_tsN, down, ScaleStr(g_outScale).c_str(), g_rW, g_rH, g_outW, g_outH,
                PerfName(g_perfQuality), g_tsN);
        else
            Log("%s: %.2f ms, downsample: %s, S=%s (vystup %ux%u, %s, snimku %u)",
                g_upActive == BMSD_UPSCALER_FSR ? "fsr" : "dlss", g_tsDlssMs / g_tsN, down,
                ScaleStr(g_outScale).c_str(), g_outW, g_outH, PerfName(g_perfQuality), g_tsN);
    }
    if (g_profN) {
        const double f = 1.0 / g_profN;
        Log("profil GPU helperu: predzprac %.2f, %s %.2f, zmenseni %.2f, dozprac %.2f, snapshot FG %.2f, kopie %.2f, "
            "celkem %.2f ms (max %.2f, snimku %u)",
            g_profMs[0] * f, g_upActive == BMSD_UPSCALER_FSR ? "fsr" : "dlss", g_profMs[1] * f, g_profMs[2] * f,
            g_profMs[3] * f, g_profMs[4] * f, g_profMs[5] * f, g_profMs[6] * f, g_profMax, g_profN);
    }
    for (double& v : g_profMs) v = 0.0;
    g_profMax = 0.0;
    g_profN = 0;
    g_tsDlssMs = g_tsDownMs = 0.0;
    g_tsN = g_tsNDown = 0;
    if (g_cpuProcN) {
        char wake[64] = "neznamo (starsi proxy)";
        if (g_cpuWakeN)
            snprintf(wake, sizeof wake, "prum %.3f / max %.2f ms", g_cpuWakeSum / g_cpuWakeN, g_cpuWakeMax);
        Log("cpu helperu: probuzeni %s, probuzeni -> odeslani prum %.3f / max %.2f ms (snimku %u)", wake,
            g_cpuProcSum / g_cpuProcN, g_cpuProcMax, g_cpuProcN);
    }
    g_cpuWakeSum = g_cpuWakeMax = g_cpuProcSum = g_cpuProcMax = 0.0;
    g_cpuWakeN = g_cpuProcN = 0;
    ObjStatsFlush();
    LightStatsFlush();
    Light2StatsFlush();
    WeaponTrailStatsFlush();
}

// Casy jednoho snimku (QPC je spolecny pro vsechny procesy, postQpc zapisuje proxy tesne pred SetEvent).
static void CpuTiming(uint64_t posted, LONGLONG wake, LONGLONG submitted) {
    const double toMs = 1000.0 / (double)g_qpf.QuadPart;
    if (posted && (LONGLONG)posted <= wake) {
        const double w = (double)(wake - (LONGLONG)posted) * toMs;
        g_cpuWakeSum += w;
        g_cpuWakeMax = std::max(g_cpuWakeMax, w);
        ++g_cpuWakeN;
    }
    const double p = (double)(submitted - wake) * toMs;
    g_cpuProcSum += p;
    g_cpuProcMax = std::max(g_cpuProcMax, p);
    ++g_cpuProcN;
}

// Po vkDeviceWaitIdle: posbirat vysledky vsech slotu (patri jeste k dosavadni feature) a vypsat je.
static void TimingCollectAll() {
    for (int i = 0; i < kSlots; ++i)
        if (g_fenceUsed[i]) {
            CollectTimestamps(i);
            CollectObjStats(i);
            CollectLightStats(i);
            CollectLight2Stats(i);
            CollectWeaponTrailStats(i);
        }
    TimingFlush(true);
}

// Kopie NGX_DLSS_GET_OPTIMAL_SETTINGS z nvsdk_ngx_helpers.h (ta hlavicka tahne D3D zavislosti).
static NVSDK_NGX_Result GetOptimalSettings(NVSDK_NGX_Parameter* p, unsigned outW, unsigned outH,
                                           NVSDK_NGX_PerfQuality_Value pq, unsigned* optW, unsigned* optH,
                                           unsigned* maxW, unsigned* maxH, unsigned* minW, unsigned* minH) {
    void* cb = nullptr;
    NVSDK_NGX_Parameter_GetVoidPointer(p, NVSDK_NGX_Parameter_DLSSOptimalSettingsCallback, &cb);
    if (!cb) return NVSDK_NGX_Result_FAIL_OutOfDate;
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_Width, outW);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_Height, outH);
    NVSDK_NGX_Parameter_SetI(p, NVSDK_NGX_Parameter_PerfQualityValue, pq);
    NVSDK_NGX_Parameter_SetI(p, NVSDK_NGX_Parameter_RTXValue, 0);  // starsi knihovny to chteji
    NVSDK_NGX_Result r = ((PFN_NVSDK_NGX_DLSS_GetOptimalSettingsCallback)cb)(p);
    if (NVSDK_NGX_FAILED(r)) return r;
    NVSDK_NGX_Parameter_GetUI(p, NVSDK_NGX_Parameter_OutWidth, optW);
    NVSDK_NGX_Parameter_GetUI(p, NVSDK_NGX_Parameter_OutHeight, optH);
    // Starsi knihovny bez dynamickeho rozliseni rozsah nevraci: pak min = max = optimalni
    *maxW = *minW = *optW;
    *maxH = *minH = *optH;
    NVSDK_NGX_Parameter_GetUI(p, NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Max_Render_Width, maxW);
    NVSDK_NGX_Parameter_GetUI(p, NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Max_Render_Height, maxH);
    NVSDK_NGX_Parameter_GetUI(p, NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Min_Render_Width, minW);
    NVSDK_NGX_Parameter_GetUI(p, NVSDK_NGX_Parameter_DLSS_Get_Dynamic_Min_Render_Height, minH);
    return r;
}

// Vyber rezimu DLSS pro vystup outW x outH a vstup (render) g_rW x g_rH, kdyz se lisi: supersampling S > 1 (vstup
// W x H, vetsi vystup) nebo cast B (mensi vstup, vystup W x H). NGX_DLSS_GET_OPTIMAL_SETTINGS vraci
// pro kazdy rezim optimalni vstup a povoleny rozsah [min, max] (Guide 3.2.2, vcetne mezi); vstup mimo rozsah by
// vyhodnoceni odmitlo (FAIL_InvalidParameter). Z rezimu, jejichz rozsah vstup obsahuje, vyhraje ten s optimalnim
// vstupem nejblize nasemu (tedy podle pomeru). Vysledek pro stejne rozmery se pamatuje (log jen jednou).
static bool PickPerfQuality(uint32_t outW, uint32_t outH, int32_t* perf, std::string* why) {
    static uint32_t s_outW, s_outH, s_inW, s_inH;
    static bool s_ok;
    static int32_t s_perf;
    static std::string s_why;
    if (outW == s_outW && outH == s_outH && g_rW == s_inW && g_rH == s_inH) {
        *perf = s_perf;
        *why = s_why;
        return s_ok;
    }
    s_outW = outW;
    s_outH = outH;
    s_inW = g_rW;
    s_inH = g_rH;
    s_ok = false;
    s_perf = -1;
    s_why.clear();
    NVSDK_NGX_Parameter* params = g_ngxCaps ? g_ngxCaps : g_ngxParams;
    static const NVSDK_NGX_PerfQuality_Value kModes[] = {
        NVSDK_NGX_PerfQuality_Value_MaxQuality, NVSDK_NGX_PerfQuality_Value_Balanced,
        NVSDK_NGX_PerfQuality_Value_MaxPerf, NVSDK_NGX_PerfQuality_Value_UltraPerformance,
        NVSDK_NGX_PerfQuality_Value_UltraQuality};
    Log("rezimy DLSS pro vystup %ux%u (vstup %ux%u, NGX_DLSS_GET_OPTIMAL_SETTINGS):", outW, outH, g_rW, g_rH);
    uint64_t best = UINT64_MAX;
    for (NVSDK_NGX_PerfQuality_Value m : kModes) {
        unsigned optW = 0, optH = 0, maxW = 0, maxH = 0, minW = 0, minH = 0;
        NVSDK_NGX_Result r = params ? GetOptimalSettings(params, outW, outH, m, &optW, &optH, &maxW, &maxH, &minW,
                                                         &minH)
                                    : NVSDK_NGX_Result_FAIL_NotInitialized;
        if (NVSDK_NGX_FAILED(r)) {
            Log("  %-17s: dotaz selhal (%s)", PerfName(m), NgxStr(r).c_str());
            continue;
        }
        if (!optW || !optH) {
            Log("  %-17s: nedostupny (0x0)", PerfName(m));
            continue;
        }
        const bool fits = minW <= g_rW && g_rW <= maxW && minH <= g_rH && g_rH <= maxH;
        Log("  %-17s: optimalni %ux%u (%.3f), rozsah %ux%u .. %ux%u -> vstup %s", PerfName(m), optW, optH,
            (double)optW / outW, minW, minH, maxW, maxH, fits ? "ano" : "mimo rozsah");
        if (!fits) continue;
        const uint64_t dist = (uint64_t)std::abs((int64_t)optW - (int64_t)g_rW) +
                              (uint64_t)std::abs((int64_t)optH - (int64_t)g_rH);
        if (dist < best) {
            best = dist;
            s_perf = m;
            s_ok = true;
        }
    }
    if (s_ok)
        Log("  -> rezim %s", PerfName(s_perf));
    else
        s_why = "zadny rezim DLSS nebere vstup " + std::to_string(g_rW) + "x" + std::to_string(g_rH) +
                " pro vystup " + std::to_string(outW) + "x" + std::to_string(outH);
    *perf = s_perf;
    *why = s_why;
    return s_ok;
}

// Hint presetu se cte pri vytvoreni feature a plati jen pro rezim, do jehoz parametru je zapsany (Guide 3.12;
// hint DLAA jen pri vstupu = vystupu). Pri S > 1 se rezim meni podle pomeru, proto preset do vsech.
static const char* const kPresetHints[] = {
    NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality,
    NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance,
    NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance,
    NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality};

// Pozadavek proxy na render (vstup DLSS, BmsdShared::renderWidth/Height): 0 nebo hodnota mimo sdileny obraz = cely
// obraz (cast A). Vola se po importu (g_w x g_h zname) a pri zmene pozadavku.
static void SetRender(uint32_t rw, uint32_t rh) {
    g_rReqW = rw;
    g_rReqH = rh;
    g_rW = rw && rw < g_w ? rw : g_w;
    g_rH = rh && rh < g_h ? rh : g_h;
}

// Cast B: DLSS pro vstup g_rW x g_rH nejde (zadny rezim, vytvoreni feature, vyhodnoceni). Neni to trvale selhani
// (g_dlaaBroken ani dlaaStatus se nemeni): helper hlasi helperRenderOk = 0, proxy v casti B most nespousti a obraz
// roztahne engine. Novy pokus pri dalsi zmene renderu (take presetu nebo vstupu) a pri reimportu.
static void SubFail(const char* fmt, ...) {
    char buf[200], msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    snprintf(msg, sizeof msg, "cast B: DLSS pro vstup %ux%u nebezi: %s", g_rW, g_rH, buf);
    Log("%s - obraz roztahne engine (novy pokus pri zmene renderu)", msg);
    SetHelperMsg(msg);
}

// ---------------------------------------------------------------------------
// Tvorba DLSS feature / FSR kontextu na pozadi (pracovni vlakno). Prvni vytvoreni varianty (preset, vstup LDR / HDR,
// rezim, rozmery) muze trvat sekundy - NGX a ovladac ji poprve sestavuji (u uzivatele K + HDR 7,9 s, jindy Quality
// 1.33x 2,6 s), dalsi uz desitky ms. Na hlavnim vlakne by to zastavilo most i prezentaci FG. Pri zmene za behu
// (preset, vstup, vystup S, upscaler; render beze zmeny) s bezicim upscalerem proto:
//   1. hlavni vlakno zmenu hned prijme a potvrdi (proxy most nevynechava), naplanuje primarni konfiguraci stejne jako
//      CreateDlss / CreateFsr (rezim, rozmery, priznaky) a spusti pracovni vlakno; dosavadni feature / kontext bezi dal,
//   2. pracovni vlakno vytvori DLSS feature (vlastni objekt parametru NGX, command pool, buffer a fence; prikazy
//      vytvoreni odesle do g_queue pod g_queueMx a pocka na ne) nebo FSR kontext (ffx bez prikazu),
//   3. hlavni vlakno po dokonceni (AsyncApply pred dalsim snimkem) udela obvyklou vymenu: DrainGpu, uvolnit dosavadni,
//      CreateUpscaler - ten na miste volani NGX / ffx hotovou feature / kontext prevezme (AsyncTakeDlss / AsyncTakeFsr),
//      kdyz parametry vytvoreni presne sedi; jinak (napr. obrazy HDR nejdou) vytvori obvykle a hotovou zahodi.
// NGX neni thread-safe (DLSS Programming Guide 5.2.4: nebezpecne je volani nad stejnou feature a stejnym objektem
// parametru z vice vlaken). Pracovni vlakno ma vlastni feature i objekt parametru (g_asyncParams); hlavni vlakno
// mezitim vyhodnocuje dosavadni feature s g_ngxParams a DLSS-G s g_fgParams. Planovani (PickPerfQuality nad g_ngxCaps,
// LoadFfx), prevzeti i uvolneni vysledku jsou jen na hlavnim vlakne a nikdy soubezne s pracovnim vlaknem. Vulkan:
// vlastni command pool (externi synchronizace poolu), fronta pod g_queueMx, tvorba objektu zarizeni je thread-safe.
// Obrazy (vstup HDR, vystup S > 1) a deskriptory meni az vymena se stojici GPU - dosavadni feature je do te doby
// pouziva. Import zdroju, zmena renderu, selhani vyhodnoceni a konec na pracovni vlakno pockaji (AsyncSettle).
// EVALUATE_DLSS ale ceka na zamek NGX, dokud CreateFeature nahrava kernely (namereno v121c): po dobu samotneho volani
// tvorby (okno g_upCreating) hlavni vlakno vyhodnoceni vynechava a vystup upscaleru nahradi roztazeny vstup
// ([debug] CreateSkipEval bit 1, vychozi; FSR bit 2 - ceka-li ffxDispatch na ffxCreateContext, zatim neprokazano).
// DLSS-G evaluate na tvorbu neceka. Tvorba a uvolneni DLSS-G / FSR FG se behem tvorby na pozadi odkladaji.
// [debug] AsyncCreate=0 = vse na hlavnim vlakne jako ve verzi 1.2.0.
// ---------------------------------------------------------------------------
struct UpReq {  // pozadavek proxy, pro ktery feature / kontext vznika
    uint32_t preset, inputMode, upscaler, upscalerValid;
    float outScale;
    uint32_t renderW, renderH;
};
static bool SameReq(const UpReq& a, const UpReq& b) {
    return a.preset == b.preset && a.inputMode == b.inputMode && a.upscaler == b.upscaler &&
           a.upscalerValid == b.upscalerValid && a.outScale == b.outScale && a.renderW == b.renderW &&
           a.renderH == b.renderH;
}
// Posledni prijaty pozadavek (= potvrzeni pro proxy v PublishState)
static UpReq ReqNow() {
    return {g_dlssPreset, g_dlssInputMode, g_upReqRaw, g_upReqValid, g_outScaleReq, g_rReqW, g_rReqH};
}

enum { ASYNC_IDLE, ASYNC_RUNNING, ASYNC_READY };
struct AsyncJob {
    int state = ASYNC_IDLE;           // RUNNING: pracovni vlakno bezi; READY: dobehlo, vysledek ceka na pouziti
    HANDLE thread = nullptr;
    uint32_t kind = BMSD_UPSCALER_OFF;  // BMSD_UPSCALER_DLSS / BMSD_UPSCALER_FSR
    UpReq req = {};
    int32_t gen = 0;                  // generace zdroju pri startu
    ULONGLONG t0 = 0;                 // start (GetTickCount64)
    std::string what;                 // popis do logu
    // DLSS (pise pracovni vlakno; hlavni cte az po jeho skonceni)
    NVSDK_NGX_DLSS_Create_Params cp = {};
    uint32_t presetHint = 0;
    NVSDK_NGX_Handle* dlss = nullptr;
    NVSDK_NGX_Result ngxRes = NVSDK_NGX_Result_Fail;
    VkResult vkRes = VK_SUCCESS;
    bool lost = false;                // prikazy vytvoreni nedobehly do 60 s: feature nepouzit ani neuvolnit
    // FSR
    uint32_t fsrFlags = 0, fsrRW = 0, fsrRH = 0, fsrOutW = 0, fsrOutH = 0;
    ffxContext fsr = nullptr;
    ffxReturnCode_t ffxRes = 0;
    bool used31 = false;
    double ms = 0.0;                  // doba tvorby na pracovnim vlakne
    double ngxMs = 0.0, gpuMs = 0.0;  // z toho volani NGX / ffx a cekani na prikazy vytvoreni na GPU
};
static AsyncJob g_job;
static NVSDK_NGX_Parameter* g_asyncParams;  // objekt parametru NGX jen pro tvorbu na pracovnim vlakne
static VkCommandPool g_asyncPool;            // prikazy vytvoreni DLSS z pracovniho vlakna (vlastni pool)
static VkCommandBuffer g_asyncCmd;
static VkFence g_asyncFence;
static bool g_asyncBroken;                   // pracovni vlakno uz nepouzivat (prikazy nedobehly / nejde pripravit)
static unsigned g_asyncTakes;                // pocet prevzeti vysledku z pozadi (log vymeny)
static volatile LONG g_featureCreates;       // pokusy o vytvoreni DLSS feature / FSR kontextu (obe vlakna)

// [debug] FeatureDelayMs (test): umele prodlouzi kazdou tvorbu DLSS feature / FSR kontextu krome prvni po startu
// ([debug] FeatureDelayStart=1 i ji), na vlakne, kde tvorba bezi. Pomale prvni vytvoreni varianty jde ve hre jinak
// vyvolat jen nahodou (ovladac si sestavene varianty pamatuje).
// FeatureDelayMode 0: spanek pred volanim NGX / ffx (mimo NGX). 1: zdrzeni se natahne a probehne uvnitr NGX / ffx
// pri prvnim zabalenem volani Vulkan z tohoto vlakna (NgxDelayHit). true = natazeno, volajici po volani NGX / ffx
// zavola FeatureDelayEnd (ten zdrzeni zrusi a kdyz neprobehlo, zalogije to a spi az po volani).
static bool FeatureDelayBegin(const char* what) {
    const bool first = InterlockedIncrement(&g_featureCreates) == 1;
    if (g_cfg.featureDelayMs <= 0 || (first && !g_cfg.featureDelayStart)) return false;
    const char* th = GetCurrentThreadId() == g_mainTid ? "hlavni" : "pracovni";
    if (NhOn()) {
        for (int i = 0; i < NH_COUNT; ++i) InterlockedExchange(&g_nhCalls[i], 0);
        InterlockedExchange(&g_ngxDelayHit, 0);
        g_ngxDelayTid = GetCurrentThreadId();
        MemoryBarrier();
        InterlockedExchange(&g_ngxDelayArmed, 1);
        Log("TEST: [debug] FeatureDelayMs=%d FeatureDelayMode=1 - tvorba %s se pozdrzi uvnitr NGX / ffx (%s vlakno)",
            g_cfg.featureDelayMs, what, th);
        return true;
    }
    Log("TEST: [debug] FeatureDelayMs - tvorba %s pozdrzena o %d ms (%s vlakno)", what, g_cfg.featureDelayMs, th);
    Sleep((DWORD)g_cfg.featureDelayMs);
    return false;
}
static void FeatureDelayEnd(const char* what) {
    InterlockedExchange(&g_ngxDelayArmed, 0);
    if (g_ngxDelayHit) {
        Log("TEST: FeatureDelayMode=1 - tvorba %s: zdrzeni uvnitr probehlo; zabalena volani pri tvorbe: %s", what,
            NhList(g_nhCalls).c_str());
        return;
    }
    Log("TEST: FeatureDelayMode=1 - tvorba %s nevolala zadnou zabalenou funkci Vulkan (vyzadane pres nas: %s) - "
        "zdrzeni uvnitr nejde, spim %d ms az po volani (mimo NGX / ffx, jako FeatureDelayMode=0)",
        what, NhList(g_nhAsked).c_str(), g_cfg.featureDelayMs);
    Sleep((DWORD)g_cfg.featureDelayMs);
}

// Totez, co do objektu parametru zapise NGX_VULKAN_CREATE_DLSS_EXT1 (nvsdk_ngx_helpers_vk.h)
static void SetDlssCreateParams(NVSDK_NGX_Parameter* p, const NVSDK_NGX_DLSS_Create_Params& cp) {
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_CreationNodeMask, 1);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_VisibilityNodeMask, 1);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_Width, cp.Feature.InWidth);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_Height, cp.Feature.InHeight);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_OutWidth, cp.Feature.InTargetWidth);
    NVSDK_NGX_Parameter_SetUI(p, NVSDK_NGX_Parameter_OutHeight, cp.Feature.InTargetHeight);
    NVSDK_NGX_Parameter_SetI(p, NVSDK_NGX_Parameter_PerfQualityValue, cp.Feature.InPerfQualityValue);
    NVSDK_NGX_Parameter_SetI(p, NVSDK_NGX_Parameter_DLSS_Feature_Create_Flags, cp.InFeatureCreateFlags);
    NVSDK_NGX_Parameter_SetI(p, NVSDK_NGX_Parameter_DLSS_Enable_Output_Subrects, cp.InEnableOutputSubrects ? 1 : 0);
}

// Hotova DLSS feature z pracovniho vlakna pro presne tyto parametry vytvoreni (CreateDlss na miste volani NGX; jen
// hlavni vlakno, pracovni uz nebezi). nullptr = zadna nebo jine parametry - CreateDlss vytvori obvykle.
static NVSDK_NGX_Handle* AsyncTakeDlss(const NVSDK_NGX_DLSS_Create_Params& cp, uint32_t presetHint, double* ms) {
    if (g_job.state != ASYNC_READY || g_job.kind != BMSD_UPSCALER_DLSS || !g_job.dlss || g_job.lost ||
        g_job.vkRes != VK_SUCCESS)
        return nullptr;
    const NVSDK_NGX_DLSS_Create_Params& j = g_job.cp;
    if (j.Feature.InWidth != cp.Feature.InWidth || j.Feature.InHeight != cp.Feature.InHeight ||
        j.Feature.InTargetWidth != cp.Feature.InTargetWidth || j.Feature.InTargetHeight != cp.Feature.InTargetHeight ||
        j.Feature.InPerfQualityValue != cp.Feature.InPerfQualityValue ||
        j.InFeatureCreateFlags != cp.InFeatureCreateFlags || j.InEnableOutputSubrects != cp.InEnableOutputSubrects ||
        g_job.presetHint != presetHint)
        return nullptr;
    NVSDK_NGX_Handle* h = g_job.dlss;
    g_job.dlss = nullptr;
    *ms = g_job.ms;
    ++g_asyncTakes;
    return h;
}

// Hotovy FSR kontext z pracovniho vlakna pro presne tyto parametry (CreateFsr, jen hlavni vlakno). false = zadny.
static bool AsyncTakeFsr(uint32_t flags, uint32_t rW, uint32_t rH, uint32_t outW, uint32_t outH, ffxContext* ctx,
                         bool* used31, double* ms) {
    if (g_job.state != ASYNC_READY || g_job.kind != BMSD_UPSCALER_FSR || !g_job.fsr || g_job.fsrFlags != flags ||
        g_job.fsrRW != rW || g_job.fsrRH != rH || g_job.fsrOutW != outW || g_job.fsrOutH != outH)
        return false;
    *ctx = g_job.fsr;
    *used31 = g_job.used31;
    *ms = g_job.ms;
    g_job.fsr = nullptr;
    ++g_asyncTakes;
    return true;
}

// Nepouzity vysledek z pozadi uvolnit (pracovni vlakno uz nebezi; prikazy vytvoreni dobehly a feature / kontext
// nikdy nebyl ve vyhodnoceni, GPU ho tedy nepouziva). Po nedobehlych prikazech (lost) se feature nesmi uvolnit -
// zustane alokovana do konce helperu (jako u SubmitInitCmd).
static void AsyncDrop(const char* why) {
    if (g_job.state != ASYNC_READY) return;
    if (g_job.dlss && !g_job.lost) {
        const NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_ReleaseFeature(g_job.dlss);
        Log("tvorba na pozadi: nepouzita DLSS feature uvolnena (%s; %s)", why, NgxStr(r).c_str());
    }
    if (g_job.fsr) {
        const ffxReturnCode_t r = g_ffxDestroy(&g_job.fsr, nullptr);
        Log("tvorba na pozadi: nepouzity FSR kontext uvolnen (%s; kod %u)", why, (unsigned)r);
    }
    g_job = AsyncJob();
    if (!strncmp(g_sh->helperMsg, "tvorba na pozadi:", 17)) SetHelperMsg("");  // hlaska z AsyncStart uz neplati
}

// DLSS feature: vstup (render) g_rW x g_rH, vystup podle tryScale (1 = vystup W x H; S > 1 = vystup
// round(W*S) x round(H*S)). Rezim: vstup = vystup -> DLAA, jinak podle pomeru (PickPerfQuality): S > 1 v casti A,
// mensi render v casti B. Dva nezavisle priznaky (viz docs\advokat-upscaling-B2.md, D2): "up" (vystup != finalni
// obraz) zapina obrazy velikosti vystupu a zmenseni, "modeUp" (vstup != vystup) jen vyber rezimu - cast B pri S = 1
// tak jde vetvi DLAA (alfa / RCAS) bez zmenseni. V casti B se nesupersampluje (S se bere jako 1).
// Vola se pri importu, zmene presetu, vstupu, S nebo renderu (proxy ceka, frameValue = 0) a pri fallbacku po selhanem
// vyhodnoceni; GPU nic nezpracovava. Obrazy velikosti vystupu (g_hdrOutImg, g_bigImg) si prizpusobi samo. Kdyz S > 1
// nejde (zadny rezim, obraz, vytvoreni), bezi S = 1: DLSS trvale nedostupne (g_dlaaBroken) je jen kdyz selze S = 1
// s plnym vstupem. Selhani v casti B trvale neni (SubFail).
static void CreateDlss(float tryScale) {
    // g_dlssPreset a g_dlssInputMode (pozadavek) nastavil CreateUpscaler
    g_hdrMode = BMSD_INPUT_LDR;
    g_encPath = false;
    g_outScale = 1.0f;
    g_outW = g_w;
    g_outH = g_h;
    g_perfQuality = -1;
    if (!g_ngxParams || g_dlaaBroken) return;
    const bool sub = g_rW != g_w || g_rH != g_h;  // cast B
    if (!g_ownOk) {
        if (sub) return SubFail("chybi compute shader nebo vlastni obrazy (viz vyse)");  // netrvale, viz SubFail
        return DlaaFail("chybi compute shader nebo vlastni obrazy (viz vyse)");
    }
    if (g_rW < 32 || g_rH < 32) {
        if (sub) return SubFail("vstup je pro DLSS moc maly");
        return DlaaFail("rozliseni %ux%u je pro DLSS moc male", g_rW, g_rH);
    }

    const uint32_t wantMode =
        ResolveInput(g_dlssInputMode < BMSD_INPUT_COUNT ? g_dlssInputMode : BMSD_INPUT_LDR, g_dlssPreset);
    bool enc = false;  // viz g_encPath
    const float reqScale = SanitizeScale(tryScale);
    float scale = reqScale;
    std::string upWhy;  // proc S > 1 neslo (log a helperMsg)
    if (scale > 1.0f && !g_upOk) {
        upWhy = "chybi shader zmenseni (viz vyse)";
        scale = 1.0f;
    }
    if (sub && scale > 1.0f) {
        // Cast B je kvuli uspore: supersampling by ji snedl (cena DLSS roste s vystupem). Pozadavek zustava
        // potvrzeny a plati zase pri plnem renderu.
        if (!g_subScaleLogged) {
            g_subScaleLogged = true;
            Log("cast B: OutputScale %sx se pri zmensenem renderu nepouziva (vystup DLSS = %ux%u), plati zase pri "
                "plnem renderu",
                ScaleStr(scale).c_str(), g_w, g_h);
        }
        scale = 1.0f;
    }
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    double adoptMs = -1.0;  // >= 0: feature prevzata z tvorby na pozadi (doba tvorby na pracovnim vlakne)
    NVSDK_NGX_DLSS_Create_Params cp = {};
    NVSDK_NGX_Result r = NVSDK_NGX_Result_Fail;
    uint32_t mode = wantMode, outW = g_w, outH = g_h;
    int32_t perf = NVSDK_NGX_PerfQuality_Value_DLAA;
    for (;;) {
        const bool up = scale > 1.0f;   // vystup DLSS != finalni obraz: obrazy velikosti vystupu + zmenseni
        const bool modeUp = up || sub;  // vstup != vystup: rezim podle pomeru misto DLAA
        outW = g_w;
        outH = g_h;
        perf = NVSDK_NGX_PerfQuality_Value_DLAA;
        if (up) {
            // vystup vztazeny k finalnimu obrazu (W x H = sdilene obrazy), v casti A = vstup
            outW = (uint32_t)lround((double)g_w * scale);
            outH = (uint32_t)lround((double)g_h * scale);
            if (outW > 16384 || outH > 16384) {
                upWhy = "vystup " + std::to_string(outW) + "x" + std::to_string(outH) + " je moc velky";
                scale = 1.0f;
                continue;
            }
        }
        if (modeUp && !PickPerfQuality(outW, outH, &perf, &upWhy)) {
            if (!up) return SubFail("%s", upWhy.c_str());  // cast B (S = 1): bez DLSS, roztahne engine
            scale = 1.0f;
            continue;
        }
        // Obrazy velikosti vystupu, ktere tento pokus nepouzije, uvolnit pred vytvorenim feature (GPU stoji, feature
        // neni): jinak by po selhani S > 1 (casto nedostatek VRAM) RGBA8 / RGBA16F vystupu S > 1 drzely pamet i pri
        // pokusu o S = 1 a fallback by zbytecne koncil trvalou ztratou DLSS. RGBA8 jen pro S > 1 se vstupem LDR
        // (selze-li HDR, EnsureBig ho vytvori), RGBA16F jen se vstupem HDR (EnsureHdr ho pri jine velikosti vytvori znovu).
        enc = wantMode == BMSD_INPUT_LDR && !g_scIn && !up && !sub && DlssPresetIsK() && LightFixActive() && g_cfg.lightDemod &&
              g_demPipeOk && g_hdrFmtOk;
        if (!(up && !FpPath(wantMode))) DestroyBig();
        if (!FpPath(wantMode) && !enc) DestroyHdr();
        mode = wantMode;
        if (enc && !EnsureHdr(outW, outH)) {
            Log("WARN: obrazy RGBA16F pro LightDemod nejdou vytvorit - K bezi bez opravy svetla");
            enc = false;
        }
        if (g_scIn) {  // obrazy RGBA16F jsou potreba i pro vstup LDR (bez nich jdou snimky jako kopie)
            if (!EnsureHdr(outW, outH)) Log("WARN: barva sceny RGBA16F: obrazy upscaleru nejdou vytvorit - snimky bez upscaleru");
        } else if (mode != BMSD_INPUT_LDR && !EnsureHdr(outW, outH)) {
            Log("vstup DLSS: %s nejde - pouzivam LDR", InputName(mode));
            mode = BMSD_INPUT_LDR;
        }
        // Preset 0 (vychozi): K i pro Performance / Ultra Performance (SDK by dal M / L - se supersamplem 2x / 3x a
        // v usporne casti B ploty blikaji vic, viz README). [dlaa] AutoPresetK=0 = vychozi SDK.
        const uint32_t presetHint =
            g_dlssPreset ? g_dlssPreset : g_cfg.autoPresetK ? (uint32_t)NVSDK_NGX_DLSS_Hint_Render_Preset_K : 0u;
        for (const char* h : kPresetHints) NVSDK_NGX_Parameter_SetUI(g_ngxParams, h, presetHint);
        NVSDK_NGX_Parameter_SetI(g_ngxParams, NVSDK_NGX_Parameter_FreeMemOnReleaseFeature, 1);
        cp = {};
        // Vstup = skutecny (a nejvetsi) vstup, i kdyz optimalni vstup rezimu je jiny: lezi v povolenem rozsahu
        // (PickPerfQuality) a presety L/M alokuji podle rozmeru pri vytvoreni (Guide 3.2.2.1, bod 3).
        cp.Feature.InWidth = g_rW;
        cp.Feature.InHeight = g_rH;
        cp.Feature.InTargetWidth = outW;
        cp.Feature.InTargetHeight = outH;
        cp.Feature.InPerfQualityValue = (NVSDK_NGX_PerfQuality_Value)perf;
        bool created = false;
        for (;;) {
            // Vystup S > 1 se vstupem LDR: vlastni RGBA8 velikosti vystupu (u HDR je vystupem g_hdrOutImg)
            if (up && !FpPath(mode) && !EnsureBig(outW, outH)) {
                r = NVSDK_NGX_Result_FAIL_OutOfGPUMemory;
                break;
            }
            // MV v rozliseni vstupu, bez jitteru v MV, hloubka near = 0 / far = 1 (D3D9, neinvertovana).
            // LDR: barva po tonemapovani v sRGB (Guide 3.1.2). HDR: linearni barva, IsHDR (Guide 3.1.2, 5.3);
            // expozice pevna 1.0 z textury (Guide 3.9) nebo AutoExposure (Guide 3.10; i InputMode 3 - rozsah
            // po inverznim tone mappingu neni 0..1 a L/M pevnou expozici stejne ignoruji).
            cp.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
            if (mode != BMSD_INPUT_LDR) cp.InFeatureCreateFlags |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
            if (mode == BMSD_INPUT_HDR_AUTO || mode == BMSD_INPUT_HDR_ITM)
                cp.InFeatureCreateFlags |= NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
            BeginInitCmd();
            double preMs = 0.0;
            if (NVSDK_NGX_Handle* pre = AsyncTakeDlss(cp, presetHint, &preMs)) {
                // Hotova feature z pracovniho vlakna (stejne parametry vytvoreni, jeji prikazy uz dobehly). Do
                // g_ngxParams totez, co by zapsala obvykla tvorba (stav parametru pro vyhodnoceni beze zmeny).
                SetDlssCreateParams(g_ngxParams, cp);
                g_dlss = pre;
                r = NVSDK_NGX_Result_Success;
                adoptMs = preMs;
            } else {
                const bool fd = FeatureDelayBegin("DLSS feature");
                r = NGX_VULKAN_CREATE_DLSS_EXT1(g_dev, g_initCmd, 1, 1, &g_dlss, g_ngxParams, &cp);
                if (fd) FeatureDelayEnd("DLSS feature");
            }
            vk.vkEndCommandBuffer(g_initCmd);
            if (NVSDK_NGX_SUCCEED(r) && g_dlss) {
                created = true;
                break;
            }
            g_dlss = nullptr;
            if (mode == BMSD_INPUT_LDR) break;
            Log("vytvoreni DLSS feature se vstupem %s selhalo: %s - zkousim LDR", InputName(mode), NgxStr(r).c_str());
            mode = BMSD_INPUT_LDR;
        }
        if (created) break;
        if (!up) {
            DestroyBig();  // DLSS nebezi: obrazy velikosti vystupu nedrzet
            DestroyHdr();
            if (sub)  // cast B: netrvale (zadne DlaaFail), viz SubFail
                return SubFail("vytvoreni DLSS feature (%s) -> %ux%u selhalo: %s", PerfName(perf), outW, outH,
                               NgxStr(r).c_str());
            return DlaaFail("vytvoreni DLSS feature %ux%u selhalo: %s", g_rW, g_rH, NgxStr(r).c_str());
        }
        upWhy = std::string("vytvoreni DLSS feature (") + PerfName(perf) + ") " + std::to_string(g_rW) + "x" +
                std::to_string(g_rH) + " -> " + std::to_string(outW) + "x" + std::to_string(outH) +
                " selhalo: " + NgxStr(r);
        Log("%s", upWhy.c_str());
        scale = 1.0f;
    }
    VkResult vr = SubmitInitCmd();
    QueryPerformanceCounter(&t1);
    if (vr == VK_TIMEOUT) {
        // Pomale GPU (napr. strankovani VRAM pri nacitani): prikazy pro vytvoreni mozna jeste bezi - feature ani obrazy
        // nerusit (zustanou alokovane), nic neni trvale nedostupne. Novy pokus za 15 s (BridgeMessage -> RecreateDlss).
        g_dlss = nullptr;
        g_bigImg = OwnImg();
        ForgetHdr();
        g_dlssRetryAt = GetTickCount64() + 15000;
        char msg[200];
        snprintf(msg, sizeof msg, "vytvoreni DLSS nedobehlo na GPU do 60 s (pomale PC?) - novy pokus za 15 s");
        Log("%s", msg);
        SetHelperMsg(msg);
        return;
    }
    if (vr != VK_SUCCESS) {
        ReleaseDlss();
        DestroyBig();
        DestroyHdr();
        if (sub) return SubFail("odeslani prikazu pro vytvoreni DLSS selhalo (%d)", vr);  // netrvale, viz SubFail
        return DlaaFail("odeslani prikazu pro vytvoreni DLSS selhalo (%d)", vr);
    }
    // Obrazy, ktere tato konfigurace nepotrebuje (GPU stoji): RGBA16F pri LDR, RGBA8 vystupu mimo S > 1 s LDR
    if (!FpPath(mode) && !enc) DestroyHdr();
    if (!(scale > 1.0f && !FpPath(mode))) DestroyBig();
    g_hdrMode = mode;
    g_encPath = enc;
    g_outScale = scale;
    g_outW = outW;
    g_outH = outH;
    g_perfQuality = perf;
    g_dlssFresh = true;
    g_dlaaFrames = 0;
    const double ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / g_qpf.QuadPart;
    char adoptNote[80] = "";  // feature z pracovniho vlakna: cas = jen prevzeti, tvorba zvlast
    if (adoptMs >= 0.0) snprintf(adoptNote, sizeof adoptNote, " (prevzata z tvorby na pozadi, tvorba %.0f ms)", adoptMs);
    if (scale > 1.0f)
        Log("DLSS feature (%s) vytvorena: vstup %ux%u -> vystup %ux%u, flags 0x%X, %.0f ms%s", PerfName(perf), g_rW,
            g_rH, outW, outH, (unsigned)cp.InFeatureCreateFlags, ms, adoptNote);
    else if (sub)
        Log("DLSS feature (%s) vytvorena: vstup %ux%u (sub-rect %ux%u) -> vystup %ux%u, flags 0x%X, %.0f ms%s",
            PerfName(perf), g_rW, g_rH, g_w, g_h, outW, outH, (unsigned)cp.InFeatureCreateFlags, ms, adoptNote);
    else
        Log("DLSS feature (DLAA) vytvorena: %ux%u, flags 0x%X, %.0f ms%s", g_rW, g_rH,
            (unsigned)cp.InFeatureCreateFlags, ms, adoptNote);
    Log("vystup DLSS: %ux%u (%sx, %s)", outW, outH, ScaleStr(scale).c_str(), PerfName(perf));
    if (reqScale > 1.0f && scale == 1.0f && !sub) {
        char msg[256];
        snprintf(msg, sizeof msg, "vystup DLSS %sx nejde: %s - bezi 1.0x (DLAA)", ScaleStr(reqScale).c_str(),
                 upWhy.c_str());
        Log("%s", msg);
        SetHelperMsg(msg);  // proxy ho zapise do sveho logu; DLSS bezi dal (dlaaStatus zustava 1)
    }
    if (g_dlssPreset == 0 && g_cfg.autoPresetK)
        Log("preset: vychozi = K ([dlaa] AutoPresetK; SDK by pro rezim %s dal %s)", PerfName(perf), DefaultPresetFor(perf));
    else if (g_dlssPreset == 0)
        Log("preset: vychozi (SDK pro rezim %s: %s)", PerfName(perf), DefaultPresetFor(perf));
    else
        Log("preset: %s", PresetName(g_dlssPreset).c_str());
    if (enc)
        Log("vstup DLSS: LDR (preset K), LightDemod v linearnim svetle (RGBA16F, kodovani %u)", g_cfg.inputEncK);
    else if (mode == wantMode && mode != g_dlssInputMode)
        Log("vstup DLSS: %s (preset K s barvou sceny RGBA16F, pozadovano %s)", InputName(mode), InputName(g_dlssInputMode));
    else if (mode == g_dlssInputMode)
        Log("vstup DLSS: %s", InputName(mode));
    else
        Log("vstup DLSS: %s (pozadovano %s, nejde - viz vyse)", InputName(mode), InputName(g_dlssInputMode));
    // Guide 3.9: pevnou expozici berou jen presety J a K, L (a M) maji vzdy vlastni auto expozici.
    if (mode == BMSD_INPUT_HDR && (g_dlssPreset == (uint32_t)NVSDK_NGX_DLSS_Hint_Render_Preset_L ||
                                   g_dlssPreset == (uint32_t)NVSDK_NGX_DLSS_Hint_Render_Preset_M))
        Log("pozn.: preset %s pevnou expozici ignoruje (Guide 3.9), bezi s auto expozici - jako InputMode 2",
            PresetName(g_dlssPreset).c_str());
    LogVram("po vytvoreni feature");
    if (!g_dlssVersionTried) {  // verze skutecne nactene knihovny (jednou; NGX ji za behu nemeni)
        g_dlssVersionTried = true;
        g_dlssVersion = LoadedNgxVersion(L"nvngx_dlss.dll", L"dlss", "DLSS");
        Log("DLSS verze: %s", g_dlssVersion.empty() ? "nezjistena" : g_dlssVersion.c_str());
    }
    // zprava o drivejsim (netrvalem) selhani v casti B uz neplati
    if (!strncmp(g_sh->helperMsg, "cast B:", 7)) SetHelperMsg("");
    MemoryBarrier();
    g_sh->dlaaStatus = 1;
}

// ---------------------------------------------------------------------------
// x64 Visual C++ runtime pro DLL AMD. Helper i proxy jsou /MT, ale amd_fidelityfx_*_vk.dll (FSR, FSR FG 2x) potrebuji
// msvcp140.dll, vcruntime140.dll a vcruntime140_1.dll (x64; prelozene linkerem 14.44, starsi runtime nez 14.40 muze
// padat v std::mutex). Hra je 32bitova, Steam instaluje jen runtime x86, takze x64 muze na cistem systemu chybet.
// Pri startu helperu (pred Vulkanem) se nactou:
//   1. z System32 (vc_redist x64), kdyz tam jsou vsechny tri a msvcp140 / vcruntime140 maji verzi aspon 14.44,
//   2. jinak pribalene kopie ze slozky vcrt\ vedle helperu (redistribuovatelne soubory z Visual Studia),
//   3. jinak starsi runtime ze System32 (varovani v logu),
//   4. jinak FSR a FSR FG 2x nejsou k dispozici (log, helperMsg, menu); DLSS, DLSS-G a FSR adaptivni bezi dal.
// Moduly zustanou nactene: DLL AMD pak importy vyresi na uz nactene moduly stejneho jmena (poradi hledani DLL ve
// Windows), takze se nepouzije jina kopie. Testovaci promenna prostredi BMS_DLSS_TEST_VCRT: "local" = jen kopie z
// vcrt\, "none" = jako bez runtime.
// ---------------------------------------------------------------------------
static bool g_vcrtMissing;
static std::string g_vcrtWhy;
static void CheckVcRuntime() {
    static const wchar_t* const kDlls[] = {L"vcruntime140.dll", L"vcruntime140_1.dll", L"msvcp140.dll"};
    const uint64_t kMinVer = (14ull << 48) | (44ull << 32);
    wchar_t test[16] = {};
    GetEnvironmentVariableW(L"BMS_DLSS_TEST_VCRT", test, 16);
    const bool tLocal = !wcscmp(test, L"local"), tNone = !wcscmp(test, L"none");
    if (tLocal || tNone) Log("TEST: runtime Visual C++ x64 = %s (BMS_DLSS_TEST_VCRT)", tLocal ? "jen vcrt\\" : "zadny");
    wchar_t sys[MAX_PATH] = {};
    GetSystemDirectoryW(sys, MAX_PATH);
    bool sysAll = !tLocal && !tNone, sysNew = sysAll, locAll = !tNone;
    for (int i = 0; i < 3; ++i) {
        uint64_t v = 0;
        const std::wstring sp = std::wstring(sys) + L"\\" + kDlls[i];
        if (GetFileAttributesW(sp.c_str()) == INVALID_FILE_ATTRIBUTES) sysAll = sysNew = false;
        else if (i != 1 && (!FileVersion(sp, &v) || v < kMinVer)) sysNew = false;
        if (GetFileAttributesW((g_dir + L"\\vcrt\\" + kDlls[i]).c_str()) == INVALID_FILE_ATTRIBUTES) locAll = false;
    }
    const bool useLocal = !sysNew && locAll;
    if (!sysAll && !useLocal) {
        g_vcrtMissing = true;
        g_vcrtWhy = "chybi Microsoft Visual C++ Redistributable x64";
        Log("CHYBA: %s (System32 ani vcrt\\ vedle helperu nema msvcp140.dll, vcruntime140.dll a vcruntime140_1.dll x64) "
            "- FSR a FSR FG 2x nejdou, DLSS, DLSS-G a FSR adaptivni bezi dal. Oprava: nainstalovat Microsoft Visual C++ "
            "Redistributable x64 (vc_redist.x64.exe od Microsoftu) nebo nakopirovat slozku vcrt z balicku modu.",
            g_vcrtWhy.c_str());
        return;
    }
    for (const wchar_t* d : kDlls) {
        const std::wstring path = useLocal ? g_dir + L"\\vcrt\\" + d : std::wstring(sys) + L"\\" + d;
        HMODULE h = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!h) {
            g_vcrtMissing = true;
            g_vcrtWhy = "chybi Microsoft Visual C++ Redistributable x64";
            Log("CHYBA: runtime Visual C++ x64: %s nejde nacist (%lu) - FSR a FSR FG 2x nejdou", Narrow(path.c_str()).c_str(),
                GetLastError());
            return;
        }
        wchar_t got[MAX_PATH] = {};
        GetModuleFileNameW(h, got, MAX_PATH);
        uint64_t v = 0;
        FileVersion(got, &v);
        Log("runtime Visual C++ x64: %s %s%s", Narrow(got).c_str(), v ? VersionStr(v).c_str() : "?",
            useLocal ? " (pribalena kopie)" : "");
    }
    if (!sysNew && !useLocal)
        Log("WARN: runtime Visual C++ x64 v System32 je starsi nez 14.44 (DLL AMD jsou prelozene 14.44) - pri potizich "
            "s FSR nainstalovat aktualni Microsoft Visual C++ Redistributable x64");
}

// ---------------------------------------------------------------------------
// FSR (AMD FidelityFX SDK 2.4, ffx API, Vulkan). Podepsane DLL vedle helperu: amd_fidelityfx_loader_vk.dll (ffx API)
// a amd_fidelityfx_upscaler_vk.dll (providery FSR 4.x ML jen pro AMD RDNA, FSR 3.1.x analyticky pro ostatni GPU).
// Vstupy jsou stejne jako u DLSS (barva LDR / linearni HDR, hloubka D24 nebo R32F, MV z mv.comp v pixelech renderu,
// minula - aktualni pozice), vystup do stejnych vlastnich obrazu; alfa, RCAS, zmenseni pri S > 1 a blit jsou spolecne.
// ---------------------------------------------------------------------------
static VkDeviceContext g_ffxDev;  // zarizeni pro ffx API (dotazy bez kontextu i vytvoreni kontextu)

// FSR trvale nedostupne (chybi DLL, podpis, zadna verze): log + helperMsg, dal DLSS nebo kopie.
static bool FsrUnavailable(const char* fmt, ...) {
    char buf[200], msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    snprintf(msg, sizeof msg, "FSR nedostupne: %s", buf);
    Log("FSR NEDOSTUPNE: %s", buf);
    SetHelperMsg(msg);
    g_fsrBroken = true;
    return false;
}

// Hlaseni ffx API (fpMessage, i z jinych vlaken - Log je zamceny)
static void FfxMsg(uint32_t type, const wchar_t* message) {
    std::string m = Narrow(message);
    while (!m.empty() && (m.back() == '\n' || m.back() == '\r')) m.pop_back();
    Log("FSR %s: %s", type == FFX_API_MESSAGE_TYPE_ERROR ? "chyba" : "varovani", m.c_str());
}

// Authenticode podpis DLL: platny (WinVerifyTrust; revokace se nekontroluje a nic se nestahuje) a podepsany AMD
// (CN=Advanced Micro Devices). Ochrana proti podvrzene DLL vedle helperu.
static bool VerifyAmdSignature(const std::wstring& path, std::string* info) {
    WINTRUST_FILE_INFO fi = {sizeof fi};
    fi.pcwszFilePath = path.c_str();
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_DATA wd = {sizeof wd};
    wd.dwUIChoice = WTD_UI_NONE;
    wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwUnionChoice = WTD_CHOICE_FILE;
    wd.pFile = &fi;
    wd.dwStateAction = WTD_STATEACTION_VERIFY;
    wd.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
    const LONG st = WinVerifyTrust((HWND)INVALID_HANDLE_VALUE, &action, &wd);
    std::string signer;
    if (st == ERROR_SUCCESS) {
        CRYPT_PROVIDER_DATA* pd = WTHelperProvDataFromStateData(wd.hWVTStateData);
        CRYPT_PROVIDER_SGNR* sg = pd ? WTHelperGetProvSignerFromChain(pd, 0, FALSE, 0) : nullptr;
        if (sg && sg->csCertChain && sg->pasCertChain && sg->pasCertChain[0].pCert) {
            wchar_t name[256] = {};
            CertGetNameStringW(sg->pasCertChain[0].pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256);
            signer = Narrow(name);
        }
    }
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust((HWND)INVALID_HANDLE_VALUE, &action, &wd);
    char b[160];
    if (st != ERROR_SUCCESS) {
        snprintf(b, sizeof b, "podpis neplatny nebo chybi (WinVerifyTrust 0x%08lX)", (unsigned long)st);
        *info = b;
        return false;
    }
    *info = "podepsano: " + signer;
    return signer.find("Advanced Micro Devices") != std::string::npos;
}

// DLL AMD vedle helperu: existuje a ([upscale] FsrSignatureCheck) ma platny podpis AMD. Vysledek se pamatuje
// (loader overuje upscaler i frame generation). false = *why rika proc.
static bool FfxCheckDll(const wchar_t* dll, std::string* why) {
    static std::vector<std::pair<std::wstring, std::string>> s_done;  // jmeno -> "" v poradku / duvod
    for (const auto& d : s_done)
        if (d.first == dll) {
            *why = d.second;
            return d.second.empty();
        }
    const std::wstring path = g_dir + L"\\" + dll;
    std::string res;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        res = "chybi " + Narrow(dll) + " vedle helperu";
    } else if (g_cfg.fsrSignatureCheck) {
        std::string info;
        if (!VerifyAmdSignature(path, &info)) res = Narrow(dll) + ": " + info;
        else Log("FSR: %s - %s (platny podpis)", Narrow(dll).c_str(), info.c_str());
    }
    s_done.push_back(std::make_pair(std::wstring(dll), res));
    *why = res;
    return res.empty();
}

// Loader ffx API (amd_fidelityfx_loader_vk.dll; jednou za beh helperu, spolecny pro upscaler i frame generation).
// Volat az po FfxCheckDll loaderu. Loader hleda DLL efektu ve slozce exe a ve sve slozce (obe = slozka helperu).
static const wchar_t* const kFfxLoaderDll = L"amd_fidelityfx_loader_vk.dll";
static bool FfxLoadLoader(std::string* why) {
    static bool s_tried;
    static std::string s_err;
    if (s_tried) {
        *why = s_err;
        return g_ffxCreate != nullptr;
    }
    s_tried = true;
    NhSetup();  // [debug] FeatureDelayMode=1: ffx dostane zabalene vkGetDeviceProcAddr (zdrzeni uvnitr ffx)
    g_ffxDev = {g_dev, g_pd, NhOn() ? NhGetDeviceProcAddr : vk.vkGetDeviceProcAddr};
    if (!g_cfg.fsrSignatureCheck) Log("WARN: kontrola podpisu DLL FSR je vypnuta ([upscale] FsrSignatureCheck=0)");
    if (g_vcrtMissing) {
        *why = s_err = g_vcrtWhy;
        return false;
    }
    const std::wstring loader = g_dir + L"\\" + kFfxLoaderDll;
    char b[160];
    g_ffxDll = LoadLibraryExW(loader.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_ffxDll) {
        snprintf(b, sizeof b, "LoadLibrary %s selhal (%lu)", Narrow(kFfxLoaderDll).c_str(), GetLastError());
        *why = s_err = b;
        return false;
    }
    if (HMODULE rt = GetModuleHandleW(L"msvcp140.dll")) {  // ktery runtime DLL AMD skutecne pouzivaji
        wchar_t rp[MAX_PATH] = {};
        GetModuleFileNameW(rt, rp, MAX_PATH);
        Log("FSR: loader nacten, runtime Visual C++: %s", Narrow(rp).c_str());
    }
    g_ffxCreate = (PfnFfxCreateContext)GetProcAddress(g_ffxDll, "ffxCreateContext");
    g_ffxDestroy = (PfnFfxDestroyContext)GetProcAddress(g_ffxDll, "ffxDestroyContext");
    g_ffxQuery = (PfnFfxQuery)GetProcAddress(g_ffxDll, "ffxQuery");
    g_ffxDispatch = (PfnFfxDispatch)GetProcAddress(g_ffxDll, "ffxDispatch");
    g_ffxConfigure = (PfnFfxConfigure)GetProcAddress(g_ffxDll, "ffxConfigure");  // nepovinna: frame generation a FsrShadingChange
    if (!g_ffxCreate || !g_ffxDestroy || !g_ffxQuery || !g_ffxDispatch) {
        g_ffxCreate = nullptr;
        snprintf(b, sizeof b, "%s nema funkce ffx API", Narrow(kFfxLoaderDll).c_str());
        *why = s_err = b;
        return false;
    }
    return true;
}

// Nacte ffx API pro upscaler (jednou za beh helperu) a zjisti verze upscaleru, ktere ffx API na tomto GPU nabizi.
static bool LoadFfx() {
    if (g_ffxTried) return g_ffxUpOk;
    g_ffxTried = true;
    static const wchar_t* const kDlls[] = {kFfxLoaderDll, L"amd_fidelityfx_upscaler_vk.dll"};
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    std::string why;
    for (const wchar_t* dll : kDlls)
        if (!FfxCheckDll(dll, &why)) return FsrUnavailable("%s", why.c_str());
    if (!FfxLoadLoader(&why)) return FsrUnavailable("%s", why.c_str());
    // Verze upscaleru pro toto zarizeni (dotaz bez kontextu; nazvy se kopiruji - ffx API je muze pozdeji prepsat)
    ffxQueryDescGetVersions q = {};
    q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    q.device = &g_ffxDev;
    uint64_t count = 0;
    q.outputCount = &count;
    ffxReturnCode_t r = g_ffxQuery(nullptr, &q.header);
    if (r != FFX_API_RETURN_OK || count == 0)
        return FsrUnavailable("ffx API nenabizi zadnou verzi upscaleru (kod %u, pocet %llu)", (unsigned)r,
                              (unsigned long long)count);
    std::vector<uint64_t> ids((size_t)count);
    std::vector<const char*> names((size_t)count);
    q.versionIds = ids.data();
    q.versionNames = names.data();
    r = g_ffxQuery(nullptr, &q.header);
    QueryPerformanceCounter(&t1);
    std::string list;
    std::vector<std::string> copies;
    for (uint64_t i = 0; i < count && r == FFX_API_RETURN_OK; ++i) {
        copies.push_back(names[i] ? names[i] : "?");
        char b[96];
        snprintf(b, sizeof b, "%s%s (id 0x%llX)", i ? ", " : "", copies.back().c_str(), (unsigned long long)ids[i]);
        list += b;
    }
    Log("FSR: ffx API nacteno (%.0f ms), verze upscaleru pro toto GPU: %s",
        (t1.QuadPart - t0.QuadPart) * 1000.0 / g_qpf.QuadPart, list.c_str());
    // Zaloha pro GPU, kde ffx API nabidne FSR 4 (ML, AMD RDNA), ale kontext nejde vytvorit (helper nezapina rozsireni,
    // ktera FSR 4 muze chtit): prvni (= nejnovejsi) verze 3.1.x
    for (size_t i = 0; i < copies.size() && !g_fsr31Id; ++i)
        if (!copies[i].compare(0, 4, "3.1.") || !copies[i].compare(0, 8, "FSR 3.1.")) {
            g_fsr31Id = ids[i];
            g_fsr31Name = copies[i];
        }
    if (!g_cfg.fsrVersion.empty()) {
        for (size_t i = 0; i < copies.size() && !g_fsrVersionId; ++i)
            if (copies[i].find(g_cfg.fsrVersion) != std::string::npos) {
                g_fsrVersionId = ids[i];
                Log("FSR: [upscale] FsrVersion=%s -> %s", g_cfg.fsrVersion.c_str(), copies[i].c_str());
            }
        if (!g_fsrVersionId)
            Log("WARN: [upscale] FsrVersion=%s mezi verzemi neni - verzi vybere ffx API", g_cfg.fsrVersion.c_str());
    }
    g_ffxUpOk = true;
    return true;
}

// Rezim FSR podle pomeru vystup / vstup jako hodnota NVSDK_NGX_PerfQuality_Value (pro proxy a log, stejne jako DLSS)
static int32_t PerfFromRatio(double r) {
    if (r < 1.05) return NVSDK_NGX_PerfQuality_Value_DLAA;
    if (r < 1.6) return NVSDK_NGX_PerfQuality_Value_MaxQuality;
    if (r < 1.85) return NVSDK_NGX_PerfQuality_Value_Balanced;
    if (r < 2.5) return NVSDK_NGX_PerfQuality_Value_MaxPerf;
    return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
}

static const char* FsrModeName(int32_t perf) {
    return perf == NVSDK_NGX_PerfQuality_Value_DLAA ? "Native AA" : PerfName(perf);
}

// FSR kontext: vstup (render) g_rW x g_rH, vystup podle tryScale - stejna pravidla jako CreateDlss (S > 1 jen v casti A,
// v casti B vystup W x H; kdyz S > 1 nejde, bezi 1.0x). FSR nema pevne rezimy: bere libovolny pomer 1.0 az 3.0
// (Native AA = 1.0, Quality 1.5, Balanced 1.7, ...). GPU nic nezpracovava, zadna feature ani kontext neexistuje.
// false = FSR pro tuto konfiguraci nejde (trvale jen kdyz LoadFfx nastavilo g_fsrBroken).
static bool CreateFsr(float tryScale) {
    g_hdrMode = BMSD_INPUT_LDR;
    g_encPath = false;
    g_outScale = 1.0f;
    g_outW = g_w;
    g_outH = g_h;
    g_perfQuality = -1;
    if (!LoadFfx()) return false;
    const bool sub = g_rW != g_w || g_rH != g_h;
    if (!g_ownOk) return Log("FSR: chybi compute shader nebo vlastni obrazy (viz vyse)"), false;
    if (g_rW < 32 || g_rH < 32) return Log("FSR: vstup %ux%u je moc maly", g_rW, g_rH), false;
    // Vstup FSR nezavisi na InputMode (Alt+Insert, ladeni DLSS): harness (test fsr hdr) - LDR (sRGB tak, jak je) je
    // nejblize referenci (26,4 dB), linearni vstup 20,1 dB (presvetlene hrany), inverzni tone mapping (InputMode 3)
    // s HDR 14,1 dB (auto expozice FSR rusi kompresi ITM, tenke svetle cary tloustnou). [upscale] FsrInput=1 =
    // linearni vstup (jako InputMode 2) pro pokusy.
    const uint32_t wantMode = g_cfg.fsrLinear ? BMSD_INPUT_HDR_AUTO : BMSD_INPUT_LDR;
    const float reqScale = SanitizeScale(g_rW == g_w && g_rH == g_h ? tryScale : 1.0f);
    float scale = reqScale;
    std::string upWhy;
    if (scale > 1.0f && !g_upOk) {
        upWhy = "chybi shader zmenseni (viz vyse)";
        scale = 1.0f;
    }
    if (sub && SanitizeScale(tryScale) > 1.0f && !g_subScaleLogged) {
        g_subScaleLogged = true;
        Log("cast B: OutputScale %sx se pri zmensenem renderu nepouziva (vystup FSR = %ux%u), plati zase pri plnem "
            "renderu",
            ScaleStr(SanitizeScale(tryScale)).c_str(), g_w, g_h);
    }
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    uint32_t mode = wantMode, outW = g_w, outH = g_h, flags = 0;
    double ratio = 1.0;
    bool used31 = false;  // tento kontext vznikl se zalohou 3.1 (jen pro tento pokus, S5: ne globalne)
    double adoptMs = -1.0;  // >= 0: kontext prevzaty z tvorby na pozadi (doba tvorby na pracovnim vlakne)
    for (;;) {
        const bool up = scale > 1.0f;
        outW = up ? (uint32_t)lround((double)g_w * scale) : g_w;
        outH = up ? (uint32_t)lround((double)g_h * scale) : g_h;
        ratio = std::max((double)outW / g_rW, (double)outH / g_rH);
        if (outW > 16384 || outH > 16384 || ratio > 3.0001) {  // FSR: nejvyse Ultra Performance (3.0x)
            char b[128];
            snprintf(b, sizeof b, "vstup %ux%u -> vystup %ux%u (pomer %.3f) FSR neumi (max 3.0)", g_rW, g_rH, outW,
                     outH, ratio);
            upWhy = b;
            if (up) {
                scale = 1.0f;
                continue;
            }
            return Log("FSR: %s", b), false;
        }
        // Obrazy velikosti vystupu, ktere tento pokus nepouzije, uvolnit pred vytvorenim kontextu (jako u DLSS)
        if (!(up && !FpPath(wantMode))) DestroyBig();
        if (!FpPath(wantMode)) DestroyHdr();
        mode = wantMode;
        if (g_scIn) {  // obrazy RGBA16F jsou potreba i pro vstup LDR (bez nich jdou snimky jako kopie)
            if (!EnsureHdr(outW, outH)) Log("WARN: barva sceny RGBA16F: obrazy upscaleru nejdou vytvorit - snimky bez upscaleru");
        } else if (mode != BMSD_INPUT_LDR && !EnsureHdr(outW, outH)) {
            Log("vstup FSR: %s nejde - pouzivam LDR", InputName(mode));
            mode = BMSD_INPUT_LDR;
        }
        if (up && !FpPath(mode) && !EnsureBig(outW, outH)) {
            upWhy = "obraz vystupu " + std::to_string(outW) + "x" + std::to_string(outH) + " nejde vytvorit";
            scale = 1.0f;
            continue;
        }
        // Auto expozice vzdy (FSR ji stejne pouziva pro zamky, vystup se expozici zase deli; pevna 1.0 dava v harnessu
        // bajtove stejny obraz). Bez HDR (barva 0..1). Hloubka D3D9: 0 = near, 1 = far (neinvertovana, konecna far).
        flags = FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
        // LDR = barva v gamma prostoru (sRGB) tak, jak ji kreslila hra: FSR to musi vedet, jinak pocita expozici,
        // zamky jasu a michani historie, jako by byla linearni (S4; ffx_upscale.h NON_LINEAR_COLORSPACE + v dispatchi
        // FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB). [upscale] FsrNonLinear=0 = bez priznaku (stav pred 2026-11-19).
        if (mode == BMSD_INPUT_LDR && g_cfg.fsrNonLinear) flags |= FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
        if (g_cfg.fsrDebug) flags |= FFX_UPSCALE_ENABLE_DEBUG_CHECKING;
        ffxCreateBackendVKDesc be = {};
        be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
        be.deviceContext = g_ffxDev;
        ffxOverrideVersion ov = {};
        ov.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
        ov.versionId = g_fsrVersionId;
        ffxCreateContextDescUpscaleVersion ver = {};
        ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
        ver.version = FFX_UPSCALER_VERSION;
        ffxCreateContextDescUpscale cd = {};
        cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        cd.flags = flags;
        cd.maxRenderSize = {g_rW, g_rH};
        cd.maxUpscaleSize = {outW, outH};
        cd.fpMessage = FfxMsg;
        cd.header.pNext = &ver.header;
        ver.header.pNext = &be.header;
        if (g_fsrVersionId) be.header.pNext = &ov.header;
        g_fsr = nullptr;
        double preMs = 0.0;
        bool pre31 = false;
        if (AsyncTakeFsr(flags, g_rW, g_rH, outW, outH, &g_fsr, &pre31, &preMs)) {
            used31 = pre31;  // hotovy kontext z pracovniho vlakna (stejne parametry, stejna volba verze)
            adoptMs = preMs;
            break;
        }
        const bool fd = FeatureDelayBegin("FSR kontextu");
        ffxReturnCode_t r = g_ffxCreate(&g_fsr, &cd.header, nullptr);
        if (fd) FeatureDelayEnd("FSR kontextu");
        if ((r != FFX_API_RETURN_OK || !g_fsr) && !g_fsrVersionId && g_fsr31Id) {
            // verze vybrana ffx API nejde (napr. FSR 4 bez rozsireni zarizeni) - zkusit FSR 3.1.x
            Log("FSR: ffxCreateContext s verzi vybranou ffx API selhal (kod %u) - zkousim %s", (unsigned)r,
                g_fsr31Name.c_str());
            g_fsr = nullptr;
            ov.versionId = g_fsr31Id;
            be.header.pNext = &ov.header;
            r = g_ffxCreate(&g_fsr, &cd.header, nullptr);
            if (r == FFX_API_RETURN_OK && g_fsr) {
                used31 = true;  // dalsi kontext zkusi zase nejdriv verzi od ffx API (napr. FSR 4 pri S = 1)
                break;
            }
        }
        if (r == FFX_API_RETURN_OK && g_fsr) break;
        g_fsr = nullptr;
        char b[160];
        snprintf(b, sizeof b, "ffxCreateContext (vstup %ux%u -> vystup %ux%u, flags 0x%X) selhal: kod %u", g_rW, g_rH,
                 outW, outH, flags, (unsigned)r);
        Log("FSR: %s", b);
        if (up) {
            upWhy = b;
            scale = 1.0f;
            continue;
        }
        DestroyBig();
        DestroyHdr();
        return false;
    }
    QueryPerformanceCounter(&t1);
    ffxQueryGetProviderVersion pv = {};
    pv.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    const ffxReturnCode_t qr = g_ffxQuery(&g_fsr, &pv.header);
    g_fsrVersionName = qr == FFX_API_RETURN_OK && pv.versionName ? pv.versionName : "?";
    if (g_fsrVersionName.compare(0, 3, "FSR")) g_fsrVersionName = "FSR " + g_fsrVersionName;
    // Obrazy, ktere tato konfigurace nepotrebuje (GPU stoji)
    if (!FpPath(mode)) DestroyHdr();
    if (!(scale > 1.0f && !FpPath(mode))) DestroyBig();
    g_hdrMode = mode;
    g_fsrNonLinFlags = (flags & FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE) != 0;
    g_outScale = scale;
    g_outW = outW;
    g_outH = outH;
    g_perfQuality = PerfFromRatio(ratio);
    g_dlssFresh = true;
    g_dlaaFrames = 0;
    g_fsrLoggedNear = -1.0f;  // parametry kamery znovu do logu
    Log("FSR verze: %s (id 0x%llX, %s)", g_fsrVersionName.c_str(), (unsigned long long)pv.versionId,
        used31 ? "zaloha 3.1 - verze od ffx API nesla" : !g_fsrVersionId ? "vybrala ffx API" : "[upscale] FsrVersion");
    char adoptNote[80] = "";
    if (adoptMs >= 0.0) snprintf(adoptNote, sizeof adoptNote, " (prevzaty z tvorby na pozadi, tvorba %.0f ms)", adoptMs);
    Log("FSR kontext (%s) vytvoren: vstup %ux%u%s -> vystup %ux%u, flags 0x%X, %.0f ms%s", FsrModeName(g_perfQuality),
        g_rW, g_rH, sub ? " (sub-rect, cast B)" : "", outW, outH, flags,
        (t1.QuadPart - t0.QuadPart) * 1000.0 / g_qpf.QuadPart, adoptNote);
    Log("vystup FSR: %ux%u (%sx, %s, pomer %.3f)", outW, outH, ScaleStr(scale).c_str(), FsrModeName(g_perfQuality),
        ratio);
    if (reqScale > 1.0f && scale == 1.0f) {
        char msg[256];
        snprintf(msg, sizeof msg, "vystup FSR %sx nejde: %s - bezi 1.0x (Native AA)", ScaleStr(reqScale).c_str(),
                 upWhy.c_str());
        Log("%s", msg);
        SetHelperMsg(msg);
    }
    if (mode == wantMode)
        Log("vstup FSR: %s ([upscale] FsrInput=%d; InputMode %u plati jen pro DLSS)",
            mode ? "linearni" : g_fsrNonLinFlags ? "LDR (sRGB, priznak NON_LINEAR_COLOR_SRGB)" : "LDR (sRGB, bez priznaku)",
            (int)g_cfg.fsrLinear, g_dlssInputMode);
    else
        Log("vstup FSR: LDR (sRGB) - linearni vstup nejde (viz vyse)");
    LogVram("po vytvoreni FSR kontextu");
    if (!strncmp(g_sh->helperMsg, "cast B:", 7)) SetHelperMsg("");
    MemoryBarrier();
    g_sh->dlaaStatus = 1;
    return true;
}

// Zadny upscaler nebezi (vypnuto nebo vse selhalo): rezim DLAA jen kopiruje, proxy nevynucuje jitter.
static void NoUpscaler(const char* msg) {
    Log("%s", msg);
    SetHelperMsg(msg);
    MemoryBarrier();
    g_sh->dlaaStatus = -1;
}

// Upscaler podle pozadavku proxy (BmsdShared::upscaler): vytvori DLSS feature nebo FSR kontext. Poradi pri selhani:
// pozadovany -> DLSS -> FSR. Z DLSS se na FSR prechazi jen kdyz je DLSS trvale nedostupne (g_dlaaBroken, napr. GPU
// bez DLSS); netrvale selhani DLSS (cast B, SubFail) zustava jako dosud (proxy nic nedela, roztahuje engine).
// XeSS zatim neni (bere se jako nedostupny). Vola se misto CreateDlss: import, zmena presetu / vstupu / S / renderu /
// upscaleru, fallback po selhanem vyhodnoceni. GPU nic nezpracovava, zadna feature ani kontext neexistuje.
// fixed = pozadavek prijaty drive (vymena po tvorbe na pozadi); nullptr = aktualni pozadavek ze sdilene pameti.
static void CreateUpscalerImpl(float tryScale, const UpReq* fixed) {
    g_upReqRaw = fixed ? fixed->upscaler : g_sh->upscaler;
    g_upReqValid = fixed ? fixed->upscalerValid : g_sh->upscalerValid;
    const uint32_t req = !g_upReqValid ? BMSD_UPSCALER_DLSS
                         : g_upReqRaw < BMSD_UPSCALER_COUNT ? g_upReqRaw : BMSD_UPSCALER_DLSS;
    // auto (od verze 13, vychozi): DLSS, kdyz jde, jinak FSR - bez hlasky o nahradnim upscaleru
    const bool autoSel = req == BMSD_UPSCALER_AUTO;
    g_dlssPreset = fixed ? fixed->preset : g_sh->preset;
    g_dlssInputMode = fixed ? fixed->inputMode : g_sh->inputMode;
    g_hdrMode = BMSD_INPUT_LDR;
    g_outScale = 1.0f;
    g_outW = g_w;
    g_outH = g_h;
    g_perfQuality = -1;
    g_upActive = BMSD_UPSCALER_OFF;
    const uint32_t logKey = g_upReqValid ? g_upReqRaw : 0x100u;
    if (logKey != g_loggedUpReq) {
        g_loggedUpReq = logKey;
        if (!g_upReqValid)
            Log("upscaler: DLSS (proxy volbu upscaleru neposila)");
        else if (g_upReqRaw >= BMSD_UPSCALER_COUNT)
            Log("upscaler: neplatna hodnota %u - pouzivam DLSS", g_upReqRaw);
        else
            Log("upscaler: pozadovano %s", UpscalerName(req));
    }
    if (req == BMSD_UPSCALER_OFF) {
        DestroyBig();
        DestroyHdr();
        return NoUpscaler("upscaler vypnut ([upscale] Upscaler=off) - most jen kopiruje");
    }
    uint32_t order[3];
    int n = 0;
    if (req == BMSD_UPSCALER_XESS)
        Log("upscaler: XeSS zatim neni implementovany - zkousim DLSS, pak FSR");
    else if (!autoSel)
        order[n++] = req;
    for (uint32_t c : {(uint32_t)BMSD_UPSCALER_DLSS, (uint32_t)BMSD_UPSCALER_FSR})
        if (c != req) order[n++] = c;
    for (int i = 0; i < n && g_upActive == BMSD_UPSCALER_OFF; ++i) {
        if (order[i] == BMSD_UPSCALER_DLSS) {
            CreateDlss(tryScale);  // pri trvale nedostupnem DLSS hned konci
            if (g_dlss) {
                g_upActive = BMSD_UPSCALER_DLSS;
                break;
            }
            if (!g_dlaaBroken && g_ngxParams) break;  // netrvale selhani (cast B) - dalsi upscaler nezkouset
        } else if (!g_fsrBroken && !g_fsrSuspended && CreateFsr(tryScale)) {
            g_upActive = BMSD_UPSCALER_FSR;
        }
    }
    if (g_upActive == req) return;
    if (autoSel && g_upActive != BMSD_UPSCALER_OFF) {
        static uint32_t s_loggedAuto = UINT32_MAX;
        if (s_loggedAuto != g_upActive) {
            s_loggedAuto = g_upActive;
            Log("upscaler: auto -> %s%s", g_upActive == BMSD_UPSCALER_FSR ? g_fsrVersionName.c_str() : "DLSS",
                g_upActive == BMSD_UPSCALER_FSR ? " (DLSS na tomto systemu neni k dispozici)" : "");
        }
        if (!strncmp(g_sh->helperMsg, "upscaler ", 9)) SetHelperMsg("");  // hlaska z drivejsi vyslovne volby uz neplati
        return;
    }
    if (g_upActive != BMSD_UPSCALER_OFF) {
        char msg[256];
        snprintf(msg, sizeof msg, "upscaler %s nejde - bezi %s (duvod v bms_dlss_helper.log)", UpscalerName(req),
                 g_upActive == BMSD_UPSCALER_FSR ? g_fsrVersionName.c_str() : "DLSS");
        Log("%s", msg);
        SetHelperMsg(msg);
        return;
    }
    // Nic nebezi. DLSS pouzitelne = netrvale selhani v casti B: dlaaStatus zustava, helperRenderOk = 0 (engine).
    DestroyBig();
    DestroyHdr();
    if (!g_dlaaBroken && g_ngxParams) return;
    char msg[256];
    snprintf(msg, sizeof msg, "zadny upscaler nejde (pozadovano %s; duvody v bms_dlss_helper.log) - most jen kopiruje",
             UpscalerName(req));
    NoUpscaler(msg);
}

// Vysledek tvorby na pozadi, ktery CreateUpscalerImpl neprevzal (jina konfigurace, upscaler vypnut, selhani), se
// hned uvolni. Pracovni vlakno tu nikdy nebezi (volajici na nej pockal - AsyncSettle - nebo ho nespustil).
static void CreateUpscaler(float tryScale, const UpReq* fixed = nullptr) {
    CreateUpscalerImpl(tryScale, fixed);
    AsyncDrop("pri tvorbe se nepouzil");
}

// Pred zmenou feature nebo obrazu: dobehnout vlastni praci na GPU s limitem (kGpuTimeoutNs), vkDeviceWaitIdle pak
// uz jen potvrdi. false = GPU nedobehla (napr. semafor od proxy po ztrate zarizeni hry neprijde) -> g_fatal, helper
// skonci a proxy most vypne (misto nekonecneho cekani).
static void DeviceWaitIdleLocked() {
    VkResult r;
    {
        MsLock(g_queueMx, MS_QLOCK);
        std::lock_guard<std::mutex> a(g_queueMx, std::adopt_lock);
        if (g_presQMx != &g_queueMx) {
            MsLock(*g_presQMx, MS_QLOCK);
            std::lock_guard<std::mutex> b(*g_presQMx, std::adopt_lock);
            const LONGLONG w0 = MsNow();
            r = vk.vkDeviceWaitIdle(g_dev);
            MsAdd(MS_FENCE, w0);
        } else {
            const LONGLONG w0 = MsNow();
            r = vk.vkDeviceWaitIdle(g_dev);
            MsAdd(MS_FENCE, w0);
        }
    }
    if (r != VK_SUCCESS) Log("WARN: vkDeviceWaitIdle -> VkResult %d%s", (int)r, r == VK_ERROR_DEVICE_LOST ? " (zarizeni helperu ztraceno)" : "");
}

static bool DrainGpu(const char* why) {
    for (int i = 0; i < kSlots; ++i) {
        if (!g_fenceUsed[i]) continue;
        const VkResult r = WaitFenceLong(g_fence[i], kGpuTimeoutNs, why);
        if (r != VK_SUCCESS) {
            g_fatal = true;
            Error("%s: rozpracovany snimek nedobehl na GPU (VkResult %d%s)", why, (int)r,
                  r == VK_TIMEOUT ? ", limit 20 s - ztracene zarizeni hry?" : "");
            return false;
        }
    }
    DeviceWaitIdleLocked();
    return true;
}

// ---------------------------------------------------------------------------
// Tvorba na pozadi: pracovni vlakno, planovani, vymena (popis u UpReq / AsyncJob vyse)
// ---------------------------------------------------------------------------
// Okno tvorby na pracovnim vlakne (k = 0 NGX, 1 ffx; popis u g_upCreating). Vstup: oznamit tvorbu, pak pockat, az
// hlavni vlakno dokonci rozpracovane vyhodnoceni (milisekundy) - dalsi uz vynecha. Seq_cst (vychozi) poradi zapis /
// cteni na obou stranach zaruci, ze vyhodnoceni a tvorba nikdy nebezi soucasne.
static void CreateWindowEnter(int k) {
    g_upCreating[k].store(1);
    while (g_upInEval[k].load()) Sleep(0);
}
static void CreateWindowLeave(int k) { g_upCreating[k].store(0); }

// Pracovni vlakno: jen vytvoreni podle planu v g_job. Pise jen vysledkova pole g_job; hlavni vlakno je cte az po
// skonceni vlakna (WaitForSingleObject je bariera) a do te doby z g_job cte jen pole, ktera vlakno nemeni.
static DWORD WINAPI AsyncProc(void*) {
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    if (g_job.kind == BMSD_UPSCALER_DLSS) {
        const bool fd = FeatureDelayBegin("DLSS feature");
        CreateWindowEnter(0);  // od ted hlavni vlakno EVALUATE_DLSS vynechava (vsechna volani NGX tohoto vlakna uvnitr)
        for (const char* h : kPresetHints) NVSDK_NGX_Parameter_SetUI(g_asyncParams, h, g_job.presetHint);
        NVSDK_NGX_Parameter_SetI(g_asyncParams, NVSDK_NGX_Parameter_FreeMemOnReleaseFeature, 1);
        VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                       VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        vk.vkResetCommandBuffer(g_asyncCmd, 0);
        vk.vkBeginCommandBuffer(g_asyncCmd, &bi);
        NVSDK_NGX_Handle* h = nullptr;
        LARGE_INTEGER n0, n1;
        QueryPerformanceCounter(&n0);
        g_job.ngxRes = NGX_VULKAN_CREATE_DLSS_EXT1(g_dev, g_asyncCmd, 1, 1, &h, g_asyncParams, &g_job.cp);
        CreateWindowLeave(0);
        if (fd) FeatureDelayEnd("DLSS feature");
        QueryPerformanceCounter(&n1);
        g_job.ngxMs = (n1.QuadPart - n0.QuadPart) * 1000.0 / g_qpf.QuadPart;
        vk.vkEndCommandBuffer(g_asyncCmd);
        if (NVSDK_NGX_SUCCEED(g_job.ngxRes) && h) {
            g_job.dlss = h;
            VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
            si.commandBufferCount = 1;
            si.pCommandBuffers = &g_asyncCmd;
            vk.vkResetFences(g_dev, 1, &g_asyncFence);
            {
                std::lock_guard<std::mutex> lk(g_queueMx);
                g_job.vkRes = vk.vkQueueSubmit(g_queue, 1, &si, g_asyncFence);
            }
            if (g_job.vkRes == VK_SUCCESS) {
                // Jako SubmitInitCmd: po krocich s logem, nejvys 60 s (pomale PC, nacitani). Bez BusyScope - most bezi.
                LARGE_INTEGER g0, g1;
                QueryPerformanceCounter(&g0);
                g_job.vkRes = vk.vkWaitForFences(g_dev, 1, &g_asyncFence, VK_TRUE, kGpuStepNs);
                if (g_job.vkRes == VK_TIMEOUT) {
                    const ULONGLONG w0 = GetTickCount64() - kGpuStepNs / 1000000ull;
                    Log("WARN: tvorba na pozadi: GPU zatim nedobehla prikazy vytvoreni DLSS (%.0f s) - cekam dal, nejvys "
                        "60 s (pomale GPU / nacitani?)",
                        kGpuStepNs / 1e9);
                    while (g_job.vkRes == VK_TIMEOUT && GetTickCount64() - w0 < 60000)
                        g_job.vkRes = vk.vkWaitForFences(g_dev, 1, &g_asyncFence, VK_TRUE, kGpuStepNs);
                }
                QueryPerformanceCounter(&g1);
                g_job.gpuMs = (g1.QuadPart - g0.QuadPart) * 1000.0 / g_qpf.QuadPart;
                g_job.lost = g_job.vkRes == VK_TIMEOUT;
            }
        }
    } else {
        // Stejny retezec popisu jako CreateFsr (verze od ffx API / [upscale] FsrVersion, pri selhani zaloha 3.1)
        const bool fd = FeatureDelayBegin("FSR kontextu");
        LARGE_INTEGER n0, n1;
        QueryPerformanceCounter(&n0);
        ffxCreateBackendVKDesc be = {};
        be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
        be.deviceContext = g_ffxDev;
        ffxOverrideVersion ov = {};
        ov.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
        ov.versionId = g_fsrVersionId;
        ffxCreateContextDescUpscaleVersion ver = {};
        ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
        ver.version = FFX_UPSCALER_VERSION;
        ffxCreateContextDescUpscale cd = {};
        cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        cd.flags = g_job.fsrFlags;
        cd.maxRenderSize = {g_job.fsrRW, g_job.fsrRH};
        cd.maxUpscaleSize = {g_job.fsrOutW, g_job.fsrOutH};
        cd.fpMessage = FfxMsg;
        cd.header.pNext = &ver.header;
        ver.header.pNext = &be.header;
        if (g_fsrVersionId) be.header.pNext = &ov.header;
        ffxContext c = nullptr;
        // Okno jako u DLSS: zda ffxDispatch upscaleru ceka na ffxCreateContext, neni zname - nahrazovani FSR je jen
        // s [debug] CreateSkipEval bit 2 (vychozi vypnuto); FeatureDelayMode=1 se zdrzenim uvnitr ffx to zmeri
        CreateWindowEnter(1);
        ffxReturnCode_t r = g_ffxCreate(&c, &cd.header, nullptr);
        CreateWindowLeave(1);
        if (fd) FeatureDelayEnd("FSR kontextu");
        if ((r != FFX_API_RETURN_OK || !c) && !g_fsrVersionId && g_fsr31Id) {
            Log("FSR: ffxCreateContext s verzi vybranou ffx API selhal (kod %u) - zkousim %s (tvorba na pozadi)",
                (unsigned)r, g_fsr31Name.c_str());
            c = nullptr;
            ov.versionId = g_fsr31Id;
            be.header.pNext = &ov.header;
            CreateWindowEnter(1);
            r = g_ffxCreate(&c, &cd.header, nullptr);
            CreateWindowLeave(1);
            g_job.used31 = r == FFX_API_RETURN_OK && c;
        }
        g_job.ffxRes = r;
        g_job.fsr = r == FFX_API_RETURN_OK ? c : nullptr;
        QueryPerformanceCounter(&n1);
        g_job.ngxMs = (n1.QuadPart - n0.QuadPart) * 1000.0 / g_qpf.QuadPart;
    }
    QueryPerformanceCounter(&t1);
    g_job.ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / g_qpf.QuadPart;
    return 0;
}

// Prostredky pracovniho vlakna pro DLSS (jednou, hlavni vlakno): command pool, buffer, fence a objekt parametru NGX.
static bool AsyncPrepare() {
    if (g_asyncFence && g_asyncParams) return true;
    if (!g_asyncFence) {
        VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                                       VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, g_qf};
        VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        bool ok = g_asyncPool || vk.vkCreateCommandPool(g_dev, &pci, nullptr, &g_asyncPool) == VK_SUCCESS;
        VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, g_asyncPool,
                                           VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        ok = ok && (g_asyncCmd || vk.vkAllocateCommandBuffers(g_dev, &cai, &g_asyncCmd) == VK_SUCCESS);
        VkFence f = VK_NULL_HANDLE;
        ok = ok && vk.vkCreateFence(g_dev, &fci, nullptr, &f) == VK_SUCCESS;
        if (!ok) {
            g_asyncBroken = true;
            Log("WARN: tvorba na pozadi: command pool / buffer / fence nejde vytvorit - zmeny feature na hlavnim vlakne");
            return false;
        }
        g_asyncFence = f;
    }
    if (!g_asyncParams) {
        const NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_AllocateParameters(&g_asyncParams);
        if (NVSDK_NGX_FAILED(r) || !g_asyncParams) {
            g_asyncParams = nullptr;
            g_asyncBroken = true;
            Log("WARN: tvorba na pozadi: NGX AllocateParameters selhal (%s) - zmeny feature na hlavnim vlakne",
                NgxStr(r).c_str());
            return false;
        }
    }
    return true;
}

// Primarni konfigurace pro pozadavek rq presne podle CreateDlss / CreateFsr (rezim, rozmery, priznaky; bez obrazu
// a bez fallbacku po selhani tvorby - ty pripadne udela obvykla tvorba pri vymene). false = na pozadi ne (upscaler
// vypnut, XeSS, upscaler nedostupny, vstup moc maly, GPU bez RGBA16F...) - zmenu udela hlavni vlakno obvykle.
static bool AsyncPlan(const UpReq& rq, AsyncJob& j) {
    const uint32_t req = !rq.upscalerValid                    ? (uint32_t)BMSD_UPSCALER_DLSS
                         : rq.upscaler < BMSD_UPSCALER_COUNT ? rq.upscaler
                                                              : (uint32_t)BMSD_UPSCALER_DLSS;
    const bool dlssOk = g_ngxParams && !g_dlaaBroken, fsrOk = !g_fsrBroken && !g_fsrSuspended;
    if (req == BMSD_UPSCALER_DLSS && dlssOk) j.kind = BMSD_UPSCALER_DLSS;
    else if (req == BMSD_UPSCALER_FSR && fsrOk) j.kind = BMSD_UPSCALER_FSR;
    else if (req == BMSD_UPSCALER_AUTO && (dlssOk || fsrOk)) j.kind = dlssOk ? BMSD_UPSCALER_DLSS : BMSD_UPSCALER_FSR;
    else return false;
    if (!(g_cfg.asyncCreate & (j.kind == BMSD_UPSCALER_DLSS ? 1 : 2))) return false;
    if (g_rW < 32 || g_rH < 32) return false;
    const bool sub = g_rW != g_w || g_rH != g_h;
    char b[200];
    if (j.kind == BMSD_UPSCALER_DLSS) {
        const uint32_t wantMode = ResolveInput(rq.inputMode < BMSD_INPUT_COUNT ? rq.inputMode : BMSD_INPUT_LDR, rq.preset);
        if (wantMode != BMSD_INPUT_LDR && !g_hdrFmtOk) return false;  // obvykla tvorba prejde na LDR (s logem)
        float scale = SanitizeScale(rq.outScale);
        if (scale > 1.0f && (!g_upOk || sub)) scale = 1.0f;  // jako CreateDlss: bez shaderu zmenseni / cast B
        uint32_t outW = g_w, outH = g_h;
        int32_t perf = NVSDK_NGX_PerfQuality_Value_DLAA;
        std::string why;
        for (;;) {
            const bool up = scale > 1.0f;
            outW = g_w;
            outH = g_h;
            perf = NVSDK_NGX_PerfQuality_Value_DLAA;
            if (up) {
                outW = (uint32_t)lround((double)g_w * scale);
                outH = (uint32_t)lround((double)g_h * scale);
                if (outW > 16384 || outH > 16384) {
                    scale = 1.0f;
                    continue;
                }
            }
            if ((up || sub) && !PickPerfQuality(outW, outH, &perf, &why)) {
                if (!up) return false;  // cast B bez rezimu: SubFail udela obvykla cesta
                scale = 1.0f;
                continue;
            }
            break;
        }
        j.presetHint = rq.preset ? rq.preset : g_cfg.autoPresetK ? (uint32_t)NVSDK_NGX_DLSS_Hint_Render_Preset_K : 0u;
        j.cp = {};
        j.cp.Feature.InWidth = g_rW;
        j.cp.Feature.InHeight = g_rH;
        j.cp.Feature.InTargetWidth = outW;
        j.cp.Feature.InTargetHeight = outH;
        j.cp.Feature.InPerfQualityValue = (NVSDK_NGX_PerfQuality_Value)perf;
        j.cp.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
        if (wantMode != BMSD_INPUT_LDR) j.cp.InFeatureCreateFlags |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
        if (wantMode == BMSD_INPUT_HDR_AUTO || wantMode == BMSD_INPUT_HDR_ITM)
            j.cp.InFeatureCreateFlags |= NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
        snprintf(b, sizeof b, "DLSS feature (%s) vstup %ux%u -> vystup %ux%u, flags 0x%X, preset %s", PerfName(perf),
                 g_rW, g_rH, outW, outH, (unsigned)j.cp.InFeatureCreateFlags, PresetName(j.presetHint).c_str());
    } else {
        if (!LoadFfx()) return false;  // FSR nedostupne (log a helperMsg uz zapsal LoadFfx)
        const uint32_t wantMode = g_cfg.fsrLinear ? BMSD_INPUT_HDR_AUTO : BMSD_INPUT_LDR;
        if (wantMode != BMSD_INPUT_LDR && !g_hdrFmtOk) return false;
        float scale = SanitizeScale(sub ? 1.0f : rq.outScale);
        if (scale > 1.0f && !g_upOk) scale = 1.0f;
        uint32_t outW = g_w, outH = g_h;
        double ratio = 1.0;
        for (;;) {
            const bool up = scale > 1.0f;
            outW = up ? (uint32_t)lround((double)g_w * scale) : g_w;
            outH = up ? (uint32_t)lround((double)g_h * scale) : g_h;
            ratio = std::max((double)outW / g_rW, (double)outH / g_rH);
            if (outW > 16384 || outH > 16384 || ratio > 3.0001) {
                if (!up) return false;
                scale = 1.0f;
                continue;
            }
            break;
        }
        j.fsrFlags = FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
        if (wantMode == BMSD_INPUT_LDR && g_cfg.fsrNonLinear) j.fsrFlags |= FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
        if (g_cfg.fsrDebug) j.fsrFlags |= FFX_UPSCALE_ENABLE_DEBUG_CHECKING;
        j.fsrRW = g_rW;
        j.fsrRH = g_rH;
        j.fsrOutW = outW;
        j.fsrOutH = outH;
        snprintf(b, sizeof b, "FSR kontext (%s) vstup %ux%u -> vystup %ux%u, flags 0x%X",
                 FsrModeName(PerfFromRatio(ratio)), g_rW, g_rH, outW, outH, j.fsrFlags);
    }
    j.what = b;
    return true;
}

// Mereni hlavniho vlakna behem tvorby (g_ms, od AsyncStart do skonceni pracovniho vlakna) do logu a vypnout.
// Kazda polozka: nejdelsi / soucet v ms a pocet (u zamku jen pripady, kdy se opravdu cekalo).
static void MsReport() {
    if (!g_msOn) return;
    g_msOn = false;
    const double win = (MsNow() - g_msT0) * g_msK;
    auto f = [](int k) {
        char b[64];
        if (!g_ms[k].n) return std::string("-");
        snprintf(b, sizeof b, "%.1f / %.1f (%u)", g_ms[k].max, g_ms[k].sum, g_ms[k].n);
        return std::string(b);
    };
    Log("tvorba na pozadi: hlavni vlakno behem tvorby (%.0f ms): iteraci %u, snimku mostu %u (z toho nahrazeno "
        "roztazenim %u), max iterace %.1f ms (zacala +%.0f ms od startu) | nejdelsi / soucet ms (pocet): evaluate "
        "DLSS/FSR %s, DLSS-G %s, FSR FG / AFG %s, cekani na zamek fronty %s, vkQueueSubmit %s, cekani na zamek logu %s, "
        "ostatni zamky (FG, busy) %s, fence / GPU %s, cekani na dokonceni tvorby %s, iterace celkem %.1f",
        win, g_ms[MS_ITER].n, g_msFrames, g_msSkipped, g_ms[MS_ITER].max,
        g_msIterMaxAt ? (g_msIterMaxAt - g_msT0) * g_msK : 0.0,
        f(MS_EVAL).c_str(), f(MS_DLSSG).c_str(), f(MS_FFXFG).c_str(), f(MS_QLOCK).c_str(), f(MS_SUBMIT).c_str(),
        f(MS_LOG).c_str(), f(MS_LOCK).c_str(), f(MS_FENCE).c_str(), f(MS_SETTLE).c_str(), g_ms[MS_ITER].sum);
    // Hlavni vlakno stalo dlouho i pres tvorbu na pozadi (napr. zamek uvnitr ovladace, ktery nahrazeni vyhodnoceni
    // neobejde): ktera merena cast mela nejdelsi jednotlive cekani
    const double iterMax = g_ms[MS_ITER].max;
    if (iterMax > 50.0) {
        int best = -1;
        for (int k = MS_ITER + 1; k < MS_COUNT; ++k)
            if (g_ms[k].n && (best < 0 || g_ms[k].max > g_ms[best].max)) best = k;
        const double part = best >= 0 ? g_ms[best].max : 0.0;
        Log("WARN: tvorba na pozadi: hlavni vlakno stalo az %.0f ms (nejdelsi merena cast: %s %.1f ms%s) - most "
            "i prezentace FG mezitim cekaly (zamek v ovladaci / NGX?)",
            iterMax, best >= 0 ? kMsNames[best] : "zadna", part,
            part < 0.5 * iterMax ? "; vetsina casu mimo merene casti" : "");
    }
}

// Pracovni vlakno skoncilo: vysledek do logu, stav READY (prevezme ho CreateUpscaler pri vymene, jinak AsyncDrop)
static void AsyncCollect() {
    CloseHandle(g_job.thread);
    g_job.thread = nullptr;
    g_job.state = ASYNC_READY;
    if (g_job.kind == BMSD_UPSCALER_DLSS) {
        if (g_job.lost) {
            g_asyncBroken = true;  // jeho command buffer a fence se uz nesmi znovu pouzit
            Log("WARN: tvorba na pozadi: prikazy vytvoreni DLSS nedobehly na GPU do 60 s (pomale PC?) - feature se "
                "nepouzije, dalsi zmeny feature na hlavnim vlakne");
        } else if (g_job.dlss && g_job.vkRes == VK_SUCCESS) {
            Log("tvorba na pozadi: DLSS feature hotova za %.0f ms (pracovni vlakno; volani NGX %.1f ms, prikazy "
                "vytvoreni na GPU %.1f ms)",
                g_job.ms, g_job.ngxMs, g_job.gpuMs);
        } else {
            // Behem tvorby existovala i dosavadni feature / kontext (dve soucasne): nedostatek VRAM tu muze nastat, i kdyz
            // obvykla tvorba (nejdriv uvolnit dosavadni, pak vytvorit) projde
            Log("tvorba na pozadi: vytvoreni DLSS feature selhalo za %.0f ms (%s, VkResult %d)%s - behem tvorby "
                "existovaly dve feature / kontexty soucasne (dosavadni i nova); pri vymene nasleduje obvykla tvorba "
                "(nejdriv se uvolni dosavadni)",
                g_job.ms, NgxStr(g_job.ngxRes).c_str(), (int)g_job.vkRes,
                g_job.ngxRes == NVSDK_NGX_Result_FAIL_OutOfGPUMemory || g_job.vkRes == VK_ERROR_OUT_OF_DEVICE_MEMORY
                    ? " - nedostatek VRAM"
                    : "");
        }
    } else if (g_job.fsr) {
        Log("tvorba na pozadi: FSR kontext hotov za %.0f ms (pracovni vlakno%s; volani ffx %.1f ms)", g_job.ms,
            g_job.used31 ? ", zaloha 3.1" : "", g_job.ngxMs);
    } else {
        Log("tvorba na pozadi: ffxCreateContext selhal za %.0f ms (kod %u)%s - behem tvorby existovaly dve feature / "
            "kontexty soucasne (dosavadni i novy); pri vymene nasleduje obvykla tvorba (nejdriv se uvolni dosavadni)",
            g_job.ms, (unsigned)g_job.ffxRes, g_job.ffxRes == FFX_API_RETURN_ERROR_MEMORY ? " - nedostatek pameti" : "");
    }
    MsReport();  // kde hlavni vlakno stalo, zatimco pracovni tvorilo
}

// Hlavni vlakno na pracovni ceka: priorita pracovniho na uroven cekajiciho (proti inverzi priorit)
static void AsyncBoost() {
    const int p = GetThreadPriority(GetCurrentThread());
    if (p != THREAD_PRIORITY_ERROR_RETURN && p > THREAD_PRIORITY_NORMAL) SetThreadPriority(g_job.thread, p);
}

// Na pracovni vlakno pockat (hlavni vlakno; jen vzacne soubehy: import zdroju, zmena renderu, selhani vyhodnoceni).
// Vysledek zustane pripraveny: nasledujici CreateUpscaler ho prevezme, kdyz sedi, jinak ho zahodi.
static void AsyncSettle(const char* why) {
    if (g_job.state != ASYNC_RUNNING) return;
    if (WaitForSingleObject(g_job.thread, 0) != WAIT_OBJECT_0) {
        BusyScope busy("(cekani na tvorbu na pozadi)");
        const ULONGLONG t0 = GetTickCount64();
        Log("tvorba na pozadi: cekam na dokonceni (%s)", why);
        AsyncBoost();
        const LONGLONG w0 = MsNow();
        WaitForSingleObject(g_job.thread, INFINITE);
        MsAdd(MS_SETTLE, w0);
        Log("tvorba na pozadi: dokoncena po %.1f s cekani", (GetTickCount64() - t0) / 1000.0);
    }
    AsyncCollect();
}

// Konec helperu: pracovni vlakno nejvys ms dokoncit. false = jeste bezi (uvnitr NGX / ffx) - NGX neuklizet a proces
// ukoncit bez CRT (AsyncTerminate).
static bool AsyncWaitExit(DWORD ms) {
    if (g_job.state != ASYNC_RUNNING) return true;
    AsyncBoost();
    if (WaitForSingleObject(g_job.thread, ms) != WAIT_OBJECT_0) {
        Log("tvorba na pozadi jeste bezi (%.1f s) - koncim bez cekani na ni", (GetTickCount64() - g_job.t0) / 1000.0);
        return false;
    }
    AsyncCollect();
    return true;
}

// Konec helperu s kodem code. Pracovni vlakno jeste uvnitr NGX / ffx (AsyncWaitExit = false): bez uklidu NGX,
// bez FgShutdown a bez navratu do CRT (ukonceni procesu by cekalo na zamky v DLL / volalo DLL_PROCESS_DETACH
// s vlaknem uvnitr NGX - hrozi visici helper), jen log (Log ho hned zapisuje) a TerminateProcess. Na pomalem PC je
// tvorba delsi nez cekani bezna. Jinak vraci code (volajici pokracuje obvyklym koncem).
static int AsyncExit(int code, DWORD ms) {
    SkipRunEnd("konec helperu");
    if (AsyncWaitExit(ms)) return code;
    Log("koncim bez uklidu NGX (TerminateProcess, kod %d) - tvorba na pozadi jeste bezi", code);
    {
        std::lock_guard<std::mutex> lk(g_logMx);
        if (g_log) fflush(g_log);
    }
    TerminateProcess(GetCurrentProcess(), (UINT)code);
    return code;  // (sem se nedojde)
}

// Zmenu (render beze zmeny) udelat na pozadi: pozadavek prijmout a potvrdit, dosavadni feature / kontext bezi dal.
// false = podminky nesplneny (nic nebezi, vypnuto, upscaler vypnut / nedostupny...) - volajici udela zmenu obvykle.
static bool AsyncStart(const UpReq& rq) {
    if (!g_cfg.asyncCreate || g_asyncBroken || g_job.state != ASYNC_IDLE) return false;
    const bool running = (g_dlss && !g_dlaaBroken) || (g_fsr && !g_fsrBroken);
    if (!running || !g_ownOk || g_dlssRetryAt || rq.renderW != g_rReqW || rq.renderH != g_rReqH) return false;
    AsyncJob j;
    j.req = rq;
    if (!AsyncPlan(rq, j)) return false;
    if (j.kind == BMSD_UPSCALER_DLSS && !AsyncPrepare()) return false;
    j.gen = g_gen;
    j.t0 = GetTickCount64();
    j.state = ASYNC_RUNNING;
    g_job = j;
    g_job.thread = CreateThread(nullptr, 0, AsyncProc, nullptr, 0, nullptr);
    if (!g_job.thread) {
        Log("WARN: tvorba na pozadi: vlakno nejde spustit (%lu) - zmena na hlavnim vlakne", GetLastError());
        g_job = AsyncJob();
        return false;
    }
    // NORMAL (ne nizsi): sdili s hlavnim vlaknem (HIGHEST) zamky g_queueMx, g_logMx a vnitrni zamky NGX - nizsi priorita
    // by pri vytizenem CPU hrozila inverzi priorit. Kdyz na ni hlavni vlakno ceka, zvedne ji (AsyncBoost).
    SetThreadPriority(g_job.thread, THREAD_PRIORITY_NORMAL);
    // Mereni hlavniho vlakna po dobu tvorby (vypis v AsyncCollect -> MsReport)
    for (MsAcc& a : g_ms) a = MsAcc();
    g_msFrames = 0;
    g_msSkipped = 0;
    g_msIterMaxAt = 0;
    g_msT0 = MsNow();
    g_msOn = true;
    // Pozadavek prijaty: potvrzeni pro proxy (PublishState) hned, skutecny stav (helperOutScale, ...) dal dosavadni
    g_dlssPreset = rq.preset;
    g_dlssInputMode = rq.inputMode;
    g_upReqRaw = rq.upscaler;
    g_upReqValid = rq.upscalerValid;
    Log("tvorba na pozadi: start - %s (pracovni vlakno; dosavadni %s bezi dal)", g_job.what.c_str(),
        g_fsr ? "FSR kontext" : "DLSS feature");
    // Pro log proxy pri potvrzeni (napr. "pozadovano 2x nejde: ..."): skutecny stav je zatim dosavadni. Maze AsyncDrop.
    char msg[256];
    snprintf(msg, sizeof msg, "tvorba na pozadi: %s - zatim bezi dosavadni", g_job.what.c_str());
    SetHelperMsg(msg);
    return true;
}

// Casti vymeny (ms) pro log: dobehnuti GPU, uvolneni dosavadni feature / kontextu, tvorba nebo prevzeti nove
struct SwapTimes {
    double drain = 0.0, release = 0.0, create = 0.0;
};

// Zmena bez zmeny renderu na hlavnim vlakne (vymena po tvorbe na pozadi nebo jeji nahrada): GPU dobehnout, uvolnit
// dosavadni feature / kontext a CreateUpscaler pro prijaty pozadavek (hotovy vysledek z pozadi prevezme, kdyz sedi).
static void RecreateSync(const UpReq& rq, SwapTimes* st = nullptr) {
    LARGE_INTEGER a, b, c, d;
    QueryPerformanceCounter(&a);
    if (!g_dlss && !g_fsr && !g_ownOk) return CreateUpscaler(g_outScaleReq, &rq);
    if (!DrainGpu("vymena feature")) return;
    QueryPerformanceCounter(&b);
    TimingCollectAll();  // casy patri jeste k dosavadni feature
    ReleaseDlss();
    ReleaseFsr();
    QueryPerformanceCounter(&c);
    CreateUpscaler(g_outScaleReq, &rq);
    QueryPerformanceCounter(&d);
    if (st) {
        const double k = 1000.0 / g_qpf.QuadPart;
        st->drain = (b.QuadPart - a.QuadPart) * k;
        st->release = (c.QuadPart - b.QuadPart) * k;
        st->create = (d.QuadPart - c.QuadPart) * k;
    }
}

// Radek o vymene se zapise az po prvnim snimku mostu s novou feature (BridgeMessage -> AsyncSwapLog): casti vymeny
// a CPU cas prvniho vyhodnoceni (NGX / ffx muze pri prvnim pouziti nove feature jeste neco pripravovat) i snimku.
static struct {
    bool pending = false;
    const char* head = "";   // jak vymena dopadla
    SwapTimes st;
    double mainMs = 0.0;     // cela prace hlavniho vlakna pri vymene
    ULONGLONG since = 0;     // start tvorby (GetTickCount64)
} g_swapLog;
static double g_swapEvalMs = -1.0;  // CPU cas prvniho vyhodnoceni po vymene (ProcessFrame); -1 = snimek bez upscaleru

static void AsyncSwapLog(double frameMs) {
    g_swapLog.pending = false;
    char ev[48] = "zadne (snimek bez upscaleru)";
    if (g_swapEvalMs >= 0.0) snprintf(ev, sizeof ev, "%.1f ms CPU", g_swapEvalMs);
    Log("tvorba na pozadi: vymena %s - prace hlavniho vlakna %.0f ms (dobehnuti GPU %.1f, uvolneni dosavadni %.1f, "
        "tvorba / prevzeti nove %.1f), prvni vyhodnoceni %s, prvni snimek mostu %.1f ms, od pozadavku %.1f s",
        g_swapLog.head, g_swapLog.mainMs, g_swapLog.st.drain, g_swapLog.st.release, g_swapLog.st.create, ev, frameMs,
        (GetTickCount64() - g_swapLog.since) / 1000.0);
    g_swapEvalMs = -1.0;
}

// Pred snimkem (BridgeMessage): dokoncenou tvorbu z pozadi pouzit. Pozadavek se mezitim zmenil -> vysledek zahodit
// a tvorit znovu pro posledni pozadavek; jinak vymena (kratka prace hlavniho vlakna jako dalsi prepnuti, desitky ms).
// Pred snimkem, ne po nem: DrainGpu pak ceka jen na minuly snimek mostu (obvykle uz hotovy), ne na prave odeslany.
// false = pracovni vlakno jeste bezi (nic se nezmenilo).
static bool AsyncApply() {
    if (g_job.state == ASYNC_RUNNING) {
        if (WaitForSingleObject(g_job.thread, 0) != WAIT_OBJECT_0) return false;
        AsyncCollect();
    }
    if (g_job.state != ASYNC_READY) return false;
    BusyScope busy("(vymena feature z pozadi)");
    const UpReq cur = ReqNow();
    const ULONGLONG since = g_job.t0;
    if (!SameReq(cur, g_job.req) || g_job.gen != g_gen) {
        Log("tvorba na pozadi: pozadavek se mezitim zmenil - vysledek zahazuji, tvorim pro posledni pozadavek");
        AsyncDrop("mezitim jiny pozadavek");
        if (!AsyncStart(cur)) RecreateSync(cur);
        return true;
    }
    const bool have = (g_job.dlss && g_job.vkRes == VK_SUCCESS && !g_job.lost) || g_job.fsr;
    const unsigned takes = g_asyncTakes;
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    SwapTimes st;
    RecreateSync(cur, &st);  // CreateUpscaler prevezme hotovou feature / kontext (log "... prevzata z tvorby na pozadi")
    QueryPerformanceCounter(&t1);
    if (g_fatal) return true;
    if (g_swapLog.pending) AsyncSwapLog(0.0);  // (predchozi vymena bez snimku mostu mezi tim)
    g_swapLog.pending = true;
    g_swapLog.head = g_asyncTakes != takes ? "hotova (prevzato z pozadi)"
                     : have                ? "obvyklou tvorbou (vysledek z pozadi se nehodil, viz vyse)"
                                           : "obvyklou tvorbou (tvorba na pozadi selhala, viz vyse)";
    g_swapLog.st = st;
    g_swapLog.mainMs = (t1.QuadPart - t0.QuadPart) * 1000.0 / g_qpf.QuadPart;
    g_swapLog.since = since;
    g_swapEvalMs = -1.0;
    return true;
}

// Proxy zmenila preset (Alt+F9), vstup DLSS (Alt+Insert), vystup DLSS (Alt+F3), render (cast B, zmena
// mat_viewportscale) nebo upscaler (menu, od verze 11): pockat na GPU, uvolnit feature / kontext a vytvorit znovu
// (obrazy velikosti vystupu si CreateDlss / CreateFsr prizpusobi, deskriptory prepise). Zmena renderu nic neimportuje
// ani nevytvari vlastni obrazy (vsechny W x H). Bez zmeny renderu a s bezicim upscalerem se nova feature / kontext
// tvori na pozadi (AsyncStart) a vymeni az po dokonceni (AsyncApply); zmena renderu zustava na hlavnim vlakne.
static void RecreateDlss() {
    BusyScope busy;
    const uint32_t p = g_sh->preset, im = g_sh->inputMode;
    const float os = g_sh->outScale;
    const uint32_t rw = g_sh->renderWidth, rh = g_sh->renderHeight;
    const uint32_t ups = g_sh->upscaler, upv = g_sh->upscalerValid;
    if (g_fsrSuspended) {  // S5: po docasnem selhani FSR zkusit znovu pri kazde zmene od proxy (menu, klavesy)
        g_fsrSuspended = false;
        Log("FSR: po selhani vyhodnoceni (%d/%d) zkousim znovu pri teto zmene", g_fsrEvalFails, kFsrMaxEvalFails);
    }
    if (g_sh->upscaler != g_upReqRaw || g_sh->upscalerValid != g_upReqValid)
        Log("zmena upscaleru: %s -> %s (bezel %s)", g_upReqValid ? UpscalerName(g_upReqRaw) : "DLSS (bez volby)",
            g_sh->upscalerValid ? UpscalerName(g_sh->upscaler) : "DLSS (bez volby)", UpscalerName(g_upActive));
    // Novy render plati az po vypsani casu dosavadni feature (TimingCollectAll pise i dosavadni render)
    auto applyRender = [&]() {
        if (rw == g_rReqW && rh == g_rReqH) return;
        const uint32_t ow = g_rW, oh = g_rH;
        SetRender(rw, rh);
        Log("zmena renderu (vstup DLSS): %ux%u -> %ux%u v obrazech %ux%u%s", ow, oh, g_rW, g_rH, g_w, g_h,
            g_rW != g_w || g_rH != g_h ? " (cast B)" : "");
    };
    if (p != g_dlssPreset) Log("zmena presetu: %s -> %s", PresetName(g_dlssPreset).c_str(), PresetName(p).c_str());
    if (im != g_dlssInputMode) Log("zmena vstupu DLSS: %s -> %s", InputName(g_dlssInputMode), InputName(im));
    if (os != g_outScaleReq)
        Log("zmena vystupu DLSS: pozadovano %sx -> %sx", ScaleStr(SanitizeScale(g_outScaleReq)).c_str(),
            ScaleStr(SanitizeScale(os)).c_str());
    g_outScaleReq = os;
    // Tvorba na pozadi (render beze zmeny): bezi-li uz, novy pozadavek jen prijmout (potvrzeni pro proxy) - po jejim
    // dokonceni ho vyridi AsyncApply (vysledek zahodi a tvori pro posledni pozadavek). Jinak ji zkusit spustit:
    // dosavadni feature / kontext bezi dal, vymena az po dokonceni.
    const UpReq rq = {p, im, ups, upv, os, rw, rh};
    const bool renderSame = rw == g_rReqW && rh == g_rReqH;
    if (renderSame && g_job.state != ASYNC_IDLE) {
        g_dlssPreset = p;
        g_dlssInputMode = im;
        g_upReqRaw = ups;
        g_upReqValid = upv;
        Log("tvorba na pozadi jeste %s (%.1f s) - novy pozadavek prijat, vyridi se po jejim dokonceni",
            g_job.state == ASYNC_RUNNING ? "bezi" : "ceka na vymenu", (GetTickCount64() - g_job.t0) / 1000.0);
        return;
    }
    AsyncSettle("zmena renderu");  // render se meni hned: nejdriv tvorbu na pozadi dokoncit (vysledek pak nesedi)
    if (renderSame && AsyncStart(rq)) return;
    // Bez vlastnich obrazu (nebo jeste pred importem) - jen zapamatovat; CreateUpscaler jen ohlasi selhani podle casti
    // (A trvale, B SubFail), GPU nic nedela. Jinak (i bez feature po selhani v casti B nebo pri trvale nedostupnem
    // DLSS - muze jit FSR) se zkousi znovu.
    if (!g_dlss && !g_fsr && !g_ownOk) {
        applyRender();
        CreateUpscaler(g_outScaleReq);
        return;
    }
    if (!DrainGpu("zmena feature DLSS")) return;
    TimingCollectAll();  // casy patri jeste k dosavadni feature
    applyRender();
    ReleaseDlss();
    ReleaseFsr();
    CreateUpscaler(g_outScaleReq);
}

// Vyhodnoceni DLSS pri S > 1 selhalo (ProcessFrame, snimek uz odeslan jako kopie): bez supersamplingu dal.
// Pozadavek proxy zustava potvrzeny; znovu se zkusi az pri dalsi zmene S nebo reimportu. Kdyz uz je prijaty jiny
// pozadavek na S (zmena behem tvorby na pozadi - dosavadni feature jeste bezela se starym S), zkusi se nejdriv on:
// selhalo jen S dosavadni feature. Jeho selhani pri vyhodnoceni pak vede sem znovu a uz na 1.0x.
static void FallbackToNative() {
    BusyScope busy;
    const float was = g_outScale;
    const uint32_t ow = g_outW, oh = g_outH;
    const char* name = g_upActive == BMSD_UPSCALER_FSR ? "FSR" : "DLSS";
    const float req = SanitizeScale(g_outScaleReq);
    const bool tryReq = req != was && req > 1.0f;
    AsyncSettle("prechod na 1.0x");  // CreateUpscaler vysledek z pozadi prevezme (sedi-li) nebo zahodi
    if (!DrainGpu("prechod na 1.0x")) return;
    TimingCollectAll();
    ReleaseDlss();
    ReleaseFsr();
    DestroyBig();  // vystup S > 1 uvolnit pred vytvorenim feature S = 1 (selhani byva nedostatek VRAM)
    if (tryReq) Log("vystup %sx selhal, prijaty pozadavek je %sx - zkousim nejdriv ten", ScaleStr(was).c_str(),
                    ScaleStr(req).c_str());
    CreateUpscaler(tryReq ? g_outScaleReq : 1.0f);
    char msg[256];
    snprintf(msg, sizeof msg, "vyhodnoceni %s s vystupem %ux%u (%sx) selhalo - bezi %sx", name, ow, oh,
             ScaleStr(was).c_str(), ScaleStr(g_dlss || g_fsr ? g_outScale : 1.0f).c_str());
    Log("%s", msg);
    if (g_dlss || g_fsr) SetHelperMsg(msg);
}

// Cast B: vyhodnoceni DLSS selhalo (ProcessFrame, snimek uz odesel roztazeny blitem): feature uvolnit, dal bez DLSS
// (helperRenderOk = 0 -> proxy most nespousti, roztahuje engine). Neni trvale, viz SubFail.
static void SubEvalFail() {
    BusyScope busy;
    AsyncSettle("cast B bez DLSS");
    AsyncDrop("cast B bez DLSS");  // novy pokus az pri dalsi zmene renderu (SubFail)
    if (!DrainGpu("cast B bez DLSS")) return;
    TimingCollectAll();
    ReleaseDlss();
    ReleaseFsr();
    DestroyHdr();  // RGBA16F vstupu HDR nedrzet (CreateDlss je pri dalsim pokusu vytvori znovu)
    g_perfQuality = -1;
    SubFail("vyhodnoceni %s selhalo (viz vyse)", g_upActive == BMSD_UPSCALER_FSR ? "FSR" : "DLSS");
}

// Vyhodnoceni FSR selhalo (S = 1, cast A; snimek uz odesel jako kopie): FSR uvolnit a zkusit dalsi upscaler (DLSS).
// Netrvale (S5): prechodny nedostatek pameti nebo deskriptoru nesmi FSR vypnout do restartu hry (na AMD by pak
// nebezel zadny upscaler). FSR se zkusi znovu pri dalsi zmene od proxy (RecreateDlss); trvale vypnuti az po
// kFsrMaxEvalFails selhanich za sebou.
static void FsrEvalFail() {
    BusyScope busy;
    AsyncSettle("FSR selhalo");
    if (!DrainGpu("FSR selhalo")) return;
    TimingCollectAll();
    ReleaseFsr();
    if (++g_fsrEvalFails >= kFsrMaxEvalFails) {
        FsrUnavailable("vyhodnoceni (ffxDispatch) selhalo %dx za sebou - zkousim dalsi upscaler", g_fsrEvalFails);
    } else {
        char msg[200];
        snprintf(msg, sizeof msg,
                 "FSR: vyhodnoceni (ffxDispatch) selhalo (%d/%d) - docasne jiny upscaler, FSR znovu pri dalsi zmene "
                 "nastaveni (menu)",
                 g_fsrEvalFails, kFsrMaxEvalFails);
        Log("%s", msg);
        SetHelperMsg(msg);
        g_fsrSuspended = true;
    }
    CreateUpscaler(g_outScaleReq);
}

// Vyhodnoceni DLSS selhalo (S = 1, cast A; snimek uz odesel jako kopie, DlaaFail uz DLSS trvale vypnulo): feature
// uvolnit (nedrzet VRAM) a zkusit FSR, symetricky s FsrEvalFail (D1). CreateUpscaler pri g_dlaaBroken DLSS preskoci.
static void DlssEvalFail() {
    BusyScope busy;
    AsyncSettle("DLSS selhalo");
    if (!DrainGpu("DLSS selhalo")) return;
    TimingCollectAll();
    ReleaseDlss();
    CreateUpscaler(g_outScaleReq);
}

static bool ImportResources() {
    BusyScope busy;
    AsyncSettle("reimport zdroju");  // CreateUpscaler nize vysledek prevezme (stejne rozmery) nebo zahodi
    if (!DrainGpu("reimport zdroju")) return false;
    {  // test pomaleho importu (proxy na nej nesmi blokovat hru ani most vypnout): BMS_DLSS_TEST_SLOWIMPORT=ms
        static int s_slow = -1;
        if (s_slow < 0) {
            wchar_t t[16] = L"";
            s_slow = GetEnvironmentVariableW(L"BMS_DLSS_TEST_SLOWIMPORT", t, 16) ? _wtoi(t) : 0;
        }
        if (s_slow > 0) {
            Log("test: BMS_DLSS_TEST_SLOWIMPORT - import pozdrzen o %d ms", s_slow);
            Sleep((DWORD)s_slow);
        }
    }
    TimingCollectAll();  // casy dosavadni feature (pred vynulovanim fence)
    // Po vkDeviceWaitIdle jsou pouzite fence signalizovane: vynulovat, jinak by je dalsi
    // vkQueueSubmit dostal signalizovane (VUID-vkQueueSubmit-fence-00063).
    for (int i = 0; i < kSlots; ++i)
        if (g_fenceUsed[i]) {
            vk.vkResetFences(g_dev, 1, &g_fence[i]);
            g_fenceUsed[i] = false;
        }
    if (g_fgPresenter) FgOnBridgeReimport();  // DLSS-G feature a snapshoty patri ke stare velikosti sceny
    DestroySized();
    for (Img& im : g_img) {
        if (im.img) vk.vkDestroyImage(g_dev, im.img, nullptr);
        if (im.mem) vk.vkFreeMemory(g_dev, im.mem, nullptr);
        im = Img();
    }
    if (!g_semP) {
        if (!ImportSemaphore(g_sh->semProxyHandle, &g_semP) || !ImportSemaphore(g_sh->semHelperHandle, &g_semH))
            return Error("import semaforu selhal"), false;
        Log("semafory importovany");
    }
    const VkExternalMemoryHandleTypeFlagBits ht = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    for (int i = 0; i < BMSD_IMG_COUNT; ++i) {
        const BmsdImage& bi = g_sh->img[i];
        Img& im = g_img[i];
        if (i == BMSD_IMG_DEPTH_IN && !IsBridgeDepthFormat((VkFormat)bi.format))
            return Error("nepodporovany format hloubky sceny %d", (int)bi.format), false;
        im.aspect = IsBridgeDepthFormat((VkFormat)bi.format)
                        ? (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)
                        : VK_IMAGE_ASPECT_COLOR_BIT;
        VkExternalMemoryImageCreateInfo emi = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr, ht};
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &emi};
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = (VkFormat)bi.format;
        ci.extent = {bi.width, bi.height, 1};
        ci.mipLevels = 1;
        ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = bi.usage;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkResult r = vk.vkCreateImage(g_dev, &ci, nullptr, &im.img);
        if (r != VK_SUCCESS) return Error("vkCreateImage %d selhal %d", i, r), false;
        VkMemoryRequirements req = {};
        vk.vkGetImageMemoryRequirements(g_dev, im.img, &req);
        if (req.size > bi.allocSize) {  // konec obrazu by lezel mimo importovanou pamet (MMU fault pri cteni)
            CloseHandle((HANDLE)(uintptr_t)bi.handle);
            return Error("obraz %d %ux%u: helper potrebuje %llu B, proxy sdili jen %llu B", i, bi.width, bi.height,
                         (unsigned long long)req.size, (unsigned long long)bi.allocSize), false;
        }
        uint32_t type = DeviceLocalType(req.memoryTypeBits);
        VkMemoryDedicatedAllocateInfo ded = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, nullptr, im.img};
        VkImportMemoryWin32HandleInfoKHR imp = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR, &ded, ht,
                                                (HANDLE)(uintptr_t)bi.handle};
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &imp, bi.allocSize, type};
        r = vk.vkAllocateMemory(g_dev, &ai, nullptr, &im.mem);
        CloseHandle((HANDLE)(uintptr_t)bi.handle);
        if (r != VK_SUCCESS) return Error("import pameti obrazu %d selhal %d (req %llu, sdileno %llu)", i, r,
                                          (unsigned long long)req.size, (unsigned long long)bi.allocSize), false;
        r = vk.vkBindImageMemory(g_dev, im.img, im.mem, 0);
        if (r != VK_SUCCESS) return Error("bind obrazu %d selhal %d", i, r), false;
        im.w = bi.width;
        im.h = bi.height;
    }
    g_w = g_sh->width;
    g_h = g_sh->height;
    if ((VkFormat)g_sh->img[BMSD_IMG_DEPTH_IN].format != g_depthFmt || g_sh->generation == 1)
        Log("hloubka sceny: %s (Vulkan format %d)",
            g_sh->img[BMSD_IMG_DEPTH_IN].format == VK_FORMAT_D32_SFLOAT_S8_UINT ? "D32S8" : "D24S8",
            (int)g_sh->img[BMSD_IMG_DEPTH_IN].format);
    g_depthFmt = (VkFormat)g_sh->img[BMSD_IMG_DEPTH_IN].format;
    {  // [bridge] HighPrecision: proxy vytvorila obrazy barvy v RGBA16F (linearni hodnoty); jinak B8G8R8A8 jako vzdy
        const bool sc = (VkFormat)g_sh->img[BMSD_IMG_COLOR_IN].format == kHdrFormat &&
                        (VkFormat)g_sh->img[BMSD_IMG_COLOR_OUT].format == kHdrFormat;
        if (sc != g_scIn)
            Log(sc ? "barva sceny od proxy je R16G16B16A16_SFLOAT (linearni hodnoty) - upscaler i finalni obrazy v RGBA16F, "
                     "bez prevodu pres 8 bitu"
                   : "barva sceny od proxy je zase B8G8R8A8 (sRGB)");
        g_scIn = sc;
    }
    g_inW = g_w;  // vlastni vstupni obrazy (MV, linearni barva, hloubka R32F) maji vzdy plnou velikost
    g_inH = g_h;
    // Render (vstup DLSS): cast A = cely sdileny obraz, cast B = sub-rect. Proxy ho zapisuje pred generation,
    // feature tak vznikne rovnou s nim.
    SetRender(g_sh->renderWidth, g_sh->renderHeight);
    Log("obrazy importovany: %ux%u (generace %d)", g_w, g_h, g_sh->generation);
    if (g_rW != g_w || g_rH != g_h) Log("render (vstup DLSS): %ux%u v obrazech %ux%u (cast B)", g_rW, g_rH, g_w, g_h);

    // Nefatalni: bez nich jen nejde DLAA a ladeni MV. S posila proxy spolu s novymi zdroji (pred generation),
    // feature tak vznikne rovnou s aktualnim S.
    if (g_computeOk && !CreateSized()) DestroySized();
    if (g_sh->outScale != g_outScaleReq)
        Log("zmena vystupu DLSS: pozadovano %sx -> %sx", ScaleStr(SanitizeScale(g_outScaleReq)).c_str(),
            ScaleStr(SanitizeScale(g_sh->outScale)).c_str());
    g_outScaleReq = g_sh->outScale;
    CreateUpscaler(g_outScaleReq);
    return true;
}

static VkImageMemoryBarrier IB(VkImage img, VkImageAspectFlags aspect, VkAccessFlags src, VkAccessFlags dst,
                               VkImageLayout oldL, VkImageLayout newL, uint32_t srcQ = VK_QUEUE_FAMILY_IGNORED,
                               uint32_t dstQ = VK_QUEUE_FAMILY_IGNORED) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    b.oldLayout = oldL;
    b.newLayout = newL;
    b.srcQueueFamilyIndex = srcQ;
    b.dstQueueFamilyIndex = dstQ;
    b.image = img;
    b.subresourceRange = {aspect, 0, 1, 0, 1};
    return b;
}

static void PB(VkCommandBuffer cmd, VkPipelineStageFlags src, VkPipelineStageFlags dst, uint32_t n,
               const VkImageMemoryBarrier* b) {
    vk.vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 0, nullptr, n, b);
}

// ---------------------------------------------------------------------------
// Reprojekce clip -> clip minuleho snimku: prevCam * inverse(cam), v double.
// Matice jsou po radcich (registry c8..c11): clip_i = dot(radek_i, (x, y, z, 1)).
// ---------------------------------------------------------------------------
static bool Invert4(const double* m, double* inv) {
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 8; ++c) a[r][c] = c < 4 ? m[r * 4 + c] : (c - 4 == r ? 1.0 : 0.0);
    for (int col = 0; col < 4; ++col) {
        int piv = col;
        for (int r = col + 1; r < 4; ++r)
            if (fabs(a[r][col]) > fabs(a[piv][col])) piv = r;
        if (fabs(a[piv][col]) < 1e-300) return false;
        if (piv != col)
            for (int c = 0; c < 8; ++c) {
                double t = a[col][c];
                a[col][c] = a[piv][c];
                a[piv][c] = t;
            }
        double d = 1.0 / a[col][col];
        for (int c = 0; c < 8; ++c) a[col][c] *= d;
        for (int r = 0; r < 4; ++r) {
            if (r == col || a[r][col] == 0.0) continue;
            double f = a[r][col];
            for (int c = 0; c < 8; ++c) a[r][c] -= f * a[col][c];
        }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) inv[r * 4 + c] = a[r][c + 4];
    return true;
}

static bool BuildReprojection(const float* cam, const float* prevCam, float* out) {
    double C[16], P[16], Ci[16];
    for (int i = 0; i < 16; ++i) {
        C[i] = cam[i];
        P[i] = prevCam[i];
    }
    if (!Invert4(C, Ci)) return false;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            double s = 0.0;
            for (int k = 0; k < 4; ++k) s += P[r * 4 + k] * Ci[k * 4 + c];
            out[r * 4 + c] = (float)s;
        }
    return true;
}

// Pohyb kamery mezi snimky pro detekci strihu (Programming Guide 3.13): posun oka v jednotkach
// sveta a zmena smeru pohledu ve stupnich. Oko je bod, kde clip x = y = w = 0, tedy
// inverse(cam) * (0, 0, 1, 0); smer pohledu je linearni cast radku w (u perspektivy w = hloubka).
static bool CameraMotion(const float* cam, const float* prevCam, double* dist, double* angleDeg) {
    double C[16], P[16], Ci[16], Pi[16];
    for (int i = 0; i < 16; ++i) {
        C[i] = cam[i];
        P[i] = prevCam[i];
    }
    if (!Invert4(C, Ci) || !Invert4(P, Pi)) return false;
    if (fabs(Ci[14]) < 1e-12 || fabs(Pi[14]) < 1e-12) return false;
    double d2 = 0.0, dot = 0.0, lc = 0.0, lp = 0.0;
    for (int k = 0; k < 3; ++k) {
        double e = Ci[k * 4 + 2] / Ci[14] - Pi[k * 4 + 2] / Pi[14];
        d2 += e * e;
        dot += C[12 + k] * P[12 + k];
        lc += C[12 + k] * C[12 + k];
        lp += P[12 + k] * P[12 + k];
    }
    if (lc <= 0.0 || lp <= 0.0) return false;
    double c = dot / sqrt(lc * lp);
    c = c > 1.0 ? 1.0 : c < -1.0 ? -1.0 : c;
    *dist = sqrt(d2);
    *angleDeg = acos(c) * 57.29577951308232;
    return true;
}

struct MvPush {  // musi odpovidat bloku push_constant v mv.comp (std430)
    float rows[16];
    float size[2];
    float jitter[2];
    float debugScale;
    uint32_t valid;
    float vmDepth;
    uint32_t objMode;   // BMSD_OBJMV_* (0 = OBJMV_IN necist)
    float objTol;
    uint32_t statBase;  // zacatek pocitadel slotu v bufferu (pocet uint)
    float prevJitter[2];  // jitter minuleho snimku (ViewmodelCheck)
    uint32_t vmCheck;     // bit 0 = zapsat jas do vazby 14[bit 2], bit 1 = cist minuly z 13[bit 2 ^ 1]
};
static_assert(sizeof(MvPush) == 116, "MvPush");

struct DownPush {  // musi odpovidat bloku push_constant v downsample.comp (std430)
    float ratio[2];    // velikost vystupu DLSS / finalni velikost po osach
    float k;           // HDR_IN: sila inverzniho tone mappingu
    uint32_t flags;    // bit 0: orezat prekmit (s doostrenim), bit 1: filtrovat v linearnim svetle
    uint32_t kernel;   // [upscale] DownsampleFilter
};
static_assert(sizeof(DownPush) == 20, "DownPush");

// Push konstanty alpha.comp (a = k inverzniho tone mappingu, jen HDR_IN) a sharpen.comp (a = con): std430 float na
// offsetu 0, vec2 na offsetu 8. scale = velikost vstupu (sub-rect COLOR_IN) / velikost vystupu: odkud cist alfu.
struct AlphaPush {
    float a;
    float pad;
    float scale[2];
};
static_assert(sizeof(AlphaPush) == 16, "AlphaPush");

// Parametry kamery pro FSR (prevod hloubky na vzdalenost: disokluze, rychlost, zamky) z cViewProj bez jitteru. Radky
// x, y, z, w (registry c8..c11), perspektiva D3D LH: z_ndc = A + B / w_view (0 = near, 1 = far). Radek w je smer
// pohledu (normalizuje se na delku 1), radek z = A * w + (0, 0, 0, B): near = -B / A, far = B / (1 - A); svisly FOV
// z delky radku y (P11 = 1 / tan(fovY / 2)). false = neni to ocekavana perspektiva (pak FSR dostane zalohu).
static bool CameraNearFarFov(const float* cam, float* nearZ, float* farZ, float* fovY) {
    double lw = 0.0, A = 0.0, ly = 0.0;
    for (int k = 0; k < 3; ++k) {
        lw += (double)cam[12 + k] * cam[12 + k];
        A += (double)cam[8 + k] * cam[12 + k];
        ly += (double)cam[4 + k] * cam[4 + k];
    }
    if (!(lw > 1e-24)) return false;
    A /= lw;
    lw = sqrt(lw);
    ly = sqrt(ly) / lw;
    const double B = ((double)cam[11] - A * cam[15]) / lw;
    if (!(A > 1.0) || !(B < 0.0) || !(ly > 1e-6)) return false;
    const double n = -B / A, f = B / (1.0 - A);
    if (!(n > 0.0) || !(f > n)) return false;
    *nearZ = (float)n;
    *farZ = (float)std::min(f, 1e9);
    *fovY = (float)(2.0 * atan(1.0 / ly));
    return true;
}

// Obraz pro ffx API: popis (format, velikost, pouziti) a stav, ve kterem je pri dispatchi; FSR si z nej udela vlastni
// pohledy a po dispatchi ho vrati do stejneho stavu. D24S8 (DEPTH_IN): format R32_UINT + DEPTH|STENCIL -> pohled
// D24_UNORM_S8_UINT s aspektem hloubky; D32S8 (AMD): R32_FLOAT + DEPTH|STENCIL -> D32_SFLOAT_S8_UINT
// (ffx_vk.cpp, getVkFormatFromSurfaceFormatAndUsage).
static FfxApiResource FfxImage(VkImage img, VkFormat fmt, uint32_t w, uint32_t h, uint32_t usage, uint32_t state) {
    FfxApiResource r = {};
    r.resource = (void*)img;
    r.description.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
    r.description.format = ffxApiGetSurfaceFormatVK(fmt);
    r.description.width = w;
    r.description.height = h;
    r.description.depth = 1;
    r.description.mipCount = 1;
    r.description.flags = FFX_API_RESOURCE_FLAGS_NONE;
    r.description.usage = usage;
    r.state = state;
    return r;
}

// Jedno vyhodnoceni FSR do cmd. Vstupy jsou v SHADER_READ_ONLY (COMPUTE_READ), vystup v GENERAL (UNORDERED_ACCESS),
// stejne jako pro NGX. Konvence (overeno v harnessu, test fsr):
//   jitter  = posun obrazu v pixelech renderu (+x doprava, +y dolu) = to, co proxy pridava do matic; FSR ho bere stejne
//             (ffx_fsr3upscaler_upsample.h: nejitterovana pozice vzorku = stred pixelu - Jitter()), znamenka z ini
//             a Alt+F11 plati jako u DLSS,
//   MV      = minula - aktualni pozice v pixelech renderu (mv.comp) -> motionVectorScale = (1, 1) (* [dlaa] MVScale),
//   hloubka = D3D9 0 = near, 1 = far (bez FFX_UPSCALE_ENABLE_DEPTH_INVERTED / _INFINITE), near/far/FOV z kamery,
//             1 jednotka Source = 1 palec (viewSpaceToMetersFactor 0.0254),
//   expozice auto (kontext), preExposure 1, ostreni FSR vypnute (RCAS dela helper sam podle [dlaa] Sharpness).
//   maska reaktivity (od verze 14) = reactive (castice, kour, ohen, jiskry z proxy, src/reactive.inl).
static ffxReturnCode_t DispatchFsr(VkCommandBuffer cmd, VkImage color, VkFormat colorFmt, VkImage depth, bool depthR32,
                                   VkImage out, VkFormat outFmt, float jx, float jy, bool reset, float dtMs,
                                   VkImage reactive, VkImage mv) {
    const uint32_t READ = FFX_API_RESOURCE_STATE_COMPUTE_READ;
    ffxDispatchDescUpscale d = {};
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    d.commandList = cmd;
    d.color = FfxImage(color, colorFmt, g_inW, g_inH, FFX_API_RESOURCE_USAGE_READ_ONLY, READ);
    d.depth = depthR32 ? FfxImage(depth, kDepthFormat, g_inW, g_inH, FFX_API_RESOURCE_USAGE_READ_ONLY, READ)
                       : FfxImage(depth, g_depthFmt, g_inW, g_inH,
                                  FFX_API_RESOURCE_USAGE_DEPTHTARGET | FFX_API_RESOURCE_USAGE_STENCILTARGET, READ);
    d.motionVectors = FfxImage(mv, kMvFormat, g_inW, g_inH, FFX_API_RESOURCE_USAGE_READ_ONLY, READ);
    d.output = FfxImage(out, outFmt, g_outW, g_outH, FFX_API_RESOURCE_USAGE_UAV, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    // exposure: zadny obraz. reactive (a s [upscale] ReactiveTC i transparencyAndComposition): maska reaktivity
    // z proxy (reactive.comp, R8 velikosti vstupu), VK_NULL_HANDLE = zadny obraz (jako verze 13).
    if (reactive) {
        d.reactive = FfxImage(reactive, kReactFormat, g_inW, g_inH, FFX_API_RESOURCE_USAGE_READ_ONLY, READ);
        if (g_cfg.reactiveTC) d.transparencyAndComposition = d.reactive;
    }
    d.jitterOffset = {jx, jy};
    d.motionVectorScale = {g_cfg.mvScaleX, g_cfg.mvScaleY};
    d.renderSize = {g_rW, g_rH};  // cast B: sub-rect od (0, 0) v obrazech W x H (FSR prepocita UV podle popisu obrazu)
    d.upscaleSize = {g_outW, g_outH};
    d.enableSharpening = false;
    d.sharpness = 0.0f;
    d.frameTimeDelta = dtMs > 0.0f && dtMs < 1000.0f ? dtMs : 1000.0f / 60.0f;
    d.preExposure = 1.0f;
    d.reset = reset;
    float n = 7.0f, f = 28000.0f, fov = 1.02f;  // zaloha: Source/BMS near 7, far 28000 j, svisle ~58 st (90 st 16:9)
    const bool camOk = g_sh->camValid && CameraNearFarFov(g_sh->cam, &n, &f, &fov);
    d.cameraNear = n;
    d.cameraFar = f;
    d.cameraFovAngleVertical = fov;
    d.viewSpaceToMetersFactor = 0.0254f;
    d.flags = g_fsrNonLinFlags ? FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB : 0;  // S4, stejne jako kontext
    static unsigned s_camLogs;
    if (g_fsrLoggedNear < 0.0f || fabsf(n - g_fsrLoggedNear) > 0.05f * g_fsrLoggedNear ||
        fabsf(f - g_fsrLoggedFar) > 0.05f * g_fsrLoggedFar || fabsf(fov - g_fsrLoggedFov) > 0.05f * g_fsrLoggedFov) {
        g_fsrLoggedNear = n;
        g_fsrLoggedFar = f;
        g_fsrLoggedFov = fov;
        if (++s_camLogs <= 20 || s_camLogs % 100 == 0)
            Log("FSR kamera: near %.2f, far %.0f, FOV svisle %.1f st%s", n, f, fov * 57.29578f,
                camOk ? "" : " (zaloha - kamera neplatna nebo neni perspektiva D3D)");
    }
    // FSR 3.1.4+: jemne pruhy (mrizky) bere FSR kvuli jitteru jako zmenu stinovani, zahazuje historii a vzor blika.
    // Mensi citlivost = klid; 0 = zmeny svetla dobihaji pomalu. Starsi FSR klic nezna (kod != 0) - bez ucinku.
    if (g_ffxConfigure) {
        static bool s_logged;
        float val = g_cfg.fsrShadingChange;
        ffxConfigureDescUpscaleKeyValue kv = {};
        kv.header.type = FFX_API_CONFIGURE_DESC_TYPE_UPSCALE_KEYVALUE;
        kv.key = FFX_API_CONFIGURE_UPSCALE_KEY_FSHADINGCHANGESCALE;
        kv.ptr = &val;
        const ffxReturnCode_t cr = g_ffxConfigure(&g_fsr, &kv.header);
        if (!s_logged) Log("FSR: citlivost na zmenu stinovani %.2f ([upscale] FsrShadingChange, kod %u)", val, (unsigned)cr);
        s_logged = true;
    }
    return g_ffxDispatch(&g_fsr, &d.header);
}

// Prezentace v hlavnim helperu a Frame Generation (jen s BmsdShared::fgPresenter)
static unsigned WindowDpi(HWND w);  // (definice u wWinMain)
#include "fg.inl"

// ---------------------------------------------------------------------------
// Ladeni masky reaktivity ([upscale] ReactiveDump): v prikazech snimku (pred predanim obrazu proxy) kopie COLOR_IN,
// COLOR_OUT a MASK_IN do bufferu viditelneho z CPU, po fence snimku zapis BMP (rmdump_NN_in / _out / _mask.bmp vedle
// helperu). Snimek s dumpem ceka na GPU (jen ladeni). A/B s maskou a bez: [upscale] ReactiveFsr=0 - proxy masku
// posila dal (stejna oblast efektu), FSR ji nedostane.
// ---------------------------------------------------------------------------
static VkBuffer g_rmdBuf;
static VkDeviceMemory g_rmdMem;
static void* g_rmdPtr;
static VkDeviceSize g_rmdSize;
static int g_rmdLeft = -1, g_rmdIdx, g_rmdSeen;
static PFN_vkCmdCopyImageToBuffer g_rmdCopy;  // vlastni ukazatele (fvk se nacita jen s presenterem FG)
static PFN_vkDestroyBuffer g_rmdDestroyBuf;

static bool RmDumpWanted() {
    // na povel (After=-1) i bez masky: srovnani vstupu a vystupu
    if ((!g_sh->maskDraws && g_cfg.reactiveDumpAfter >= 0) || !FullInput(BMSD_IMG_MASK_IN)) return false;
    if (g_cfg.reactiveDumpAfter < 0) {
        // ReactiveDumpAfter=-1: kazde vytvoreni souboru rmdump.go vedle helperu (test ho vytvori ve spravnou chvili)
        // spusti davku ReactiveDump trojic; helper soubor smaze. Celkem nejvys 400 trojic.
        if (g_rmdLeft <= 0) {
            const std::wstring go = g_dir + L"\\rmdump.go";
            if (GetFileAttributesW(go.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
            DeleteFileW(go.c_str());
            if (g_rmdIdx >= 400) return false;
            g_rmdLeft = g_cfg.reactiveDump;
            g_rmdSeen = 0;
            Log("maska: dump spusten souborem rmdump.go (%d trojic od indexu %d)", g_rmdLeft, g_rmdIdx);
        }
        ++g_rmdSeen;
        return (g_rmdSeen - 1) % g_cfg.reactiveDumpEvery == 0;
    }
    if (g_rmdLeft < 0) g_rmdLeft = g_cfg.reactiveDump;
    if (g_rmdLeft <= 0) return false;
    ++g_rmdSeen;
    return g_rmdSeen > g_cfg.reactiveDumpAfter && (g_rmdSeen - g_cfg.reactiveDumpAfter) % g_cfg.reactiveDumpEvery == 0;
}

static bool RmDumpRecord(VkCommandBuffer cmd) {
    if (!g_rmdCopy) {
        g_rmdCopy = (PFN_vkCmdCopyImageToBuffer)vk.vkGetDeviceProcAddr(g_dev, "vkCmdCopyImageToBuffer");
        g_rmdDestroyBuf = (PFN_vkDestroyBuffer)vk.vkGetDeviceProcAddr(g_dev, "vkDestroyBuffer");
        if (!g_rmdCopy || !g_rmdDestroyBuf) return false;
    }
    const VkDeviceSize one = (VkDeviceSize)g_w * g_h * 4, size = one * 3;
    if (g_rmdSize != size) {
        if (g_rmdBuf) g_rmdDestroyBuf(g_dev, g_rmdBuf, nullptr);
        if (g_rmdMem) vk.vkFreeMemory(g_dev, g_rmdMem, nullptr);
        g_rmdBuf = VK_NULL_HANDLE;
        g_rmdMem = VK_NULL_HANDLE;
        g_rmdPtr = nullptr;
        g_rmdSize = 0;
        VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        if (vk.vkCreateBuffer(g_dev, &bci, nullptr, &g_rmdBuf) != VK_SUCCESS) return false;
        VkMemoryRequirements req = {};
        vk.vkGetBufferMemoryRequirements(g_dev, g_rmdBuf, &req);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size,
                                   HostVisibleType(req.memoryTypeBits)};
        if (ai.memoryTypeIndex == UINT32_MAX || vk.vkAllocateMemory(g_dev, &ai, nullptr, &g_rmdMem) != VK_SUCCESS ||
            vk.vkBindBufferMemory(g_dev, g_rmdBuf, g_rmdMem, 0) != VK_SUCCESS ||
            vk.vkMapMemory(g_dev, g_rmdMem, 0, VK_WHOLE_SIZE, 0, &g_rmdPtr) != VK_SUCCESS)
            return false;
        g_rmdSize = size;
    }
    const VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT,
                                VK_ACCESS_TRANSFER_READ_BIT};
    vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0,
                            nullptr, 0, nullptr);
    const int src[3] = {BMSD_IMG_COLOR_IN, BMSD_IMG_COLOR_OUT, BMSD_IMG_MASK_IN};
    for (int k = 0; k < 3; ++k) {
        VkBufferImageCopy r = {};
        r.bufferOffset = one * k;
        r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        r.imageExtent = {g_w, g_h, 1};
        g_rmdCopy(cmd, g_img[src[k]].img, VK_IMAGE_LAYOUT_GENERAL, g_rmdBuf, 1, &r);
    }
    const VkMemoryBarrier hb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                                VK_ACCESS_HOST_READ_BIT};
    vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hb, 0, nullptr, 0,
                            nullptr);
    return true;
}

static void RmDumpWrite(VkFence fence, uint64_t N, bool fsr, bool maskUsed) {
    if (vk.vkWaitForFences(g_dev, 1, &fence, VK_TRUE, kGpuTimeoutNs) != VK_SUCCESS || !g_rmdPtr) return;
    static const wchar_t* names[3] = {L"in", L"out", L"mask"};
    const size_t one = (size_t)g_w * g_h * 4;
    bool ok = true;
    for (int k = 0; k < 3; ++k) {
        wchar_t path[MAX_PATH + 64];
        swprintf(path, MAX_PATH + 64, L"%ls\\rmdump_%02d_%ls.bmp", g_dir.c_str(), g_rmdIdx, names[k]);
        FILE* fp = _wfopen(path, L"wb");
        if (!fp) {
            ok = false;
            continue;
        }
        BITMAPFILEHEADER fh = {};
        BITMAPINFOHEADER ih = {};
        fh.bfType = 0x4D42;
        fh.bfOffBits = sizeof fh + sizeof ih;
        fh.bfSize = (DWORD)(fh.bfOffBits + one);
        ih.biSize = sizeof ih;
        ih.biWidth = (LONG)g_w;
        ih.biHeight = -(LONG)g_h;
        ih.biPlanes = 1;
        ih.biBitCount = 32;
        fwrite(&fh, sizeof fh, 1, fp);
        fwrite(&ih, sizeof ih, 1, fp);
        fwrite((const uint8_t*)g_rmdPtr + one * k, 1, one, fp);
        fclose(fp);
    }
    Log("maska: dump %d (N %llu, render %ux%u, %s, maska %s, %u draw) %s", g_rmdIdx, (unsigned long long)N, g_rW, g_rH,
        fsr ? "FSR" : "DLSS", maskUsed ? "pouzita" : "nepouzita", g_sh->maskDraws, ok ? "ulozen" : "SELHAL");
    ++g_rmdIdx;
    --g_rmdLeft;
}

// ---------------------------------------------------------------------------
// Stabilizator po DLSS ([dlaa] Stabilize, vychozi -1 = auto): src\helper\stab.comp. Vlastni layout, sada a obrazy
// (kruh P vystupu jako pole vrstev, pocitadlo shody, vystup) - s vypnutou volbou se nic z toho nevytvori ani nevola.
// Jen pro finalni obraz RGBA8 (ne [bridge] HighPrecision) a 2..16 fazi jitteru.
// ---------------------------------------------------------------------------
#include "stab_comp.h"  // kStabCompSpv
static DWORD g_gamePid;  // PID hry (nastavi wWinMain; jen pro vypinac stabilizatoru klavesou)
static struct {
    int on = -2, stillOnly = 1;      // on: -2 = nastaveni jeste nenacteno, -1 auto, 0 vypnuto, 1 vzdy
    int moveOn = 0;                  // [dlaa] StabilizeMove (stabm_*.comp), stejne hodnoty
    float moveAlpha = 0.2f, moveLo = 8.0f / 255.0f, moveHi = 20.0f / 255.0f, moveMax = 16.0f / 255.0f, moveStrength = 1.0f;
    float darkLo = 64.0f / 255.0f, darkHi = 112.0f / 255.0f;   // [debug] StabMoveDark: ve tme se za pohybu neustaluje (svitilna)
    bool actStill = false, actMove = false, moveFailed = false;
    int key = 0;                     // [dlaa] StabilizeKey: Alt + klavesa prepina za behu (0 = zadna)
    bool live = true, keyDown = false;
    float lo = 8.0f / 255.0f, hi = 20.0f / 255.0f, strength = 1.0f;
    bool failed = false;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    // sady: klic (vstup, obraz MV snimku) - s FG se obraz MV strida mezi g_mvImg a snapshoty, sada se prepisuje jen vyjimecne
    VkDescriptorSet set[8] = {};
    VkImageView inView[8] = {}, mvView[8] = {}, maskView[8] = {};
    uint32_t nextSet = 0;
    VkImage ring = VK_NULL_HANDLE;
    VkDeviceMemory ringMem = VK_NULL_HANDLE;
    VkImageView ringView = VK_NULL_HANDLE;
    OwnImg cnt, out;
    uint32_t w = 0, h = 0, layers = 0;
    bool fresh = true;
    uint32_t frame = 0, sinceReset = 0;
    uint64_t lastN = 0;
} g_stab;
struct StabPush {
    int32_t slot, phases, reset, mask;   // mask: 1 = proxy v tomto snimku poslala masku (voda, vyboje, castice)
    float lo, hi, strength;
    float mvMin;   // MV (px renderu) nad tuto mez a v obraze = pohyb v obraze (posouvana textura, objekt): neustalovat
    int32_t rw, rh;   // platna cast vstupu (render) od (0, 0)
};

// Jednou za snimek: nacte nastaveni, vypinac za behu (Alt + StabilizeKey, jen kdyz je nastavena) a urci, co v tomto
// snimku bezi. -1 = auto: ve stoje DLSS se vsemi presety (do 1.2.9 jen L a M) i FSR (do 1.4.3 ne), za pohybu vychozi vypnuto (StabilizeMove=0). U K se v nekterych vzdalenostech potka
// mrizka demodulace svetla s rozteci pletiva a po plotu chodi mekke skvrny jasu v rytmu fazi jitteru. FSR kmita
// mene, ale tenke vzdalene prouzky se s nim chveji take.
static void StabUpdate(bool dlssLM, bool fsr) {
    if (g_stab.on < -1) {
        auto mode = [](const wchar_t* key, const wchar_t* def) {
            const int v = (int)wcstol(IniStr(L"dlaa", key, def).c_str(), nullptr, 0);
            return v < 0 ? -1 : v ? 1 : 0;
        };
        g_stab.on = mode(L"Stabilize", L"-1");
        g_stab.lo = std::min(254.0f, std::max(0.0f, IniFloat(L"StabilizeLow", 8.0f))) / 255.0f;
        g_stab.hi = std::max(g_stab.lo + 1.0f / 255.0f, IniFloat(L"StabilizeHigh", 20.0f) / 255.0f);
        g_stab.strength = std::min(1.0f, std::max(0.0f, IniFloat(L"StabilizeStrength", 1.0f)));
        g_stab.stillOnly = wcstol(IniStr(L"dlaa", L"StabilizeStill", L"1").c_str(), nullptr, 0) != 0 ? 1 : 0;
        g_stab.key = (int)wcstol(IniStr(L"dlaa", L"StabilizeKey", L"0").c_str(), nullptr, 0) & 0xFF;
        g_stab.moveOn = mode(L"StabilizeMove", L"0");   // 1.2.9: -1 (L / M) - tahlo svetlo svitilny (skvrnita stopa za kuzelem)
        g_stab.moveAlpha = std::min(1.0f, std::max(0.05f, IniFloat(L"StabilizeMoveAlpha", 0.2f)));
        g_stab.moveLo = std::max(0.0f, IniFloat(L"StabilizeMoveLow", 8.0f)) / 255.0f;
        g_stab.moveHi = std::max(g_stab.moveLo + 1.0f / 255.0f, IniFloat(L"StabilizeMoveHigh", 20.0f) / 255.0f);
        g_stab.moveMax = std::max(0.0f, IniFloat(L"StabilizeMoveMax", 16.0f)) / 255.0f;
        g_stab.moveStrength = std::min(1.0f, std::max(0.0f, IniFloat(L"StabilizeMoveStrength", 1.0f)));
        static const float darkT[4][2] = {{0.0f, 0.0f}, {64.0f, 112.0f}, {128.0f, 176.0f}, {168.0f, 216.0f}};
        const long dk = std::min(3L, std::max(0L, wcstol(IniStr(L"debug", L"StabMoveDark", L"1").c_str(), nullptr, 0)));
        g_stab.darkLo = darkT[dk][0] / 255.0f;
        g_stab.darkHi = darkT[dk][1] / 255.0f;
        Log("config [debug] StabMoveDark: uklidneni za pohybu od jasu %.0f..%.0f / 255", g_stab.darkLo * 255.0f, g_stab.darkHi * 255.0f);
        Log("config [dlaa] Stabilize=%d (-1 = auto: DLSS i FSR; za pohybu jen preset L / M) StabilizeLow=%.0f StabilizeHigh=%.0f StabilizeStrength=%.2f "
            "StabilizeStill=%d StabilizeKey=0x%02X StabilizeMove=%d StabilizeMoveAlpha=%.2f StabilizeMoveLow=%.0f StabilizeMoveHigh=%.0f StabilizeMoveMax=%.0f",
            g_stab.on, g_stab.lo * 255.0f, g_stab.hi * 255.0f, g_stab.strength, g_stab.stillOnly, g_stab.key, g_stab.moveOn, g_stab.moveAlpha, g_stab.moveLo * 255.0f, g_stab.moveHi * 255.0f, g_stab.moveMax * 255.0f);
    }
    if (g_stab.key && (g_stab.on || g_stab.moveOn)) {
        const bool down = (GetAsyncKeyState(g_stab.key) & 0x8000) && (GetAsyncKeyState(VK_MENU) & 0x8000);
        if (down && !g_stab.keyDown) {
            DWORD fp = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &fp);
            if (fp == g_gamePid) {
                g_stab.live = !g_stab.live;
                Log("stabilizator: %s klavesou (Alt + 0x%02X)", g_stab.live ? "zapnut" : "vypnut", g_stab.key);
            }
        }
        g_stab.keyDown = down;
    }
    const bool allow = g_stab.live && !fsr && !g_scIn;
    // auto: DLSS vzdy, FSR jen kdyz proxy znaci tekouci vodu (maskFlags) - jinak by ji prumer pres snimky zpomalil a rozmazal
    const bool still = g_stab.live && !g_scIn && !g_stab.failed && (g_stab.on == 1 || (g_stab.on < 0 && (!fsr || (g_sh->maskFlags & 1u))));
    const bool move = allow && !g_stab.moveFailed && (g_stab.moveOn == 1 || (g_stab.moveOn < 0 && dlssLM));
    if (still != g_stab.actStill || move != g_stab.actMove)
        Log("stabilizator: ve stoje %s, za pohybu %s (%s)", still ? "zapnut" : "vypnut", move ? "zapnut" : "vypnut",
            fsr ? "FSR" : "DLSS");
    if (!still) g_stab.lastN = 0;   // po zapnuti: N != lastN + 1 -> kruh od zacatku
    g_stab.actStill = still;
    g_stab.actMove = move;
}

// Pohledy finalnich obrazu zanikly (DestroySized, GPU stoji): sady stabilizatoru prepsat i pri stejnem rozliseni - novy
// pohled muze dostat stejny handle a porovnani v StabEnsure by zmenu nepoznalo. Historie patri ke starym obrazum.
static void StabViewsGone() {
    for (int i = 0; i < 8; ++i) g_stab.inView[i] = g_stab.mvView[i] = VK_NULL_HANDLE;
    g_stab.lastN = 0;
}

static void StabDestroyImages() {
    if (g_stab.ringView) vk.vkDestroyImageView(g_dev, g_stab.ringView, nullptr);
    if (g_stab.ring) vk.vkDestroyImage(g_dev, g_stab.ring, nullptr);
    if (g_stab.ringMem) vk.vkFreeMemory(g_dev, g_stab.ringMem, nullptr);
    g_stab.ringView = VK_NULL_HANDLE;
    g_stab.ring = VK_NULL_HANDLE;
    g_stab.ringMem = VK_NULL_HANDLE;
    DestroyOwn(g_stab.cnt);
    DestroyOwn(g_stab.out);
    g_stab.w = g_stab.h = g_stab.layers = 0;
}

// Pripravi pipeline, obrazy velikosti W x H s P vrstvami a sadu pro dany vstupni pohled. false = nejde (trvale).
// Vraci index sady (0..7) pro vstup inView a obraz MV mvView, -1 = chyba
static int StabEnsure(uint32_t P, VkImageView inView, VkImageView mvView, VkImageView maskView) {
    const VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
    if (!g_stab.pipe) {
        const VkDescriptorSetLayoutBinding b[6] = {
            {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
        const VkDescriptorSetLayoutCreateInfo dlci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 6, b};
        const VkPushConstantRange pcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(StabPush)};
        if (!FormatHas(fmt, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) || !FormatHas(VK_FORMAT_R8_UNORM, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) ||
            vk.vkCreateDescriptorSetLayout(g_dev, &dlci, nullptr, &g_stab.dsl) != VK_SUCCESS)
            return -1;
        const VkPipelineLayoutCreateInfo plci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &g_stab.dsl, 1, &pcr};
        if (vk.vkCreatePipelineLayout(g_dev, &plci, nullptr, &g_stab.layout) != VK_SUCCESS) return -1;
        VkShaderModuleCreateInfo smci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, sizeof kStabCompSpv, kStabCompSpv};
        VkShaderModule sm = VK_NULL_HANDLE;
        if (vk.vkCreateShaderModule(g_dev, &smci, nullptr, &sm) != VK_SUCCESS) return -1;
        VkComputePipelineCreateInfo cpci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, sm, "main"};
        cpci.layout = g_stab.layout;
        const VkResult r = vk.vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpci, nullptr, &g_stab.pipe);
        vk.vkDestroyShaderModule(g_dev, sm, nullptr);
        if (r != VK_SUCCESS) return -1;
        const VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 32}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16}};
        const VkDescriptorPoolCreateInfo dpci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 8, 2, ps};
        if (vk.vkCreateDescriptorPool(g_dev, &dpci, nullptr, &g_stab.pool) != VK_SUCCESS) return -1;
        VkDescriptorSetLayout l8[8];
        for (int i = 0; i < 8; ++i) l8[i] = g_stab.dsl;
        const VkDescriptorSetAllocateInfo dsai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, g_stab.pool, 8, l8};
        if (vk.vkAllocateDescriptorSets(g_dev, &dsai, g_stab.set) != VK_SUCCESS) return -1;
    }
    if (g_stab.w != g_w || g_stab.h != g_h || g_stab.layers != P) {
        DeviceWaitIdleLocked();
        StabDestroyImages();
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = fmt;
        ci.extent = {g_w, g_h, 1};
        ci.mipLevels = 1;
        ci.arrayLayers = P;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vk.vkCreateImage(g_dev, &ci, nullptr, &g_stab.ring) != VK_SUCCESS) return -1;
        VkMemoryRequirements req = {};
        vk.vkGetImageMemoryRequirements(g_dev, g_stab.ring, &req);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, DeviceLocalType(req.memoryTypeBits)};
        if (ai.memoryTypeIndex == UINT32_MAX || vk.vkAllocateMemory(g_dev, &ai, nullptr, &g_stab.ringMem) != VK_SUCCESS ||
            vk.vkBindImageMemory(g_dev, g_stab.ring, g_stab.ringMem, 0) != VK_SUCCESS)
            return -1;
        VkImageViewCreateInfo vci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = g_stab.ring;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        vci.format = fmt;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, P};
        if (vk.vkCreateImageView(g_dev, &vci, nullptr, &g_stab.ringView) != VK_SUCCESS) return -1;
        if (!MakeOwnImage(g_stab.cnt, VK_FORMAT_R8_UNORM, VK_IMAGE_USAGE_STORAGE_BIT, g_w, g_h) ||
            !MakeOwnImage(g_stab.out, fmt, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, g_w, g_h))
            return -1;
        g_stab.w = g_w;
        g_stab.h = g_h;
        g_stab.layers = P;
        g_stab.fresh = true;
        g_stab.sinceReset = 0;
        for (int k = 0; k < 8; ++k) g_stab.inView[k] = g_stab.mvView[k] = VK_NULL_HANDLE;
        Log("stabilizator: obrazy %ux%u, kruh %u vrstev (%.0f MB), prah %.0f..%.0f / 255", g_w, g_h, P,
            (double)req.size / 1048576.0, g_stab.lo * 255.0f, g_stab.hi * 255.0f);
    }
    for (int k = 0; k < 8; ++k)
        if (g_stab.inView[k] == inView && g_stab.mvView[k] == mvView && g_stab.maskView[k] == maskView) return k;
    int k = -1;
    for (int i = 0; i < 8 && k < 0; ++i)
        if (!g_stab.inView[i]) k = i;
    if (k < 0) {  // vsech 8 obsazeno (nove pohledy po zmene obrazu): prepsat dalsi v poradi
        k = (int)(g_stab.nextSet++ % 8u);
        DeviceWaitIdleLocked();   // sada muze byt v rozpracovanem snimku
    }
    const VkDescriptorImageInfo ii[6] = {{VK_NULL_HANDLE, inView, VK_IMAGE_LAYOUT_GENERAL},
                                         {VK_NULL_HANDLE, g_stab.ringView, VK_IMAGE_LAYOUT_GENERAL},
                                         {VK_NULL_HANDLE, g_stab.cnt.view, VK_IMAGE_LAYOUT_GENERAL},
                                         {VK_NULL_HANDLE, g_stab.out.view, VK_IMAGE_LAYOUT_GENERAL},
                                         {g_sampler, mvView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                         // bez masky (pohled jeste neni) jen platna vazba, shader ji s mask = 0 necte
                                         {g_sampler, maskView ? maskView : mvView,
                                          maskView ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet wr[6];
    for (uint32_t i = 0; i < 6; ++i)
        wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_stab.set[k], i, 0, 1,
                 i >= 4 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[i], nullptr, nullptr};
    vk.vkUpdateDescriptorSets(g_dev, 6, wr, 0, nullptr);
    g_stab.maskView[k] = maskView;
    g_stab.inView[k] = inView;
    g_stab.mvView[k] = mvView;
    return k;
}

// Prida pruchod za finalni obraz (GENERAL, naposledy zapsany compute shaderem). Vraci novy finalni obraz, nebo puvodni.
static VkImage StabPass(VkCommandBuffer cmd, VkImage finalImg, uint64_t N, bool reset) {
    const uint32_t P = g_sh->jitterPhases;
    if (g_scIn || P < 2 || P > 16 || (finalImg != g_outImg.img && finalImg != g_sharpImg.img) || !g_mvCur || !g_mvCur->view) {
        static bool s_said;
        if (!s_said) Log("stabilizator: vynechan (finalni obraz RGBA16F, nebo %u fazi jitteru mimo 2..16)", P);
        s_said = true;
        return finalImg;
    }
    const int which = finalImg == g_sharpImg.img ? 1 : 0;
    const bool mask = g_maskInView && g_reactImgOk && g_sh->maskDraws > 0 && FullInput(BMSD_IMG_MASK_IN);
    const int si = StabEnsure(P, which ? g_sharpImg.view : g_outImg.view, g_mvCur->view, g_reactImgOk ? g_maskInView : VK_NULL_HANDLE);
    if (si < 0) {
        g_stab.failed = true;
        StabDestroyImages();
        Log("WARN: stabilizator: priprava selhala (pamet GPU?), bezi se bez nej");
        return finalImg;
    }
    if (reset || N != g_stab.lastN + 1) g_stab.sinceReset = 0;   // strih / vynechany snimek mostu: historie neplati
    g_stab.lastN = N;
    const VkImageAspectFlags COLOR = VK_IMAGE_ASPECT_COLOR_BIT;
    const VkImageLayout GEN = VK_IMAGE_LAYOUT_GENERAL, from = g_stab.fresh ? VK_IMAGE_LAYOUT_UNDEFINED : GEN;
    VkImageMemoryBarrier b[4] = {
        IB(finalImg, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN, GEN),
        IB(g_stab.ring, COLOR, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, from, GEN),
        IB(g_stab.cnt.img, COLOR, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, from, GEN),
        IB(g_stab.out.img, COLOR, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GEN)};
    b[1].subresourceRange.layerCount = P;
    vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 4, b);
    vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_stab.pipe);
    vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_stab.layout, 0, 1, &g_stab.set[si], 0, nullptr);
    const StabPush sp = {(int32_t)(g_stab.frame % P), (int32_t)P, g_stab.sinceReset < P ? 1 : 0, mask ? 1 : 0, g_stab.lo, g_stab.hi, g_stab.strength,
                         0.25f, (int32_t)g_rW, (int32_t)g_rH};
    vk.vkCmdPushConstants(cmd, g_stab.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof sp, &sp);
    vk.vkCmdDispatch(cmd, (g_w + 7) / 8, (g_h + 7) / 8, 1);
    ++g_stab.frame;
    if (g_stab.sinceReset < 0x7fffffffu) ++g_stab.sinceReset;
    g_stab.fresh = false;
    return g_stab.out.img;
}

// ---------------------------------------------------------------------------
// Stabilizator za pohybu ([dlaa] StabilizeMove, vychozi -1 = auto: presety L a M): stabm_a.comp (bunky 8 px: nizke frekvence, EMA
// s reprojekci podle MV snimku, odmitnuti pri velkem rozdilu) + stabm_b.comp (oprava do obrazu). Vlastni layouty,
// obrazy a sady po slotech snimku (sada slotu se prepisuje az po dobehnuti jeho fence). Bez volby se nic nevytvori.
// ---------------------------------------------------------------------------
#include "stabm_a_comp.h"  // kStabmACompSpv
#include "stabm_b_comp.h"  // kStabmBCompSpv
static struct {
    VkDescriptorSetLayout dslA = VK_NULL_HANDLE, dslB = VK_NULL_HANDLE;
    VkPipelineLayout layA = VK_NULL_HANDLE, layB = VK_NULL_HANDLE;
    VkPipeline pipeA = VK_NULL_HANDLE, pipeB = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet setA[kSlots] = {}, setB[kSlots] = {};
    VkSampler smp = VK_NULL_HANDLE;
    OwnImg S[2], C, out;
    uint32_t w = 0, h = 0, par = 0;
    bool fresh = true;
    uint64_t lastN = 0;
} g_stm;
struct StabmPushA {
    float mvToOut[2], outToMv[2], alpha, lo, hi, maxc;
    int32_t reset;
    float vmDepth, darkLo, darkHi;
};
struct StabmPushB {
    float strength;
    int32_t pad;
};

static bool StabMoveEnsure() {
    const VkFormat lf = VK_FORMAT_R16G16B16A16_SFLOAT, fmt = VK_FORMAT_R8G8B8A8_UNORM;
    if (!g_stm.pipeB) {
        if (!FormatHas(lf, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) return false;
        VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vk.vkCreateSampler(g_dev, &sci, nullptr, &g_stm.smp) != VK_SUCCESS) return false;
        const VkShaderStageFlags CS = VK_SHADER_STAGE_COMPUTE_BIT;
        const VkDescriptorSetLayoutBinding ba[6] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},
                                                    {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
                                                    {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
                                                    {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},
                                                    {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},
                                                    {5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr}};
        const VkDescriptorSetLayoutBinding bb[3] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr},
                                                    {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, CS, nullptr},
                                                    {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, CS, nullptr}};
        const VkDescriptorSetLayoutCreateInfo la = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 6, ba};
        const VkDescriptorSetLayoutCreateInfo lb = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 3, bb};
        if (vk.vkCreateDescriptorSetLayout(g_dev, &la, nullptr, &g_stm.dslA) != VK_SUCCESS ||
            vk.vkCreateDescriptorSetLayout(g_dev, &lb, nullptr, &g_stm.dslB) != VK_SUCCESS)
            return false;
        const VkPushConstantRange pa = {CS, 0, sizeof(StabmPushA)}, pb = {CS, 0, sizeof(StabmPushB)};
        const VkPipelineLayoutCreateInfo pla = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &g_stm.dslA, 1, &pa};
        const VkPipelineLayoutCreateInfo plb = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &g_stm.dslB, 1, &pb};
        if (vk.vkCreatePipelineLayout(g_dev, &pla, nullptr, &g_stm.layA) != VK_SUCCESS ||
            vk.vkCreatePipelineLayout(g_dev, &plb, nullptr, &g_stm.layB) != VK_SUCCESS)
            return false;
        auto mk = [](const uint32_t* code, size_t size, VkPipelineLayout lay, VkPipeline* out) {
            VkShaderModuleCreateInfo smci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, size, code};
            VkShaderModule sm = VK_NULL_HANDLE;
            if (vk.vkCreateShaderModule(g_dev, &smci, nullptr, &sm) != VK_SUCCESS) return false;
            VkComputePipelineCreateInfo cpci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, sm, "main"};
            cpci.layout = lay;
            const VkResult r = vk.vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpci, nullptr, out);
            vk.vkDestroyShaderModule(g_dev, sm, nullptr);
            return r == VK_SUCCESS;
        };
        const VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 5 * kSlots}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 * kSlots}};
        const VkDescriptorPoolCreateInfo dpci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 2 * kSlots, 2, ps};
        if (vk.vkCreateDescriptorPool(g_dev, &dpci, nullptr, &g_stm.pool) != VK_SUCCESS) return false;
        for (int i = 0; i < kSlots; ++i) {
            const VkDescriptorSetAllocateInfo aa = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, g_stm.pool, 1, &g_stm.dslA};
            const VkDescriptorSetAllocateInfo ab = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, g_stm.pool, 1, &g_stm.dslB};
            if (vk.vkAllocateDescriptorSets(g_dev, &aa, &g_stm.setA[i]) != VK_SUCCESS ||
                vk.vkAllocateDescriptorSets(g_dev, &ab, &g_stm.setB[i]) != VK_SUCCESS)
                return false;
        }
        if (!mk(kStabmACompSpv, sizeof kStabmACompSpv, g_stm.layA, &g_stm.pipeA) ||
            !mk(kStabmBCompSpv, sizeof kStabmBCompSpv, g_stm.layB, &g_stm.pipeB))
            return false;
    }
    if (g_stm.w != g_w || g_stm.h != g_h) {
        DeviceWaitIdleLocked();
        for (OwnImg* o : {&g_stm.S[0], &g_stm.S[1], &g_stm.C, &g_stm.out}) DestroyOwn(*o);
        const uint32_t cw = (g_w + 7) / 8, ch = (g_h + 7) / 8;
        const VkImageUsageFlags u = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        if (!MakeOwnImage(g_stm.S[0], lf, u, cw, ch) || !MakeOwnImage(g_stm.S[1], lf, u, cw, ch) || !MakeOwnImage(g_stm.C, lf, u, cw, ch) ||
            !MakeOwnImage(g_stm.out, fmt, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, g_w, g_h))
            return false;
        g_stm.w = g_w;
        g_stm.h = g_h;
        g_stm.fresh = true;
        Log("stabilizator pohybu: bunky %ux%u (obraz %ux%u), alfa %.2f, prah %.0f..%.0f, oprava nejvys %.0f / 255", cw, ch, g_w, g_h,
            g_stab.moveAlpha, g_stab.moveLo * 255.0f, g_stab.moveHi * 255.0f, g_stab.moveMax * 255.0f);
    }
    return true;
}

// finalImg / finalView: obraz v GENERAL naposledy zapsany compute shaderem; MV snimku (g_mvCur) je v SHADER_READ_ONLY.
static VkImage StabMovePass(VkCommandBuffer cmd, VkImage finalImg, VkImageView finalView, uint64_t N, bool reset, int slot) {
    if (g_scIn || !g_mvCur || !g_mvCur->view || !finalView || !g_depthInView) return finalImg;
    if (!StabMoveEnsure()) {
        g_stab.moveFailed = true;
        for (OwnImg* o : {&g_stm.S[0], &g_stm.S[1], &g_stm.C, &g_stm.out}) DestroyOwn(*o);
        g_stm.w = g_stm.h = 0;
        Log("WARN: stabilizator pohybu: priprava selhala (pamet GPU?), bezi se bez nej");
        return finalImg;
    }
    const bool rst = reset || g_stm.fresh || N != g_stm.lastN + 1;
    g_stm.lastN = N;
    const uint32_t rd = g_stm.par, wr = g_stm.par ^ 1u;
    const VkImageLayout GEN = VK_IMAGE_LAYOUT_GENERAL, SRO = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkDescriptorImageInfo ia[6] = {{VK_NULL_HANDLE, finalView, GEN}, {g_stm.smp, g_mvCur->view, SRO}, {g_stm.smp, g_stm.S[rd].view, GEN},
                                         {VK_NULL_HANDLE, g_stm.S[wr].view, GEN}, {VK_NULL_HANDLE, g_stm.C.view, GEN},
                                         {g_stm.smp, g_depthInView, SRO}};   // hloubka je do bariery "post" v SHADER_READ_ONLY
    const VkDescriptorImageInfo ib[3] = {{VK_NULL_HANDLE, finalView, GEN}, {g_stm.smp, g_stm.C.view, GEN}, {VK_NULL_HANDLE, g_stm.out.view, GEN}};
    const VkDescriptorType ta[6] = {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER};
    const VkDescriptorType tb[3] = {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    VkWriteDescriptorSet w[9];
    for (uint32_t i = 0; i < 6; ++i) w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_stm.setA[slot], i, 0, 1, ta[i], &ia[i], nullptr, nullptr};
    for (uint32_t i = 0; i < 3; ++i) w[6 + i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g_stm.setB[slot], i, 0, 1, tb[i], &ib[i], nullptr, nullptr};
    vk.vkUpdateDescriptorSets(g_dev, 9, w, 0, nullptr);
    const VkImageAspectFlags COLOR = VK_IMAGE_ASPECT_COLOR_BIT;
    const VkAccessFlags RW = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    const VkImageLayout from = g_stm.fresh ? VK_IMAGE_LAYOUT_UNDEFINED : GEN;
    VkImageMemoryBarrier b[5] = {IB(finalImg, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN, GEN),
                                 IB(g_stm.S[rd].img, COLOR, RW, VK_ACCESS_SHADER_READ_BIT, from, GEN),
                                 IB(g_stm.S[wr].img, COLOR, RW, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GEN),
                                 IB(g_stm.C.img, COLOR, RW, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GEN),
                                 IB(g_stm.out.img, COLOR, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GEN)};
    vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 5, b);
    vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_stm.pipeA);
    vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_stm.layA, 0, 1, &g_stm.setA[slot], 0, nullptr);
    const float sx = (float)g_w / (float)std::max(1u, g_rW), sy = (float)g_h / (float)std::max(1u, g_rH);
    const StabmPushA pa = {{sx, sy}, {1.0f / sx, 1.0f / sy}, g_stab.moveAlpha, g_stab.moveLo, g_stab.moveHi, g_stab.moveMax, rst ? 1 : 0, g_cfg.viewmodelDepth,
                           g_stab.darkLo, g_stab.darkHi};
    vk.vkCmdPushConstants(cmd, g_stm.layA, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pa, &pa);
    const uint32_t cw = (g_w + 7) / 8, ch = (g_h + 7) / 8;
    vk.vkCmdDispatch(cmd, (cw + 7) / 8, (ch + 7) / 8, 1);
    VkImageMemoryBarrier cb = IB(g_stm.C.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN, GEN);
    vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &cb);
    vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_stm.pipeB);
    vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_stm.layB, 0, 1, &g_stm.setB[slot], 0, nullptr);
    const StabmPushB pb = {g_stab.moveStrength, 0};
    vk.vkCmdPushConstants(cmd, g_stm.layB, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pb, &pb);
    vk.vkCmdDispatch(cmd, (g_w + 7) / 8, (g_h + 7) / 8, 1);
    g_stm.par = wr;
    g_stm.fresh = false;
    return g_stm.out.img;
}

// Uvolni obrazy stabilizatoru, ktery v tomto snimku nebezi (preset K, FSR, vypnuto): bez nej zadna pamet navic.
static void StabmRelease() {
    if (!g_stm.w) return;
    DeviceWaitIdleLocked();
    for (OwnImg* o : {&g_stm.S[0], &g_stm.S[1], &g_stm.C, &g_stm.out}) DestroyOwn(*o);
    g_stm.w = g_stm.h = 0;
    g_stm.fresh = true;
}

// ---------------------------------------------------------------------------
// Snimek
// ---------------------------------------------------------------------------
static bool ProcessFrame(uint64_t N, uint32_t mode) {
    int s = g_slot;
    g_slot = (g_slot + 1) % kSlots;
    if (g_fenceUsed[s]) {
        const VkResult wr = WaitFenceLong(g_fence[s], kGpuTimeoutNs, "snimek mostu");
        if (wr != VK_SUCCESS) {
            g_fatal = true;
            return Error("snimek z doby pred %d snimky nedobehl na GPU (VkResult %d%s)", kSlots, (int)wr,
                         wr == VK_TIMEOUT ? ", limit 20 s - ztracene zarizeni hry?" : ""),
                   false;
        }
        vk.vkResetFences(g_dev, 1, &g_fence[s]);
        g_fenceUsed[s] = false;
        CollectTimestamps(s);
        CollectObjStats(s);
        CollectLightStats(s);
        CollectLight2Stats(s);
        CollectWeaponTrailStats(s);
    }
    TimingFlush(false);
    const uint32_t EXT = VK_QUEUE_FAMILY_EXTERNAL;
    const VkImageLayout GEN = VK_IMAGE_LAYOUT_GENERAL, SRO = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkImageAspectFlags COLOR = VK_IMAGE_ASPECT_COLOR_BIT;
    const VkPipelineStageFlags ALL = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    const Img& in = g_img[BMSD_IMG_COLOR_IN];
    const Img& depth = g_img[BMSD_IMG_DEPTH_IN];
    const Img& out = g_img[BMSD_IMG_COLOR_OUT];

    // Cast B (od verze 10): platny vstup je jen sub-rect g_rW x g_rH sdilenych obrazu, vystup je cely g_w x g_h
    const bool sub = g_rW != g_w || g_rH != g_h;
    // Co se skutecne provede (DLAA bez NGX a ladeni MV bez shaderu = kopie, v casti B roztazeni sub-rectu)
    // Upscaler: DLSS feature nebo FSR kontext (od verze 11); vse ostatni (vstupy, alfa, RCAS, zmenseni) je spolecne
    const bool fsrOn = g_fsr != nullptr && !g_fsrBroken;
    // Barva sceny RGBA16F (g_scIn): jen s obrazy RGBA16F a variantami SC shaderu (finalni obrazy jsou RGBA16F); jinak kopie
    const bool scOk = !g_scIn || (g_hdrImgOk && g_scPipes > 0);
    const bool dlaa = mode == BMSD_MODE_DLAA && ((g_dlss && !g_dlaaBroken) || fsrOn) && g_ownOk && scOk;
    if (!dlaa) SkipRunEnd("snimek bez upscaleru (jiny rezim / upscaler nebezi)");  // nahrazovani skoncilo bez vyhodnoceni
    const bool mvDebug = mode == BMSD_MODE_MVDEBUG && g_ownOk && !g_scIn;  // (mv.comp pise vizualizaci do RGBA8)
    // Vstup DLSS v linearnim HDR (feature vytvorena s IsHDR a obrazy RGBA16F existuji). Barva sceny RGBA16F: cesta pres
    // obrazy RGBA16F i se vstupem LDR - scEnc: 1 = hodnoty sRGB 0..1 (DLSS LDR), 2 = krivka sRGB bez orezu nad 1.0 (FSR)
    const bool encPath = g_encPath && !fsrOn && !g_scIn;  // K se vstupem LDR pres obrazy RGBA16F (LightDemod)
    const uint32_t encK = encPath ? g_cfg.inputEncK : 0u;
    const bool hdr = dlaa && (FpPath(g_hdrMode) || encPath) && g_hdrImgOk;
    const uint32_t scEnc = g_scIn && g_hdrMode == BMSD_INPUT_LDR ? (fsrOn ? 2u : 1u) : 0u;
    const float itmK = hdr && g_hdrMode == BMSD_INPUT_HDR_ITM ? g_cfg.itmStrength : 0.0f;  // linearize/alpha HDR_IN
    // Supersampling (S > 1): vystup DLSS (g_hdrOutImg u HDR, jinak g_bigImg) je vetsi nez finalni obraz, zmensuje ho
    // downsample.comp (u HDR vcetne prevodu do sRGB) misto alpha.comp. Pri S = 1 presne puvodni cesta DLAA - i v casti
    // B (vystup DLSS = finalni obraz, zadne zmenseni; rezim podle pomeru vybral uz CreateDlss).
    const bool up = dlaa && (g_outW != g_w || g_outH != g_h);
    // Hloubka pro DLSS (Alt+F5): bez obrazu R32F jen puvodni. Zmena za behu = jen jiny zdroj pro DLSS (feature
    // se nemeni, format hloubky se predava pri kazdem vyhodnoceni), historie se ale resetuje.
    // V casti B se DepthMode 1 a 2 nepodporuji (pokus pro L/M; depthmin.comp pocita pres cely obraz): vzdy puvodni.
    const uint32_t depthReq = g_sh->depthMode < BMSD_DEPTH_COUNT ? g_sh->depthMode : BMSD_DEPTH_RAW;
    // Obrazy hloubky / masky az pri prvnim pouziti: GPU nejdriv dobehnout (zmena descriptor setu)
    {
        const bool wantDepth = g_depthPending && dlaa && !sub && depthReq != BMSD_DEPTH_RAW;
        // LiveScreens: mv.comp cte MASK_IN z vazby 11, kterou zapisuje EnsureReactImg
        const bool wantReact = g_reactPending && dlaa && g_sh->maskDraws > 0 &&
                               ((fsrOn ? g_cfg.reactiveFsr : g_cfg.reactiveDlss) || g_cfg.liveScreens ||
                                g_cfg.waterDlss || g_stab.on != 0) &&
                               FullInput(BMSD_IMG_MASK_IN);
        if ((wantDepth || wantReact) && DrainGpu("novy obraz hloubky / masky")) {
            if (wantDepth) EnsureDepthImg();
            if (wantReact) EnsureReactImg();
        }
        if (g_vmPrevPending && dlaa && DrainGpu("obrazy mereni MV zbrane")) EnsureVmPrev();
        if (g_lightPending && dlaa && !fsrOn && DrainGpu("obrazy LightHistoryFix")) EnsureLightImg();
        if (g_light2Pending && dlaa && DrainGpu("obrazy LightHistoryFix (metoda 1)")) EnsureLight2Img();
        if (g_demPending && dlaa && !fsrOn && DrainGpu("obrazy LightDemod")) EnsureDemImg();
        if (g_wtPending && dlaa && !fsrOn && WeaponTrailActive() && DrainGpu("obrazy WeaponTrailFix")) EnsureWeaponTrailImg();
    }
    const bool depthSubOff = sub && depthReq != BMSD_DEPTH_RAW;
    const uint32_t depthMode = g_depthImgOk && !sub ? depthReq : BMSD_DEPTH_RAW;
    const bool depthPass = dlaa && depthMode != BMSD_DEPTH_RAW;
    // [dlaa] WeaponTrailFix: min 3x3 bez pixelu zbrane (zbran si necha svou hloubku a do pozadi se nerozsiri). Podle
    // volby a presetu, ne podle toho, zda oprava bezi prave v tomto snimku - zdroj hloubky se nesmi stridat.
    const bool depthNoWeapon = depthPass && depthMode == BMSD_DEPTH_MIN3 && !fsrOn && g_depthWtPipe && g_wtPipeOk &&
                               WeaponTrailActive();
    if (dlaa && !fsrOn && g_cfg.weaponTrail && (int)WeaponTrailActive() != g_wtLogged) {
        g_wtLogged = (int)WeaponTrailActive();
        Log("WeaponTrailFix%s: preset %s - oprava %s", g_cfg.weaponTrailAuto ? " auto" : "",
            g_dlssPreset ? PresetName(g_dlssPreset).c_str() : "K (vychozi)",
            g_wtLogged ? "zapnuta" : "vypnuta (jen preset K)");
    }
    const uint32_t depthLogKey = depthReq | (depthSubOff ? 0x100u : 0u);
    if (depthLogKey != g_loggedDepthMode) {
        g_loggedDepthMode = depthLogKey;
        if (depthMode == depthReq)
            Log("hloubka DLSS: %s", DepthName(depthReq));
        else if (depthSubOff)
            Log("hloubka DLSS: %s (pozadovano %s - v casti B se nepodporuje)", DepthName(depthMode),
                DepthName(depthReq));
        else
            Log("hloubka DLSS: %s (pozadovano %s, obraz R32F neni - viz vyse)", DepthName(depthMode),
                DepthName(depthReq));
    }
    // Maska reaktivity (od verze 14): proxy ji v tomto snimku poslala (maskDraws > 0) a upscaler ji ma dostat
    // ([upscale] ReactiveFsr / ReactiveDlss). Jinak presne cesta verze 13 (zadny obraz, zadny pruchod).
    const bool maskFsr = fsrOn && g_cfg.reactiveFsr, maskDlss = !fsrOn && g_cfg.reactiveDlss;
    const bool maskPass = dlaa && g_reactImgOk && g_sh->maskDraws > 0 && (maskFsr || maskDlss) &&
                          FullInput(BMSD_IMG_MASK_IN);
    {
        const int key = !dlaa || !g_sh->maskDraws ? 0 : maskPass ? (fsrOn ? 1 : 2) : (fsrOn ? 3 : 4);
        if (key && key != g_loggedMask) {
            static const char* why[5] = {"", "FSR reactive%s", "DLSS Bias Current Color Mask", "FSR: vypnuto v ini (ReactiveFsr=0)",
                                         "DLSS: vypnuto v ini (ReactiveDlss=0) nebo obraz R8 chybi"};
            char buf[96];
            snprintf(buf, sizeof buf, why[key], g_cfg.reactiveTC ? " + transparencyAndComposition" : "");
            Log("maska reaktivity od proxy: %s (scale %g, max %g)", buf, g_cfg.reactiveScale, g_cfg.reactiveMax);
            g_loggedMask = key;
        }
    }
    const uint32_t depthKey = depthMode | (depthNoWeapon ? 0x100u : 0u);
    const bool depthChanged = dlaa && depthKey != g_lastDepthMode;
    if (dlaa) g_lastDepthMode = depthKey;
    // Filtr zmenseni (Alt+F1) jen jina push konstanta; pocet fazi jitteru (Alt+F2 nebo auto podle S): jina sekvence
    // jitteru -> reset historie DLSS. 0 = proxy pocet neposila.
    const uint32_t downFilter = g_sh->downsampleFilter < BMSD_DOWN_COUNT ? g_sh->downsampleFilter : g_cfg.downsampleFilter;
    if (downFilter != g_loggedDownFilter) {
        g_loggedDownFilter = downFilter;
        Log("zmenseni: %s (%s)%s", FilterName(downFilter), g_cfg.downsampleLinear ? "linearni" : "srgb",
            up ? "" : " - projevi se jen pri vystupu DLSS > 1.0x");
    }
    const uint32_t phases = g_sh->jitterPhases, phasesAuto = g_sh->jitterPhasesAuto;
    const bool phasesChanged = phases && (phases != g_lastPhases || phasesAuto != g_lastPhasesAuto);
    if (phasesChanged) {
        if (phasesAuto)
            Log("jitter: auto 8*S^2 = %u fazi%s", phases, g_lastPhases ? " - reset historie DLSS" : "");
        else
            Log("jitter: %u fazi (rucne)%s", phases, g_lastPhases ? " - reset historie DLSS" : "");
        g_lastPhases = phases;
        g_lastPhasesAuto = phasesAuto;
    }
    if (mode != g_lastMode) {
        Log("rezim %u -> %u (%s%s)", g_lastMode, mode,
            dlaa ? (fsrOn ? (sub || up ? "FSR" : "FSR Native AA") : sub ? "DLSS" : "DLAA")
            : mvDebug ? "ladeni MV" : mode == BMSD_MODE_MIRROR && !sub ? "zrcadleni" : "kopie",
            sub ? (dlaa ? ", cast B" : ", cast B: roztazeni sub-rectu") : "");
    }
    // Reprojekce kamery (jen pro DLAA a ladeni MV); bez platne kamery jsou MV nulove a historie se resetuje.
    MvPush pc = {};
    const bool camOk = (dlaa || mvDebug) && g_sh->camValid && BuildReprojection(g_sh->cam, g_sh->prevCam, pc.rows);
    bool cut = false;
    bool camMoved = true;  // LightHistoryFix: kamera se mezi snimky pohnula (jinak se jeho pruchody vynechaji)
    if (camOk && dlaa) {
        double dist = 0.0, angle = 0.0;
        const bool motionOk = CameraMotion(g_sh->cam, g_sh->prevCam, &dist, &angle);
        if (motionOk) camMoved = dist > 0.05 || angle > 0.005;
        if (motionOk &&
            ((g_cfg.cutDistance > 0.0f && dist > g_cfg.cutDistance) || (g_cfg.cutAngle > 0.0f && angle > g_cfg.cutAngle))) {
            cut = true;
            if (++g_cuts <= 20 || g_cuts % 100 == 0)
                Log("strih kamery #%u: posun %.0f j, otoceni %.0f st -> reset historie DLSS", g_cuts, dist, angle);
        }
    }
    // (g_evalSkipped: minuly snimek nahradilo roztazeni - historie upscaleru na nej nenavazuje)
    const bool reset = !camOk || cut || g_sh->resetHint || g_lastMode != BMSD_MODE_DLAA || g_dlssFresh || depthChanged ||
                       phasesChanged || g_evalSkipped;
    // MV pohyblivych objektu (od verze 9): proxy je v tomto snimku prehrala do OBJMV_IN (objMvCount > 0). Bez platne
    // kamery se nepouziji (MV jsou nulove a historie DLSS se stejne resetuje).
    const uint32_t objReq = g_sh->objMvMode & (BMSD_OBJMV_ON | BMSD_OBJMV_VALIDATE | BMSD_OBJMV_VIEWMODEL);
    const float objTol = std::min(1.0f, std::max(0.0f, g_sh->objMvTol));
    if (objReq != g_loggedObjMode || (objReq && objTol != g_objTolLogged)) {
        g_loggedObjMode = objReq;
        g_objTolLogged = objTol;
        if (objReq & BMSD_OBJMV_ON)
            Log("MV objektu: zapnuto (tolerance hloubky %g)%s%s", objTol,
                (objReq & BMSD_OBJMV_VALIDATE) ? ", validace statickych objektu" : "",
                (objReq & BMSD_OBJMV_VIEWMODEL) ? ", i zbran v ruce" : "");
        else
            Log("MV objektu: vypnuto");
    }
    const bool objOn = camOk && (objReq & BMSD_OBJMV_ON) && g_sh->objMvCount > 0 && g_objStatPtr != nullptr &&
                       FullInput(BMSD_IMG_OBJMV_IN);
    // Doostreni a znamenko jitteru posila proxy kazdy snimek (Ctrl+Home, Ctrl+F11 v DLAA)
    const float sharpness = std::min(1.0f, std::max(0.0f, g_sh->sharpness));
    const bool sharpen = dlaa && sharpness > 0.0f;
    const float signX = g_cfg.jitterSignX * (g_sh->liveJitterSignX < 0 ? -1.0f : 1.0f);
    const float signY = g_cfg.jitterSignY * (g_sh->liveJitterSignY < 0 ? -1.0f : 1.0f);
    if (sharpness != g_loggedSharpness) {
        g_loggedSharpness = sharpness;
        Log("ostrost: %.1f%s", sharpness, sharpness > 0.0f ? " (RCAS)" : " (vypnuto)");
    }
    if (signX != g_loggedSignX || signY != g_loggedSignY) {
        g_loggedSignX = signX;
        g_loggedSignY = signY;
        Log("znamenko jitteru: %+.0f %+.0f (ini %+.0f %+.0f, klavesa %+d %+d)", signX, signY, g_cfg.jitterSignX,
            g_cfg.jitterSignY, g_sh->liveJitterSignX < 0 ? -1 : 1, g_sh->liveJitterSignY < 0 ? -1 : 1);
    }
    g_lastMode = mode;

    VkCommandBuffer cmd = g_cmd[s];
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                   VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vk.vkResetCommandBuffer(cmd, 0);
    vk.vkBeginCommandBuffer(cmd, &bi);
    // Casova razitka slotu (pred DLSS, po DLSS, po zmenseni) se nuluji pred kazdym pouzitim
    const bool timing = dlaa && g_qpool;
    if (timing) vk.vkCmdResetQueryPool(cmd, g_qpool, s * kTsPerSlot, kTsPerSlot);
    auto ts = [&](uint32_t i) {
        if (!timing) return;
        vk.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_qpool, s * kTsPerSlot + i);
        g_tsMask[s] |= 1u << i;
    };
    g_tsMask[s] = 0;
    ts(kTsStart);

    // Prevzeti sdilenych obrazu od DXVK (layout GENERAL, viz interop.cpp)
    VkImageMemoryBarrier acq[BMSD_IMG_COUNT];
    for (int i = 0; i < BMSD_IMG_COUNT; ++i) {
        VkAccessFlags dst = i == BMSD_IMG_COLOR_OUT ? VK_ACCESS_TRANSFER_WRITE_BIT
                                                    : VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
        acq[i] = IB(g_img[i].img, g_img[i].aspect, 0, dst, GEN, GEN, EXT, g_qf);
    }
    PB(cmd, ALL, ALL, BMSD_IMG_COUNT, acq);

    // Alfa po DLSS se cte z COLOR_IN: cast A stejny pixel (meritko presne 1), cast B v meritku sub-rectu
    const float alphaSx = (float)g_rW / (float)g_w, alphaSy = (float)g_rH / (float)g_h;
    // Bez zpracovani: COLOR_IN -> COLOR_OUT (oba v GENERAL). Cast A: kopie 1:1. Cast B: vstup je jen v sub-rectu,
    // kopie by dala obraz 1:1 v rohu a mimo nej stary obsah -> roztahnout sub-rect na cely vystup jako engine
    // (LINEAR). Jen pro rezim kopie a snimek, ktery uz je ve fronte (selhane vyhodnoceni, DLSS pro tento vstup
    // nebezi); proxy jinak v casti B bez DLSS most nespousti a roztahuje engine.
    auto copyIn = [&]() {
        if (!sub) {
            VkImageCopy c = {};
            c.srcSubresource = {COLOR, 0, 0, 1};
            c.dstSubresource = {COLOR, 0, 0, 1};
            c.extent = {g_w, g_h, 1};
            vk.vkCmdCopyImage(cmd, in.img, GEN, out.img, GEN, 1, &c);
            return;
        }
        // LINEAR blit cte u praveho a dolniho okraje i texel tesne za sub-rectem (stary obsah): okraj sub-rectu
        // nejdriv zopakovat o 1 texel dal (= clamp). Dve kopie po sobe (zdroj radku zahrnuje cil sloupce).
        const VkPipelineStageFlags XFER = VK_PIPELINE_STAGE_TRANSFER_BIT;
        const VkAccessFlags RW = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        VkImageMemoryBarrier eb = IB(in.img, in.aspect, VK_ACCESS_TRANSFER_READ_BIT, RW, GEN, GEN);
        PB(cmd, ALL, XFER, 1, &eb);
        eb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        VkImageCopy e = {};
        e.srcSubresource = {COLOR, 0, 0, 1};
        e.dstSubresource = {COLOR, 0, 0, 1};
        if (g_rW < g_w) {
            e.srcOffset = {(int32_t)g_rW - 1, 0, 0};
            e.dstOffset = {(int32_t)g_rW, 0, 0};
            e.extent = {1, g_rH, 1};
            vk.vkCmdCopyImage(cmd, in.img, GEN, in.img, GEN, 1, &e);
            PB(cmd, XFER, XFER, 1, &eb);
        }
        if (g_rH < g_h) {
            e.srcOffset = {0, (int32_t)g_rH - 1, 0};
            e.dstOffset = {0, (int32_t)g_rH, 0};
            e.extent = {std::min(g_rW + 1, g_w), 1, 1};
            vk.vkCmdCopyImage(cmd, in.img, GEN, in.img, GEN, 1, &e);
            PB(cmd, XFER, XFER, 1, &eb);
        }
        VkImageBlit blit = {};
        blit.srcSubresource = {COLOR, 0, 0, 1};
        blit.srcOffsets[1] = {(int32_t)g_rW, (int32_t)g_rH, 1};
        blit.dstSubresource = {COLOR, 0, 0, 1};
        blit.dstOffsets[1] = {(int32_t)g_w, (int32_t)g_h, 1};
        vk.vkCmdBlitImage(cmd, in.img, GEN, out.img, GEN, 1, &blit,
                          g_blitLinearOk ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    };

    if (dlaa || mvDebug) {
        // Vstupy pro cteni ve shaderech (NGX ocekava "sampled" stav), vlastni obrazy pro zapis.
        // Stary obsah vlastnich obrazu se zahazuje (UNDEFINED); bariera ALL->ALL ceka i na minuly snimek.
        // Vstup HDR: linearni vstup (pise linearize.comp) a vystup DLSS (RGBA16F, pise NGX) taky z UNDEFINED.
        // Hloubka DLSS R32F (pise depthmin.comp) taky; DLSS ji minuly snimek cetl v SHADER_READ_ONLY.
        // S > 1 se vstupem LDR: vystup DLSS RGBA8 velikosti vystupu (pise NGX, cte downsample.comp) taky.
        // Obraz MV tohoto snimku: s FG primo obraz snapshotu B % 3 (FgMvTarget), jinak g_mvImg
        VkDescriptorSet mvSet = g_mvSet;
        g_mvCur = &g_mvImg;
        if (dlaa && g_fgPresenter) FgMvTarget(N, &g_mvCur, &mvSet);
        // Vodni hladina s DLSS ([upscale] WaterDlss): maska proxy prisla -> pixely hladiny dostanou MV mimo obraz.
        // S generovanim snimku jde obraz MV primo generatoru (snapshot): ten ma dostat MV kamery jako v 1.2.5, proto se
        // MV pocitaji dvakrat - do snapshotu bez znacky hladiny a do g_mvImg se znackou pro DLSS (mvUp).
        // (snapshot bez vlastniho obrazu MV si MV kopiruje z g_mvImg: pak bez znacky, generator ji dostat nesmi)
        const bool fgCopiesMv = dlaa && g_fgPresenter && g_fgSnapWanted && g_fgSnapOk && g_mvCur == &g_mvImg;
        const bool waterMv = !fsrOn && g_cfg.waterDlss && dlaa && g_reactImgOk && g_sh->maskDraws > 0 &&
                             FullInput(BMSD_IMG_MASK_IN) && !fgCopiesMv;
        // Elektricke vyboje s FSR (proxy: hodnota 248/255): MV mimo obraz jen pro FSR, generator snimku MV kamery.
        // Jen kdyz v masce nejaky je (arcDraws): s generovanim snimku se kvuli nim MV pocitaji dvakrat (waterSplit).
        const bool arcMv = fsrOn && dlaa && g_reactImgOk && g_sh->maskDraws > 0 && g_sh->arcDraws > 0 &&
                           FullInput(BMSD_IMG_MASK_IN) && !fgCopiesMv;
        // [dlaa] LightHistoryFix (light.comp): pixely se zmenou osvetleni dostanou v MV pro DLSS (g_mvImg) MV mimo obraz.
        // Stejne jako u hladiny generator snimku znacku dostat nesmi: s vlastnim obrazem MV snapshotu se MV pocitaji
        // dvakrat (waterSplit), se snapshotem, ktery si MV kopiruje z g_mvImg, volba v tom snimku nebezi.
        // Kamera v klidu: bez pruchodu (zadna cena, zadna zmena). Stav zustava: patri k teze poloze kamery, dalsi snimek
        // v pohybu ma MV prave k ni (snimky bez pohybu mysi mezi snimky s pohybem stav nenuluji). Az po 100 ms klidu
        // se zahodi a pri dalsim pohybu se zalozi znovu.
        // Cas posledniho pohybu kamery (spolecny pro obe metody; LightHistoryHoldMs).
        const uint64_t l2Now = GetTickCount64();
        if (camOk && camMoved) g_light2MoveMs = l2Now;
        const bool lightInHold = g_light2MoveMs && l2Now - g_light2MoveMs <= (uint64_t)g_cfg.lightHoldMs;
        const bool lightFixNow = LightFixActive();
        if (dlaa && !fsrOn && g_cfg.lightFix && g_cfg.lightAuto && (int)lightFixNow != g_lightFixLogged) {
            g_lightFixLogged = (int)lightFixNow;
            Log("LightHistoryFix auto: preset %s - oprava %s", g_dlssPreset ? PresetName(g_dlssPreset).c_str() : "K (vychozi)",
                lightFixNow ? "zapnuta" : "vypnuta (jen preset K)");
        }
        const bool lightAct = lightFixNow && g_lightOk && dlaa && !fsrOn && camOk && !fgCopiesMv;
        // [dlaa] LightHistoryOldHold=1: stara metoda bezi i ve snimcich bez pohybu kamery do LightHistoryHoldMs po pohybu
        // (mys s nizsi frekvenci nez FPS dava snimky bez pohybu i uprostred otaceni a stav by se po 100 ms zahodil)
        const bool lightOn = lightAct && (camMoved || (g_cfg.lightOldHold && lightInHold));
        if (lightAct && !lightOn) {
            const uint64_t nowMs = GetTickCount64();
            if (!g_lightStillMs) g_lightStillMs = nowMs;
            else if (nowMs - g_lightStillMs >= 100) g_lightValid = false;
        } else {
            g_lightStillMs = 0;
        }
        if (g_lightOk && !lightAct) g_lightValid = false;  // stav minuleho snimku pak neplati
        // [dlaa] LightHistoryMethod=1 (light2.comp): mereni po DLSS (vystup proti okoli vstupu) bezi pri pohybu kamery
        // a jeste LightHistoryHoldMs po nem (svetlo svitilny se za kamerou zpozduje a stopa v historii dohasina i po
        // zastaveni; mys s nizsi frekvenci nez FPS dava snimky bez pohybu i uprostred otaceni). Oznaceni (MV mimo obraz)
        // pred DLSS podle mereni minuleho snimku - jen DLSS, ne pri resetu a ne kdyz si generator snimku MV kopiruje
        // z g_mvImg. Bez pohybu a po LightHistoryHoldMs nic nebezi (zadna cena).
        const bool light2Act = g_light2Ok && dlaa && camOk && !mvDebug && (!fsrOn || g_cfg.lightMeasure) && lightInHold &&
                               (lightFixNow || g_cfg.lightMeasure);
        const bool light2Mark = light2Act && lightFixNow && g_cfg.lightMethod != 0 && !fsrOn && !fgCopiesMv &&
                                g_light2Valid && !reset;
        if (!light2Act) g_light2Valid = false;
        // [dlaa] WeaponTrailFix (weapontrail.comp): pozadi odkryte zpod zbrane v ruce dostane v MV pro DLSS MV mimo obraz.
        // Generator snimku znacku dostat nesmi (stejne jako u hladiny a svetla): MV se pocitaji dvakrat (waterSplit), se
        // snapshotem, ktery si MV kopiruje z g_mvImg, volba v tom snimku nebezi.
        const bool wtOn = g_wtOk && WeaponTrailActive() && dlaa && !fsrOn && camOk && !fgCopiesMv;
        if (!wtOn) g_wtValid = false;  // vzdalenosti minuleho snimku pak neplati
        // [dlaa] ThinMotion (ThinDepth v mv.comp): jen MV pro DLSS. FSR si MV rozsiruje samo a generator je dostat nesmi.
        const bool thinMv = g_cfg.mvDilate && (!g_cfg.mvDilateAuto || DlssPresetIsK()) && dlaa && !fsrOn && camOk && camMoved && !mvDebug && !fgCopiesMv;
        static int s_thinLogged = -1;
        if (dlaa && !fsrOn && g_cfg.mvDilate && s_thinLogged != (int)thinMv && (thinMv || (g_cfg.mvDilateAuto && !DlssPresetIsK()))) {
            s_thinLogged = (int)thinMv;
            Log("ThinMotion: %s", thinMv ? "bezi (MV pro DLSS u hran a tenkych dratu podle blizsiho povrchu)" : "vypnuto (auto: jen preset K)");
        }
        const uint32_t thinBits = thinMv ? (uint32_t)g_cfg.mvDilate << 6 : 0u;
        const bool waterSplit = (waterMv || arcMv || lightOn || light2Mark || wtOn || thinMv) && g_mvCur != &g_mvImg;
        const OwnImg* mvUp = waterSplit ? &g_mvImg : g_mvCur;
        VkImageMemoryBarrier pre[12] = {
            IB(in.img, in.aspect, 0, VK_ACCESS_SHADER_READ_BIT, GEN, SRO),
            IB(depth.img, depth.aspect, 0, VK_ACCESS_SHADER_READ_BIT, GEN, SRO),
            IB(g_mvCur->img, COLOR, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GEN),
            IB(g_outImg.img, COLOR, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GEN)};
        uint32_t nPre = 4;
        if (waterSplit) pre[nPre++] = IB(g_mvImg.img, COLOR, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GEN);
        if (hdr) {
            pre[nPre++] = IB(g_linImg.img, COLOR, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GEN);
            pre[nPre++] = IB(g_hdrOutImg.img, COLOR, 0, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                             VK_IMAGE_LAYOUT_UNDEFINED, GEN);
        }
        if (depthPass)
            pre[nPre++] = IB(g_depthImg.img, COLOR, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GEN);
        if (maskPass)
            pre[nPre++] = IB(g_reactImg.img, COLOR, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GEN);
        if (up && !hdr)
            pre[nPre++] = IB(g_bigImg.img, COLOR, 0, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                             VK_IMAGE_LAYOUT_UNDEFINED, GEN);
        const bool vmOn = g_vmPrevOk && dlaa;
        if (vmOn)
            for (OwnImg& o : g_vmPrev)
                pre[nPre++] = IB(o.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT,
                                 VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                                 g_vmPrevInit ? VK_IMAGE_LAYOUT_UNDEFINED : GEN, GEN);
        PB(cmd, ALL, ALL, nPre, pre);

        // MV a linearizace jen v renderu (cast A: cely obraz; cast B: sub-rect od (0, 0) - viewport hry zacina
        // v rohu, takze pixel p odpovida NDC 2p / render - 1 a MV vychazi v pixelech renderu). Ladeni MV pise do
        // g_outImg taky jen sub-rect, na cely obraz ho roztahne az zaverecny blit.
        pc.size[0] = (float)g_rW;
        pc.size[1] = (float)g_rH;
        pc.jitter[0] = g_sh->jitterX;  // skutecny posun obrazu (znamenka z ini plati jen pro DLSS)
        pc.jitter[1] = g_sh->jitterY;
        pc.debugScale = mvDebug ? 0.5f / g_cfg.mvDebugRange : 0.0f;
        pc.valid = camOk ? 1u : 0u;
        pc.vmDepth = g_cfg.viewmodelDepth;
        pc.objMode = objOn ? objReq : 0u;
        pc.objTol = objTol;
        pc.statBase = (uint32_t)s * kObjStatPerSlot;
        pc.prevJitter[0] = g_vmPrevJit[0];
        pc.prevJitter[1] = g_vmPrevJit[1];
        pc.vmCheck = waterSplit ? 0u : thinBits;
        if (vmOn) {
            if (g_vmPrevW != g_rW || g_vmPrevH != g_rH) g_vmPrevValid = false;
            pc.vmCheck |= 1u | (g_vmPrevValid && objOn ? 2u : 0u) | (g_vmParity ? 4u : 0u);
            g_vmPrevJit[0] = g_sh->jitterX;
            g_vmPrevJit[1] = g_sh->jitterY;
            g_vmPrevW = g_rW;
            g_vmPrevH = g_rH;
            g_vmParity ^= 1u;
            g_vmPrevValid = true;
            g_vmPrevInit = false;
        }
        // Zive obrazovky: maska proxy v tomto snimku prisla a nejaka v ni je (screenDraws > 0) - mv.comp ji cte z vazby 11
        if (g_cfg.liveScreens && dlaa && g_reactImgOk && g_sh->screenDraws > 0 && FullInput(BMSD_IMG_MASK_IN)) {
            pc.vmCheck |= 8u;
            static bool s_logged;
            if (!s_logged) {
                s_logged = true;
                Log("zive obrazovky: maska od proxy prisla, MV v oznacenych pixelech mimo obraz");
            }
        }
        if (arcMv && !waterSplit) pc.vmCheck |= 256u;
        if (waterMv && !waterSplit) pc.vmCheck |= 16u;  // bez generovani: jeden obraz MV se znackou hladiny
        if (waterMv) {
            static int s_logged = -1;
            if (s_logged != (int)waterSplit) {
                s_logged = (int)waterSplit;
                Log("vodni hladina: maska od proxy prisla, DLSS dostava v pixelech hladiny MV mimo obraz%s",
                    waterSplit ? " (generator snimku MV kamery: MV se pocitaji dvakrat)" : "");
            }
        }
        if (objOn) {
            // pocitadla slotu: minula prace slotu dobehla (cekani na fence vyse) a je sectena
            memset(g_objStatPtr + (size_t)s * kObjStatPerSlot, 0, kObjStatPerSlot * sizeof(uint32_t));
            g_objSlotUsed[s] = true;
        }
        vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipe);
        vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 0, 1, &g_descSet, 0, nullptr);
        vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 1, 1, &mvSet, 0, nullptr);
        vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vk.vkCmdDispatch(cmd, (g_rW + 7) / 8, (g_rH + 7) / 8, 1);
        if (waterSplit) {
            // druhy vypocet pro DLSS: se znackou hladiny (bit 4), bez pocitadel, mereni zbrane a ladiciho obrazu (bit 5)
            auto pc2 = pc;
            pc2.vmCheck = (pc.vmCheck & ~3u) | (waterMv ? 16u : 0u) | (arcMv ? 256u : 0u) | 32u | thinBits;
            pc2.debugScale = 0.0f;
            vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 1, 1, &g_mvSet, 0, nullptr);
            vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc2, &pc2);
            vk.vkCmdDispatch(cmd, (g_rW + 7) / 8, (g_rH + 7) / 8, 1);
        }
        if (lightOn) {
            // LightHistoryFix: pruchod 1a (jas bloku), 1b (jas vyhlazeny po plose, stav, rozdil proti stinove historii)
            // a pruchod pixelu (MV mimo obraz) nad obrazem MV pro DLSS (g_mvImg, set 1 = g_mvSet; bez generovani je to
            // i g_mvCur). Novy stav (bez minuleho): po resetu historie DLSS, prvnim snimku nebo po klidu kamery - jen
            // pruchody bloku.
            const bool fresh = reset || !g_lightValid;
            if (fresh) ++g_lightNew;
            const uint32_t gw = (g_rW + 7) / 8, gh = (g_rH + 7) / 8;
            VkImageMemoryBarrier lb[4] = {
                IB(g_mvImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                   GEN, GEN),
                IB(g_lightImg[g_lightPar].img, COLOR, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                   g_lightInit ? VK_IMAGE_LAYOUT_UNDEFINED : GEN, GEN),
                IB(g_lightImg[g_lightPar ^ 1u].img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                   g_lightInit ? VK_IMAGE_LAYOUT_UNDEFINED : GEN, GEN),
                IB(g_lightBlkImg.img, COLOR, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                   g_lightInit ? VK_IMAGE_LAYOUT_UNDEFINED : GEN, GEN)};
            PB(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 4, lb);
            struct {
                float rows[16];
                float size[2], jitter[2], prevJitter[2];
                float alpha, thresh, minMotion, vmDepth;
                uint32_t flags, statBase;
                float maxArea;
            } lp = {};
            static_assert(sizeof lp <= 116, "LightPush");
            memcpy(lp.rows, pc.rows, sizeof lp.rows);
            lp.size[0] = (float)g_rW;
            lp.size[1] = (float)g_rH;
            lp.jitter[0] = g_sh->jitterX;
            lp.jitter[1] = g_sh->jitterY;
            lp.prevJitter[0] = g_lightPrevJit[0];
            lp.prevJitter[1] = g_lightPrevJit[1];
            lp.alpha = g_cfg.lightAlpha;
            lp.thresh = g_cfg.lightThresh;
            lp.minMotion = g_cfg.lightMinMotion;
            lp.vmDepth = g_cfg.viewmodelDepth;
            lp.flags = (fresh ? 2u : 0u) | (g_lightPar ? 4u : 0u) | (g_scIn ? 8u : 0u) | 16u |
                       (g_cfg.lightFix == 2 ? 32u : 0u);
            lp.statBase = (uint32_t)s * kObjStatPerSlot;
            lp.maxArea = g_cfg.lightMaxArea * 0.01f;
            memset(g_objStatPtr + (size_t)s * kObjStatPerSlot + 11 * kObjStatBuckets, 0,
                   3 * kObjStatBuckets * sizeof(uint32_t));
            g_lightSlotUsed[s] = !fresh;
            g_lightSlotPx[s] = g_rW * g_rH;
            g_lightSlotBlk[s] = gw * gh;
            vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_lightPipe);
            vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 0, 1, &g_descSet, 0, nullptr);
            vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 1, 1, &g_mvSet, 0, nullptr);
            vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof lp, &lp);
            vk.vkCmdDispatch(cmd, gw, gh, 1);  // 1a: pracovni skupina 8 x 8 = jeden blok
            VkImageMemoryBarrier lb1 =
                IB(g_lightBlkImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN, GEN);
            PB(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 1, &lb1);
            lp.flags |= 64u;
            vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof lp, &lp);
            vk.vkCmdDispatch(cmd, (gw + 7) / 8, (gh + 7) / 8, 1);  // 1b: vlakno = blok
            if (!fresh) {
                // + pocitadla pruchodu 1b (pole 13) pro pruchod pixelu
                const VkMemoryBarrier lmb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
                                             VK_ACCESS_SHADER_READ_BIT};
                VkImageMemoryBarrier lb2[2] = {
                    IB(g_lightImg[g_lightPar].img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN, GEN),
                    IB(g_mvImg.img, COLOR, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                       VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, GEN, GEN)};
                vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                                        &lmb, 0, nullptr, 2, lb2);
                lp.flags = (lp.flags & ~64u) | 1u;
                vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof lp, &lp);
                vk.vkCmdDispatch(cmd, (g_rW + 7) / 8, (g_rH + 7) / 8, 1);
            }
            g_lightPar ^= 1u;
            g_lightValid = true;
            g_lightInit = false;
            g_lightPrevJit[0] = g_sh->jitterX;
            g_lightPrevJit[1] = g_sh->jitterY;
            static int s_loggedLight = -1;
            if (s_loggedLight != (int)waterSplit) {
                s_loggedLight = (int)waterSplit;
                Log("LightHistoryFix: bezi (%s)%s", g_cfg.lightFix == 2 ? "pokles i narust svetla" : "pokles svetla",
                    waterSplit ? ", generator snimku MV kamery: MV se pocitaji dvakrat" : "");
            }
        }
        Light2Push l2p = {};
        if (light2Act) {
            memcpy(l2p.rows, pc.rows, sizeof l2p.rows);
            l2p.size[0] = (float)g_rW;
            l2p.size[1] = (float)g_rH;
            l2p.jitter[0] = g_sh->jitterX;
            l2p.jitter[1] = g_sh->jitterY;
            l2p.prevJitter[0] = g_light2PrevJit[0];
            l2p.prevJitter[1] = g_light2PrevJit[1];
            l2p.thresh = g_cfg.lightThresh;
            LARGE_INTEGER q;
            QueryPerformanceCounter(&q);
            const float dt = g_light2Qpc.QuadPart && g_light2Valid
                                 ? (float)((q.QuadPart - g_light2Qpc.QuadPart) * 1000.0 / g_qpf.QuadPart)
                                 : 0.0f;
            g_light2Qpc = q;
            l2p.latchStep = g_cfg.lightLatchMs > 0.0f && dt > 0.0f ? std::min(1.0f, dt / g_cfg.lightLatchMs) : 1.0f;
            l2p.vmDepth = g_cfg.viewmodelDepth;
            l2p.flags = (g_light2Par ? 8u : 0u) | 16u | (g_cfg.lightFix == 2 ? 32u : 0u) | (g_scIn ? 64u : 0u) |
                        (g_light2Valid && !reset ? 128u : 0u) | (g_cfg.lightDilate ? 256u : 0u) | (g_cfg.lightNbr == 0 ? 512u : 0u);
            l2p.statBase = (uint32_t)s * kObjStatPerSlot;
            l2p.tailBase = kSlots * kObjStatPerSlot;
            l2p.maxArea = g_cfg.lightMaxArea * 0.01f;
            // statistika slotu (pole 13, [4] az [9]); pocitadla mezi snimky (tailBase) CPU nenuluje
            memset(g_objStatPtr + (size_t)s * kObjStatPerSlot + 13 * kObjStatBuckets + 4, 0, 6 * sizeof(uint32_t));
            g_light2SlotMark[s] = light2Mark;
            g_light2SlotPx[s] = g_rW * g_rH;
        }
        if (light2Mark) {
            // LightHistoryFix metoda 1, pruchod M: stav minuleho snimku (g_light2Img[par ^ 1]) reprojektovany podle MV,
            // nad prahem MV mimo obraz v obrazu MV pro DLSS (g_mvImg, set 1 = g_mvSet)
            const VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
                                        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
            VkImageMemoryBarrier mbi[2] = {
                IB(g_mvImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                   GEN, GEN),
                IB(g_light2Img[g_light2Par ^ 1u].img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN,
                   GEN)};
            vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb,
                                    0, nullptr, 2, mbi);
            Light2Push mp = l2p;
            mp.flags |= 1u;
            vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_scIn ? g_light2ScPipe : g_light2Pipe);
            vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 0, 1, &g_descSet, 0, nullptr);
            vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 1, 1, &g_mvSet, 0, nullptr);
            vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof mp, &mp);
            vk.vkCmdDispatch(cmd, (g_rW + 7) / 8, (g_rH + 7) / 8, 1);
            static int s_loggedL2 = -1;
            if (s_loggedL2 != (int)waterSplit) {
                s_loggedL2 = (int)waterSplit;
                Log("LightHistoryFix (metoda 1): oznacuje (%s)%s",
                    g_cfg.lightFix == 2 ? "vystup jasnejsi i tmavsi nez okoli vstupu" : "vystup jasnejsi nez okoli vstupu",
                    waterSplit ? ", generator snimku MV kamery: MV se pocitaji dvakrat" : "");
            }
        }
        if (wtOn) {
            // WeaponTrailFix: vzdalenosti tohoto snimku do g_wtImg[par], podle minulych (g_wtImg[par ^ 1]) oznaceni v obrazu
            // MV pro DLSS (g_mvImg, set 1 = g_mvSet). Po resetu historie nebo bez minuleho snimku jen zapis vzdalenosti.
            const bool mark = g_wtValid && !reset;
            const VkImageLayout from = g_wtInit ? VK_IMAGE_LAYOUT_UNDEFINED : GEN;
            VkImageMemoryBarrier wb[3] = {
                IB(g_mvImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                   GEN, GEN),
                IB(g_wtImg[g_wtPar].img, COLOR, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT, from, GEN),
                IB(g_wtImg[g_wtPar ^ 1u].img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, from, GEN)};
            PB(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 3, wb);
            struct {  // weapontrail.comp
                float size[2], jitter[2], prevJitter[2];
                float vmDepth;
                int32_t radius;
                uint32_t flags, statIdx;
                float edge;
            } wp = {};
            static_assert(sizeof wp == 44, "weapontrail push");
            wp.size[0] = (float)g_rW;
            wp.size[1] = (float)g_rH;
            wp.jitter[0] = g_sh->jitterX;
            wp.jitter[1] = g_sh->jitterY;
            wp.prevJitter[0] = g_wtPrevJit[0];
            wp.prevJitter[1] = g_wtPrevJit[1];
            wp.vmDepth = g_cfg.viewmodelDepth;
            wp.radius = g_cfg.weaponTrail;
            wp.flags = (g_wtPar ? 1u : 0u) | (mark ? 2u : 0u) | (g_cfg.weaponTrailEdgeVm ? 4u : 0u);
            wp.edge = (float)g_cfg.weaponTrailEdge;
            wp.statIdx = (uint32_t)s * kObjStatPerSlot + 13 * kObjStatBuckets + 10;
            g_objStatPtr[wp.statIdx] = g_objStatPtr[wp.statIdx + 1] = 0;
            g_wtSlotUsed[s] = mark;
            vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_wtPipe);
            vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 0, 1, &g_descSet, 0, nullptr);
            vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 1, 1, &g_mvSet, 0, nullptr);
            vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof wp, &wp);
            vk.vkCmdDispatch(cmd, (g_rW + 7) / 8, (g_rH + 7) / 8, 1);
            g_wtPar ^= 1u;
            g_wtValid = true;
            g_wtInit = false;
            g_wtPrevJit[0] = g_sh->jitterX;
            g_wtPrevJit[1] = g_sh->jitterY;
            static int s_loggedWt = -1;
            if (mark && s_loggedWt != (int)waterSplit) {
                s_loggedWt = (int)waterSplit;
                Log("WeaponTrailFix: bezi (%d px)%s", g_cfg.weaponTrail,
                    waterSplit ? ", generator snimku MV kamery: MV se pocitaji dvakrat" : "");
            }
        } else if (g_wtOk && WeaponTrailActive() && dlaa && !fsrOn && fgCopiesMv) {
            static bool s_loggedWtOff;
            if (!s_loggedWtOff) {
                s_loggedWtOff = true;
                Log("WARN: WeaponTrailFix nebezi - generator snimku nema vlastni obraz MV");
            }
        }
        if (objOn || lightOn || wtOn) {
            // Pocitadla (atomiky mv.comp, light.comp a weapontrail.comp) -> cteni na CPU po fence slotu: fence sama zapisy zarizeni pro hosta
            // nezviditelni, je potreba bariera do HOST (pamet je HOST_COHERENT, vkInvalidate netreba)
            const VkMemoryBarrier hostRead = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
                                              VK_ACCESS_HOST_READ_BIT};
            vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                                    &hostRead, 0, nullptr, 0, nullptr);
        }
        // [dlaa] LightDemodMotionOnly=1: demodulace jen pri pohybu kamery a LightHistoryHoldMs po nem. Vaha (podil
        // exponentu) roste za 150 ms a po skonceni drzeni klesa k 0 za 500 ms (DLSS si historii prevede plynule),
        // pak demodulace nebezi - ve stoji zadna cena (svetlo svitilny se ve stoji v historii ustali i bez ni).
        static float s_demW = 0.0f;
        static LARGE_INTEGER s_demWQpc;
        {
            LARGE_INTEGER q;
            QueryPerformanceCounter(&q);
            float dt = s_demWQpc.QuadPart ? (float)((q.QuadPart - s_demWQpc.QuadPart) * 1000.0 / g_qpf.QuadPart) : 0.0f;
            s_demWQpc = q;
            dt = std::min(dt, 100.0f);
            if (g_cfg.dlssDtMs > 0.0f) dt = g_cfg.dlssDtMs;  // [debug] DlssFrameTimeMs (test se startmovie)
            const bool want = !g_cfg.demodMotionOnly || lightInHold;
            s_demW = want ? std::min(1.0f, s_demW + dt / 150.0f) : std::max(0.0f, s_demW - dt / 500.0f);
        }
        const float demPw = g_cfg.demodStrength * s_demW;
        // [dlaa] LightDemod: vstup HDR (linearni, IsHDR) nebo K se vstupem LDR (encPath), DLAA v casti A bez zmenseni a FSR
        const bool demodOn = g_demOk && lightFixNow && demPw > 0.0f && hdr && !up && !sub && !fsrOn && !mvDebug &&
                             (g_hdrMode == BMSD_INPUT_HDR || g_hdrMode == BMSD_INPUT_HDR_AUTO || encPath);
        if (hdr) {
            const uint32_t dgw = (g_rW + 7) / 8, dgh = (g_rH + 7) / 8;
            if (demodOn) {
                // [dlaa] LightDemod: L = 2^rozmazani(log2 jasu bloku) aktualniho snimku z COLOR_IN (demod.comp pred
                // linearize.comp), linearize.comp DEM pak vstup DLSS rovnou deli L^s a alpha.comp DEM vystup nasobi.
                const VkImageLayout from = g_demInit ? VK_IMAGE_LAYOUT_UNDEFINED : GEN;
                // vaha noveho prumeru sceny: 1 - exp(-dt / LightDemodGlobalMs); prvni snimek, mezera nad 0,5 s = 1
                static LARGE_INTEGER s_demQpc;
                LARGE_INTEGER demNow;
                QueryPerformanceCounter(&demNow);
                float demDt = s_demQpc.QuadPart ? (float)((demNow.QuadPart - s_demQpc.QuadPart) * 1000.0 / g_qpf.QuadPart)
                                                : 1e9f;
                s_demQpc = demNow;
                if (g_cfg.dlssDtMs > 0.0f && demDt < 500.0f) demDt = g_cfg.dlssDtMs;
                const float demGa = g_demInit || demDt >= 500.0f || g_cfg.demodGlobalMs <= 0.0f
                                        ? 1.0f
                                        : 1.0f - expf(-demDt / g_cfg.demodGlobalMs);
                VkImageMemoryBarrier db0[2] = {
                    IB(g_demImg[0].img, COLOR, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT, from, GEN),
                    IB(g_demImg[1].img, COLOR, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT, from, GEN)};
                PB(cmd, ALL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 2, db0);
                g_demInit = false;
                vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_demPipe);
                DemPush dmp = {1u, (int32_t)dgw, (int32_t)dgh, g_cfg.demodRadius, (int32_t)g_rW, (int32_t)g_rH,
                               (int32_t)g_outW, (int32_t)g_outH, demPw, g_cfg.demodWide, demGa,
                               g_cfg.demodGlobal, g_cfg.viewmodelDepth};
                const VkMemoryBarrier dmb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
                                             VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
                // bit 512: pixely zbrane v ruce (DEPTH_IN, v SHADER_READ_ONLY od bariery "pre") mimo jas bloku
                const uint32_t blk = 1u | 32u | (g_scIn ? 64u : 0u) | (g_cfg.demodLinMean ? 128u : 0u) |
                                     (g_cfg.demodWeapon ? 512u : 0u);
                // bloky z COLOR_IN, 2x (vodorovne + svisle), prumer pres cely obraz (LightDemodGlobal)
                const uint32_t last = 4u | (g_cfg.demodWeapon == 2 ? 1024u : 0u);  // bit 1024: vnitrek zbrane temer X = I
                const uint32_t seq[6] = {blk, 2u, 4u, 2u, last, 256u};
                const uint32_t nSeq = g_cfg.demodGlobal > 0.0f ? 6u : 5u;
                for (uint32_t i = 0; i < nSeq; ++i) {
                    if (i) vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                                   0, 1, &dmb, 0, nullptr, 0, nullptr);
                    dmp.flags = seq[i];
                    vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof dmp, &dmp);
                    if (seq[i] == 256u) vk.vkCmdDispatch(cmd, 1, 1, 1);
                    else vk.vkCmdDispatch(cmd, (dgw + 7) / 8, (dgh + 7) / 8, 1);
                }
                // mrizka -> linearize.comp DEM i alpha.comp DEM po DLSS (druhy rozsah bariery = vsechny dalsi prikazy)
                vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                                        &dmb, 0, nullptr, 0, nullptr);
                static bool s_loggedDem = false;
                if (!s_loggedDem) {
                    s_loggedDem = true;
                    Log("LightDemod: bezi (mrizka %ux%u, polomer %d px, sila %.2f, jas bloku %s%s)", dgw, dgh,
                        g_cfg.demodRadius * 8, g_cfg.demodStrength, g_cfg.demodLinMean ? "log2 prumeru" : "prumer log2",
                        g_cfg.demodWeapon == 2 ? ", zbran mimo L (2)" : g_cfg.demodWeapon ? ", zbran mimo L (1)" : "");
                }
            }
            // COLOR_IN (sRGB) -> linearni RGBA16F pro DLSS. Na MV nezavisi (jiny vystup), bariera mezi nimi neni
            // potreba; descriptor set zustava navazany (stejny layout). Push konstanta k (InputMode 3) prepise
            // zacatek MvPush az po dispatchi mv.comp, ten uz ma hodnoty zaznamenane.
            vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                                 demodOn ? (g_scIn ? g_linScDemPipe : g_linDemPipe) : g_scIn ? g_linScPipe : g_linPipe);
            // (v casti B jen skupiny pokryvajici sub-rect; DLSS cte jen sub-rect)
            if (demodOn) {  // linearize.comp DEM: k, kodovani (SC_IN) / vypln, mrizka a sila
                const struct {
                    float k;
                    uint32_t enc;
                    int32_t gw, gh;
                    float pw;
                } lp = {itmK, g_scIn ? scEnc : encK, (int32_t)dgw, (int32_t)dgh, demPw};
                vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof lp, &lp);
            } else if (g_scIn) {  // linearize.comp SC_IN: k a kodovani vstupu upscaleru
                const struct {
                    float k;
                    uint32_t enc;
                } lp = {itmK, scEnc};
                vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof lp, &lp);
            } else {
                const struct {
                    float k;
                    uint32_t enc;
                } lp = {itmK, encK};
                vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof lp, &lp);
            }
            vk.vkCmdDispatch(cmd, (g_rW + 7) / 8, (g_rH + 7) / 8, 1);
        }
        if (depthPass) {
            // DEPTH_IN (uz v SHADER_READ_ONLY z bariery "pre") -> R32F min 3x3 / konstanta 1.0 pro DLSS.
            // Jen cteni sdilene hloubky a zapis do vlastniho obrazu, bez zavislosti na predchozich dispatchich.
            // Push konstanta mode prepise zacatek MvPush az po jejich dispatchich (hodnoty uz zaznamenane).
            vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, depthNoWeapon ? g_depthWtPipe : g_depthPipe);
            if (depthNoWeapon) {  // depthmin.comp WEAPON
                const struct {
                    uint32_t mode;
                    float vm;
                } dp = {depthMode, g_cfg.viewmodelDepth};
                vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof dp, &dp);
                static bool s_loggedNoWeapon;
                if (!s_loggedNoWeapon) {
                    s_loggedNoWeapon = true;
                    Log("hloubka DLSS: min 3x3 bez zbrane v ruce (WeaponTrailFix)");
                }
            } else {
                vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof depthMode, &depthMode);
            }
            vk.vkCmdDispatch(cmd, (g_inW + 7) / 8, (g_inH + 7) / 8, 1);
        }
        if (maskPass) {
            // MASK_IN (GENERAL, prevzaty od DXVK) -> R8 maska pro FSR / DLSS, jen render. Push konstanty jako u depthmin.
            struct {
                uint32_t w, h;
                float scale, maxValue, particleScale, mark;
            } rp = {g_rW, g_rH, g_cfg.reactiveScale, g_cfg.reactiveMax, g_cfg.particleReactive, g_sh->maskMark - 0.01f};
            vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_reactPipe);
            vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof rp, &rp);
            vk.vkCmdDispatch(cmd, (g_rW + 7) / 8, (g_rH + 7) / 8, 1);
        }

        // Zapisy compute -> cteni v DLSS (vstupy v "sampled" stavu, Guide 3.4)
        VkImageMemoryBarrier mid[6];
        uint32_t nMid = 0;
        mid[nMid++] = IB(g_mvCur->img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN, SRO);
        if (waterSplit)
            mid[nMid++] = IB(g_mvImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN, SRO);
        if (hdr) mid[nMid++] = IB(g_linImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN, SRO);
        if (depthPass)
            mid[nMid++] = IB(g_depthImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN, SRO);
        if (maskPass)
            mid[nMid++] = IB(g_reactImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN, SRO);
        if (mvDebug)
            mid[nMid++] = IB(g_outImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, GEN,
                             VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        PB(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, ALL, nMid, mid);

        bool outReady = mvDebug;
        VkImage finalImg = g_outImg.img;  // co jde blitem do COLOR_OUT
        if (dlaa) {
            const VkImageSubresourceRange colorRange = {COLOR, 0, 1, 0, 1};
            const VkImageSubresourceRange depthRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
            // Vstup HDR: barva = linearni RGBA16F, vystup = RGBA16F (Guide 3.3: libovolny format, IsHDR pri
            // linearnich barvach, 3.1.2), expozice 1x1 = 1.0 jen v InputMode 1 (v 2 a 3 pocita DLSS sam, 3.10).
            // Vstupy (barva, hloubka, MV) jsou obrazy plne velikosti W x H, platny je sub-rect g_rW x g_rH od (0, 0)
            // (InRenderSubrectDimensions; cast A: cely obraz). Vystup g_outW x g_outH (= g_w x g_h pri S = 1):
            // LDR do g_outImg (S = 1) nebo g_bigImg (S > 1), HDR do g_hdrOutImg.
            NVSDK_NGX_Resource_VK rColor =
                hdr ? NVSDK_NGX_Create_ImageView_Resource_VK(g_linImg.view, g_linImg.img, colorRange, kHdrFormat, g_inW,
                                                             g_inH, false)
                    : NVSDK_NGX_Create_ImageView_Resource_VK(g_colorInView, in.img, colorRange,
                                                             VK_FORMAT_B8G8R8A8_UNORM, g_inW, g_inH, false);
            // Hloubka: DEPTH_IN (D24, aspekt hloubky) nebo R32F z depthmin.comp (stejny rozsah 0 = near, 1 = far)
            NVSDK_NGX_Resource_VK rDepth =
                depthPass ? NVSDK_NGX_Create_ImageView_Resource_VK(g_depthImg.view, g_depthImg.img, colorRange,
                                                                   kDepthFormat, g_inW, g_inH, false)
                          : NVSDK_NGX_Create_ImageView_Resource_VK(g_depthInView, depth.img, depthRange,
                                                                   g_depthFmt, g_inW, g_inH, false);
            NVSDK_NGX_Resource_VK rMv = NVSDK_NGX_Create_ImageView_Resource_VK(mvUp->view, mvUp->img, colorRange,
                                                                               kMvFormat, g_inW, g_inH, false);
            const OwnImg& dlssOut = hdr ? g_hdrOutImg : up ? g_bigImg : g_outImg;
            NVSDK_NGX_Resource_VK rOut = NVSDK_NGX_Create_ImageView_Resource_VK(
                dlssOut.view, dlssOut.img, colorRange, hdr ? kHdrFormat : kOutFormat, g_outW, g_outH, true);
            NVSDK_NGX_Resource_VK rExp = NVSDK_NGX_Create_ImageView_Resource_VK(g_expImg.view, g_expImg.img,
                                                                                colorRange, kExpFormat, 1, 1, false);
            NVSDK_NGX_Resource_VK rBias = NVSDK_NGX_Create_ImageView_Resource_VK(
                g_reactImg.view, g_reactImg.img, colorRange, kReactFormat, g_inW, g_inH, false);
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            float dtMs = g_lastEvalTime.QuadPart ? (float)((now.QuadPart - g_lastEvalTime.QuadPart) * 1000.0 /
                                                           g_qpf.QuadPart)
                                                 : 0.0f;
            g_lastEvalTime = now;
            if (g_cfg.dlssDtMs > 0.0f) dtMs = g_cfg.dlssDtMs;  // [debug] DlssFrameTimeMs (test se startmovie)

            NVSDK_NGX_VK_DLSS_Eval_Params ep = {};
            ep.Feature.pInColor = &rColor;
            ep.Feature.pInOutput = &rOut;
            ep.pInDepth = &rDepth;
            ep.pInMotionVectors = &rMv;
            // Jitter = posun obrazu v pixelech vstupu, stejna soustava jako MV (+x doprava, +y dolu);
            // proxy posouva obraz o (+jitterX, +jitterY). Znamenka lze otocit v ini a za behu (Ctrl+F11).
            ep.InJitterOffsetX = signX * g_sh->jitterX;
            ep.InJitterOffsetY = signY * g_sh->jitterY;
            ep.InRenderSubrectDimensions = {g_rW, g_rH};  // cast B: sub-rect (feature je vytvorena presne pro nej)
            ep.InReset = reset ? 1 : 0;
            ep.InMVScaleX = g_cfg.mvScaleX;
            ep.InMVScaleY = g_cfg.mvScaleY;
            ep.InFrameTimeDeltaInMsec = dtMs > 0.0f && dtMs < 1000.0f ? dtMs : 0.0f;
            if (maskPass && maskDlss) ep.pInBiasCurrentColorMask = &rBias;  // jinak nullptr = jako verze 13
            if (hdr && g_hdrMode != BMSD_INPUT_LDR) {
                // Guide 3.9: expozice z textury (jen presety J, K; L a M ji ignoruji), 3.9.2: bez pre-expozice.
                if (g_hdrMode == BMSD_INPUT_HDR) ep.pInExposureTexture = &rExp;
                ep.InPreExposure = 1.0f;
                ep.InExposureScale = 1.0f;
            }
            // Mereni: razitka "po vsem predchozim" (BOTTOM_OF_PIPE) pred a po DLSS, po zmenseni
            ts(kTsPre);
            // FSR: stejne vstupy a vystup jako DLSS (DispatchFsr), jitter a MV ve stejne konvenci (posun obrazu,
            // minula - aktualni pozice v pixelech renderu; viz docs\fsr-upscaling.md)
            const char* upName = fsrOn ? "FSR" : "DLSS";
            bool evalOk;
            std::string evalErr;
            LARGE_INTEGER ev0 = {};  // prvni vyhodnoceni po vymene z pozadi: CPU cas do logu (AsyncSwapLog)
            if (g_swapLog.pending) QueryPerformanceCounter(&ev0);
            const LONGLONG evMs0 = MsNow();  // mereni behem tvorby na pozadi (MS_EVAL)
            // Pracovni vlakno je uvnitr tvorby NGX / ffx (g_upCreating): vyhodnoceni by cekalo na jeji konec (zamek
            // NGX) - misto nej vstup roztazeny blitem do vystupu upscaleru, dozpracovani nize je stejne (alfa, RCAS,
            // HDR -> sRGB, zmenseni pri S > 1), MV, snapshot FG a DLSS-G jedou dal. Dekker: g_upInEval = 1, pak
            // g_upCreating (seq_cst); vynechane vyhodnoceni g_upInEval hned vraci.
            const int gk = fsrOn ? 1 : 0;
            const bool guard = (g_cfg.createSkipEval & (gk ? 2 : 1)) && g_skipBlitOk[hdr ? 1 : 0];
            bool skipEval = false;
            if (guard) {
                g_upInEval[gk].store(1);
                if (g_upCreating[gk].load()) {
                    g_upInEval[gk].store(0);
                    skipEval = true;
                }
            }
            if (skipEval) {
                // Vstup: HDR linearni RGBA16F (po linearize.comp), jinak COLOR_IN; oba ted v SHADER_READ_ONLY. Vystup
                // upscaleru je od bariery "pre" v GENERAL. Vstup jen v renderu (cast B: sub-rect), vystup cely.
                const VkImage srcImg = hdr ? g_linImg.img : in.img;
                const VkImageAspectFlags srcAsp = hdr ? COLOR : in.aspect;
                const VkAccessFlags XRW = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
                VkImageMemoryBarrier sb[2] = {
                    IB(srcImg, srcAsp, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, XRW, SRO, GEN),
                    IB(dlssOut.img, COLOR, 0, VK_ACCESS_TRANSFER_WRITE_BIT, GEN, GEN)};
                PB(cmd, ALL, VK_PIPELINE_STAGE_TRANSFER_BIT, 2, sb);
                if (sub) {
                    // Cast B: LINEAR blit cte u praveho a dolniho okraje i texel tesne za sub-rectem (COLOR_IN: stary
                    // obsah; g_linImg: linearize.comp ho pri g_rW % 8 == 0 nezapsal) - okraj sub-rectu nejdriv zopakovat
                    // o 1 texel dal (= clamp), stejne jako copyIn. Dve kopie po sobe (zdroj radku zahrnuje cil sloupce).
                    const VkPipelineStageFlags XFER = VK_PIPELINE_STAGE_TRANSFER_BIT;
                    const VkImageMemoryBarrier eb = IB(srcImg, srcAsp, VK_ACCESS_TRANSFER_WRITE_BIT, XRW, GEN, GEN);
                    VkImageCopy e = {};
                    e.srcSubresource = {COLOR, 0, 0, 1};
                    e.dstSubresource = {COLOR, 0, 0, 1};
                    if (g_rW < g_w) {
                        e.srcOffset = {(int32_t)g_rW - 1, 0, 0};
                        e.dstOffset = {(int32_t)g_rW, 0, 0};
                        e.extent = {1, g_rH, 1};
                        vk.vkCmdCopyImage(cmd, srcImg, GEN, srcImg, GEN, 1, &e);
                        PB(cmd, XFER, XFER, 1, &eb);
                    }
                    if (g_rH < g_h) {
                        e.srcOffset = {0, (int32_t)g_rH - 1, 0};
                        e.dstOffset = {0, (int32_t)g_rH, 0};
                        e.extent = {std::min(g_rW + 1, g_w), 1, 1};
                        vk.vkCmdCopyImage(cmd, srcImg, GEN, srcImg, GEN, 1, &e);
                        PB(cmd, XFER, XFER, 1, &eb);
                    }
                }
                VkImageBlit sbl = {};
                sbl.srcSubresource = {COLOR, 0, 0, 1};
                sbl.srcOffsets[1] = {(int32_t)g_rW, (int32_t)g_rH, 1};
                sbl.dstSubresource = {COLOR, 0, 0, 1};
                sbl.dstOffsets[1] = {(int32_t)g_outW, (int32_t)g_outH, 1};
                vk.vkCmdBlitImage(cmd, srcImg, GEN, dlssOut.img, GEN, 1, &sbl,
                                  g_skipLinear[hdr ? 1 : 0] ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
                // vstup zpet pro cteni ve shaderech (alfa a RCAS ctou COLOR_IN, bariera "post" ceka SHADER_READ_ONLY);
                // zapis vystupu zviditelni bariera dozpracovani nize (MEMORY_WRITE ze vsech stupnu)
                VkImageMemoryBarrier sr = IB(srcImg, srcAsp, XRW, VK_ACCESS_SHADER_READ_BIT, GEN, SRO);
                PB(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, ALL, 1, &sr);
                evalOk = true;
                g_evalSkipped = true;
                if (MsOn()) ++g_msSkipped;
                if (!g_skipRun.on) {
                    g_skipRun.on = true;
                    g_skipRun.n = 0;
                    g_skipRun.t0 = MsNow();
                    g_skipRun.name = upName;
                    Log("%s docasne nahrazeno roztazenim - nova feature / kontext se tvori na pozadi (vyhodnoceni by "
                        "cekalo na tvorbu)",
                        upName);
                }
                ++g_skipRun.n;
                g_skipRun.last = MsNow();
            } else if (fsrOn) {
                const ffxReturnCode_t fr =
                    DispatchFsr(cmd, hdr ? g_linImg.img : in.img, hdr ? kHdrFormat : VK_FORMAT_B8G8R8A8_UNORM,
                                depthPass ? g_depthImg.img : depth.img, depthPass, dlssOut.img,
                                hdr ? kHdrFormat : kOutFormat, ep.InJitterOffsetX, ep.InJitterOffsetY, reset, dtMs,
                                maskPass && maskFsr ? g_reactImg.img : VK_NULL_HANDLE, mvUp->img);
                if (guard) g_upInEval[gk].store(0);
                evalOk = fr == FFX_API_RETURN_OK;
                if (evalOk) g_fsrEvalFails = 0;  // S5: pocitaji se jen selhani za sebou
                evalErr = "ffxDispatch kod " + std::to_string(fr);
            } else {
                NVSDK_NGX_Result r = NGX_VULKAN_EVALUATE_DLSS_EXT(cmd, g_dlss, g_ngxParams, &ep);
                if (guard) g_upInEval[gk].store(0);
                evalOk = NVSDK_NGX_SUCCEED(r);
                if (!evalOk) evalErr = NgxStr(r);
            }
            if (!skipEval) {
                g_evalSkipped = false;
                SkipRunEnd(nullptr);  // prvni skutecne vyhodnoceni po nahrazovani
            }
            MsAdd(MS_EVAL, evMs0);
            if (g_swapLog.pending) {
                LARGE_INTEGER ev1;
                QueryPerformanceCounter(&ev1);
                g_swapEvalMs = (ev1.QuadPart - ev0.QuadPart) * 1000.0 / g_qpf.QuadPart;
            }
            ts(kTsDlss);
            if (!evalOk && up) {
                // S > 1 nesmi DLSS vypnout natrvalo: tento snimek jde jako kopie, po nem FallbackToNative (S = 1)
                Log("vyhodnoceni %s (vystup %ux%u, %s) selhalo: %s - prechazim na 1.0x", upName, g_outW, g_outH,
                    PerfName(g_perfQuality), evalErr.c_str());
                g_upFailPending = true;
            } else if (!evalOk && sub) {
                // Cast B nesmi DLSS vypnout natrvalo: tento snimek jde roztazeny blitem, po nem SubEvalFail
                Log("vyhodnoceni %s (cast B: vstup %ux%u -> %ux%u, %s) selhalo: %s - snimek roztahuji bilinearne",
                    upName, g_rW, g_rH, g_outW, g_outH, PerfName(g_perfQuality), evalErr.c_str());
                g_subFailPending = true;
            } else if (!evalOk && fsrOn) {
                // FSR v casti A pri S = 1: tento snimek jde jako kopie, po nem FsrEvalFail (FSR vypnout, zkusit DLSS)
                Log("vyhodnoceni FSR selhalo: %s - snimek jde jako kopie", evalErr.c_str());
                g_fsrFailPending = true;
            } else if (!evalOk) {
                DlaaFail("vyhodnoceni DLSS selhalo: %s", evalErr.c_str());
                g_dlssFailPending = true;  // po snimku DlssEvalFail: uvolnit feature, zkusit FSR (D1)
            } else if (up) {
                // S > 1: vystup DLSS -> downsample.comp (HDR: prevod do sRGB pro kazdy tap, alfa z COLOR_IN) do
                // g_outImg W x H -> volitelne RCAS (vstup g_outImg, stejne jako pri S = 1) -> blit.
                // NGX meni stav cmd bufferu, proto znovu navazat pipeline i descriptor set.
                VkImageMemoryBarrier db[2];
                uint32_t nDb = 0;
                db[nDb++] = IB(dlssOut.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                               VK_ACCESS_SHADER_READ_BIT, GEN, GEN);
                if (sharpen)
                    db[nDb++] = IB(g_sharpImg.img, COLOR, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GEN);
                PB(cmd, ALL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, nDb, db);
                vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 0, 1, &g_descSet, 0,
                                           nullptr);
                // g_outImg je od bariery "pre" v GENERAL pro zapis. Prekmit filtru se orezava jen s doostrenim.
                DownPush dp = {};
                dp.ratio[0] = (float)g_outW / (float)g_w;
                dp.ratio[1] = (float)g_outH / (float)g_h;
                dp.k = itmK;
                // (bity 2 a 3 = scEnc, jen varianta SC_OUT: zdroj v hodnotach sRGB misto linearnich)
                dp.flags = (sharpen ? 1u : 0u) | (g_cfg.downsampleLinear ? 2u : 0u) | (scEnc << 2);
                dp.kernel = downFilter;
                const int dv = std::max(dp.ratio[0], dp.ratio[1]) <= kDownSmallMax ? 0 : 1;  // dlazdice podle S
                vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                                     g_scIn ? g_downHdrScPipe[dv] : hdr ? g_downHdrPipe[dv] : g_downPipe[dv]);
                vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof dp, &dp);
                vk.vkCmdDispatch(cmd, (g_w + 7) / 8, (g_h + 7) / 8, 1);
                ts(kTsDown);
                if (sharpen) {
                    VkImageMemoryBarrier enc =
                        IB(g_outImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN, GEN);
                    PB(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 1, &enc);
                    vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_scIn ? g_sharpScPipe : g_sharpPipe);
                    // jako nize (FSR 2); alfa z COLOR_IN na finalni mrizce (S > 1 je jen v casti A: meritko 1)
                    const AlphaPush sp = {exp2f(-(2.0f - 2.0f * sharpness)), 0.0f, {alphaSx, alphaSy}};
                    vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof sp, &sp);
                    vk.vkCmdDispatch(cmd, (g_w + 7) / 8, (g_h + 7) / 8, 1);
                    finalImg = g_sharpImg.img;
                }
                ts(kTsPost);
                outReady = true;
                g_dlssFresh = false;
                if (++g_dlaaFrames == 1 || g_dlaaFrames % 3000 == 0)
                    Log("%s snimku: %u (vystup %ux%u %sx %s, jitter %.3f,%.3f px, reset %d, kamera %s, vstup %s, "
                        "hloubka %s)",
                        upName, g_dlaaFrames, g_outW, g_outH, ScaleStr(g_outScale).c_str(), PerfName(g_perfQuality),
                        ep.InJitterOffsetX, ep.InJitterOffsetY, ep.InReset, camOk ? "ok" : "neplatna",
                        InputName(hdr ? g_hdrMode : BMSD_INPUT_LDR), DepthName(depthMode));
            } else {
                // Alfa vystupu DLSS je nesmysl (Guide 3.16): vratit alfu ze vstupu sceny. S doostrenim to
                // dela RCAS (do vlastniho obrazu, cte sousedy), bez nej levny pruchod primo ve vystupu.
                // Cast B: vystup W x H, alfa z COLOR_IN v sub-rectu (AlphaPush::scale = render / W; odpovida
                // roztazeni, ktere by udelal engine). V casti A je meritko 1 = stejny pixel.
                // Vstup HDR: nejdriv alpha.comp HDR_IN (linearni RGBA16F -> sRGB RGBA8 + alfa do g_outImg),
                // RCAS pak pracuje v sRGB stejne jako u LDR.
                // NGX meni stav cmd bufferu, proto znovu navazat pipeline i descriptor set.
                VkImageMemoryBarrier ab[2];
                uint32_t nAb = 0;
                ab[nAb++] = IB(hdr ? g_hdrOutImg.img : g_outImg.img, COLOR,
                               VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                               VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, GEN, GEN);
                if (sharpen)
                    ab[nAb++] = IB(g_sharpImg.img, COLOR, 0, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, GEN);
                PB(cmd, ALL, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, nAb, ab);
                vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 0, 1, &g_descSet, 0,
                                           nullptr);
                if (hdr) {
                    // g_outImg je od bariery "pre" v GENERAL pro zapis, NGX na nej v HDR nesaha.
                    // Push konstanta k: inverze rozsireni z linearize.comp (InputMode 3), jinak 0.
                    // [dlaa] LightDemod: varianta DEM nasobi vystup DLSS L^s tehoz snimku (mrizka z pruchodu pred DLSS).
                    vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                                         demodOn ? (g_scIn ? g_alphaHdrScDemPipe : g_alphaHdrDemPipe)
                                                 : g_scIn ? g_alphaHdrScPipe : g_alphaHdrPipe);
                    if (demodOn) {  // alpha.comp DEM: k, kodovani (SC_OUT) / vypln, alphaScale, mrizka a sila
                        const uint32_t encBits = g_scIn ? scEnc : encK;
                        const struct {
                            float k;
                            uint32_t enc;
                            float scale[2];
                            int32_t gw, gh;
                            float pw;
                        } hp = {itmK, encBits, {alphaSx, alphaSy}, (int32_t)((g_rW + 7) / 8), (int32_t)((g_rH + 7) / 8),
                                demPw};
                        vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof hp, &hp);
                    } else if (g_scIn) {  // alpha.comp SC_OUT: na miste vyplne kodovani vystupu upscaleru
                        const struct {
                            float k;
                            uint32_t enc;
                            float scale[2];
                        } hp = {itmK, scEnc, {alphaSx, alphaSy}};
                        vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof hp, &hp);
                    } else {
                        const struct {
                            float k;
                            uint32_t enc;
                            float scale[2];
                        } hp = {itmK, encK, {alphaSx, alphaSy}};
                        vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof hp, &hp);
                    }
                    vk.vkCmdDispatch(cmd, (g_w + 7) / 8, (g_h + 7) / 8, 1);
                    if (sharpen) {
                        VkImageMemoryBarrier enc = IB(g_outImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT,
                                                      VK_ACCESS_SHADER_READ_BIT, GEN, GEN);
                        PB(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 1, &enc);
                    }
                }
                if (sharpen || !hdr) {
                    vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                                         !sharpen ? g_alphaPipe : g_scIn ? g_sharpScPipe : g_sharpPipe);
                    // RCAS: stejne mapovani jako FSR 2: stops = 2 - 2 * sharpness, con = 2^-stops (alpha.comp
                    // bez HDR_IN prvni hodnotu nepouziva)
                    const AlphaPush ap = {sharpen ? exp2f(-(2.0f - 2.0f * sharpness)) : 0.0f, 0.0f, {alphaSx, alphaSy}};
                    vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof ap, &ap);
                    if (sharpen) finalImg = g_sharpImg.img;
                    vk.vkCmdDispatch(cmd, (g_w + 7) / 8, (g_h + 7) / 8, 1);
                }
                ts(kTsPost);
                outReady = true;
                g_dlssFresh = false;
                if (++g_dlaaFrames == 1 || g_dlaaFrames % 3000 == 0) {
                    if (sub)
                        Log("%s snimku: %u (cast B: vstup %ux%u -> vystup %ux%u %s, jitter %.3f,%.3f px, reset %d, "
                            "kamera %s, vstup %s, hloubka %s)",
                            upName, g_dlaaFrames, g_rW, g_rH, g_outW, g_outH, PerfName(g_perfQuality), ep.InJitterOffsetX,
                            ep.InJitterOffsetY, ep.InReset, camOk ? "ok" : "neplatna",
                            InputName(hdr ? g_hdrMode : BMSD_INPUT_LDR), DepthName(depthMode));
                    else
                        Log("%s snimku: %u (jitter %.3f,%.3f px, reset %d, kamera %s, vstup %s, hloubka %s)",
                            fsrOn ? "FSR Native AA" : "DLAA", g_dlaaFrames, ep.InJitterOffsetX, ep.InJitterOffsetY, ep.InReset,
                            camOk ? "ok" : "neplatna", InputName(hdr ? g_hdrMode : BMSD_INPUT_LDR),
                            DepthName(depthMode));
                }
            }
        }

        // LightHistoryFix metoda 1, pruchody A a B: vystup DLSS pred RCAS (g_outImg W x H; u S > 1 po zmenseni, v HDR po
        // prevodu do sRGB) proti vstupu po blocich 8 x 8 px -> stav pro oznaceni v dalsim snimku. Vstupy (barva, hloubka)
        // jsou jeste v SHADER_READ_ONLY. NGX meni stav cmd bufferu: pipeline a sety znovu.
        if (light2Act && outReady && !mvDebug) {
            const uint32_t gw = (g_rW + 7) / 8, gh = (g_rH + 7) / 8;
            const VkImageLayout from = g_light2Init ? VK_IMAGE_LAYOUT_UNDEFINED : GEN;
            const VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
                                        VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                                        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
            VkImageMemoryBarrier ab2[4] = {
                IB(g_outImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                   GEN, GEN),
                IB(g_light2BlkImg.img, COLOR, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT, from, GEN),
                IB(g_light2Img[g_light2Par].img, COLOR, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_SHADER_WRITE_BIT, from, GEN),
                IB(g_light2Img[g_light2Par ^ 1u].img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, from,
                   GEN)};
            vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb,
                                    0, nullptr, 4, ab2);
            vk.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_scIn ? g_light2ScPipe : g_light2Pipe);
            vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 0, 1, &g_descSet, 0, nullptr);
            vk.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_pipeLayout, 1, 1, &g_mvSet, 0, nullptr);
            Light2Push ap = l2p;
            ap.flags |= 2u;
            vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof ap, &ap);
            vk.vkCmdDispatch(cmd, gw, gh, 1);  // A: pracovni skupina = blok
            VkImageMemoryBarrier bb =
                IB(g_light2BlkImg.img, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, GEN, GEN);
            vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb,
                                    0, nullptr, 1, &bb);
            ap.flags = (ap.flags & ~2u) | 4u;
            vk.vkCmdPushConstants(cmd, g_pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof ap, &ap);
            vk.vkCmdDispatch(cmd, (gw + 7) / 8, (gh + 7) / 8, 1);  // B: vlakno = blok
            // pocitadla -> cteni na CPU po fence slotu
            const VkMemoryBarrier hostRead = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT,
                                              VK_ACCESS_HOST_READ_BIT};
            vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &hostRead,
                                    0, nullptr, 0, nullptr);
            g_light2SlotUsed[s] = true;
            g_light2Par ^= 1u;
            g_light2Valid = true;
            g_light2Init = false;
            g_light2PrevJit[0] = g_sh->jitterX;
            g_light2PrevJit[1] = g_sh->jitterY;
            static bool s_loggedMeas;
            if (!s_loggedMeas) {
                s_loggedMeas = true;
                Log("LightHistoryFix (metoda 1): mereni vystupu proti vstupu bezi (%s)",
                    g_cfg.lightFix && g_cfg.lightMethod != 0 ? "s oznacovanim" : "jen mereni, LightHistoryMeasure");
            }
        } else if (light2Act) {
            g_light2Valid = false;
        }

        // Stabilizator po DLSS ([dlaa] Stabilize / StabilizeMove): jen DLSS, vychozi auto = ve stoje vsechny presety, za pohybu L a M
        if (dlaa && outReady && !mvDebug) {
            StabUpdate(!fsrOn && (g_dlssPreset == (uint32_t)NVSDK_NGX_DLSS_Hint_Render_Preset_L ||
                                  g_dlssPreset == (uint32_t)NVSDK_NGX_DLSS_Hint_Render_Preset_M), fsrOn);
            if (g_stab.actStill) {
                // jen se stojici kamerou: pri pohybu by se opakujici vzor (pletivo) posunuty o nasobek roztece shodl se
                // snimkem stejne faze a zprumeroval by se
                bool still = camOk;
                for (int ci = 0; ci < 16 && still; ++ci)   // jakakoli zmena matice kamery nad 1e-5 (pomerne) = pohyb
                    still = fabsf(g_sh->cam[ci] - g_sh->prevCam[ci]) <= 1e-5f * std::max(1.0f, fabsf(g_sh->cam[ci]));
                finalImg = StabPass(cmd, finalImg, N, reset || (g_stab.stillOnly && !still));
            } else if (g_stab.w) {
                DeviceWaitIdleLocked();
                StabDestroyImages();
            }
            if (g_stab.actMove) {
                const VkImageView fv = finalImg == g_outImg.img ? g_outImg.view : finalImg == g_sharpImg.img ? g_sharpImg.view :
                                       finalImg == g_stab.out.img ? g_stab.out.view : VK_NULL_HANDLE;
                finalImg = StabMovePass(cmd, finalImg, fv, N, reset, s);
            } else {
                StabmRelease();
            }
        }
        // Vstupy zpet do GENERAL (pro predani DXVK), vystup (DLSS + alfa) ke kopirovani.
        // NGX po vyhodnoceni vraci obrazy do puvodnich stavu (Programming Guide 3.4).
        VkImageMemoryBarrier post[3];
        uint32_t nPost = 0;
        post[nPost++] = IB(in.img, in.aspect, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT, SRO, GEN);
        post[nPost++] = IB(depth.img, depth.aspect, VK_ACCESS_SHADER_READ_BIT, 0, SRO, GEN);
        if (dlaa && outReady)
            post[nPost++] = IB(finalImg, COLOR, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, GEN,
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        PB(cmd, ALL, VK_PIPELINE_STAGE_TRANSFER_BIT, nPost, post);
        // Frame Generation: MV a hloubka tohoto snimku do kruhu snapshotu (generator je cte az v Present; most je
        // dalsim snimkem prepise). Reset generatoru: neplatna kamera, strih, nebo predchozi snimek hry nesel mostem.
        if (dlaa && g_fgPresenter) {
            FgSnapshot(cmd, N, camOk, !camOk || cut || g_sh->resetHint != 0);
            ts(kTsSnap);
        }

        if (outReady) {
            // RGBA8 -> BGRA8: blit prevadi format (kopie by prohodila kanaly). Vystup DLSS je vzdy W x H. Ladeni MV
            // v casti B: vizualizace je jen v sub-rectu g_outImg -> roztahnout na cely obraz (NEAREST, at jsou
            // videt pixely renderu); v casti A je zdroj = cil.
            const bool stretch = sub && !dlaa;
            VkImageBlit blit = {};
            blit.srcSubresource = {COLOR, 0, 0, 1};
            blit.srcOffsets[1] = {(int32_t)(stretch ? g_rW : g_w), (int32_t)(stretch ? g_rH : g_h), 1};
            blit.dstSubresource = {COLOR, 0, 0, 1};
            blit.dstOffsets[1] = {(int32_t)g_w, (int32_t)g_h, 1};
            vk.vkCmdBlitImage(cmd, finalImg, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, out.img, GEN, 1, &blit,
                              VK_FILTER_NEAREST);
        } else {
            copyIn();
        }
    } else if (mode == BMSD_MODE_MIRROR && !sub) {  // zrcadleni se v casti B nepodporuje (jde jako kopie)
        VkImageBlit blit = {};
        blit.srcSubresource = {COLOR, 0, 0, 1};
        blit.srcOffsets[1] = {(int32_t)g_w, (int32_t)g_h, 1};
        blit.dstSubresource = {COLOR, 0, 0, 1};
        blit.dstOffsets[0] = {(int32_t)g_w, 0, 0};
        blit.dstOffsets[1] = {0, (int32_t)g_h, 1};
        vk.vkCmdBlitImage(cmd, in.img, GEN, out.img, GEN, 1, &blit, VK_FILTER_NEAREST);
    } else {
        copyIn();
    }

    ts(kTsEnd);
    // Predani sdilenych obrazu zpet DXVK
    const bool rmDump = dlaa && g_cfg.reactiveDump > 0 && RmDumpWanted() && RmDumpRecord(cmd);
    VkImageMemoryBarrier rel[BMSD_IMG_COUNT];
    for (int i = 0; i < BMSD_IMG_COUNT; ++i) {
        VkAccessFlags src = i == BMSD_IMG_COLOR_OUT ? VK_ACCESS_TRANSFER_WRITE_BIT : 0;
        rel[i] = IB(g_img[i].img, g_img[i].aspect, src, 0, GEN, GEN, g_qf, EXT);
    }
    PB(cmd, ALL, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, BMSD_IMG_COUNT, rel);
    vk.vkEndCommandBuffer(cmd);

    VkTimelineSemaphoreSubmitInfo ti = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    ti.waitSemaphoreValueCount = 1;
    ti.pWaitSemaphoreValues = &N;
    ti.signalSemaphoreValueCount = 1;
    ti.pSignalSemaphoreValues = &N;
    VkPipelineStageFlags waitStage = ALL;
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, &ti};
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &g_semP;
    si.pWaitDstStageMask = &waitStage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &g_semH;
    VkResult r;
    {
        MsLock(g_queueMx, MS_QLOCK);
        std::lock_guard<std::mutex> lk(g_queueMx, std::adopt_lock);
        const LONGLONG s0 = MsNow();
        r = vk.vkQueueSubmit(g_queue, 1, &si, g_fence[s]);
        MsAdd(MS_SUBMIT, s0);
    }
    if (r != VK_SUCCESS) return Error("vkQueueSubmit selhal %d", r), false;
    g_fenceUsed[s] = true;
    if (rmDump) RmDumpWrite(g_fence[s], N, fsrOn, maskPass);
    return true;
}

// Potvrzeni a skutecny stav pro proxy (po kazde zprave a po fallbacku). Potvrzuje se presne prijaty pozadavek,
// i kdyz nesel (proxy na skutecnou hodnotu necheka, jen ji cte - pocet fazi jitteru, mip bias, log).
// Poradi: nejdriv skutecny stav (vcetne helperRenderOk), bariera, pak vsechna potvrzeni a potvrzeni renderu uplne
// posledni - proxy po shode potvrzeni hned cte stav, nesmi videt potvrzeni presetu se starym stavem.
static void PublishState() {
    const bool on = g_dlss != nullptr || g_fsr != nullptr;
    // bezici upscaler: DLSS feature (ne po trvalem selhani vyhodnoceni) nebo FSR kontext
    const bool running = (g_dlss && !g_dlaaBroken) || (g_fsr && !g_fsrBroken);
    g_sh->helperOutScale = on ? g_outScale : 1.0f;
    g_sh->helperOutWidth = on ? g_outW : g_w;
    g_sh->helperOutHeight = on ? g_outH : g_h;
    g_sh->helperPerfQuality = on ? g_perfQuality : -1;
    g_sh->helperRenderOk = running ? 1 : 0;
    g_sh->helperUpscaler = running ? (int32_t)g_upActive : (int32_t)BMSD_UPSCALER_OFF;
    const std::string dlssName = g_dlssVersion.empty() ? std::string("DLSS") : "DLSS " + g_dlssVersion;
    const char* name = !running ? "" : g_upActive == BMSD_UPSCALER_FSR ? g_fsrVersionName.c_str() : dlssName.c_str();
    strncpy(g_sh->helperUpscalerName, name, sizeof g_sh->helperUpscalerName - 1);
    g_sh->helperUpscalerName[sizeof g_sh->helperUpscalerName - 1] = 0;
    g_sh->helperDlssBroken = g_dlaaBroken ? (g_ngxUnsupported ? 1 : 2) : 0;
    MemoryBarrier();
    g_sh->helperPreset = g_dlssPreset;        // potvrzeni zmeny presetu pro proxy
    g_sh->helperInputMode = g_dlssInputMode;  // potvrzeni zmeny vstupu (i kdyz HDR neslo a bezi LDR)
    g_sh->helperOutScaleAck = g_outScaleReq;  // potvrzeni zmeny S (i kdyz neslo a bezi 1.0)
    g_sh->helperUpscalerAck = g_upReqRaw;     // potvrzeni volby upscaleru (i kdyz nesel a bezi jiny / nic)
    MemoryBarrier();
    g_sh->helperRenderAckW = g_rReqW;
    g_sh->helperRenderAckH = g_rReqH;
}

// Ceka na rozpracovane snimky (s limitem: kdyby hra spadla, semafor od DXVK uz neprijde).
static bool WaitSlots(uint64_t timeoutNs) {
    for (int i = 0; i < kSlots; ++i)
        if (g_fenceUsed[i] && vk.vkWaitForFences(g_dev, 1, &g_fence[i], VK_TRUE, timeoutNs) != VK_SUCCESS)
            return false;
    return true;
}

// Jedna zprava mostu od proxy (udalost ..._frame): reimport zdroju / zmena feature / snimek N. false = fatalni chyba,
// helper konci. Vola hlavni smycka a (s prezentaci v helperu) FgOnPresentMsg pred kazdym snimkem presentu: prace
// mostu pro snimek hry musi byt odeslana DRIV nez prace presentu tehoz (nebo pozdejsiho) snimku. Jinak vznikne
// kruhove cekani na GPU: prace presentu ceka na kopii backbufferu od proxy, ta je ve fronte DXVK az za kopii B mostu,
// B ceka na signal helperu a ten je ve fronte helperu az za praci presentu.
static bool BridgeMessage() {
    LARGE_INTEGER tWake;
    QueryPerformanceCounter(&tWake);
    MemoryBarrier();
    if (g_sh->generation != g_gen) {
        if (!ImportResources()) {
            SetEvent(g_evDone);
            return false;
        }
        g_gen = g_sh->generation;
        PublishState();  // skutecny stav (vystup, render) driv nez potvrzeni importu: proxy ho po nem hned cte
        MemoryBarrier();
        g_sh->helperGeneration = g_gen;
    } else if (g_sh->preset != g_dlssPreset || g_sh->inputMode != g_dlssInputMode ||
               g_sh->outScale != g_outScaleReq || g_sh->renderWidth != g_rReqW ||
               g_sh->renderHeight != g_rReqH || g_sh->upscaler != g_upReqRaw ||
               g_sh->upscalerValid != g_upReqValid) {
        RecreateDlss();
        if (g_fatal) {  // GPU nedobehla: konec (proxy uvidi helperError / konec procesu a most vypne)
            SetEvent(g_evDone);
            return false;
        }
    }
    // Tvorba na pozadi dokoncena: vymena pred snimkem (DrainGpu ceka jen na minuly snimek mostu), nebo nova tvorba
    // pro mezitim zmeneny pozadavek. Dokud bezi, nic (dosavadni feature / kontext pracuje dal). Stav pro proxy
    // (PublishState) jde nize spolu se snimkem.
    if (g_job.state != ASYNC_IDLE && AsyncApply() && g_fatal) {
        SetEvent(g_evDone);
        return false;
    }
    uint64_t N = g_sh->frameValue;
    if (N) {
        const uint64_t posted = g_sh->postQpc;
        LARGE_INTEGER tFrame;
        QueryPerformanceCounter(&tFrame);
        if (!ProcessFrame(N, g_sh->mode)) {
            SetEvent(g_evDone);
            return false;
        }
        LARGE_INTEGER tSub;
        QueryPerformanceCounter(&tSub);
        CpuTiming(posted, tWake.QuadPart, tSub.QuadPart);
        if (MsOn()) ++g_msFrames;
        if (g_swapLog.pending) AsyncSwapLog((tSub.QuadPart - tFrame.QuadPart) * 1000.0 / g_qpf.QuadPart);
        ++g_framesDone;
        if (g_framesDone == 1 || g_framesDone % 3000 == 0)
            Log("snimku zpracovano: %llu", (unsigned long long)g_framesDone);
    }
    PublishState();
    MemoryBarrier();
    g_sh->helperDoneValue = N;
    SetEvent(g_evDone);
    if (g_upFailPending) {
        // Vyhodnoceni s S > 1 selhalo: snimek N uz odesel jako kopie, proxy ma "done" - feature pro S = 1
        // vytvorit hned (dalsi snimek pripadne jednou nestihne 100 ms, to proxy snese).
        g_upFailPending = false;
        FallbackToNative();
        if (g_fatal) return false;
        PublishState();
    }
    if (g_subFailPending) {
        // Cast B: vyhodnoceni selhalo, snimek N uz odesel roztazeny blitem. Feature uvolnit a nahlasit
        // helperRenderOk = 0 (pripadny dalsi snimek, ktery proxy mezitim zaradila, pujde taky blitem).
        g_subFailPending = false;
        SubEvalFail();
        if (g_fatal) return false;
        PublishState();
    }
    if (g_fsrFailPending) {
        // FSR (cast A, S = 1): vyhodnoceni selhalo, snimek N uz odesel jako kopie. FSR vypnout, zkusit DLSS.
        g_fsrFailPending = false;
        FsrEvalFail();
        if (g_fatal) return false;
        PublishState();
    }
    if (g_dlssFailPending) {
        // DLSS (cast A, S = 1): vyhodnoceni selhalo, snimek N uz odesel jako kopie. Feature uvolnit, zkusit FSR.
        g_dlssFailPending = false;
        DlssEvalFail();
        if (g_fatal) return false;
        PublishState();
    }
    if (g_dlssRetryAt && GetTickCount64() >= g_dlssRetryAt) {
        // Vytvoreni DLSS predtim nedobehlo na GPU (pomale PC): zkusit znovu
        g_dlssRetryAt = 0;
        if (!g_dlss && !g_dlaaBroken) {
            Log("DLSS: novy pokus o vytvoreni po predchozim pomalem GPU");
            RecreateDlss();
            if (g_fatal) return false;
            PublishState();
        }
    }
    return true;
}

// Spike S2 (src/helper/present.cpp): prezentacni instance "<pid> present" ([present] HelperPresent=1 v proxy)
int PresentMain(unsigned long pid, const wchar_t* dir);

// Rozpoznani DPI: helper prezentuje (FG) do okna procesu hry, ktery je od nacteni Qt per-monitor DPI aware. Bez
// toho by Windows souradnice cizich oken pro helper pri skalovani != 100 % virtualizovalo (GetClientRect 1707x960
// misto 2560x1440) a velikost swapchainu by nesedela s oknem. Volat pred vytvorenim oken a Vulkanu.
static const char* g_dpiMode = "?";
static void SetupDpiAwareness() {
    typedef BOOL(WINAPI * PfnCtx)(HANDLE);
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    PfnCtx setCtx = u32 ? (PfnCtx)GetProcAddress(u32, "SetProcessDpiAwarenessContext") : nullptr;
    if (setCtx && setCtx((HANDLE)-4 /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */)) g_dpiMode = "per-monitor v2";
    else if (setCtx && GetLastError() == ERROR_ACCESS_DENIED) g_dpiMode = "uz nastaveno (manifest)";
    else if (setCtx && setCtx((HANDLE)-3 /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE */)) g_dpiMode = "per-monitor";
    else if (SetProcessDPIAware()) g_dpiMode = "system";
    else g_dpiMode = "nenastaveno";
}

// DPI okna (Windows 10 1607+; jinak 0 = nezjisteno)
static unsigned WindowDpi(HWND w) {
    typedef UINT(WINAPI * PfnDpi)(HWND);
    static PfnDpi f = (PfnDpi)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    return f && w ? f(w) : 0u;
}

// Rezim "relaunch <pid hry> <pid helperu> <pid helperu 2> <prikazova radka>": proxy ho spousti pri restartu enginu
// ve stejnem procesu (prepnuti hry v nabidce Add-ons / Games). Prevzeti potvrdi udalosti
// Local\bms_dlss_relaunch_<pid> (proxy bez potvrzeni hru neukonci), pocka na konec procesu hry (hra dovoli jen jednu
// instanci) a starych helperu a spusti hru znovu danou prikazovou radkou v aktualni slozce. Cil musi byt bms.exe.
// Bez okna; selhani pripise jednim radkem do bms_dlss.log.
static void RelaunchLog(const wchar_t* dir, const char* fmt, ...) {
    FILE* f = _wfsopen((std::wstring(dir) + L"\\bms_dlss.log").c_str(), L"a", _SH_DENYNO);
    if (!f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "[%02d:%02d:%02d.%03d] game switch (helper): ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}
static int RelaunchMain(const wchar_t* args, const wchar_t* dir) {
    wchar_t* end = nullptr;
    DWORD pids[3] = {};
    for (DWORD& p : pids) {
        p = wcstoul(args, &end, 10);
        if (!end || end == args) return 2;
        while (*end == L' ') ++end;
        args = end;
    }
    if (!pids[0] || !*args) return 2;
    // Cil: prvni token, jmeno souboru bms.exe
    std::wstring target;
    {
        const wchar_t* p = args;
        if (*p == L'"') {
            const wchar_t* q = wcschr(p + 1, L'"');
            target = q ? std::wstring(p + 1, q) : std::wstring(p + 1);
        } else {
            const wchar_t* q = wcschr(p, L' ');
            target = q ? std::wstring(p, q) : std::wstring(p);
        }
    }
    const size_t slash = target.find_last_of(L"\\/");
    if (_wcsicmp(slash == std::wstring::npos ? target.c_str() : target.c_str() + slash + 1, L"bms.exe") != 0) {
        RelaunchLog(dir, "refused, the program to start is not bms.exe");
        return 6;
    }
    wchar_t name[96];
    swprintf(name, 96, L"Local\\bms_dlss_relaunch_%lu", pids[0]);
    HANDLE ack = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
    swprintf(name, 96, L"Local\\bms_dlss_relaunch_%lu_cancel", pids[0]);
    HANDLE cancel = OpenEventW(SYNCHRONIZE, FALSE, name);
    HANDLE game = OpenProcess(SYNCHRONIZE, FALSE, pids[0]);
    if (!ack || !cancel || !game || WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0) return 3;  // proxy hru neukonci
    SetEvent(ack);
    HANDLE w2[2] = {game, cancel};
    const DWORD w = WaitForMultipleObjects(2, w2, FALSE, 60000);
    if (w != WAIT_OBJECT_0) {
        if (w == WAIT_TIMEOUT) RelaunchLog(dir, "the game process did not end in 60 s - the game is not started again");
        return 3;
    }
    // Stare helpery (konci s procesem hry): pockat, at se dva helpery neprekryvaji; po 10 s ukoncit
    for (int i = 1; i < 3; ++i) {
        if (!pids[i] || (i == 2 && pids[2] == pids[1])) continue;
        HANDLE h = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pids[i]);
        if (!h) continue;
        wchar_t img[MAX_PATH] = {};
        DWORD n = MAX_PATH;
        const wchar_t* base = QueryFullProcessImageNameW(h, 0, img, &n) ? wcsrchr(img, L'\\') : nullptr;
        if (base && !_wcsicmp(base + 1, L"bms_dlss_helper.exe") && WaitForSingleObject(h, 10000) != WAIT_OBJECT_0) {
            TerminateProcess(h, 4);
            WaitForSingleObject(h, 5000);
        }
        CloseHandle(h);
    }
    Sleep(300);
    wchar_t tick[32];
    swprintf(tick, 32, L"%llu", (unsigned long long)GetTickCount64());
    SetEnvironmentVariableW(L"BMS_DLSS_RELAUNCHED", tick);  // proxy noveho procesu: pojistka proti smycce
    std::wstring cmd = args;
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(target.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        RelaunchLog(dir, "could not start the game again (error %lu): %ls", GetLastError(), args);
        return 4;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR cmdLine, int) {
    wchar_t dir[MAX_PATH];
    GetModuleFileNameW(nullptr, dir, MAX_PATH);
    if (wchar_t* p = wcsrchr(dir, L'\\')) *p = 0;
    if (!wcsncmp(cmdLine, L"relaunch ", 9)) return RelaunchMain(cmdLine + 9, dir);
    SetupDpiAwareness();
    if (wcsstr(cmdLine, L" present")) return PresentMain(wcstoul(cmdLine, nullptr, 10), dir);  // vlastni log
    g_dir = dir;
    g_mainTid = GetCurrentThreadId();
    // Log minuleho spusteni se zachova jako .prev.
    MoveFileExW((g_dir + L"\\bms_dlss_helper.log").c_str(), (g_dir + L"\\bms_dlss_helper.log.prev").c_str(),
                MOVEFILE_REPLACE_EXISTING);
    // Sdileni cteni i zapisu; log zamceny jinym programem -> nahradni bms_dlss_helper.<pid>.log
    g_log = _wfsopen((g_dir + L"\\bms_dlss_helper.log").c_str(), L"w", _SH_DENYNO);
    if (!g_log)
        g_log = _wfsopen((g_dir + L"\\bms_dlss_helper." + std::to_wstring(GetCurrentProcessId()) + L".log").c_str(),
                         L"w", _SH_DENYNO);
    QueryPerformanceFrequency(&g_qpf);
    g_msK = 1000.0 / (double)g_qpf.QuadPart;

    DWORD pid = wcstoul(cmdLine, nullptr, 10);
    g_prevUef = SetUnhandledExceptionFilter(CrashUef);
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        Log("bms_dlss_helper start - bms-dlss %s (rozhrani %d, sestaveno %s %s), %04u-%02u-%02u, hra pid %lu, DPI rezim "
            "procesu: %s", BMSDLSS_VER_STR, BMSD_VERSION, __DATE__, __TIME__, st.wYear, st.wMonth, st.wDay, pid, g_dpiMode);
    }
    LoadConfig();
    CheckVcRuntime();
    SetupNgxCommon();
    wchar_t name[128];
    swprintf(name, 128, L"Local\\bms_dlss_%lu", pid);
    HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    if (!map) return Log("nelze otevrit sdilenou pamet"), 1;
    // Cele mapovani (velikost dava proxy; jina verze muze mit jinou velikost struktury).
    void* view = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    MEMORY_BASIC_INFORMATION mbi = {};
    if (!view || !VirtualQuery(view, &mbi, sizeof mbi) || mbi.RegionSize < sizeof(BmsdShared))
        return Log("sdilenou pamet nelze namapovat (nebo je moc mala)"), 1;
    BmsdShared* sh = (BmsdShared*)view;
    if (sh->magic != BMSD_MAGIC) return Log("sdilena pamet ma spatny format"), 1;
    if (sh->version != BMSD_VERSION) {
        char msg[160];
        snprintf(msg, sizeof msg, "ruzne verze: proxy %u, helper %u - nainstaluj d3d9.dll i helper ze stejneho buildu",
                 sh->version, BMSD_VERSION);
        Log("CHYBA: %s", msg);
        if (sh->version >= 3) {  // od verze 3 je helperMsg na pevnem miste hned za hlavickou
            g_sh = sh;
            SetHelperMsg(msg);
        }
        return 1;
    }
    g_sh = sh;
    g_gamePid = (DWORD)pid;
    g_fgPresenter = sh->fgPresenter != 0;  // prezentace v tomto helperu (Frame Generation); pred InitVulkan
    if (g_fgPresenter) Log("proxy chce prezentaci v helperu (Frame Generation): swapchain, druha fronta, kanal presentu");
    swprintf(name, 128, L"Local\\bms_dlss_%lu_frame", pid);
    HANDLE evFrame = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, name);
    swprintf(name, 128, L"Local\\bms_dlss_%lu_done", pid);
    HANDLE evDone = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, name);
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!evFrame || !evDone || !parent) return Error("nelze otevrit eventy nebo proces hry"), 1;

    if (!InitVulkan()) return 1;
    g_computeOk = InitCompute();
    if (!g_computeOk) DlaaFail("compute shader motion vektoru nejde vytvorit");
    if (!g_dlaaBroken && !InitNgx()) g_ngxUnsupported = true;
    g_sh->helperDlssBroken = g_dlaaBroken ? (g_ngxUnsupported ? 1 : 2) : 0;
    g_sh->helperFsrBroken = g_vcrtMissing ? 1 : 0;
    if (g_vcrtMissing) SetHelperMsg(("FSR nedostupne: " + g_vcrtWhy).c_str());
    if (g_fgPresenter) FgInit(pid);
    MemoryBarrier();
    g_sh->helperReady = 1;

    // Vyssi priorita vlakna: helper se jednou za snimek probudi na kratkou praci (zaznam + odeslani), na kterou
    // v synchronnim rezimu ceka hra a v pipeline GPU. Vetsinu casu spi v cekani na udalost.
    if (!SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST)) Log("SetThreadPriority selhal (%lu)", GetLastError());
    g_evBridge = evFrame;
    g_evDone = evDone;
    HANDLE waits[3] = {evFrame, parent, nullptr};
    for (;;) {
        // S prezentaci v helperu: treti udalost = novy snimek presentu (kanal vznika az pri prvnim Present hry, do
        // te doby se hleda v kratkem intervalu); periodicke probuzeni i kvuli zadosti proxy o konec a statistice.
        if (g_fgPresenter && !g_ps) FgTryAttach();  // i kdyz most bezi bez prestavky (zadne periodicke probuzeni)
        if (g_fgPresenter && !waits[2] && g_fgEvFrame) waits[2] = g_fgEvFrame;
        DWORD w = WaitForMultipleObjects(waits[2] ? 3 : 2, waits, FALSE, g_fgPresenter ? 100 : 5000);
        MsIterScope iter;  // mereni iterace behem tvorby na pozadi (bez cekani na udalost)
        SkipRunIdleCheck();  // konec nahrazovani do logu, i kdyz dalsi snimek mostu neprisel
        if (w == WAIT_OBJECT_0 + 1) {
            Log("hra skoncila, koncim (zpracovano snimku: %llu)", (unsigned long long)g_framesDone);
            break;
        }
        if (g_fgPresenter && w != WAIT_OBJECT_0) {  // snimek presentu nebo periodicke probuzeni
            LARGE_INTEGER t;
            QueryPerformanceCounter(&t);
            FgOnPresentMsg(t.QuadPart);
            // zprava mostu zpracovana uvnitr selhala (pracovni vlakno uvnitr NGX: AsyncExit proces ukonci primo)
            if (g_bridgeFatal) return AsyncExit(1, 2000);
            continue;
        }
        if (w != WAIT_OBJECT_0) continue;
        if (!BridgeMessage()) return AsyncExit(1, 2000);
    }

    // Uklid NGX jen kdyz pracovni vlakno nebezi (je-li jeste uvnitr NGX, AsyncExit proces ukonci bez FgShutdown, ktery
    // uvolnuje DLSS-G, a bez uklidu NGX) a GPU dobehla (jinak by uvolnovani mohlo cekat).
    AsyncExit(0, 3000);
    if (g_fgPresenter) FgShutdown();  // vlakno presentu ukoncit, swapchain a DLSS-G feature uvolnit
    if (g_dev && WaitSlots(2000000000ull)) {
        AsyncDrop("konec");
        DestroySized();
        if (g_ngxParams) NVSDK_NGX_VULKAN_DestroyParameters(g_ngxParams);
        g_ngxParams = nullptr;
        if (g_ngxCaps) NVSDK_NGX_VULKAN_DestroyParameters(g_ngxCaps);
        g_ngxCaps = nullptr;
        if (g_asyncParams) NVSDK_NGX_VULKAN_DestroyParameters(g_asyncParams);
        g_asyncParams = nullptr;
        if (g_ngxInit) NVSDK_NGX_VULKAN_Shutdown1(g_dev);
        Log("NGX ukonceno");
    } else if (g_dev) {
        Log("GPU nedobehla do 2 s, koncim bez uklidu");
    }
    return 0;
}
