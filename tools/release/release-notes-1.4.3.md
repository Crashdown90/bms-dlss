# bms-dlss 1.4.3

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

A small update after 1.4.2. If your `bms_dlss.ini` has no decimal commas in it, you will probably not notice a
difference.

## Changes since 1.4.2
- Fixed: a decimal comma in `bms_dlss.ini` (`0,75` instead of `0.75`) was not read correctly in a few settings. In
  `[upscale] WaterReactive` it counted as 0 and turned off the water fix for FSR. Both spellings now work there and in
  `[fg] AutoUpHold`, `AutoDownHold`, `AdaptMarginMs` and `[dlaa] Stabilize...`. If `WaterReactive` is empty or not a
  number, the mod uses the default `0.75`.
- With FSR and frame generation, the mod calculated motion vectors twice whenever the game drew water, a laser, a live
  camera monitor or a scrolling texture. Now it does that only when the game draws an electric arc or another beam with
  the same texture. The image stays the same. This saves a little GPU time; I haven't measured how much.

Known issues are under "Known limitations" in `README.md`.

## Tested
- On one PC (RTX 5080, 165 Hz VRR), normal Steam branch.
- The electric arcs in Blue Shift look the same as in 1.4.2 with FSR and FSR frame generation. So does the water at the
  dam in Black Mesa.
- The final build also ran with DLSS preset K, FSR with FSR frame generation 2× and DLSS preset M with DLSS frame
  generation 2×, each with Alt+Tab. No crash, no errors or warnings in the logs.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. To update, do the same over the old version. Your
settings are kept. Don't copy single files by hand, because 1.4.3 does not work together with files from older versions.
Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.4.3.zip`: `997bfe0ea1e5d44f00dc000e89a14d6e7958d9c43f922a0550d5a7b88c2e646c`

VirusTotal: 0 / 67 (https://www.virustotal.com/gui/file/997bfe0ea1e5d44f00dc000e89a14d6e7958d9c43f922a0550d5a7b88c2e646c)
