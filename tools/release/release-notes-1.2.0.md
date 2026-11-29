# bms-dlss 1.2.0

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation. Includes everything
from the 1.1.0 pre-release.

## New since 1.1.0
- **Steadier frame generation:** real and generated frames reach the screen at much more even intervals with 2×–4× and
  the adaptive modes (DLSS-G and FSR). On the test PC (NVIDIA, with administrator rights) uneven display
  intervals dropped from up to about 50 % to about 1 % or less. Costs about 0.5–2.5 ms of input latency at 2×–4×;
  5× and 6× trade some real frames for even pacing.
- **Automatic multiplier and adaptive modes go up to 4×** (`[fg] AutoMaxMultiplier`; an older ini with 6 is read as 4).
  5× and 6× stay available as a fixed multiplier.
- **Frame cap with a fixed multiplier:** when the game itself slows down for a moment (CPU spike, short hitch) and the
  GPU is not the limit, the cap usually (not always after the game's Esc menu) comes back at once instead of staying
  lower for tens of seconds. A real GPU overload is still handled as before. Input latency in the log is measured
  more accurately.
- **Frame generation at a resolution lower than the monitor** (e.g. 1920×1080 on a 2560×1440 monitor): the mod
  switches the monitor to the game resolution (temporarily, nothing is saved), so every frame is shown by a direct
  flip. Before, the game stayed a small window in the middle of the desktop and many frames were skipped. The desktop
  mode comes back on Alt+Tab and on exit. Turn it off with `[present] FgModeSwitch=0`.
- **Adaptive modes:**
  - Fixed: DLSS-G adaptive could get stuck generating from a low real frame rate when the game's GPU counter stopped
    working. It no longer falls back to "always generate", and the counter is reopened.
  - When it is unsure whether the game reaches the target alone, the mode briefly tries real frames only instead of
    generating for good.
  - The DLSS-G adaptive lock remembers a failed step longer (up to 10 min): fewer periodic hitches.
- **Menu cleanup:** the Common page keeps only the basics (Image, Frame Generation, Performance), everything else is
  on the Advanced page. Enter sets a number item to its default, "(recommended)" marks the default where it applies
  ("Balanced" is now "Auto (recommended)"), help texts are rewritten and corrected (the cut-off help of Latency
  reduction is fixed).
- **Latency reduction** (`[latency] Mode=1`) stays on by default and is marked as recommended.
- `[latency] SampleSync` stays off by default and is not recommended (visible stutter with FSR). If you turned it on in
  1.1.0, turn it off: Advanced → Latency in the menu, or `SampleSync=0` in `bms_dlss.ini`.

## Not verified
- Tested on one PC only (RTX 5080, 1440p, 165 Hz VRR). Other GPUs: AMD, Intel and other NVIDIA cards (DLSS-G
  adaptive on RTX 50 only, others fall back to FSR adaptive).
- Monitors without VRR; 4K with the adaptive modes; the monitor mode switch with other resolutions than 1920×1080 on
  2560×1440 and with more monitors.
- Adaptive modes when the game alone runs just below the target (about 75–85 % of it).
- A Windows account without administrator rights (only emulated), including the steadier pacing without administrator
  rights at the default cap. Slow PCs were only emulated as well.
- Alt+Tab with frame generation at a resolution other than the desktop (not checked on screen).

## Known limitations
- The steadier frame pacing needs an NVIDIA GPU and administrator rights (`[fg] GamePresentPriority`). Without them
  frames are shown much as in earlier versions (measured only with a target above the refresh rate).
- At a resolution other than the desktop, frame generation turned on while playing starts only after a game restart
  (start the game with frame generation on). The screen may go black for up to about a second when the monitor mode
  switches (Alt+Tab, exit).
- Thin halo around the weapon and hands with frame generation during fast turns.
- FSR 3×–6× blends very fast effects (tau cannon beam).
- After Alt+Tab while the game does not respond (long loading), its last image stays until the game minimizes.
- If the game image stays on the screen after Alt+Tab, set `[present] DxvkFse=0` and please report it with the log.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. Over an older version just do the same, settings are
kept. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.2.0.zip`: `8a2f9d9a35a33ea6b2e932dd9c0b6a3045d18e5242cb7a6ebdea848b6eb3d773`

VirusTotal: 0 / 67 (https://www.virustotal.com/gui/file/8a2f9d9a35a33ea6b2e932dd9c0b6a3045d18e5242cb7a6ebdea848b6eb3d773)
