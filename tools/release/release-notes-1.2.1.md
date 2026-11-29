# bms-dlss 1.2.1

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

## Changes since 1.2.0
- **No more freeze when switching the DLSS preset while playing.** The first switch to a preset (e.g. L → K) could freeze
  the game for several seconds while the NVIDIA library prepared it. The new DLSS feature (and FSR context) is now
  created in the background and the game keeps running. While the library is busy, the image is upscaled
  with a simple stretch for that moment (slightly softer, no freeze). Frame generation keeps running. Turn it off
  with `[debug] AsyncCreate=0`.
- **Newer DXVK versions:** any DXVK 3.x is accepted (the check only recognised strings like `v3.1.1`, so `v3.2` turned the
  mod off). DXVK 3.2 was tested side by side with the game's 3.1.1: same frame rate and pacing. 2.x stays behind
  `[bridge] AllowUnknownDxvk=1` (untested).
- **DXVK HDR-mod (render target / back buffer upgrades):** upscaling and frame generation now work when the game's
  render targets and back buffer are upgraded to RGBA16F (tested with HDR-mod v0.3.4). Before, the upscaled image was
  garbage. A crash of HDR-mod in the game's menu with render target upgrades is avoided as well.

## Not verified
- Tested on one PC only (RTX 5080, 1440p, 165 Hz VRR); see `README.md` for the full list.
- The background DLSS creation was tested with an artificial multi-second delay inside the NVIDIA library; the original
  long freeze could not be reproduced on the test PC.
- HDR-mod with Windows HDR on (HDR output) and HDR-mod with frame generation on screen (only logs and frame rates).

## Known limitations
- With HDR-mod, the upscaler and frame generation still work in 8-bit SDR: with Windows HDR on, values above SDR white are
  clipped in the upscaled scene and in generated frames. Full HDR output through the mod is not done yet.
- With HDR-mod's back buffer upgrade and Windows HDR off, the picture is darker, also without the mod (HDR-mod shows linear
  values as sRGB). The experimental `[debug] HdrSdrEncode=1` brings it close to normal brightness without frame
  generation.
- Everything listed for 1.2.0 still applies.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.2.1.zip`: `51469f8d21b42bd7b9596e00bd16890fb370f28f5eac00e92d553def67e5c1cd`

VirusTotal: 0 / 66 (https://www.virustotal.com/gui/file/51469f8d21b42bd7b9596e00bd16890fb370f28f5eac00e92d553def67e5c1cd)
