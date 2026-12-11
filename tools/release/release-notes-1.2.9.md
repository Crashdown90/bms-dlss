# bms-dlss 1.2.9

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

## Changes since 1.2.8
- **Fixed: bright / dark halo around the weapon with DLSS preset K** when turning, with and without the flashlight (#5).
  It came from the flashlight fix in 1.2.8: the dark weapon was counted into the lighting that is divided out of the
  image around it. The weapon no longer changes the brightness of the scene around it.
  `[dlaa] LightDemodWeapon`: `2` = default, `0` = as in 1.2.8.
- **DLSS frame generation: the thin line next to the weapon is much fainter** when turning. The soft edge of the weapon
  now moves with the weapon in generated frames, not with the background. Costs about 0.1 ms per generated frame. `[fg] DlssgWeaponEdge`: `2` = default, `0` = as in 1.2.8.
- **Fixed: grey smudges behind the weapon with DLSS preset K** (faint copies of the weapon on the wall when turning),
  mostly seen with frame generation. Where the wall was behind the weapon in the previous frame, DLSS now drops its old
  history. On automatically with preset K (the default).
  `[dlaa] WeaponTrailFix`: `-1` = auto (default, preset K only), `0` = off, `1`–`4` = with every preset.
- **Fixed: uneven motion with the upscaler turned off and frame generation on** (fixed multiplier). The game then ran
  without any FPS limit and frames reached the screen irregularly. It now keeps the output FPS cap (at most just below
  the monitor refresh rate) whenever frame generation is on but cannot generate, also in the game's Esc menu with the
  upscaler off.
- **Fences and fine wire mesh no longer ripple with DLSS presets L and M while you stand still, and ripple less while
  you move:** at 3840×2160 by about a third when walking forward and back and by about a fifth to a quarter when walking
  sideways. On automatically with L and M only; preset K and FSR are not touched. Costs up to 0.5 ms of GPU time per
  frame and about 300 MB of video memory at 3840×2160 (about 130 MB at 2560×1440).
  `[dlaa] Stabilize` (standing still) and `StabilizeMove` (moving): `-1` = auto (default, L and M only), `0` = off,
  `1` = with every DLSS preset.

## Known issues
- Frame generation: a faint halo around the weapon and hands during fast turns remains; FSR frame generation 3×–6× can
  double very fast effects (e.g. the tau cannon beam).
- DLSS presets L and M: while you move, fences and wire mesh still ripple a little more than with FSR, mostly when
  moving sideways, and frame generation makes it easier to see. While moving, mid-sized texture detail loses a few
  percent of contrast and slow, soft changes (smoke, light) can lag by a few frames; `[dlaa] StabilizeMove=0` turns
  that part off.
- Flashlight fix with preset K: the trail is much weaker, but not always completely gone, and it costs some FPS while
  moving (see `README.md`). `[dlaa] LightHistoryFix=0` turns it off.
- **Overlays do not work with frame generation:** RivaTuner / MSI Afterburner (RTSS) on-screen display, DXVK HUD and
  OBS "game capture". Instead: the mod's own FPS counter (menu, or `[menu] FpsCounter=1`), OBS window or display
  capture. With frame generation off these overlays work as usual.
- Steam overlay with frame generation: it appears about 2 seconds after Shift+Tab; Steam notifications and the Steam
  FPS counter are not visible (#3).
- DXVK HDR-mod: with frame generation on, the shown image is still 8-bit. **HDR output is not supported yet.** The fence
  fix for L and M does not run when HDR-mod upgrades the scene to a 16-bit format.
- Tested on one PC only (RTX 5080). AMD, Intel and other NVIDIA cards are not verified.
- Everything listed in `README.md` under "Known limitations" still applies.

## Tested
- On one PC (RTX 5080, 165 Hz VRR): the halo around the weapon with preset K at 2560×1440 and 3413×1920 (DLDSR) with the
  crowbar, also checked by eye at 2560×1440. The line next to the weapon and the smudges with the crowbar and DLSS frame
  generation 2× at 2560×1440, also by eye. Motion with the upscaler off at 2560×1440 with DLSS frame generation 2× and
  adaptive and FSR frame generation 2×: long gaps between shown frames fell from 8–13 % to about 1 % with 2×. The fence
  with presets K, L, M and FSR at 3840×2160 (DLDSR), standing still also checked by eye with DLSS and FSR frame
  generation, moving by eye with preset L and DLSS frame generation 2×.
- Complete 1.2.9 builds, same PC: DLSS presets K, L and M, FSR, DLSS frame generation 2× and adaptive, FSR frame generation 2×;
  switching preset, upscaler and resolution while playing; 58 Alt+Tab returns at 2560×1440 checked on the screen. No
  crash and no warning in the logs. With the upscaler off at 3840×2160 and DLSS frame generation 2×, long gaps between
  shown frames fell from 4.0 % to 1.3–1.6 %. With L and M the fence flickers more than 90 % less while standing still.
  With preset K and no frame generation, FPS is about 2–3 % lower than in 1.2.8.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. All fixes also work with an older installed `bms_dlss.ini` (missing keys use the defaults); new options are only
described in the `bms_dlss.ini` inside the zip. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use
the mod in multiplayer.

SHA256 of `bms-dlss-1.2.9.zip`: `5cd8a9901d17c78a56a519c3f8151d8eef5d8038cfbe0a5194dd18ab38c2786b`

VirusTotal: 0 / 66 (https://www.virustotal.com/gui/file/5cd8a9901d17c78a56a519c3f8151d8eef5d8038cfbe0a5194dd18ab38c2786b)
