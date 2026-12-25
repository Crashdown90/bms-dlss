# bms-dlss 1.4.4

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

For FSR this update fixes waterfalls, electric arcs and shimmering fine patterns. For frame generation it fixes dropped
frames and the Steam overlay. The mouse also works again after Alt+Tab in a case that 1.2.7 missed.

## Changes since 1.4.3
- Waterfalls, spray and other fast particles no longer tear into ragged streaks with FSR (GitHub #3). FSR gets no motion
  for them from the game, so it dragged the drops along. Now the mod marks them and FSR relies more on the current frame
  there. I compared a waterfall in Blue Shift and one on Xen: the drops look much closer to the game without the mod.
  Smoke, sparks and fire are marked too. When a scene has more than 64 smoke or spray particles at once (the clouds in
  one menu background have 200), the mod leaves those alone, because marking them costs GPU time. `[upscale]
  ParticleFix=1` (default); `2` = always mark all of them, `0` = as before.
- Electric arcs made of particles (loose cables and electrified water in Blue Shift) stay whole with FSR. In 1.4.3 only
  torn dots were left of them. DLSS preset K dimmed them and lost thin branches; now it keeps about as much of them as
  FSR does.
- Fine patterns in the distance stay calm with FSR while you stand still, for example the striped screens in the main
  menu and wire mesh. DLSS already had this (`[dlaa] Stabilize=-1`), now it runs with FSR too. It uses about 130 MB of
  video memory at 2560×1440 and about 300 MB at 3840×2160.
- Flowing water with DLSS preset K no longer looks slowed down while you stand still (checked in the canal in Blue
  Shift). The same averaging took the moving water for flicker.
- Frame generation no longer drops frames when the NVIDIA driver routes the mod's output through DXGI. On my PC that
  cost 31 to 101 of about 780 frames every 5 seconds, which you could see as stutter. Now it is 0 to 4.
- Fixed another case of the mouse not turning the camera after Alt+Tab while the keyboard still worked. Windows
  sometimes tells the minimized game that it is active again, and the game then ignored the real return. The mod now
  catches this.
- The Steam overlay stays open with frame generation (GitHub #3). Steam sometimes closed it about 2.5 seconds after
  Shift+Tab, or it kept flashing on and off. If it closes by itself, the mod opens it again, so you may see it blink
  once (`[fg] OverlayReopen=1`, default; `0` = off).
- Shift+Tab also opens the Steam overlay while the mod menu is open, and the menu no longer reacts to keys you press
  in the overlay.

Known issues are under "Known limitations" in `README.md`.

## Tested
- On one PC (RTX 5080, 165 Hz VRR), normal Steam branch.
- Compared with 1.4.3 on wire mesh, the flashlight and the weapon in hand, standing still and moving sideways: DLSS
  presets K, L and M look the same. With FSR the mesh is calmer while you stand still and the same while you move.
- The menu background with the most smoke (200 particles) costs about 0.2 ms more GPU time per frame with FSR than in
  1.4.3. I measured no difference in FPS at the 157 FPS cap.
- I went through the reported places on screen (arcs, waterfalls, canal, main menu) at 1920×1080 with FSR and no
  extra scaling, and compared them with DLSS.
- 58 Alt+Tabs without frame generation and with FSR and DLSS frame generation: the image, mouse and frame rate came
  back each time. In 6 more openings of the Steam overlay, Steam closed it by itself 4 times and the mod brought it
  back each time.
- Not tested: AMD cards, HDR and more than one monitor.
- The final build also ran with DLSS preset K, FSR with FSR frame generation 2× and DLSS preset M with DLSS frame
  generation 2×, each with Alt+Tab. No crash, no errors or warnings in the logs.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. To update, do the same over the old version. Your
settings are kept. Don't copy single files by hand, because 1.4.4 does not work together with files from older versions.
Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.4.4.zip`: `1270d913b1ae02eb2b1d7fc4aec2d6aee97715ab02c462843c6e779701091a6a`

VirusTotal: [1 / 68](https://www.virustotal.com/gui/file/1270d913b1ae02eb2b1d7fc4aec2d6aee97715ab02c462843c6e779701091a6a). Only Bkav Pro flags the zip, as it did with 1.4.1 and 1.4.2, most likely a false positive.
