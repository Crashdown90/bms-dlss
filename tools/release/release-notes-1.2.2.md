# bms-dlss 1.2.2

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

## Changes since 1.2.1
- **Black Mesa: Blue Shift from the Add-ons menu.** Switching the game there restarts the engine inside the running
  process, with a new window and a new graphics device. The mod kept waiting for the old one, so it stayed off in Blue
  Shift and also after switching back to Black Mesa. (DXVK was never the problem: Blue Shift still runs on DXVK.)
  The mod now notices the switch and starts the game again as a fresh process with the same options. It takes about as
  long as the switch itself, and DLSS / FSR and frame generation work in both games. The game is only closed once the
  restart has been taken over. Turn it off with `[bridge] RelaunchOnGameSwitch=0` (then the mod stays off after a
  switch, as before).
- **Endgame chapter: black background while G-Man speaks.** In that scene the game renders G-Man and the background
  separately, clears the screen and only then blends them. The mod took the cleared screen for the finished scene and
  wrote it over the background. It now waits for the blended image. Tested with DLAA, DLSS Quality / Performance and FSR,
  with and without frame generation.

## Not verified
- Tested on one PC only (RTX 5080, 1440p, 165 Hz VRR); see `README.md` for the full list.
- The game was started directly (`bms.exe -steam`) in the tests, not with Play in the Steam client. After the restart
  on a game switch, Steam's overlay and playtime tracking were not checked.

## Known limitations
- Switching games in the Add-ons menu closes and restarts the game process.
- **HDR: not supported yet. This release does not change anything about HDR.** With DXVK HDR-mod the mod works, but:
  - DLSS / FSR upscaling and frame generation work in 8-bit SDR. With Windows HDR on, everything above SDR white is
    clipped in the upscaled image and in generated frames.
  - NVIDIA DLSS frame generation cannot produce HDR frames in the format HDR-mod uses (scRGB). Full HDR with DLSS frame
    generation needs a different output path that is not done.
  - With HDR-mod's back buffer upgrade and Windows HDR off, the picture is darker, also without this mod
    (experimental fix without frame generation: `[debug] HdrSdrEncode=1`).
  - HDR output for upscaling and FSR frame generation is being worked on and is not in this release.
- Everything listed for 1.2.1 still applies.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.2.2.zip`: `71f05a0dc5bccda3879500bbee3132ea518046ea412ddf90c986ae9efb67abd7`

VirusTotal: 0 / 66 (https://www.virustotal.com/gui/file/71f05a0dc5bccda3879500bbee3132ea518046ea412ddf90c986ae9efb67abd7)

## Known issues (found after release)
- **Lens flares / sun glare flicker with DLSS and FSR** when the light source is partly covered (e.g. at the edge of a wall); the flicker also shows on the area around the glare. This affects all versions. Workaround: turn off lens flares in the game's video settings. A fix is planned.
- **The experimental F4 power saving modes (lower render resolution) will be removed in the next version.** In this engine the image is much blurrier than DLAA, and lights, shadows and effects don't match everywhere. Please use DLAA (default) or supersampling (Alt+F3).
