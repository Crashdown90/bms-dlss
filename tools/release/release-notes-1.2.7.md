# bms-dlss 1.2.7

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

## Changes since 1.2.6
- **Grass and other thin things standing in water no longer shake** with DLSS and FSR. The water mask added in 1.2.6
  caught their edges differently every frame; it now keeps a few pixels away from them (`[upscale] WaterEdge=3`,
  default; `0` = as in 1.2.6). Costs about 0.1 ms per frame.
- **Fixed: after Alt+Tab the mouse sometimes stopped turning the camera** while the keyboard still worked, until the
  next Alt+Tab. When the game minimizes its window after Alt+Tab, Windows sometimes activated the minimized game
  window itself, and the game then never turned its mouse input back on. The window is now minimized without
  activating another window (`[present] MinimizeNoActivate=1`, default; `0` = as in 1.2.6).
- Two test options for the Steam overlay with frame generation (#3), both off by default, so nothing changes unless
  you turn them on: `[debug] KeepPresentWindow=1` (the frame generation window is reused instead of created again) and
  `[debug] HelperNoSteamOverlay=1` / `2` (no Steam overlay inside the mod's helper process). Descriptions are in
  `bms_dlss.ini`.

## Known issues
- **Overlays do not work with frame generation:** RivaTuner / MSI Afterburner (RTSS) on-screen display, DXVK HUD and
  OBS "game capture". With frame generation on, the mod shows the frames itself, so overlays that draw into the
  game's image are not visible. Instead: the mod's own FPS counter (menu, or `[menu] FpsCounter=1`), OBS window or
  display capture; a frame rate limit set in RTSS still limits the game's real frames. With frame generation off
  these overlays work as usual.
- Steam overlay with frame generation: it still appears about 2 seconds after Shift+Tab (without frame generation
  about 0.2 s), because Steam needs that long to start drawing into the game window again. A second Shift+Tab during
  that wait is ignored, and pressing it right after the overlay appears closes it again. Steam notifications and the
  Steam FPS counter are not visible.
- Water: things seen through the water surface (the bottom, submerged parts of plants) are not anti-aliased and can
  look pixelated, because the surface is drawn without the upscaler's history. With FSR the water itself is still a
  little softer than without the mod. Checked on a few places only (not Xen or Blue Shift water).
- With ReShade and FSR frame generation, effects that change the colour of the HUD differently from the scene (e.g.
  Daltonize, DisplayDepth with blending, depth of field) can leave a faint coloured fringe next to the crosshair;
  UIMask with a widened or blurred mask leaves a faint halo around the HUD.
- DXVK HDR-mod: with frame generation on, the shown image is still 8-bit (dark areas can band). **HDR output is not
  supported yet.**
- Frame generation: a thin halo around the weapon and hands during fast turns; FSR frame generation 3×–6× can double
  very fast effects (e.g. the tau cannon beam).
- Thin shiny edges (e.g. on the weapon) can shimmer slightly with DLSS / FSR.
- With DLSS frame generation the driver uses its own frame generation preset (overrides may not apply).
- Tested on one PC only (RTX 5080). AMD, Intel and other NVIDIA cards are not verified.
- Everything listed in `README.md` under "Known limitations" still applies.

## Tested
- On one PC (RTX 5080, 2560×1440, 165 Hz VRR): grass in water at the dam with DLSS and FSR (also checked by eye),
  DLSS frame generation 2× with the change; the mouse after Alt+Tab in 62 Alt+Tabs without frame generation, with DLSS
  frame generation 2× and adaptive (away 5–60 s, return by Alt+Tab and by switching straight to the game window), Alt+Tab checked on screen. The
  Steam overlay test options with DLSS and FSR frame generation. Final build (short runs): DLSS with Alt+Tab, FSR with
  FSR frame generation 2×, DLSS with DLSS frame generation 2× and Alt+Tab, all with ReShade in front, the mouse turns
  the camera after returning. No self-check warnings in the log.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.2.7.zip`: `341a88c3c162e6f974fc5b4de099b408cb0153e4e26acee3dac854ec6caa61e4`

VirusTotal: 0 / 63 (https://www.virustotal.com/gui/file/341a88c3c162e6f974fc5b4de099b408cb0153e4e26acee3dac854ec6caa61e4)
