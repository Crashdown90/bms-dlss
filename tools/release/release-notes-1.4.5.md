# bms-dlss 1.4.5

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

This update fixes shimmering crystals in Gonarch's arena with FSR, which 1.4.4 caused, shimmering wire mesh and other
thin details with DLSS preset K, and energy beams that faded with FSR or smeared with DLSS preset M. DLSS also comes
back by itself after a failure.

## Changes since 1.4.4
- DLSS and FSR take a little less GPU time, because the mod did some work on every frame that didn't change the image.
  With preset L at 3840×2160 the game went from 90 to 92 FPS, with FSR from 147 to 152 (RTX 5080, standing still,
  frame generation off).
- With FSR, distant crystals and grass in Gonarch's arena no longer shimmer while you stand still. The particle fix
  from 1.4.4 caused it, because it also marked the glowing fog in front of them. Fog and smoke are now left alone.
  Water drops, spray, sparks and fire are still marked.
- Energy beams no longer fade with FSR (GitHub #3), most visibly the blue arcs in Office Complex. One of those arcs
  kept about 35 % of its brightness with FSR and about half with DLSS preset K. Now it keeps about 90 % or more with
  both.
- DLSS preset M no longer smears the pattern inside energy beams. I checked it on the teleport beam in the Vortigaunt
  village in Interloper.
- With DLSS preset K, wire mesh, cages and other thin details shimmer less while you move, and almost not at all right
  after you stop. The fix for the trail behind the flashlight mistook them for a changing light and kept throwing away
  their anti-aliasing history. The trail is still removed, and K runs about 3 % faster while you move.
- If DLSS fails while you play, the mod switches to FSR and tries DLSS again after 15 seconds, then after 1 and 5
  minutes. After that it stays on FSR until you change the upscaler, the preset or the resolution. Before, DLSS stayed
  off until you restarted the game.
- DLSS frame generation no longer turns off until a restart when it takes more than a minute to start, for example on
  a slow PC. The mod tries again after 10 seconds and gives up only after five failures in a row.
- When you change the resolution, the mod waits up to 30 seconds for a frame that is still being processed. It used to
  wait 2 seconds and then turn DLSS / FSR and frame generation off until a restart.
- With a fixed frame generation multiplier the game could stay 2 % below its frame cap. With 2× and a target of 157
  FPS that was 76.9 real FPS instead of 78.5.
- Fixed: on AMD and Intel cards without queue priority support, frame generation left out a Vulkan extension it needs
  and might not start. I found this in the code and don't have such a card to test it on.
- Enter and Del on a number item in the menu now always go back to the default. Before, nothing happened when the
  value was far from it.
- "All to defaults" in the menu now also resets `[fg] PreferencePct` and the DLSS input of presets K and L. It no
  longer turns the mod back on after you turned it off with Alt+F8.
- Removed a few unused test options. If your `bms_dlss.ini` still has them, the mod ignores them.

Known issues are under "Known limitations" in `README.md`.

## Tested
- On one PC (RTX 5080, 165 Hz VRR), normal Steam branch.
- A cage in Blue Shift (map bs_c3m1a) with preset K at 1920×1080, in the state right after you stop: the change from
  frame to frame went from 8.4 (1.4.4) to 0.9 on a 0 to 255 scale; with the flashlight fix turned off it is 0.8. The
  flashlight trail on a wall and in a corridor is the same as in 1.4.4.
- The crystals and grass in Gonarch's arena with FSR at 1920×1080, standing still: the change from frame to frame on
  the distant crystals went from 3.15 (1.4.4) to 0.05 on a 0 to 255 scale; without the mod it is 0.10.
- Six places with waterfalls or spray, three on Xen and three in Blue Shift, at 1920×1080 with FSR, because some of
  the spray uses the same smoke texture. The drops look the same as in 1.4.4.
- Compared with 1.4.4 on wire mesh, the flashlight and the weapon in hand, standing still and moving sideways: DLSS
  presets K, L and M and FSR look the same, apart from the calmer wire mesh with preset K described above.
- Not tested: AMD and Intel cards, HDR and more than one monitor.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. To update, do the same over the old version. Your
settings are kept. Don't copy single files by hand. Files are not code-signed, checksums are in `SHA256SUMS.txt`. Do
not use the mod in multiplayer.

SHA256 of `bms-dlss-1.4.5.zip`: `443172c9485a8e0c93d9ad9a565727345c721853f96c005b37993d4693c8254e`

VirusTotal: [1 / 66](https://www.virustotal.com/gui/file/443172c9485a8e0c93d9ad9a565727345c721853f96c005b37993d4693c8254e). Only Bkav Pro flags the zip, as it did with 1.4.1, 1.4.2 and 1.4.4, most likely a false positive.
