# bms-dlss 1.2.8

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

## Changes since 1.2.7
- **Fixed: bright, blotchy trail behind the flashlight cone with DLSS preset K** when turning or moving (#5). Where
  the lighting slides over a surface, DLSS now drops its old history there, and with DLAA the large-scale lighting is
  also divided out of the image DLSS gets, so the cone cannot smear into the history. On automatically with preset K
  (the default); presets L and M leave only a faint trail and run without it. Costs about 6–14 % FPS while the camera
  moves at 2560×1440 and about 14–20 % at 3413×1920 (DLDSR), about 1–2.5 % while standing still.
  `[dlaa] LightHistoryFix`: `-1` = auto (default, preset K only), `0` = off (as in 1.2.7), `1` = with every preset.
- **Correct scaling with DLDSR / DSR, on by default.** At a game resolution above the desktop (DLDSR / DSR chosen in
  the game video options) Windows scales the game to 150 %, the game is not aware of it, and the image, menus and
  mouse ended up in the top-left part of the screen. The mod now makes the game DPI aware, so the game window, menus
  and frame generation use the real pixels. New menu item Advanced → Image → "Correct scaling with DLDSR" (takes
  effect after a game restart), or `[present] DpiAware` (`1` default, `0` = as in 1.2.7).
- **`[upscale] WaterDlss=2`** (new value, the default stays `1`): the water surface is handled only from above. Seen
  from under water, DLSS keeps its history on the surface, so it no longer looks grainy and pixelated.

## Known issues
- Flashlight fix: the trail is much weaker, but not always completely gone (at 3413×1920 about as faint as with
  preset L, at 2560×1440 roughly twice as strong as with L, still far weaker than before). Fences can shimmer a few percent more while turning. With `OutputScale` above 1 only the history part
  of the fix runs, which helps less (not measured with this version). Measured on one PC at 2560×1440 and 3413×1920;
  slower PCs and other cards not tested. If you prefer the frame rate, set `[dlaa] LightHistoryFix=0`.
- Correct scaling with DLDSR: if the image or menus look wrong, turn the menu item off (or set
  `[present] DpiAware=0`) and restart the game.
- `WaterDlss=2` was checked at one place (the dam), not with the camera right at the water level.
- **Overlays do not work with frame generation:** RivaTuner / MSI Afterburner (RTSS) on-screen display, DXVK HUD and
  OBS "game capture". Instead: the mod's own FPS counter (menu, or `[menu] FpsCounter=1`), OBS window or display
  capture. With frame generation off these overlays work as usual.
- Steam overlay with frame generation: it appears about 2 seconds after Shift+Tab; Steam notifications and the Steam
  FPS counter are not visible (#3 is still open).
- DXVK HDR-mod: with frame generation on, the shown image is still 8-bit. **HDR output is not supported yet.**
- Frame generation: a thin halo around the weapon and hands during fast turns; FSR frame generation 3×–6× can double
  very fast effects (e.g. the tau cannon beam).
- Tested on one PC only (RTX 5080). AMD, Intel and other NVIDIA cards are not verified.
- Everything listed in `README.md` under "Known limitations" still applies.

## Tested
- On one PC (RTX 5080, 2560×1440, 165 Hz VRR): the flashlight trail with DLSS presets K, L and M at DLAA, at 2560×1440
  and 3413×1920 (DLDSR), compared with the game's own image, also checked by eye at 3413×1920; fences, railings and
  sharpness while turning. Correct scaling with DLDSR at 3840×2160 and 3413×1920, the menu item, Alt+Tab
  checked on screen. `WaterDlss=2` under water at the dam. Final build with default settings (short runs): DLSS
  (DLAA, preset K, flashlight fix on) with Alt+Tab, FSR with FSR frame generation 2×, DLSS with DLSS frame generation
  2× and Alt+Tab, all with ReShade in front, the mouse turns the camera after returning; Alt+Tab checked on screen
  without frame generation, with DLSS-G and FSR adaptive and when switching frame generation on and off. No self-check
  warnings in the log, except one borderline one in an adaptive DLSS-G run at a 482 FPS target that did not repeat.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. The flashlight fix and the correct scaling with DLDSR also work with an older installed `bms_dlss.ini` (missing
keys use the defaults); new options are only described in the `bms_dlss.ini` inside the zip. Files are not code-signed,
checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.2.8.zip`: `4a9319574eb74a6369a169097f3cc584b4f1a0ea17a8da7e97b737858d688031`

The zip was replaced on 2026-12-10: the first upload contained a wrong `README.md`. Only `README.md` and
`SHA256SUMS.txt` changed, the mod files are the same - no need to reinstall.

VirusTotal: PENDING
