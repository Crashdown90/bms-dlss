// bms-dlss: texty menu (cestina / anglictina). Soubor je v UTF-8 (build.ps1 preklada proxy s /utf-8); vklada ho
// src\menu.inl. Jeden zaznam = jeden text: X(identifikator, cesky, anglicky). Znaky mimo ASCII a ceskou abecedu, ktere
// se tu objevi, si generator atlasu pisma (OvAtlasBuild) vezme sam z teto tabulky. Log zustava ASCII cesky.
// Napoveda (S_HELP_*) ma nejvys 3 radky pri sirce panelu ~38 znaku velikosti pisma (delsi se zkrati "…"), vcetne
// poznamky ke stavu. Napoveda rika: co polozka dela, co znamenaji hodnoty, co je vychozi / doporucene a jaky to ma dopad.
// Text volby (Choice::txt) nejvys 23 znaku. Klavesu Enter = vychozi u ciselnych polozek ukazuje radek klaves dole.
#define MENU_STRINGS(X)                                                                                              \
    X(S_NONE, L"", L"")                                                                                              \
    /* hlavicka, stranky, klavesy */                                                                                 \
    X(S_TITLE, L"Nastavení", L"Settings")                                                                            \
    X(S_PAGE_COMMON, L"Běžné", L"Common")                                                                            \
    X(S_PAGE_ADV, L"Pokročilé", L"Advanced")                                                                         \
    X(S_HINT_CLOSE, L"zavřít", L"close")                                                                             \
    X(S_HINT_SELECT, L"výběr", L"select")                                                                            \
    X(S_HINT_VALUE, L"hodnota", L"value")                                                                            \
    X(S_HINT_APPLY, L"přepnout", L"cycle")                                                                           \
    X(S_HINT_DEFAULT, L"výchozí", L"default")                                                                        \
    X(S_HINT_PAGE, L"stránka", L"page")                                                                              \
    /* stavove radky */                                                                                              \
    X(S_ST_DLSS_OFF, L"DLSS / FSR vypnuto", L"DLSS / FSR off")                                                       \
    X(S_ST_DLSS_WAIT, L"Upscaler se spouští", L"Upscaler is starting")                                               \
    X(S_ST_DEBUG, L"ladicí režim helperu", L"helper debug mode")                                                     \
    X(S_ST_PRESET, L"preset", L"preset")                                                                             \
    X(S_ST_DEFAULT, L"výchozí", L"default")                                                                          \
    X(S_ST_DEFAULT_K, L"výchozí (K)", L"default (K)")                                                                \
    X(S_ST_OUTPUT, L"výstup", L"output")                                                                             \
    X(S_ST_RENDER, L"render", L"render")                                                                             \
    X(S_ST_ECO, L"úsporný režim (exp.)", L"power saving (exp.)")                                                     \
    X(S_ST_RUNNING, L"Upscaler běží", L"Upscaler running")                                                           \
    X(S_ST_IDLE, L"Upscaler neběží – důvod v bms_dlss_helper.log", L"Upscaler is not running – reason in bms_dlss_helper.log") \
    X(S_ST_SAVE_FAIL, L"Uložení do bms_dlss.ini selhalo:", L"Saving bms_dlss.ini failed:")                           \
    X(S_ST_NATIVE, L"nativní", L"native")                                                                            \
    X(S_ST_OTHER, L"jiný", L"custom")                                                                                \
    /* sekce */                                                                                                      \
    X(S_SEC_IMAGE, L"Obraz", L"Image")                                                                               \
    X(S_SEC_ECO, L"Úsporný režim (F4, experimentální)", L"Power saving (F4, experimental)")                          \
    X(S_SEC_FG, L"Frame Generation", L"Frame Generation")                                                            \
    X(S_SEC_FG_ADAPT, L"Adaptivní Frame Generation", L"Adaptive Frame Generation")                                    \
    X(S_SEC_PERF, L"Výkon", L"Performance")                                                                          \
    X(S_SEC_LATENCY, L"Odezva", L"Latency")                                                                          \
    X(S_SEC_DLSS, L"Upscaler – technické", L"Upscaler – technical")                                                  \
    X(S_SEC_DIAG, L"Diagnostika", L"Diagnostics")                                                                    \
    X(S_SEC_DEBUG, L"Ladění (neukládá se)", L"Debugging (not saved)")                                                \
    X(S_SEC_MENU, L"Menu", L"Menu")                                                                                  \
    X(S_SEC_KEYS, L"Klávesy", L"Keys")                                                                               \
    /* polozky */                                                                                                    \
    X(S_IT_ENABLED, L"Zapnuto (Alt+F8)", L"Enabled (Alt+F8)")                                                        \
    X(S_IT_UPSCALER, L"Upscaler", L"Upscaler")                                                                       \
    X(S_IT_OUTSCALE, L"Výstup (supersampling)", L"Output (supersampling)")                                           \
    X(S_IT_PRESET, L"Preset DLSS", L"DLSS preset")                                                                   \
    X(S_IT_SHARP, L"Ostrost", L"Sharpening")                                                                         \
    X(S_IT_DOWN, L"Filtr zmenšení", L"Downscale filter")                                                             \
    X(S_IT_MIPBIAS, L"Ostrost textur (mip bias)", L"Texture sharpness (mip bias)")                                   \
    X(S_IT_MIPBIAS_B, L"Ostrost textur (úsporný)", L"Texture sharpness (power saving)")                              \
    X(S_IT_OBJMV, L"Pohybové vektory objektů", L"Object motion vectors")                                             \
    X(S_IT_ECO, L"Rozlišení renderu", L"Render resolution")                                                          \
    X(S_IT_LIGHTSB, L"Opravy efektů", L"Effect fixes")                                                               \
    X(S_IT_FG_MODE, L"Režim", L"Mode")                                                                               \
    X(S_IT_FG_MULT, L"Násobek", L"Multiplier")                                                                       \
    X(S_IT_FG_TARGET, L"Strop zobrazených FPS", L"Displayed FPS cap")                                                \
    X(S_IT_FG_TARGET_AD, L"Cíl zobrazených FPS", L"Displayed FPS target")                                            \
    X(S_IT_FG_REALCAP, L"Strop skutečných FPS", L"Real FPS cap")                                                     \
    X(S_IT_FG_FILL, L"Vždy: generovat pod", L"Always: generate below")                                               \
    X(S_IT_FG_MENUPAUSE, L"Pozastavit v menu", L"Pause in menu")                                                     \
    X(S_HELP_FG_MENUPAUSE, L"Zapnuto: při otevřeném menu modu se negeneruje (menu bez deformací). Vypnuto (výchozí): " \
                           L"změny Frame Generation a čísla v řádku Stav jsou vidět hned.",                          \
      L"On: no frame generation while this menu is open (no artifacts on the menu). Off (default): Frame Generation " \
      L"changes and the Status numbers show immediately.")                                                           \
    X(S_IT_FG_STATE, L"Stav", L"Status")                                                                             \
    X(S_IT_FG_PREF, L"Kdy generovat", L"When to generate")                                                           \
    X(S_IT_FG_PREFFPS, L"Vlastní: generovat pod", L"Custom: generate below")                                         \
    X(S_IT_FG_PREFSTATE, L"Rozhodnutí", L"Decision")                                                                 \
    X(S_IT_LATENCY, L"Snížení odezvy", L"Latency reduction")                                                         \
    X(S_IT_SAMPLESYNC, L"Synchronizace vstupu s FG", L"Input sync with FG")                                          \
    X(S_IT_DPIAWARE, L"Správné měřítko při DLDSR", L"Correct scaling with DLDSR")                                    \
    X(S_IT_FPSCOUNTER, L"Ukazatel FPS", L"FPS counter")                                                              \
    X(S_IT_OVERLAYVER, L"Zobrazit verze", L"Show versions")                                                          \
    X(S_OV_FG_OFF, L"FG vyp", L"FG off")                                                                             \
    X(S_OV_PAUSED, L"pauza", L"paused")                                                                              \
    X(S_IT_DIAG, L"Diagnostika plynulosti", L"Smoothness diagnostics")                                               \
    X(S_IT_DG_GAME, L"  Hra", L"  Game")                                                                             \
    X(S_IT_DG_MON, L"  Monitor", L"  Monitor")                                                                       \
    X(S_IT_DG_SKIP, L"  Přeskočeno", L"  Skipped")                                                                   \
    X(S_IT_DG_FG, L"  FG", L"  FG")                                                                                  \
    X(S_IT_DG_GRAPH, L"  Graf", L"  Graph")                                                                          \
    X(S_DG_GAME_TXT, L"FPS vykreslené hrou", L"FPS rendered by the game")                                            \
    X(S_DG_MON_TXT, L"snímky/s na monitoru, i generované", L"frames/s on the monitor, incl. generated")              \
    X(S_DG_SKIP_TXT, L"hotové snímky, které monitor nedostal (~1 s)", L"finished frames the monitor never got (~1 s)") \
    X(S_DG_FG_TXT, L"generuje N× / jen skutečné a proč", L"generating N× / real frames only, and why")                \
    X(S_DG_GRAPH_TXT, L"mezery mezi snímky na monitoru; plynulé = rovná čára",                                       \
      L"gaps between frames on the monitor; smooth = flat line")                                                     \
    X(S_IT_DG_OUT, L"  Krátké / dlouhé", L"  Short / long")                                                          \
    X(S_DG_OUT_TXT, L"mezery < 0,75× / > 1,33× běžné za ~1 s (ideál 0)",                                            \
      L"gaps < 0.75× / > 1.33× the typical, last ~1 s (ideal 0)")                                                    \
    X(S_DG_L1, L"Hra %ls · Monitor %ls FPS", L"Game %ls · Monitor %ls FPS")                                          \
    X(S_DG_DXVK, L"Hra %ls · Monitor %ls FPS (bez FG: snímky od hry)", L"Game %ls · Monitor %ls FPS (no FG: frames from the game)") \
    X(S_DG_L2, L"Přeskočeno %d / s (%ls %%)", L"Skipped %d / s (%ls%%)")                                             \
    X(S_DG_L2NA, L"Přeskočeno: měří se jen s FG", L"Skipped: measured with FG only")                                 \
    X(S_DG_IV, L"Mezera %ls ms · kolísání %ls · krátké %d / dlouhé %d", L"Gap %ls ms · variation %ls · short %d / long %d") \
    X(S_IT_INPUT, L"Vstup DLSS", L"DLSS input")                                                                      \
    X(S_IT_DEPTH, L"Hloubka pro DLSS", L"Depth for DLSS")                                                            \
    X(S_IT_PHASES, L"Fáze jitteru", L"Jitter phases")                                                                \
    X(S_IT_PIPELINE, L"Synchronizace helperu", L"Helper sync")                                                       \
    X(S_IT_JSIGN, L"Znaménko jitteru", L"Jitter sign")                                                               \
    X(S_IT_JITTER, L"Jitter bez DLSS", L"Jitter without DLSS")                                                       \
    X(S_IT_BRIDGE, L"Režim helperu", L"Helper mode")                                                                 \
    X(S_IT_CAPTURE, L"Záchyt snímků", L"Frame capture")                                                              \
    X(S_IT_RESETADV, L"Vše na výchozí (doporučené)", L"All to defaults (recommended)")                               \
    X(S_IT_REPORT, L"Uložit hlášení chyby", L"Save a bug report")                                                    \
    X(S_IT_LANG, L"Jazyk", L"Language")                                                                              \
    X(S_IT_OSD, L"Hlášky u kláves", L"Key change messages")                                                          \
    X(S_IT_SCALE, L"Velikost textu", L"Text size")                                                                   \
    X(S_IT_MENUPOS, L"Poloha menu", L"Menu position")                                                                \
    X(S_POS_CENTER, L"uprostřed", L"center")                                                                         \
    X(S_POS_LEFT, L"vlevo", L"left")                                                                                 \
    X(S_POS_RIGHT, L"vpravo", L"right")                                                                              \
    X(S_POS_TL, L"vlevo nahoře", L"top left")                                                                        \
    X(S_POS_TR, L"vpravo nahoře", L"top right")                                                                      \
    X(S_IT_TESTKEYS, L"Zkratky pro testování", L"Testing shortcuts")                                                 \
    /* hodnoty */                                                                                                    \
    X(S_ON, L"zapnuto", L"on")                                                                                       \
    X(S_OFF, L"vypnuto", L"off")                                                                                     \
    X(S_AUTO, L"auto", L"auto")                                                                                      \
    X(S_UPS_AUTO, L"Auto", L"Auto")                                                                                  \
    X(S_UPS_AUTO_REC, L"Auto (doporučeno)", L"Auto (recommended)")                                                   \
    X(S_REC, L"doporučeno", L"recommended")                                                                          \
    X(S_UPS_DLSS, L"DLSS", L"DLSS")                                                                                  \
    X(S_UPS_FSR, L"FSR", L"FSR")                                                                                     \
    X(S_UPS_XESS, L"XeSS", L"XeSS")                                                                                  \
    X(S_FG_DLSSG, L"DLSS-G", L"DLSS-G")                                                                              \
    X(S_FG_FSR2X, L"FSR", L"FSR")                                                                                    \
    X(S_FG_FSRADAPT, L"FSR adaptivní", L"FSR adaptive")                                                              \
    X(S_FG_DLSSGADAPT, L"DLSS-G adaptivní", L"DLSS-G adaptive")                                                      \
    X(S_FGS_ACTIVE, L"běží", L"running")                                                                             \
    X(S_FGS_STARTING, L"spouští se", L"starting")                                                                    \
    X(S_FGS_PAUSED, L"pozastaveno", L"paused")                                                                       \
    X(S_FGS_PAUSED_MENU, L"pozastaveno (menu)", L"paused (menu)")                                                    \
    X(S_FGS_UNAVAIL, L"nedostupné", L"unavailable")                                                                  \
    X(S_FGS_FAILED, L"chyba – vypnuto do restartu hry", L"error – off until the game restarts")                      \
    X(S_FGS_RESTART, L"zapne se po restartu hry", L"starts after a game restart")                                    \
    X(S_FGS_FALLBACK, L"neběží – obraz bez FG", L"not running – image without FG")                                   \
    X(S_PREF_RESP, L"Přednost odezvě", L"Responsiveness")                                                            \
    X(S_PREF_BAL, L"Auto (doporučeno)", L"Auto (recommended)")                                                       \
    X(S_PREF_SMOOTH, L"Plynulost", L"Smoothness")                                                                    \
    X(S_PREF_ALWAYS, L"Vždy", L"Always")                                                                             \
    X(S_PREF_CUSTOM, L"Vlastní", L"Custom")                                                                          \
    X(S_PREF_STEADY, L"Stálé FPS (ini, pokus)", L"Steady FPS (ini, test)")                                           \
    X(S_PFS_GEN, L"generuje", L"generating")                                                                         \
    X(S_PFS_REAL, L"jen skutečné", L"real frames only")                                                              \
    X(S_PFR_GEN, L"hra %ls FPS pod %ls, zisk +%ls %%", L"game %ls FPS below %ls, gain +%ls%%")                       \
    X(S_PFR_ABOVE, L"hra %ls FPS nad prahem %ls", L"game %ls FPS above threshold %ls")                               \
    X(S_PFR_GAIN, L"zisk jen +%ls %% (potřeba +%ls %%)", L"gain only +%ls%% (needs +%ls%%)")                         \
    X(S_PFR_TARGET, L"hra stíhá cíl sama (%ls FPS)", L"game meets the target (%ls FPS)")                             \
    X(S_PFR_HOLD, L"hra %ls FPS mezi prahy %ls–%ls: beze změny", L"game %ls FPS between thresholds %ls–%ls: unchanged") \
    X(S_PFR_ROUGH, L"hra bez FG ≥ %ls FPS (hrubý odhad), práh %ls", L"game without FG ≥ %ls FPS (rough estimate), threshold %ls") \
    X(S_PFR_GUARD, L"pauza / menu: beze změny", L"pause / menu: unchanged")                                          \
    X(S_PFR_USELESS, L"generování nepřidalo snímky, zkusí znovu později", L"generating added no frames, will retry later") \
    X(S_PFR_BLOCK, L"odhad se nepotvrdil, chvíli generuje dál", L"estimate did not hold, keeps generating for now")  \
    X(S_PFR_ALWAYS, L"Vždy: doplňuje do cíle", L"Always: fills up to the target")                                    \
    X(S_PFR_NOEST, L"FPS hry nejde změřit – jako Vždy", L"game FPS cannot be measured – acts as Always")              \
    X(S_PFR_WAIT, L"měří se…", L"measuring…")                                                                        \
    X(S_LAT_ADAPTIVE, L"zapnuto (doporučeno)", L"on (recommended)")                                                  \
    X(S_LAT_MEASURE, L"jen měření (log)", L"measure only (log)")                                                     \
    X(S_SS_EXP, L"pokus", L"experiment")                                                                             \
    X(S_IN_HDR, L"lineární HDR", L"linear HDR")                                                                      \
    X(S_IN_HDRAE, L"HDR + auto expozice", L"HDR + auto exposure")                                                    \
    X(S_IN_ITM, L"HDR + inverzní TM", L"HDR + inverse TM")                                                           \
    X(S_DEPTH_RAW, L"původní", L"original")                                                                          \
    X(S_DEPTH_CONST, L"konstantní (test)", L"constant (test)")                                                       \
    X(S_PH_AUTO, L"auto (8·S²)", L"auto (8·S²)")                                                                     \
    X(S_PIPE_SYNC, L"synchronní", L"synchronous")                                                                    \
    X(S_MIPB_0, L"log2(r) + bias", L"log2(r) + bias")                                                                \
    X(S_MIPB_1, L"jako DLAA", L"as DLAA")                                                                            \
    X(S_BR_COPY, L"kopie", L"copy")                                                                                  \
    X(S_BR_MIRROR, L"zrcadlení", L"mirror")                                                                          \
    X(S_BR_MVDEBUG, L"ladění MV", L"MV debug")                                                                       \
    X(S_LANG_CS, L"čeština", L"čeština")                                                                             \
    X(S_LANG_EN, L"English", L"English")                                                                             \
    X(S_ACT_RUN, L"spustit", L"start")                                                                               \
    /* proc polozka neplati (sede) */                                                                                \
    X(S_WHY_SOON, L"připravuje se", L"coming later")                                                                 \
    X(S_WHY_ECO, L"V úsporném režimu (F4) se nepoužívá.", L"Not used in power saving mode (F4).")                    \
    X(S_WHY_S1, L"Jen při výstupu nad 1×.", L"Only with output above 1×.")                                           \
    X(S_WHY_DLAA, L"Jen když DLSS běží.", L"Only while DLSS is running.")                                            \
    X(S_WHY_FORCED, L"Když DLSS běží, je jitter vždy zapnutý.", L"Always on while DLSS is running.")                  \
    X(S_WHY_CAPBUSY, L"Záchyt právě běží.", L"A capture is in progress.")                                            \
    /* poznamky k napovede */                                                                                        \
    X(S_NOTE_RESTART, L"Zapnutí platí po restartu hry.", L"Turning it on takes effect after a game restart.")         \
    X(S_NOTE_RESTART_ANY, L"Změněno – platí po restartu hry.", L"Changed – takes effect after a game restart.")       \
    X(S_NOTE_DLSS_RTX, L"DLSS: jen NVIDIA RTX.", L"DLSS: NVIDIA RTX only.")                                          \
    X(S_NOTE_DLSS_BROKEN, L"DLSS se nepodařilo spustit (viz bms_dlss_helper.log).",                                 \
      L"DLSS could not be started (see bms_dlss_helper.log).")                                                       \
    X(S_NOTE_FSR_VCRT, L"FSR nedostupné: chybí Microsoft Visual C++ Redistributable x64 – nainstaluj ho.",          \
      L"FSR unavailable: Microsoft Visual C++ Redistributable x64 is missing – install it.")                         \
    X(S_NOTE_GPU_IGPU, L"Hra běží na integrované grafice – v Nastavení Windows → Grafika nastav bms.exe na Vysoký výkon.", \
      L"The game runs on the integrated GPU – in Windows Settings → Graphics set bms.exe to High performance.")      \
    X(S_NOTE_GPU_NODLSS, L"Hra běží na grafice bez DLSS – v Nastavení Windows → Grafika nastav bms.exe na Vysoký výkon.", \
      L"The game runs on a GPU without DLSS – in Windows Settings → Graphics set bms.exe to High performance.")     \
    X(S_NOTE_NOSAVE, L"Neukládá se.", L"Not saved.")                                                                 \
    X(S_NOTE_FG_MULT_FSR, L"FSR tu umí jen 2× (generátor pro 3×–6× se nepodařilo spustit).",                        \
      L"FSR does 2× only here (the 3×–6× generator could not be started).")                                          \
    X(S_NOTE_FG_MULT_FSR5, L"FSR 3×–6× používá generátor modu; velmi rychlé efekty se mohou zdvojit.",              \
      L"FSR 3×–6× uses the mod's own generator; very fast effects may appear doubled.")                              \
    X(S_NOTE_FG_DGADAPT_GPU, L"DLSS-G adaptivní jen na RTX 50 (DLSS-G nad 2×); na této kartě použij FSR adaptivní.", \
      L"DLSS-G adaptive needs RTX 50 (DLSS-G above 2×); on this GPU use FSR adaptive.")                              \
    X(S_NOTE_FG_ADAPT_IDLE, L"Hra teď stíhá cíl – jen skutečné snímky.", L"The game meets the target – real frames only.") \
    X(S_NOTE_FG_ADAPT_REAL, L"Teď jen skutečné snímky – proč, ukazuje Pokročilé → Rozhodnutí.",                       \
      L"Real frames only right now – Advanced → Decision shows why.")                                                \
    X(S_NOTE_FG_MULT_RTX50, L"DLSS-G 3×–6× jen na RTX 50 (tato karta 2×); režim FSR umí až 6×.",                    \
      L"DLSS-G 3×–6× needs RTX 50 (this GPU: 2×); FSR mode does up to 6×.")                                          \
    X(S_NOTE_FG_MULT_AUTO2, L"Auto: tato karta umí jen 2×, Auto zůstane na 2×.", L"Auto: this GPU does 2× only, Auto stays at 2×.") \
    X(S_NOTE_FG_MULT_MAX3, L"4× a víc: tato karta umí nejvýš 3×.", L"4× and up: this GPU does at most 3×.")          \
    X(S_NOTE_FG_MULT_MAX4, L"5× a 6×: tato karta umí nejvýš 4×.", L"5× and 6×: this GPU does at most 4×.")           \
    X(S_NOTE_FG_MULT_AUTO, L"Auto: 2×–4× podle výkonu GPU; zvýší se, jen když GPU nestíhá.",                         \
      L"Auto: 2×–4× by GPU headroom; goes up only when the GPU cannot keep up.")                                     \
    X(S_LEGACY_KEY, L"Klávesa:", L"Key:")                                                                            \
    X(S_NOHOOK, L"Bez háčku klávesnice: I/K výběr, J/L hodnota, O použít, Alt+N zavřít (klávesy dostane i hra).",    \
      L"No keyboard hook: I/K select, J/L value, O apply, Alt+N close (the game receives the keys too).")            \
    /* napoveda k polozkam (nejvys 3 radky dole) */                                                                  \
    X(S_HELP_ENABLED, L"Totéž co Alt+F8: zapne nebo vypne DLSS / FSR, např. pro porovnání s původním obrazem hry.",  \
      L"Same as Alt+F8: turns DLSS / FSR on or off, e.g. to compare with the game's own image.")                     \
    X(S_HELP_UPSCALER, L"Čím se obraz vyhlazuje a dopočítává: NVIDIA DLSS nebo AMD FSR. Auto (výchozí) = DLSS na "  \
                       L"kartách NVIDIA RTX, jinak FSR. Vypnuto platí jen do restartu hry.",                         \
      L"What smooths and reconstructs the image: NVIDIA DLSS or AMD FSR. Auto (default) = DLSS on NVIDIA RTX "       \
      L"cards, otherwise FSR. Off lasts only until the game restarts.")                                              \
    X(S_HELP_OUTSCALE, L"DLSS dopočítá větší obraz a mod ho zmenší na monitor. Může být ostřejší, ale stojí víc "    \
                       L"výkonu GPU. Hra kreslí vždy nativně, DLDSR ukáže víc detailu. 1.0× = DLAA (výchozí).",      \
      L"DLSS builds a larger image and the mod scales it down to the monitor. It can look sharper, but it costs "    \
      L"more GPU time. The game always renders natively; DLDSR shows more detail. 1.0× = DLAA (default).")           \
    X(S_OUT_NATIVE, L"1.0× (nativní)", L"1.0× (native)")                                                             \
    X(S_ST_SUPERSAMPLE, L"supersampling", L"supersampling")                                                          \
    X(S_HELP_PRESET, L"Jak DLSS skládá obraz. Výchozí (K) je doporučený: nejklidnější ploty (nejlépe 4/3–1,5×) a "   \
                     L"nejlepší s Frame Generation. L: klidný od 2× (náročné). M: jen nativně. L a M jsou pokusné.", \
      L"How DLSS builds the image. Default (K) is recommended: calmest fences (best 4/3–1.5×) and best with Frame "  \
      L"Generation. L: calm from 2× (costly). M: native only. L and M are experimental.")                            \
    X(S_PRE_K, L"K – výchozí, doporučeno", L"K – default, recommended")                                              \
    X(S_PRE_L, L"L – experimentální", L"L – experimental")                                                           \
    X(S_PRE_M, L"M – experimentální", L"M – experimental")                                                           \
    X(S_HELP_SHARP, L"Doostření po DLSS / FSR (AMD RCAS). Vypnuto (výchozí), 0,1–1,0 = síla. Vyšší hodnota zvýrazní " \
                    L"i zrno a šum.",                                                                                \
      L"Sharpening after DLSS / FSR (AMD RCAS). Off (default), 0.1–1.0 = strength. Higher values also bring out "    \
      L"grain and noise.")                                                                                           \
    X(S_HELP_DOWN, L"Zmenšení výstupu nad 1×: Catmull-Rom (výchozí) a Lanczos-2 ostré, Mitchell měkčí, box jen pro " \
                   L"porovnání.",                                                                                    \
      L"Downscaling of output above 1×: Catmull-Rom (default) and Lanczos-2 sharp, Mitchell softer, box for "        \
      L"comparison.")                                                                                                \
    X(S_HELP_MIPBIAS, L"Ostřejší textury scény (HUD a menu ne). Výchozí −0,5; −1 už dělá moaré na mřížích, vypnuto " \
                      L"= měkčí textury.",                                                                           \
      L"Sharper scene textures (not the HUD or menus). Default −0.5; −1 already causes moiré on grates, off = "      \
      L"softer textures.")                                                                                           \
    X(S_HELP_MIPBIAS_B, L"Ostrost textur při zmenšeném renderu (F4). Výchozí: log2(render / výstup) + Ostrost textur; " \
                        L"jako DLAA, jen log2(r), nebo vypnuto.",                                                    \
      L"Texture sharpness with a reduced render (F4). Default: log2(render / output) + Texture sharpness; as DLAA, " \
      L"log2(r) only, or off.")                                                                                      \
    X(S_HELP_OBJMV, L"Pohybové vektory pro postavy, dveře, výtahy a další pohyblivé objekty: méně šmouh (duchů) za " \
                    L"nimi. Zapnuto (výchozí).",                                                                     \
      L"Motion vectors for characters, doors, lifts and other moving objects: less ghosting behind them. On "         \
      L"(default).")                                                                                                 \
    X(S_HELP_ECO, L"Pokus: hra kreslí menší obraz a upscaler ho dopočítá – méně práce pro GPU, obraz o něco měkčí. " \
                  L"F4: nativní → Quality → Balanced (konzole: dlss_q / dlss_b / dlss_nat).",                        \
      L"Experimental: the game renders a smaller image and the upscaler reconstructs it – less GPU work, slightly "  \
      L"softer image. F4: native → Quality → Balanced (console: dlss_q / dlss_b / dlss_nat).")                       \
    X(S_HELP_LIGHTSB, L"Opraví světla, stín slunce, částice a lom světla, když hra kreslí zmenšený obraz (F4). "      \
                      L"Zapnuto (výchozí); v nativním rozlišení nic nedělá.",                                        \
      L"Fixes lights, sun shadow, particles and refraction when the game renders a reduced image (F4). On "          \
      L"(default); does nothing at native resolution.")                                                              \
    X(S_HELP_FG, L"Vkládá mezi snímky hry dopočítané snímky: plynulejší pohyb, ale odezva je asi 2× delší než při "  \
                 L"stejných FPS bez FG. DLSS-G: NVIDIA RTX 40+, FSR: všechny karty; adaptivní = jen co chybí do cíle.", \
      L"Inserts generated frames between game frames: smoother motion, but latency is about twice that of the "      \
      L"same FPS without FG. DLSS-G: NVIDIA RTX 40+, FSR: all GPUs; adaptive = only what is missing to the target.") \
    X(S_HELP_FG_TARGET, L"Nejvíc snímků za sekundu na monitoru (hra + generované); hra kreslí strop / násobek. Auto "  \
                        L"(doporučeno) = kousek pod Hz monitoru (165 Hz → 157), G-SYNC / FreeSync zůstane v rozsahu. " \
                        L"Nad Hz se obraz může trhat.",                                                              \
      L"Most frames per second on the monitor (game + generated); the game renders cap / multiplier. Auto "          \
      L"(recommended) = just below the monitor Hz (165 Hz → 157), keeps G-SYNC / FreeSync in range. Above Hz the "   \
      L"image may tear.")                                                                                            \
    X(S_HELP_FG_TARGET_AD, L"Kolik snímků za sekundu má jít na monitor; co hra sama nestihne, doplní FG (nejvýš 4× FPS " \
                           L"hry). Auto (doporučeno) = kousek pod Hz monitoru (165 Hz → 157). Nad Hz se obraz může " \
                           L"trhat.",                                                                                \
      L"How many frames per second go to the monitor; FG fills in what the game cannot render (at most 4× the game " \
      L"FPS). Auto (recommended) = just below the monitor Hz (165 Hz → 157). Above Hz the image may tear.")          \
    X(S_HELP_FG_REALCAP, L"Hra sama kreslí nejvýš tolik FPS, zbytek do cíle doplní FG. Vypnuto (výchozí) = hra kreslí, " \
                         L"kolik zvládne: nejmenší odezva. Nižší strop = víc generovaných snímků a delší odezva.",   \
      L"The game itself renders at most this many FPS; FG fills up to the target. Off (default) = the game renders " \
      L"as fast as it can: lowest latency. A lower cap = more generated frames and higher latency.")                 \
    X(S_HELP_FG_FILL, L"Jen pro Kdy generovat = Vždy: generovat, až hra klesne pod tolik FPS; nad 95 % cíle přestane. " \
                      L"Auto (doporučeno) = 90 % cíle.",                                                             \
      L"Only for When to generate = Always: start generating once the game drops below this; stops above 95% of "    \
      L"the target. Auto (recommended) = 90% of the target.")                                                        \
    X(S_HELP_FG_STATE, L"Co Frame Generation právě dělá: snímky hry + generované = FPS na monitoru a čas generátoru " \
                       L"na snímek. Když je pozastavená v menu, ukazuje poslední hodnoty.",                          \
      L"What Frame Generation is doing: game frames + generated = FPS on the monitor, and generator time per frame. " \
      L"While paused in this menu it shows the last values.")                                                        \
    X(S_HELP_FG_PREF, L"Generovat, jen když hra sama nestíhá (FPS hry v % cíle): Přednost odezvě pod 50 %, Auto "     \
                      L"(doporučeno) pod 75 %, Plynulost pod 85 %, Vždy = pokaždé do cíle. Bez G-SYNC / FreeSync "   \
                      L"zvol Vždy.",                                                                                 \
      L"Generate only when the game cannot keep up (game FPS in % of the target): Responsiveness below 50%, Auto "   \
      L"(recommended) below 75%, Smoothness below 85%, Always = always fill to the target. Without G-SYNC / "         \
      L"FreeSync choose Always.")                                                                                    \
    X(S_HELP_FG_PREFFPS, L"Vlastní práh: generovat, jen když hra bez generování jede pod tolik % cíle (výchozí 75 %). " \
                         L"Vyšší = generuje častěji: plynulejší, ale delší odezva.",                                 \
      L"Custom threshold: generate only while the game runs below this % of the target without it (default 75%). "   \
      L"Higher = generates more often: smoother, but higher latency.")                                               \
    X(S_HELP_FG_PREFSTATE, L"Proč adaptivní režim teď generuje, nebo ne: FPS hry bez generování, práh a zisk FPS "    \
                           L"na monitoru.",                                                                          \
      L"Why the adaptive mode is generating or not: game FPS without generation, threshold and gain in monitor FPS.") \
    X(S_HELP_FG_MULT, L"Kolik snímků se zobrazí na jeden skutečný. 2× (výchozí). Víc = méně skutečných snímků při "   \
                      L"stejném stropu: delší odezva a víc chyb v obraze; hodí se pro 240 Hz a víc.",                \
      L"Displayed frames per real frame. 2× (default). More = fewer real frames at the same cap: higher latency and " \
      L"more artifacts; meant for 240 Hz and up.")                                                                   \
    X(S_HELP_FPSCOUNTER, L"Malý řádek vpravo nahoře: FPS hry / FPS na monitoru (bez FG jedno číslo). Výchozí vypnuto.", \
      L"Small line top-right: game FPS / monitor FPS (one number without FG). Off by default.")                      \
    X(S_HELP_OVERLAYVER, L"Řádek vpravo nahoře: který upscaler a Frame Generation běží, s verzí a násobkem. Výchozí "  \
                         L"vypnuto.",                                                                                \
      L"Line top-right: which upscaler and Frame Generation are running, with version and multiplier. Off by "       \
      L"default.")                                                                                                   \
    X(S_HELP_DIAG, L"Vpravo nahoře čísla a graf: kolik snímků kreslí hra a kolik jich opravdu dojde na monitor. "    \
                   L"Význam řádků je níže. Výchozí vypnuto.",                                                        \
      L"Top-right numbers and graph: how many frames the game renders and how many really reach the monitor. The "   \
      L"lines are explained below. Off by default.")                                                                 \
    X(S_HELP_DG, L"Význam čísla v diagnostice plynulosti (vpravo nahoře).",                                          \
      L"Meaning of this number in the smoothness diagnostics (top-right).")                                          \
    X(S_HELP_LATENCY, L"Nižší odezva myši, když hru brzdí grafická karta (bez FG až o ~9 ms). Když ji omezuje "      \
                      L"procesor nebo strop FPS, samo se vypne. Vypnout jen pro měření FPS; Jen měření = jen zápis "  \
                      L"do logu.",                                                                                   \
      L"Lower mouse latency when the graphics card limits the game (up to ~9 ms without FG). Turns itself off "      \
      L"when the CPU or the FPS cap is the limit. Turn off only for FPS benchmarks; Measure only = log only.")       \
    X(S_HELP_DPIAWARE, L"Rozlišení nad rozlišením plochy (DLDSR / DSR): obraz, menu a myš přes celou "               \
                      L"obrazovku. Vypni, jen když by se s tím obraz nebo menu zobrazovaly špatně. "                 \
                      L"Projeví se po restartu hry.",                                                                \
      L"Resolutions above the desktop (DLDSR / DSR): image, menus and mouse cover the whole screen. "                \
      L"Turn off only if the image or menus look wrong with it. Takes effect after a game restart.")                 \
    X(S_HELP_SAMPLESYNC, L"S Frame Generation čte myš těsně před vykreslením snímku hry: odezva typicky o 11–14 ms "  \
                         L"nižší, při nízkých FPS i víc. Bez FG nic nemění. Výchozí vypnuto. Projeví se po restartu " \
                         L"hry.",                                                                                    \
      L"With Frame Generation the mouse is read right before the game renders a frame: typically 11–14 ms lower "    \
      L"latency, more at low FPS. No effect without FG. Off by default. Takes effect after a game restart.")         \
    X(S_HELP_INPUT, L"Jak DLSS dostává barvu: LDR (8 bit), lineární HDR (výchozí), s auto expozicí, nebo s inverzním " \
                    L"TM.",                                                                                          \
      L"How DLSS receives color: LDR (8 bit), linear HDR (default), with auto exposure, or with inverse tone "       \
      L"mapping.")                                                                                                   \
    X(S_HELP_DEPTH, L"Hloubka scény pro DLSS. Původní (výchozí). Min 3×3 tlumí chvění tenkého pletiva. Konstantní je " \
                    L"jen pro test (neukládá se).",                                                                  \
      L"Scene depth for DLSS. Original (default). Min 3×3 reduces shimmer on thin wire mesh. Constant is for "       \
      L"testing only (not saved).")                                                                                  \
    X(S_HELP_PHASES, L"Délka sekvence jemného posunu obrazu (jitter) pro DLSS / FSR. 8 (výchozí) je na plotech v BMS " \
                     L"nejklidnější; auto = 8·S² podle supersamplingu.",                                             \
      L"Length of the sub-pixel jitter sequence for DLSS / FSR. 8 (default) is the calmest on fences in BMS; auto "  \
      L"= 8·S² by supersampling.")                                                                                   \
    X(S_HELP_PIPELINE, L"Spolupráce hry s bms_dlss_helper.exe. Pipeline (výchozí): hra na helper nečeká, vyšší FPS. " \
                       L"Synchronní: hra čeká, až helper snímek převezme – jen pro porovnání.",                      \
      L"How the game works with bms_dlss_helper.exe. Pipeline (default): the game does not wait for the helper, "    \
      L"higher FPS. Synchronous: the game waits until the helper takes the frame – for comparison only.")            \
    X(S_HELP_JSIGN, L"Otočí znaménko jitteru předávaného DLSS (když se statický obraz vlní).",                       \
      L"Flips the sign of the jitter passed to DLSS (when a still image wobbles).")                                  \
    X(S_HELP_JITTER, L"Subpixelový jitter bez DLSS (obraz se jemně třese).",                                         \
      L"Sub-pixel jitter without DLSS (the image shakes slightly).")                                                 \
    X(S_HELP_BRIDGE, L"Kopie, zrcadlení a obraz pohybových vektorů pro hledání chyb.",                               \
      L"Copy, mirror and motion vector view for debugging.")                                                         \
    X(S_HELP_REPORT, L"Enter: zkopíruje logy (i z minulého spuštění), ini a dxvk.conf do nové složky "               \
                     L"bms_dlss_report_… vedle d3d9.dll. Přilož ji k hlášení chyby.",                                \
      L"Enter: copies the logs (including the previous run), ini and dxvk.conf to a new bms_dlss_report_… folder "  \
      L"next to d3d9.dll. Attach it to your bug report.")                                                            \
    X(S_HELP_CAPTURE, L"Enter: popis volání D3D9 dalších snímků do bms_dlss_capture_NNN.txt (menu se zavře).",       \
      L"Enter: writes the D3D9 calls of the next frames to bms_dlss_capture_NNN.txt (closes the menu).")            \
    X(S_HELP_LANG, L"Jazyk menu: auto (výchozí) podle jazyka hry – čeština, jinak angličtina; nebo pevně čeština "    \
                   L"či angličtina.",                                                                                \
      L"Menu language: auto (default) from the game language – Czech, otherwise English; or always Czech or "        \
      L"English.")                                                                                                   \
    X(S_HELP_RESETADV, L"Enter: vrátí všechny položky stránky Pokročilé na výchozí (doporučené) hodnoty, i skryté "   \
                       L"a sekce Menu a Klávesy.",                                                                   \
      L"Enter: resets every item on the Advanced page to its default (recommended) value, including hidden ones "    \
      L"and the Menu and Keys sections.")                                                                            \
    X(S_HELP_OSD, L"Krátký řádek vlevo nahoře, když se nastavení změní klávesou (Alt+F8, zkratky pro testování). "   \
                  L"Výchozí zapnuto; varování se ukazují vždy. Změny z kláves se neukládají.",                       \
      L"A short line top-left when a setting is changed with a key (Alt+F8, testing shortcuts). On by default; "     \
      L"warnings are always shown. Key changes are not saved.")                                                      \
    X(S_HELP_SCALE, L"Velikost textu menu a hlášek, 50–150 % (výchozí 100 %).",                                      \
      L"Text size of the menu and messages, 50–150% (default 100%).")                                                \
    X(S_HELP_MENUPOS, L"Kam se menu kreslí (výchozí uprostřed). Mimo střed zůstane obraz volný pro porovnání "        \
                      L"nastavení.",                                                                                 \
      L"Where the menu is drawn (default center). Off-center leaves the picture free for comparing settings.")       \
    X(S_HELP_TESTKEYS, L"Alt+F9: Frame Generation dokola (vyp → DLSS-G → DLSS-G adaptivní → FSR → FSR adaptivní). "  \
                       L"Alt+F10: DLSS ↔ FSR. Změny z kláves se neukládají. Výchozí vypnuto.",                       \
      L"Alt+F9: cycles Frame Generation (off → DLSS-G → DLSS-G adaptive → FSR → FSR adaptive). Alt+F10: DLSS ↔ "     \
      L"FSR. Changes made with these keys are not saved. Off by default.")                                           \
    /* OSD */                                                                                                        \
    X(S_OSD_WARN_B, L"DLSS / FSR nedopočítává zmenšený render – zapni ho (Alt+F8), nebo v konzoli mat_viewportscale 1", \
      L"DLSS / FSR is not upscaling the reduced render – turn it on (Alt+F8) or type mat_viewportscale 1 in the console") \
    X(S_OSD_SAVE_FAIL, L"Nastavení z menu se nepodařilo uložit (viz bms_dlss.log)",                                  \
      L"Menu settings could not be saved (see bms_dlss.log)")                                                        \
    X(S_OSD_WARN_MSAA, L"MSAA ve hře je zapnuté – vypni ho v nastavení videa hry",                                   \
      L"In-game MSAA is on – turn it off in the game's video settings")                                              \
    X(S_OSD_HINT, L"Nastavení modu bms-dlss: ", L"bms-dlss settings: ")                                              \
    X(S_OSD_FG_RESTART, L"Frame Generation teď zapnout nejde – zapni ji v menu a restartuj hru",                     \
      L"Frame Generation cannot start now – turn it on in the menu and restart the game")                           \
    X(S_OSD_FG_SUBST, L"DLSS-G adaptivní na této kartě nejde (jen RTX 50) – přepnuto na náhradní režim FG",          \
      L"DLSS-G adaptive is not available on this GPU (RTX 50 only) – switched to a substitute FG mode")             \
    X(S_OSD_FAIL_FG, L"Frame Generation selhala – vypnutá do restartu hry, podrobnosti v bms_dlss.log",              \
      L"Frame Generation failed – off until the game restarts, details in bms_dlss.log")                            \
    X(S_OSD_FAIL_FG_RETRY, L"Frame Generation se nestihla spustit – mod to zkusí znovu sám (až 4×); hned: vypni a zapni ji v menu", \
      L"Frame Generation did not start in time – the mod retries by itself (up to 4×); to retry now, turn it off and on in the menu") \
    X(S_OSD_FAIL_BRIDGE, L"DLSS / FSR přestalo běžet – vypnuto do restartu hry, podrobnosti v bms_dlss.log",         \
      L"DLSS / FSR stopped working – off until the game restarts, details in bms_dlss.log")                         \
    X(S_OSD_SAFESTART, L"Minulé spuštění skončilo chybou – Frame Generation je teď vypnutá (zapnout jde v menu)",     \
      L"The last session ended with an error – Frame Generation is off for now (it can be turned on in the menu)")  \
    X(S_OSD_RENDER, L"Render (úsporný režim)", L"Render (power saving)")                                             \
    X(S_OSD_RENDER_NATIVE, L"nativní", L"native")                                                                    \
    X(S_OSD_F4_OFF, L"Úsporný režim (F4) byl odstraněn", L"Power saving mode (F4) was removed")                      \
    X(S_OSD_LOWRES_OFF, L"Nižší rozlišení renderu bylo odstraněno – v konzoli zadej mat_viewportscale 1",            \
      L"Lower render resolution was removed – type mat_viewportscale 1 in the console")                              \
    X(S_OSD_REPORT, L"Hlášení chyby uloženo vedle d3d9.dll: ", L"Bug report saved next to d3d9.dll: ")              \
    X(S_OSD_REPORT_FAIL, L"Hlášení chyby nejde uložit: ", L"The bug report could not be saved: ")                    \
    X(S_OSD_DXVK, L"bms-dlss: DXVK hry chybí nebo má neznámou verzi – mod je vypnutý (viz bms_dlss.log)",            \
      L"bms-dlss: the game's DXVK is missing or has an unknown version – the mod is off (see bms_dlss.log)")       \
    X(S_OSD_RESHADE_VK, L"ReShade (Vulkan) není s Frame Generation vidět – nainstaluj ReShade pro Direct3D 9 a znovu spusť install.bat", \
      L"ReShade (Vulkan) is not visible with frame generation – install ReShade for Direct3D 9, then run install.bat again")

enum StrId : uint16_t {
#define X(id, cs, en) id,
    MENU_STRINGS(X)
#undef X
    S_COUNT
};

static const wchar_t* const kMenuStr[S_COUNT][2] = {
#define X(id, cs, en) {cs, en},
    MENU_STRINGS(X)
#undef X
};

// Znaky, ktere atlas pisma obsahuje vzdy (krome ASCII 32-126 a znaku z tabulky vyse): cela ceska a slovenska abeceda
// a znacky pouzivane v rozvrzeni menu a v cislech.
static const wchar_t kMenuExtraChars[] =
    L"ÁČĎÉĚÍŇÓŘŠŤÚŮÝŽáčďéěíňóřšťúůýžÄĹĽÔŔäĺľôŕ‹›←→↑↓•…–−×≈°·²";
