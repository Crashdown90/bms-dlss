# bms-dlss 1.4.2

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

This update is mostly about FSR. The first two fixes come from Dollfinest97's reports in GitHub #3.

## Changes since 1.4.1
- Fixed: electric arcs were almost completely smoothed away with FSR and with DLSS preset K, for example at the
  electrified water in Blue Shift. With FSR and preset K they can still look somewhat fainter than without the mod.
  The default `[upscale] LaserFix=1` now covers them. If you set it to `3` because of this, you can set it back to `1`.
- Grilles with thin stripes flicker much less with FSR while you stand still, and about a third less while you walk.
  FSR mistook the stripes for a change in lighting and kept redrawing them. In exchange, light that
  switches on takes a few frames longer to settle. `[upscale] FsrShadingChange=0.3` (default); `1` = as before.
- Water with FSR shimmers about 40 to 50 % less while you stand still than in 1.4.1. While you walk its fine ripples are
  a little softer. The default of `[upscale] WaterReactive` is now `0.75` instead of `0.9`. Updates keep your
  `bms_dlss.ini`, so the mod reads `0.9` in it as `0.75`. For the old strength set `1`.
- Menu: the DLSS preset list no longer shows preset K twice.
- `README.md` now says more clearly that frame generation is off after installation, and what supersampling does
  compared to DLDSR.

Known issues are under "Known limitations" in `README.md`.

## Tested
- On one PC (RTX 5080, 165 Hz VRR), normal Steam branch. The arcs and the grille were checked in Blue Shift at the spots
  from the bug reports, at 1920×1080. While you stand still, the grille now flickers about four times less in
  the brightest moments of the flickering lamp there and about six times less in the dark.
- Water was measured at the dam in Black Mesa at 2560×1440 and at one spot in Blue Shift.
- The final build also ran with DLSS preset K, FSR with FSR frame generation 2× and DLSS preset M with DLSS frame
  generation 2×, each with Alt+Tab. No crash, no errors or warnings in the logs.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.4.2.zip`: `4a08da9342c5df6556c913563723b29f871a0e5efe04735bd3899034383cb04c`

VirusTotal: 1 / 65 (https://www.virustotal.com/gui/file/4a08da9342c5df6556c913563723b29f871a0e5efe04735bd3899034383cb04c). Only Bkav Pro flags it, most likely a false positive. It flagged 1.4.1 too, and I reported that one to Bkav.
