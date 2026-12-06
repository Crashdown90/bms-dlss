# bms-dlss 1.2.5

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

## Changes since 1.2.4
- **ReShade for Direct3D 9: the image in motion is no longer worse** (crosshair ghosting, smeared FSR). ReShade replaces
  the game's depth buffer with its own readable one and the mod did not pass that depth to DLSS / FSR. It does now.
- **Small glows no longer flicker with DLSS / FSR.** Glows that the game measures only every few frames are now also
  smoothed (`[upscale] OcclusionSmooth=2`, new default; `1` = as in 1.2.4). A small glow can take up to about 2 s to
  fade out when it gets hidden. After a longer time in the game some glows could also lose this smoothing (two lights
  shared one place in an internal table); fixed.
- **In-game monitors with a live security-camera feed** keep the original grain with DLSS / FSR and no longer leave
  traces of the previous image when the feed changes (`[upscale] LiveScreens=1`, default; `0` = as in 1.2.4). This
  also fixes the blurred graphs on the relay screens in Blue Shift (Focal Point) with DLSS preset M.
- **Underwater at the dam (Surface Tension) a strip on the horizon no longer flickers** with DLSS / FSR. The game cuts
  the image at the water surface and that cut now follows the sub-pixel shift the upscaler needs
  (`[upscale] ClipPlaneJitter=1`, default; `0` = as in 1.2.4).

## Known issues
- With ReShade for Direct3D 9 in front of the mod and FSR frame generation (also FSR adaptive while it generates frames), the HUD and
  crosshair can leave ghost copies in generated frames: the image without HUD is not used with ReShade
  (`[fg] HudLessReShade=0`). DLSS frame generation is not affected.
- Animated water surfaces look smeared with FSR, and slightly with DLSS preset K (preset L keeps them closer to the
  original): the water animation has no motion vectors.
- **Steam overlay with frame generation:** Shift+Tab pauses the game and shows the cursor, but the overlay is not
  visible. The same applies to other overlays that draw into the game image (RTSS / Afterburner, DXVK HUD, OBS game
  capture). A fix for the Steam overlay is planned.
- Security-camera monitors: ghost trails behind objects moving in the camera image were reported but could not be
  reproduced. If you still see them with 1.2.5, please report the place.
- Frame generation: a thin halo around the weapon and hands during fast turns; FSR frame generation 3×–6× can double
  very fast effects (e.g. the tau cannon beam).
- Thin shiny edges (e.g. on the weapon) can shimmer slightly with DLSS / FSR.
- With DLSS frame generation the driver uses its own frame generation preset (overrides may not apply).
- **HDR output is not supported yet** (unchanged).
- Tested on one PC only (RTX 5080). AMD, Intel and other NVIDIA cards are not verified.
- Everything listed in `README.md` under "Known limitations" still applies.

## Tested
- On one PC (RTX 5080, 2560×1440, 165 Hz VRR): ReShade for Direct3D 9 with DLSS and FSR (Xen), the security-camera
  monitor (Black Mesa Inbound) with DLSS, FSR and frame generation, the relay graphs in Blue Shift (Focal Point)
  with preset M, the dam (Surface Tension) with DLSS presets K / L / M,
  FSR and frame generation. Final build: DLSS, FSR with FSR frame generation and DLSS frame generation, Alt+Tab, all
  with ReShade in front. No self-check warnings in the log.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.2.5.zip`: `05fb5bb297c755489cb97d9ac0c548d4366440cf04a4f820200b84a9bde00fb8`

VirusTotal: 0 / 66 (https://www.virustotal.com/gui/file/05fb5bb297c755489cb97d9ac0c548d4366440cf04a4f820200b84a9bde00fb8)
