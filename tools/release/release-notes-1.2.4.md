# bms-dlss 1.2.4

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

## Changes since 1.2.3
- **Lens flares, the sun glow, lamps and glowing crystals no longer flicker with DLSS / FSR** while the light is partly
  hidden (e.g. at the edge of a wall). Two causes were fixed:
  - At some places (e.g. Xen) the mod switched between two points where the scene ends, so the glow of lights was
    sometimes processed by DLSS / FSR and sometimes not (`[upscale] SceneEndSkipModel`).
  - The game measures how much of a light is visible to set the glow brightness. The sub-pixel camera shift that DLSS /
    FSR need changed that measurement from frame to frame; the mod now averages it over the shift cycle
    (`[upscale] OcclusionSmooth`).
  - A slight change of the glow while the camera moves is normal; it happens without the upscaler too.
- **The experimental F4 power saving modes (lower render resolution, Quality / Balanced) were removed.** In this engine
  the image was much blurrier than DLAA, and lights, shadows and effects did not match everywhere. F4 no longer does
  anything; use DLAA (default) or supersampling (Alt+F3).
- **With ReShade, keys used in the mod menu (arrows, Enter, Esc) no longer reach the game** (the arrows turned the
  camera while changing settings).
- Includes everything from 1.2.3 (ReShade for Direct3D 9 connected in front of the mod), see below.

## Known issues
- **ReShade for Direct3D 9:** with ReShade connected in front of the mod, the image in motion is worse than without it
  (the crosshair leaves ghost copies, mostly over bright objects, and FSR looks smeared). Until this is fixed, play
  without ReShade if you notice it. ReShade for Vulkan without frame generation is not affected.
- Thin shiny edges (e.g. on the weapon) can shimmer slightly with DLSS / FSR.
- **HDR output is not supported yet** (unchanged): with DXVK HDR-mod the upscaler and frame generation work in 8-bit SDR;
  NVIDIA DLSS frame generation cannot produce HDR-mod's scRGB frames.
- Everything listed in `README.md` under "Known limitations" still applies.

## Tested
- On one PC (RTX 5080, 2560×1440, 165 Hz VRR): Xen (bm_c4a1a) at the spot from the bug report with DLSS and FSR, a
  normal map (HUD, Esc menu, Alt+Tab), F4. The menu keys with ReShade were checked on a test build with the same fix.
  No self-check warnings in the log.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.2.4.zip`: `f3a1a33022f96b5e22ba77f17f3b2e4ddc68d5301aeb1ad8db681366e9cae57c`

VirusTotal: 0 / 67 (https://www.virustotal.com/gui/file/f3a1a33022f96b5e22ba77f17f3b2e4ddc68d5301aeb1ad8db681366e9cae57c)
