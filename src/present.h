// Spike S2 (FG varianta 2): helper prezentuje do okna hry ([present] HelperPresent=1, vychozi 0).
// Pri HelperPresent=0 jsou vsechny funkce bez ucinku (proxy se chova jako bez spiku) - volat je jen pres
// Present_Enabled().
#pragma once
#include <d3d9.h>

// Nacte [present] z ini (DllMain); pri HelperPresent=0 nic nezaloguje.
void Present_LoadConfig(const wchar_t* iniPath);
bool Present_Enabled();

// CreateDevice(Ex): z parametru hry udela parametry pro DXVK (Windowed, skryte okno jako hDeviceWindow i focus,
// D3DCREATE_NOWINDOWCHANGES, bez VSync). Zarizeni, ktere by kreslilo do okna hry (hlavni a pripadne ANGLE), dostane
// vlastni skryte okno. *token predat do Present_AfterCreate.
void Present_PrepareCreate(HWND* focus, DWORD* flags, D3DPRESENT_PARAMETERS* pp, void** token);
void Present_AfterCreate(void* token, HRESULT hr, IDirect3DDevice9* dev);
// Reset(Ex): totez pro Reset (skryte okno dostane novou velikost). Pred/po Resetu hlavniho zarizeni dobehnout kopie.
bool Present_PrepareReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp);  // true = pp upraveno
void Present_BeforeReset(IDirect3DDevice9* dev);
void Present_AfterReset(IDirect3DDevice9* dev, HRESULT hr);
// [present] FgModeSwitch (src/modeswitch.inl): mod prepnul rezim monitoru pro hru na cele obrazovce v jinem rozliseni nez
// plocha. OnDeviceRelease = posledni Release zarizeni hry (hacek jen s prepnutym rezimem), Shutdown = DLL_PROCESS_DETACH,
// CrashRestore = filtr neosetrenych vyjimek (bez logu; true = rezim vracen, *res = vysledek ChangeDisplaySettingsEx).
void Present_OnDeviceRelease(IDirect3DDevice9* dev);
void Present_Shutdown(bool procExit);
unsigned long Present_HelperPid();  // PID beziciho helperu prezentace (0 = nebezi nebo zadny vlastni)
bool Present_CrashRestore(long* res);
// proxy.cpp: hacek Release zarizeni (vtable[2]) - jen kdyz mod rezim monitoru prepina
void Proxy_HookDeviceRelease(IDirect3DDevice9* dev);
// Nejvnejsi Present / PresentEx / SwapChain::Present kazdeho zarizeni: u hlavniho predani snimku helperu (nebo
// zalozni cesta). Vraci hDestWindowOverride, se kterym ma proxy zavolat DXVK. caller = navratova adresa (log, kudy
// vola Steam overlay), ourHook = nas hook Present (kontrola vtable[17]).
HWND Present_OnPresent(IDirect3DDevice9* dev, IDirect3DSwapChain9* sc, HWND override, bool isMain, void* caller,
                       void* ourHook);
// Po nejvnejsim Present (mereni doby o_Present na CPU hry - tam spi omezovac FPS ovladace; pri generovani snimku
// tu spi limiter skutecnych snimku na TargetFps / 2)
void Present_AfterPresent(IDirect3DDevice9* dev, bool isMain);

// ---- Frame Generation (od BMSD_VERSION 12; [fg] Mode != 0 pri startu hry = prezentuje hlavni helper) ----
// Rezimy jsou BMSD_FG_* z bmsd_shared.h (0 vyp, 1 DLSS-G, 2 FSR 2x, 3 FSR adaptivni, 4 DLSS-G adaptivni), stavy BMSD_FGS_*.
// Pozadovany rezim (ini pri startu, pak menu). SetMode: plati za behu (vyp <-> FG zapne / zastavi presenter pri
// nejblizsim Present, [fg] LiveSwitch); jen kdyz zarizeni hry neni presmerovane, plati po restartu hry.
int Present_FgGetMode();
void Present_FgSetMode(int mode);
void Tl_Add(char t, uint64_t id, uint64_t a, uint64_t b);  // ladici casova osa GPU (abplan.inl)
// Prepinani FG je zive: cesta presenteru v hlavnim helperu existuje (zarizeni presmerovane) a neni v zaloze.
bool Present_FgPresenterActive();
bool Present_FgRetryable();  // zaloha z casoveho limitu startu: vyp / zap FG = novy pokus
// Frame Generation presla za behu do zalohy (jednou true, pak false): proxy ukaze OSD
int Present_TakeFallbackNote();  // 0 = nic, 1 = FG selhala, 2 = jen casovy limit startu (jde znovu)
const wchar_t* Present_BlindText();  // slepy test plynulosti: radek na obrazovku, prazdny = nic
int Present_TakeFgSubstNote();   // 0 = nic, jinak 1 + nahradni rezim za nedostupny DLSS-G adaptivni (jednou)
// Bezpecny start: pred Present_LoadConfig - duvod (minule spusteni skoncilo chybou), "" = ne. SafeStartHit = FG
// pro tento start vypnuta
void Present_SetSafeStart(const char* why);
void Present_SetReShadeChain(bool on);  // proxy nactena z ReShade D3D9 (pred Present_LoadConfig)
bool Present_SafeStartHit();
// Rezim jde nabidnout: DLSS-G, FSR 2x a FSR adaptivni ano, dokud helper nerekne opak (fgAvailValid / fgAvailMask).
bool Present_FgModeAvailable(int mode);
// Otevrene menu modu: FG pozastavit (jen s [fg] PauseInMenu=1). Volat kazdy snimek.
void Present_FgSetPause(bool menuOpen);
// [fg] PauseInMenu (menu: Pozastavit v menu), vychozi vypnuto
bool Present_FgGetPauseInMenu();
void Present_FgSetPauseInMenu(bool on);
// Strop / cil vystupu [fg] TargetFps (0 = auto z obnovovaci frekvence monitoru f - f^2/3600, jako Reflex: 165 -> 157,4);
// hra pri generovani N x bezi na 1/N (minus rezerva LimiterMargin).
static const int kFgTargetMax = 9999;  // nejvyssi rucni cil (jen mez zapisu, zadny strop zobrazeni)
int Present_FgGetTargetFps();
void Present_FgSetTargetFps(int fps);
// Nasobek FG 2 / 3 / 4 ([fg] Multiplier): pozadovany (helper ho omezi podle generatoru a GPU). MultMax(mode) =
// nejvyssi nasobek rezimu (FSR 2x: 2; DLSS-G: podle helperu - NGX MultiFrameCountMax + 1, dokud nevi 4).
// MultKnown = helper uz nasobek DLSS-G na tomto GPU nahlasil.
int Present_FgGetMult();
void Present_FgSetMult(int mult);
int Present_FgMultMax(int mode);
bool Present_FgMultAuto();          // [fg] Multiplier=auto (Present_FgGetMult pak vraci 0)
void Present_FgSetMultEff(int mult);  // zvoleny nasobek bez zmeny rezimu auto
bool Present_FgMultKnown();
// Adaptivni FSR ([fg] Mode=fsradaptive): strop skutecnych FPS ([fg] RealCap, 0 = vyp; limiter v proxy), hranice
// "doplnovat pod X FPS" pro pacing A ([fg] FillBelow, 0 = auto 90 % cile) a pacing ([fg] Pacing 0 = A pevny rytmus,
// 1 = B skutecne + generovane do mezer). Meni se za behu (helper bere od dalsiho snimku).
int Present_FgGetRealCap();
void Present_FgSetRealCap(int fps);
int Present_FgGetFillBelow();
void Present_FgSetFillBelow(int fps);
// Ukazatel FPS ([menu] FpsCounter): Tick kazdy Present hlavniho zarizeni (pred kreslenim prekryvu), Get = posledni
// hodnoty (okno ~0.5 s): real = skutecne zobrazene snimky / s, total = vsechny zobrazene (s FG vcetne generovanych),
// split = v okne byly generovane snimky. false = zatim nic.
void Present_FpsTick();
bool Present_FpsGet(float* real, float* total, bool* split);
// Diagnosticky prekryv ([menu] DiagOverlay, v103g): Tick kazdy Present hlavniho zarizeni (jen se zapnutym prekryvem),
// Get = posledni ~1 s: FPS hry, obrazy na monitoru (presenter FG v procesu hry, bez nej Present DXVK), preskocene obrazy
// presenteru a intervaly obrazu na monitoru (nejnovejsi posledni). false = zatim nic.
struct PresentDiag {
    float gameFps, monFps;  // Present hry za s; obrazy na monitoru za s (vcetne generovanych)
    bool presenter;         // monitor = presenter FG v procesu hry (false = Present DXVK)
    int skipped, shown;     // presenter: preskoceno / zobrazeno za ~1 s (-1 = nevi se)
    float ivMed, ivSd;      // interval obrazu na monitoru za ~1 s: median a smerodatna odchylka (ms)
    int ivShort, ivLong;    // za ~1 s: intervaly < 0,75 x a > 1,33 x median (jednotlive kratke / dlouhe = viditelne skubnuti)
    int n;                  // platnych intervalu v iv
    float iv[200];          // intervaly za posledni ~2 s (ms), nejnovejsi posledni
};
void Present_DiagTick(bool on);  // on = prekryv zapnuty (jinak jen vypne sber)
bool Present_DiagGet(PresentDiag* o);
// Limiter FG v poslednich 64 snimcich spal aspon v 8: strop drzi mod, regulator latence (latency.inl) ma jen merit.
bool Present_FgLimiting();
// v103g ([debug] PrefBpReg): cekani zpetneho tlaku v tomto Present (ms, 0 = bez nej) - regulator latence ho pocita jako
// cekani na GPU, takze spi pred dalsim snimkem (pred odberem vstupu) misto aby hotovy snimek cekal pred predanim
double Present_BpWaitMs();
// Konec Present hry na vlakne renderu (po vsech spancich proxy): hlavni vlakno hry muze pokracovat (src/gamethreads.inl).
void Present_FrameReleased();
// Stav pro menu (stavovy radek) a log. Retezce jsou ASCII (cesky bez diakritiky, jako log); plati do dalsiho volani.
struct PresentFgInfo {
    int requested;               // pozadovany rezim (BMSD_FG_*)
    bool presenter;              // cesta presenteru v hlavnim helperu existuje (FG jde zapnout za behu)
    bool fallback;               // presenter spadl do zalohy (DXVK prezentuje primo; FG az po restartu hry)
    const char* fallbackReason;  // duvod zalohy
    bool helperReady;            // helper se k prezentacnimu kanalu pripojil
    bool menuPause;              // FG je pozastavene kvuli otevrenemu menu modu ([fg] PauseInMenu)
    int state;                   // BMSD_FGS_* od helperu (0, kdyz presenter nebezi)
    int activeMode;              // rezim, ktery helper prave generuje (BMSD_FG_*), 0 = zadny
    int activeMult;              // nasobek, se kterym helper generuje (2..4), 0 = nic
    const char* msg;             // duvod stavu pozastaveno / nedostupne / selhalo ("" = nic)
    unsigned targetFps;          // strop vystupu (0 = zatim neznamy)
    float realFps, outFps;       // skutecne / zobrazene snimky za sekundu (statistika helperu, 0 = zatim nic)
    float evalMs;                // GPU cas generatoru na snimek
    bool genShare;               // v poslednim intervalu statistiky helper opravdu generoval (>= 80 % snimku)
    const char* name;            // nazev a verze generatoru od helperu ("DLSS-G 310.9.16", "FSR FG 3.1.6"; "" = zadny)
    // Posledni interval statistiky, ve kterem pozadovany rezim generoval (menu je pri otevreni pozastavi): 0 = zatim nic
    float lastRealFps, lastOutFps, lastEvalMs;
    int refreshHz;               // obnovovaci frekvence monitoru okna hry (0 = nezjistena)
    float adaptTarget;           // adaptivni FSR: cil vystupu (FPS, po rezerve) a hranice doplnovani A (auto 90 %)
    float adaptFill;
    bool adaptEngaged;           // adaptivni FSR prave generuje (jinak jen skutecne snimky: nad cilem / mrtva zona)
};
void Present_FgInfo(PresentFgInfo* out);

// ---- Kdy adaptivni rezim generuje ([fg] Preference, v103e, src/fgpref.inl) ----
enum {
    PREF_ALWAYS = 0,  // vzdy doplnit do cile (chovani do v103d: dolni / horni hranice FillBelow)
    PREF_RESP = 1,    // prednost odezve: generovat jen pod 70 FPS hry, zisk aspon 40 %
    PREF_BAL = 2,     // vyvazene (vychozi): pod 100 FPS, zisk aspon 25 %
    PREF_SMOOTH = 3,  // plynulost: pod 130 FPS, zisk aspon 15 %
    PREF_CUSTOM = 4,  // vlastni: pod PreferenceFps, zisk aspon 25 %
    PREF_STEADY = 5,  // jen ini, pokus: stale FPS pro monitory se strobovanim (105 / 125, bez zisku, jen DLSS-G adaptivni)
    PREF_COUNT
};
// Duvod pro menu: BMSD_PFW_* (bmsd_shared.h) a navic tyto (preference nerozhoduje)
enum { PFI_ALWAYS = 16, PFI_NOEST = 17, PFI_WAIT = 18, PFI_OFF = 19 };
struct PresentFgPref {
    int pref;         // PREF_* (z ini / menu)
    int prof;         // profil, ktery opravdu plati (steady mimo DLSS-G adaptivni -> vyvazene)
    int why;          // BMSD_PFW_* nebo PFI_*
    bool gen;         // helper prave generuje
    float base;       // FPS hry bez generovani (zmereno, nebo odhad pri generovani; 0 = nezname)
    float nOn, nOff;  // prah zapnuti / vypnuti (FPS hry)
    float gain;       // zisk zobrazenych FPS v % (predpoved bez generovani, namereno pri generovani)
    float gainMin;    // nejmensi zisk profilu v % (< 0 = profil zisk nepouziva)
    float target;     // cil vystupu
    bool rough;       // v103f (S10): base pri generovani je hruby odhad (omezeno GPU, < 2 vzorky kG -> spis nizko)
};
void Present_FgPrefInfo(PresentFgPref* out);
int Present_FgGetPref();
void Present_FgSetPref(int pref);
int Present_FgGetPrefPct();  // v103f2: vlastni prah v % cile
void Present_FgSetPrefPct(int pct);

// ---- HUD-less vstup FG (K5, BMSD_PRESENT_VERSION 3, [fg] HudLess=1) ----
// Vlastni RT velikosti a formatu backbufferu, do ktereho proxy v bode "konec post-processingu, pred HUD" zkopiruje
// barvu sceny (StretchRect). nullptr = HUD-less ted netreba / nejde (FG negeneruje, menu, zaloha, [fg] HudLess=0).
IDirect3DSurface9* Present_HudlessTarget(IDirect3DDevice9* d);
// Z OnFrameEnd proxy pred kreslenim menu: valid = RT obsahuje HUD-less prave konciciho snimku (snaps = pocet kopii
// do RT v tomto snimku, statistika). Predava se se snimkem v nejblizsim PostFrame.
void Present_HudlessFrame(bool valid, unsigned snaps);
// ReShade D3D9 v retezu a [fg] HudLessReShade >= 2: proxy sklada obraz bez HUD s efekty ReShade (src/reshade.inl)
bool Present_HudlessRsCompose();
bool Present_SameVkFormat(IDirect3DSurface9* a, IDirect3DSurface9* b);  // stejny format Vulkan obou povrchu (DXVK)
void Present_NoteScene();  // konec sceny v tomto snimku ([fg] PresentStartSkip)

// Hned po nacteni d3d9_dxvk.dll: [present] DxvkFse (vychozi 1) - swapchain DXVK bez zakazu celoobrazovkoveho flipu
// (VkSurfaceFullScreenExclusiveInfoEXT DISALLOWED -> DEFAULT), jinak FG vypnuta jde jen pres kompozici DWM.
void Present_HookDxvkVulkan(HMODULE dxvk, const wchar_t* iniPath);
bool Present_OverlayOpen();  // Steam overlay otevreny ([fg] OverlayFallback=1): klavesy patri jemu (menu.inl)
// proxy (menu.inl): kumulativni otaceni kamery, snimky s kamerou, pohyb mysi (raw input vlakna hry), hacek zprav
// nainstalovan, aktivace hry podle WM_ACTIVATEAPP (1 / 0 / -1 = zatim zadna) - samokontrola "mys neotaci kamerou"
void Proxy_CamInputTotals(double* turnDeg, unsigned* camFrames, uint64_t* mouseDist, bool* hooked, int* appActive);
