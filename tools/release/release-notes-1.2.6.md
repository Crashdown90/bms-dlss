# bms-dlss 1.2.6

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

## Changes since 1.2.5
- **The Steam overlay (Shift+Tab) now works with frame generation.** While it is open, the game is shown without
  frame generation (capped at the frame generation output target); frame generation comes back about a second after
  closing it (`[fg] OverlayFallback=1`, default; `0` = as in 1.2.5). Steam notifications and the Steam FPS counter
  are still not visible with frame generation on.
- **Animated water surfaces are much less smeared** with FSR (`[upscale] WaterReactive=0.9`, default; `0` = as in
  1.2.5) and with DLSS, mostly preset K (`[upscale] WaterDlss=1`, default; `0` = as in 1.2.5). With FSR without frame
  generation this costs about 3 % frame rate.
- **DXVK HDR-mod with DLSS / FSR: no more banding in dark areas** (#1). The scene now goes to the upscaler and back in
  16-bit float instead of 8-bit, for all upgraded formats including `rgba16_unorm` (`[bridge] HighPrecision=1`,
  default; `0` = as in 1.2.5). Nothing changes with the game's own DXVK. Frame generation still gets 8-bit frames.
- **ReShade for Direct3D 9 with FSR frame generation** (also FSR adaptive while it generates frames): the HUD and
  crosshair no longer leave ghost copies in generated frames, and the ReShade effects stay in them (#2,
  `[fg] HudLessReShade=2`, new default; `0` = as in 1.2.5). The old value `1` never removed the HUD and is now read
  as `2`.
- With ReShade effects on, the mod no longer mistakes ReShade's own drawing for the game's (this could put the end of
  the scene and the texture sharpness adjustment in the wrong place).

## Known issues
- **Overlays do not work with frame generation:** RivaTuner / MSI Afterburner (RTSS) on-screen display, DXVK HUD and
  OBS "game capture". With frame generation on, the mod shows the frames itself, so overlays that draw into the
  game's image are not visible. Instead: the mod's own FPS counter (menu, or `[menu] FpsCounter=1`), OBS window or
  display capture; a frame rate limit set in RTSS still limits the game's real frames. With frame generation off
  these overlays work as usual.
- Steam overlay with frame generation: it appears about 2 seconds after Shift+Tab (without frame generation about
  0.2 s), because Steam needs that long to start drawing into the game window again. A second Shift+Tab during that
  wait is ignored, and pressing it right after the overlay appears closes it again. Steam notifications and the Steam
  FPS counter are not visible.
- With ReShade and FSR frame generation, effects that change the colour of the HUD differently from the scene (e.g.
  Daltonize, DisplayDepth with blending, depth of field) can leave a faint coloured fringe next to the crosshair;
  UIMask with a widened or blurred mask leaves a faint halo around the HUD.
- Animated water: with FSR still a little softer than without the mod. Checked on a few places only (not Xen or
  Blue Shift water).
- DXVK HDR-mod: with frame generation on, the shown image is still 8-bit (dark areas can band). **HDR output is not
  supported yet.**
- Security-camera monitors: ghost trails behind objects moving in the camera image were reported but could not be
  reproduced. If you still see them, please report the place.
- Frame generation: a thin halo around the weapon and hands during fast turns; FSR frame generation 3×–6× can double
  very fast effects (e.g. the tau cannon beam).
- Thin shiny edges (e.g. on the weapon) can shimmer slightly with DLSS / FSR.
- With DLSS frame generation the driver uses its own frame generation preset (overrides may not apply).
- Tested on one PC only (RTX 5080). AMD, Intel and other NVIDIA cards are not verified.
- Everything listed in `README.md` under "Known limitations" still applies.

## Tested
- On one PC (RTX 5080, 2560×1440, 165 Hz VRR): Steam overlay with DLSS frame generation and FSR frame generation,
  water with FSR and DLSS presets K / M, ReShade for Direct3D 9 with FSR frame generation and DLSS frame generation
  and several effects (MXAO, depth of field, sharpening, LUT, colour grading, Daltonize, DisplayDepth, UIMask), dark
  areas with DXVK HDR-mod (`rgba16_sfloat` and `rgba16_unorm`), Alt+Tab checked on screen without frame generation,
  with DLSS frame generation adaptive, FSR adaptive and while switching frame generation. Final build (short runs):
  DLSS with Alt+Tab, FSR with FSR frame generation 2×, DLSS with DLSS frame generation 2× and Alt+Tab, all with ReShade
  in front. No self-check warnings in the log.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.2.6.zip`: `b8758d9f204c248b128fc2e798b94089c9ecf5275698d5017e16a54ed5a5b1bd`

VirusTotal: 0 / 66 (https://www.virustotal.com/gui/file/b8758d9f204c248b128fc2e798b94089c9ecf5275698d5017e16a54ed5a5b1bd)
