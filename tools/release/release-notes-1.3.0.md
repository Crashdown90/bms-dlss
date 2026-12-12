# bms-dlss 1.3.0

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

## Changes since 1.2.9
- **Fixed: blotchy trail behind the flashlight with DLSS presets L and M.** It came from the fence fix for moving in
  1.2.9, which also smoothed the moving light. That part is now off by default (`[dlaa] StabilizeMove=0`; `-1` = as in
  1.2.9, L and M only). The fix for standing still stays.
- **Preset K: fuller wire fences while you stand still**, and they flicker less. With preset K, DLSS now gets the image
  in SDR; the flashlight fix works with it as before. `[dlaa] InputModeK=0` (default); `1` = linear HDR as in 1.2.9.
- **Preset K: thin wires (chain-link fences, barbed wire) no longer break up into dots when you move sideways** in front
  of a distant background; they now stay about as whole as with FSR. `[dlaa] ThinMotion=-1` (default, preset K only);
  `0` = off, `1` = with every preset.
- **Preset K: no more flickering patches on fences while you stand still.** The fence fix for standing still now runs
  with every DLSS preset (`[dlaa] Stabilize=-1`). With preset K it costs about 5 % FPS standing still at 2560×1440 and
  about 130 MB of video memory (about 300 MB at 3840×2160).
- Fixed: "All to defaults" in the menu switched preset L to HDR input until the game was restarted.

## Known issues
- DLSS: while you move, fences and wire mesh ripple a little more than with FSR, mostly when moving sideways and with
  frame generation; after you stop they take a moment (about 16 real frames) to settle.
- Frame generation: a faint halo around the weapon and hands during fast turns remains; FSR frame generation 3×–6× can
  double very fast effects (e.g. the tau cannon beam).
- Flashlight fix with preset K: the trail is much weaker, but not always completely gone, and it costs some FPS while
  moving (see `README.md`). `[dlaa] LightHistoryFix=0` turns it off.
- **Overlays do not work with frame generation:** RivaTuner / MSI Afterburner (RTSS) on-screen display, DXVK HUD and
  OBS "game capture". Instead: the mod's own FPS counter (menu, or `[menu] FpsCounter=1`), OBS window or display
  capture. With frame generation off these overlays work as usual.
- Steam overlay with frame generation: it appears about 2 seconds after Shift+Tab; Steam notifications and the Steam
  FPS counter are not visible (#3).
- DXVK HDR-mod: with frame generation on, the shown image is still 8-bit. **HDR output is not supported yet.** The fence
  fix for standing still does not run when HDR-mod upgrades the scene to a 16-bit format.
- Tested on one PC only (RTX 5080). AMD, Intel and other NVIDIA cards are not verified.
- Everything listed in `README.md` under "Known limitations" still applies.

## Tested
- On one PC (RTX 5080, 165 Hz VRR) at 2560×1440: the flashlight with presets K, L and M at 60 and 225 FPS; the crowbar
  with preset K when turning and when moving sideways; fences with presets K, L, M and FSR standing still and moving
  sideways, also by eye with preset K and DLSS frame generation 3×.
- Complete 1.3.0 builds, same PC: DLSS presets K, L and M, FSR, switching preset, upscaler, resolution (3840×2160) and
  OutputScale while playing, DLSS frame generation 2× and adaptive, FSR frame generation 2×, a fresh `bms_dlss.ini`,
  Alt+Tab. No crash and no warning in the logs.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. All fixes also work with an older installed `bms_dlss.ini` (missing keys use the defaults); new options are only
described in the `bms_dlss.ini` inside the zip. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use
the mod in multiplayer.

SHA256 of `bms-dlss-1.3.0.zip`: `c3eac5dc2f549cda83ffd4d8241ebc2ae058bd58a17d6b1174fb4578817006e9`

VirusTotal: 0 / 66 (https://www.virustotal.com/gui/file/c3eac5dc2f549cda83ffd4d8241ebc2ae058bd58a17d6b1174fb4578817006e9)
