# bms-dlss 1.2.3 (pre-release)

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

> **Pre-release.** The ReShade support below was tested with automated runs (logs, frame rates, screenshots) but has
> not been checked by eye in normal play yet (Alt+Tab, the image without HUD with frame generation, effects in motion).
> If you don't use ReShade, 1.2.3 behaves like 1.2.2 – stay on 1.2.2 (Latest) unless you want to try ReShade.

## Changes since 1.2.2
- **ReShade for Direct3D 9 works together with the mod, also with frame generation.**
  - ReShade setup puts its `d3d9.dll` into the game's `bin\` folder. The game loads it before the mod, so until now
    ReShade for Direct3D 9 silently ran the game without DXVK and without this mod.
  - `install.bat` now finds ReShade (6.7.1 or newer) and connects it in front of the mod: game → ReShade → bms-dlss →
    DXVK. It only changes the `[PROXY]` keys (and `[INSTALL] MaxEffectRuntimes=1`) in ReShade's `ReShade.ini`; your
    other ReShade settings, presets and shaders stay. Install order does not matter: after installing or updating
    ReShade, run `install.bat` of the mod again. `uninstall.bat` puts ReShade's settings back.
  - ReShade's effects are then also in the frames made by frame generation, and the mod menu (Alt+N) stays on top of
    them. Depth-based effects line up without any setting in the default DLAA mode.
  - Check: `bms_dlss.log` contains `ReShade: D3D9 chained`.
- **ReShade for Vulkan with frame generation:** its effects are not visible (frame generation presents the frames
  itself), but it still costs performance. The mod now writes a warning to `bms_dlss.log` and shows a short note in
  the game. Fix: install ReShade for Direct3D 9 instead and run `install.bat` again.
- `install.bat` warns about an unknown `d3d9.dll` in `bin\` or the game folder (another wrapper would also stop the mod
  from loading).

## Performance warning
ReShade costs frame rate even with all effects off. In the test (RTX 5080, 2560×1440, DLAA) the game went from 146 to
132 FPS (about −10 %) just by having ReShade in front of the mod – that is ReShade's own work per frame (0.7 ms without
frame generation, 1.7 ms with it), not the mod's. Every effect you turn on costs more on top. ReShade for Vulkan costs
frame rate too, also while its effects are not visible with frame generation.

## Not verified
- Eye check in normal play (see above). Automated Alt+Tab runs returned to the game every time, but the visual part
  of the test was inconclusive.
- Tested with ReShade 6.8.0 only; the version check for older ReShade was tested on version values, not with an old
  ReShade. The add-on build of ReShade was not tested.
- With ReShade in front of the mod, frame generation does not use the image without HUD (`[fg] HudLessReShade=0`);
  whether `1` works with ReShade was not checked.
- Tested on one PC only (RTX 5080, 1440p, 165 Hz VRR).

## Known limitations
- The experimental F4 power saving modes (lower render resolution) need ReShade's depth scale settings, see `README.md`
  ("ReShade"). These modes stay experimental.
- With ReShade connected, "Verify integrity of game files" in Steam does not remove the mod; use `uninstall.bat`.
  The `uninstall.bat` of 1.2.2 and older leaves the ReShade connection behind.
- **HDR output is not supported yet** (unchanged from 1.2.2): with DXVK HDR-mod the upscaler and frame generation work
  in 8-bit SDR; NVIDIA DLSS frame generation cannot produce HDR-mod's scRGB frames.
- Everything listed for 1.2.2 still applies.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.2.3.zip`: `82e538f4d018d9c4e06a70a7d637bb4d5b6d1ab21ace80a686494f987007e5cc`

VirusTotal: 0 / 66 (https://www.virustotal.com/gui/file/82e538f4d018d9c4e06a70a7d637bb4d5b6d1ab21ace80a686494f987007e5cc)

## Known issues (found after release)
- **Lens flares / sun glare flicker with DLSS and FSR** when the light source is partly covered (e.g. at the edge of a wall); the flicker also shows on the area around the glare. This affects all versions. Workaround: turn off lens flares in the game's video settings. A fix is planned.
- **ReShade for Direct3D 9:** with ReShade connected in front of the mod, the image in motion gets worse: the crosshair leaves ghost copies (mostly over bright objects) and FSR looks smeared. Until this is fixed, don't use ReShade with the mod. ReShade for Vulkan without frame generation is not affected.
- **ReShade:** keys used in the mod menu (arrows, Enter, Esc) also reach the game, so the arrows turn the camera. Fixed for the next version.
- **The experimental F4 power saving modes (lower render resolution) will be removed in the next version.** In this engine the image is much blurrier than DLAA, and lights, shadows and effects don't match everywhere. Please use DLAA (default) or supersampling (Alt+F3).
