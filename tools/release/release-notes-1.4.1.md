# bms-dlss 1.4.1

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

This is a small update that fixes a bug I introduced in 1.4.0.

## Changes since 1.4.0
- Fixed: on Xen, edges seen through force fields (pipes, grids, cables) shimmered, mostly with FSR (GitHub #3). The new
  scrolling texture fix in 1.4.0 also marked the see-through force field, and that turned off the smoothing for
  everything behind it. See-through layers are now left alone, as in 1.3.0. Conveyor belts and the slime river are still
  handled as in 1.4.0. If you set `[upscale] ScrollFix=0` because of this, you can set it back to `2`.
- "Jitter phases" is no longer in the menu. Fences are less stable with anything other than the default 8. If you
  changed it before, set `[jitter] Phases=8` in `bms_dlss.ini`.

Known issues are the same as in 1.4.0, see "Known limitations" in `README.md`.

## Tested
- On one PC (RTX 5080, 165 Hz VRR) at 2560×1440, normal Steam branch. In the Interloper spot from the bug report with
  FSR and a still camera, edges behind the force field now change about 45 % less from frame to frame than with 1.4.0.
- Also DLSS preset K, FSR with FSR frame generation 2× and DLSS preset M with DLSS frame generation 2×, each with
  Alt+Tab. No crash, no errors or warnings in the logs.
- The final 1.4.1 build was not run on the Steam public beta. The part that makes the mod work there did not change
  since 1.4.0.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.4.1.zip`: `06285e6274ea03114707cec9e93bad50ce6e5276681e3b8685a932a224011255`

VirusTotal: 1 / 67 (https://www.virustotal.com/gui/file/06285e6274ea03114707cec9e93bad50ce6e5276681e3b8685a932a224011255). Only Bkav Pro flags it, most likely a false positive: the file it reports (bms_dlss_helper.exe) has the same code as in 1.4.0, only the version number and the build date differ.
