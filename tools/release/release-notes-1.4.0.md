# bms-dlss 1.4.0

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

## Changes since 1.3.0
- Fixed for the Steam public beta of Black Mesa (build 27526170): motion vectors of moving objects work again, so the
  tram, moving signs and other moving things stay sharp with DLSS (GitHub #1). The beta stores scene depth in a
  different format; the mod now accepts both, so it works on the beta and on the normal branch.
- Fixed: at native resolution (DLAA / FSR Native AA) the floor in the light of lamps and glowing objects could
  flicker with small black spots (GitHub #3). `[upscale] LightJitterFix=1` (default); `0` = off.
- Laser beams (Lambda labs, Xen, tripmines, turrets) keep their look with DLSS and FSR. Before, the upscaler smoothed
  the moving beam and it looked calmer or more smeared than in the game, mostly with presets K and M. DLSS now uses only
  the current frame on the beams and FSR gets them in its reactive mask. Only the bright part of the beam is marked,
  so walls behind the beams keep a clean image. `[upscale] LaserFix=1` and `LaserMaskMin=0.35` (defaults); `LaserFix=0`
  = off. Also works in Black Mesa: Blue Shift, which uses the same beam textures.
- Conveyor belts and other scrolling textures (flowing slime, energy shields on Xen) are no longer smeared with DLSS.
  The mod gives DLSS motion vectors for the moving texture, and the fence fix for standing still skips pixels that
  move on screen, so a running belt stays as sharp as with FSR. `[upscale] ScrollFix=2` (default, needs
  `[mv] ObjectMV=1`). Where that is not possible (the slime river with its wave layer) and with FSR, the surface gets
  the same treatment as water; `ScrollFix=1` does that everywhere, `0` = off.

## Known issues
- DLSS preset K: laser beams ripple while you move and can leave faint outlines of the walls behind them. This comes
  from preset K itself (the same with `[upscale] LaserFix=0`); presets L, M and FSR look fine there.
- Visible steps in dark grey gradients (e.g. in dark tunnels) come from the game. They look the same with the mod
  switched off (Alt+F8).
- DLSS: while you move, fences and wire mesh ripple a little more than with FSR, mostly when moving sideways and with
  frame generation; after you stop they take a moment (about 16 real frames) to settle.
- Frame generation: a faint halo around the weapon and hands during fast turns remains; FSR frame generation 3×–6× can
  double very fast effects (e.g. the tau cannon beam).
- **Overlays do not work with frame generation:** RivaTuner / MSI Afterburner (RTSS) on-screen display, DXVK HUD and
  OBS "game capture". Instead: the mod's own FPS counter (menu, or `[menu] FpsCounter=1`), OBS window or display
  capture. With frame generation off these overlays work as usual.
- DXVK HDR-mod: with frame generation on, the shown image is still 8-bit. **HDR output is not supported yet.**
- Tested on one PC only (RTX 5080). AMD, Intel and other NVIDIA cards are not verified.
- Everything listed in `README.md` under "Known limitations" still applies.

## Tested
- On one PC (RTX 5080, 165 Hz VRR) at 2560×1440, on the Steam public beta (build 27526170): the tram with preset M,
  laser beams on Xen with presets K, L, M and FSR, the electric arcs in Anomalous Materials with preset K, a conveyor
  belt with presets K and M against FSR, the floor flicker next to lights, fences with DLSS frame generation 2×.
- Complete 1.4.0 build, same PC: DLSS preset K, FSR with FSR frame generation 2×, DLSS preset M with DLSS frame
  generation 2×, Alt+Tab, the new options at their defaults. No crash and no errors in the logs (the only warning is
  that this game build is newer than the ones the mod was checked on).

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. All fixes also work with an older installed `bms_dlss.ini` (missing keys use the defaults); new options are only
described in the `bms_dlss.ini` inside the zip. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use
the mod in multiplayer.

SHA256 of `bms-dlss-1.4.0.zip`: `a54cee127397decb697032e6a9309669484ad819c524232ee7ab6b2758ad4afe`

VirusTotal: 0 / 65 (https://www.virustotal.com/gui/file/a54cee127397decb697032e6a9309669484ad819c524232ee7ab6b2758ad4afe)
