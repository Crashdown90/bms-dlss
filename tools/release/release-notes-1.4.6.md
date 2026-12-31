# bms-dlss 1.4.6

Unofficial mod for Black Mesa (Steam, Windows): NVIDIA DLSS / DLAA, AMD FSR and frame generation.

This update calms the flickering of grates over flowing water and of the fleshy walls on Xen (both reported in GitHub #3),
keeps see-through fences together and makes the static on TV sets much sharper with FSR. The installer now puts the image fixes
back to their defaults every time it runs, so everyone plays with the same ones.

## Changes since 1.4.5
- Every time `install.bat` runs, it sets the image fixes in `bms_dlss.ini` back to their defaults, so everyone has the same
  ones. Your menu settings and hotkeys stay. The installer lists what it changed and keeps your old file as
  `bms_dlss.ini.before-1.4.6`.
- Grates, railings and footbridges in front of flowing water flicker much less with FSR (GitHub #3). A little grain
  remains, and the edges are jagged while you move. Most flowing water and waterfalls are softer with FSR than in 1.4.5
  and in places look slower, also where nothing stands in front of them. `[upscale] ScrollReactive=1` brings back the
  1.4.5 behaviour.
- The river in Gonarch's arena no longer shimmers in the distance with DLSS. The change covers other rivers and pools too,
  and it calmed the grate above the water in Blue Shift. The water is softer, and with preset K it looks slower.
  `[upscale] ScrollWaterDlss=0` brings back the 1.4.5 behaviour.
- Algae floating on the water in the swamp in Blue Shift no longer shimmers with DLSS while you stand still. With preset K
  it floats more slowly than without the mod and is a little softer. With FSR it is calmer too, but slower and softer than
  in 1.4.5.
- Water with foam or scum on it in Blue Shift, for example the lake in the basalt cave, no longer shimmers in the distance
  with DLSS while you stand still. It is softer and flows more slowly in exchange, most of all with preset K.
- The fleshy walls on Xen in Blue Shift flicker much less, mostly while you stand still (GitHub #3). Standing still with L
  and M, they still flicker up to about twice as much as without the mod. With FSR and K their surface moves more slowly
  than without the mod, and with FSR it is a little softer while you move.
- See-through fences and grates that used to fade or lose whole patches while you move hold together better. Wires and other
  fences look about the same as before.
- Some plants in the wind shimmer less, mostly in Blue Shift (GitHub #3). With FSR and preset K they are a little
  softer there.
- The static on TV sets is much sharper with FSR. By eye it looks nearly the same as without the mod. Other screens have
  not changed.
- Glossy floors shimmer much less while you stand still. With preset K they are a little softer while you move.
- With preset K, walls under the siren and in the tram are less grainy while you move with the flashlight off. The fix for
  the flashlight trail caused that. It now runs, and costs frame rate, only while the flashlight is on (`[dlaa]
  LightFlashOnly=0` = always, as in 1.4.5). The price is a little less fine detail on the ground and plants in some places
  while you move.
- Blue Shift crashed right after the map loaded in 3 of my 155 or so starts. The mod now skips the memory clean-up in
  which the game crashed. I can't trigger the crash on demand, so I don't know for sure that it is gone.
- The menu no longer recommends DLSS preset K. It says what each preset does well and badly. K is still the default.
- Removed from the menu and from `bms_dlss.ini`: `[latency] SampleSync` and "Depth for DLSS" (`[dlaa] DepthMode`, Alt+F5),
  along with several other test options. If your file still has them, the mod ignores them.
- Update with `install.bat`, not by copying single files.

## Known issues in short
I can't fix everything from outside the game, and a few things look worse with the mod than without it. These are the
issues you are most likely to notice. At a low frame rate they can stand out more. The full list is under [Known
limitations](https://github.com/Crashdown90/bms-dlss#known-limitations).

- Animated surfaces look slower or softer than without the mod: flowing water, the light patterns that water throws on
  walls, the fleshy walls on Xen. DLSS preset K shows it most.
- With DLSS preset K, smoke and fog look blotchy while you move. L and M draw them better.
- Bits of debris floating in the air are blurred while you move with FSR and preset K.
- Grass, thin wires and fences still shimmer or ripple while you move, with DLSS and with FSR. Fences ripple most with presets L
  and M.
- Small glowing dots (sparks, flies) fade or disappear with DLSS and with FSR.
- With preset K, the flashlight can leave a faint trail, and in daylight some surfaces look blotchy from certain angles
  while it is on.
- With frame generation, there is a faint halo around the weapon when you turn fast, and overlays such as RivaTuner or OBS
  game capture are not visible.
- HDR output is not supported yet.

## Tested
- On one PC (RTX 5080, 165 Hz VRR), normal Steam branch.
- 44 places in Black Mesa and Blue Shift and 23 rows of plants in a test scene, at 1920×1080 and 60 FPS, standing still
  and moving, with FSR and DLSS presets K and M, compared with 1.4.5. Apart from the softer and slower water and plants
  described above, I found two small drawbacks, both with preset K and the flashlight off. The ground and plants in some
  places lose 1 to 3 % of their fine detail while you move (small patches lose more), and one place in Blue Shift shimmers
  a little more than in 1.4.5, still less than without the mod.
- Blue Shift at the same settings, standing still, how much the picture shimmers compared with 1.4.5: the algae and the
  lake 44 to 71 % less with DLSS, the fleshy walls on Xen 89 to 98 % less, a grate above flowing water 78 to 87 % less
  (the last two with FSR and DLSS).
- FSR and DLSS frame generation at 2×, Alt+Tab (both at 2560×1440), and the flashlight at low and high light quality: no
  problems found.
- The game didn't crash in the automated tests. It did crash once when I loaded nine Blue Shift maps in a row by hand. I
  think it ran out of memory. That can happen after many map loads, and it happened with 1.4.5 too.
- Not tested: AMD and Intel cards, HDR and more than one monitor.

## Installation
Extract the zip and run `install.bat`; details are in `README.md`. To update, do the same over the old version. What
you set in the menu is kept, the image fixes go back to their defaults. Don't copy single files by hand. Files are not
code-signed, checksums are in `SHA256SUMS.txt`. Do not use the mod in multiplayer.

SHA256 of `bms-dlss-1.4.6.zip`: `cef4c2afd3fc86b3f89bdf1c49ef8ea9796b2bc2080092f31d40bde612627984`

VirusTotal: [0 / 68](https://www.virustotal.com/gui/file/cef4c2afd3fc86b3f89bdf1c49ef8ea9796b2bc2080092f31d40bde612627984).
