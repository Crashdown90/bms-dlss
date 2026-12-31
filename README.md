# bms-dlss 1.4.6 – DLSS, DLAA, FSR and Frame Generation for Black Mesa

Unofficial mod for **Black Mesa** (Steam, Windows). Replaces the game's anti-aliasing with **NVIDIA DLSS / DLAA** or
**AMD FSR** and adds **frame generation** (NVIDIA DLSS Frame Generation or FSR) – a much cleaner image on fences,
wires and grates, and smooth high frame rates. Made by **Crashdown**. Česky níže.

## Known issues in short
I can't fix everything from outside the game, and a few things look worse with the mod than without it. These are the
issues you are most likely to notice. At a low frame rate they can stand out more. The full list is under [Known
limitations](#known-limitations).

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

## Features
- **DLAA** (DLSS at native resolution) with DLSS presets K, L and M.
- **DLSS supersampling** (off by default): the game still renders at native resolution, DLSS builds a larger image from
  it and the mod scales it down to your screen. It can look sharper, but it costs more GPU time. DLDSR renders the game
  itself at a higher resolution, so it shows more detail and costs more.
- **AMD FSR** upscaling for any card with Vulkan (native AA).
- **Frame Generation:**
  - **DLSS-G** (NVIDIA RTX 40 and newer): 2×, on RTX 50 up to **6×**.
  - **FSR** (any card with Vulkan, incl. RTX 20/30, AMD, Intel): 2× (AMD FSR FG) and **3×–6×** (the mod's own
    generator based on FSR 3.1.4). FSR frame generation has not been tested on AMD / Intel GPUs yet – reports welcome.
  - **FSR adaptive** and **DLSS-G adaptive** (DLSS-G adaptive: RTX 50): generate only as many frames as are missing to
    reach the target (at most 4×).
  - **Any output target:** a `TargetFps` number is kept exactly, also above the monitor refresh rate. If it cannot be
    reached (fixed multiplier up to 6×, adaptive up to 4×), a whole multiple of the real frame rate is shown.
  - **When to generate** (`Preference`: balanced = "Auto (recommended)" in the menu, responsiveness, smooth, custom,
    always): the adaptive modes stop generating when the game alone is close enough to the target.
  - **Auto multiplier:** picks the lowest multiplier (2×–4×) that reaches the output frame rate – real frames have
    priority.
  - Output FPS cap (default: monitor refresh rate minus a small margin, works with G-SYNC / FreeSync).
  - Even frame pacing: real and generated frames reach the screen at regular intervals (steadiest on NVIDIA with
    administrator rights, see Known limitations).
  - **Lower game resolution than the monitor** (e.g. 1920×1080 on 2560×1440): with frame generation on at game start
    the mod switches the monitor to the game resolution while you play (temporarily, nothing is saved), so every frame
    is shown.
- Motion vectors for moving objects and for the weapon in hand (fewer ghosting trails).
- Latency reduction similar to NVIDIA Reflex when the GPU is the bottleneck (on by default, recommended).
- In-game menu (**Alt+N**), Czech and English: the basics on the Common page, the rest on the Advanced page; Enter sets
  a number item to its default. Settings are saved to `bms_dlss.ini`.

## Requirements
- Black Mesa from Steam, current Windows version (the game folder must contain
  `bin\thirdparty\dxvk-windows-x86\d3d9.dll` – it ships with the game). Windows only; Linux / Steam Deck (Proton) is
  not supported. The mod runs on top of the game's DXVK; a replaced DXVK works if it is version 3.x (e.g. 3.2 or the
  DXVK HDR-mod 3.x).
- Graphics card with Vulkan. DLSS / DLAA: NVIDIA GeForce RTX. DLSS Frame Generation: RTX 40 or newer
  (more than 2×: RTX 50). FSR upscaling and FSR frame generation: any card with Vulkan.
- Windows 10/11, hardware-accelerated GPU scheduling on (Windows Settings > Display > Graphics) for DLSS-G.
- In the game options: **anti-aliasing (MSAA) off** – the mod replaces it.

## Installation
1. Close the game.
2. Steam > Black Mesa > Manage > Browse local files. Extract the **whole** zip into that folder (a `bms-dlss` folder
   appears next to `bms.exe`).
3. Run `bms-dlss\install.bat`. It keeps the game's DXVK as `d3d9_dxvk.dll` (backup `d3d9.dll.original`), copies the
   mod next to it and adds one line to `bms\cfg\autoexec.cfg` (see below).
4. **Start the game with the Steam launch option "DXVK"** (Steam shows "Play DXVK"). If Steam does not ask:
   Black Mesa > Properties > General > Selected launch option > DXVK. With the default "Play Black Mesa" the mod is
   not loaded at all (no error, just no effect).
5. In game: **Alt+N** = menu, **Alt+F8** = mod on/off (to compare with the original image).
6. DLSS (or FSR on cards without DLSS) is on right away. **Frame generation is off until you turn it on** in the menu:
   Common → Frame Generation → Mode.

After a game update or "Verify integrity of game files", Steam may restore the original `d3d9.dll`. Run
`install.bat` again – what you set in the menu is kept.

Most settings are in the menu. The settings file is `bin\thirdparty\dxvk-windows-x86\bms_dlss.ini`; the one in the
`bms-dlss` folder is only a template. If you edit it by hand, remove the `;` in front of the setting if there is one, and
restart the game. If the setting is not in your file, add it as a new line under its section, for example under
`[debug]`.

Since 1.4.6 `install.bat` puts the image fixes and the fine tuning in that file back to their defaults every time it
runs (not if the file is read-only). Everything you set in the menu stays, and so do the hotkeys. Fixes you changed by
hand (for example `LightHistoryFix`, `Stabilize` or `WaterDlss`) have to be set again after each install. If it changes
anything, it keeps your old file as `bms_dlss.ini.before-<version>`.

**Uninstall:** close the game and run `bms-dlss\uninstall.bat`. It restores the game's DXVK (if Steam has already put
a newer DXVK back, it is left unchanged), removes the mod's libraries and replaces its line in `autoexec.cfg` with
`mat_viewportscale 1` (native resolution, you can delete it). An F4 binding replaced by an older version of the mod is
restored. Settings, logs and the backup `d3d9.dll.original` stay in `bin\thirdparty\dxvk-windows-x86`; delete them and
the `bms-dlss` folder manually if you want. As a fallback you can also verify the game files in Steam – the mod's line
in `autoexec.cfg` then stays (remove the line `exec bms_dlss_upscale` by hand); with ReShade connected this fallback
does not work (see ReShade below).

## autoexec.cfg and the removed F4 power saving mode
- The experimental power saving mode (F4: Quality / Balanced, a lower render resolution reconstructed by DLSS) was
  removed – it caused ghosting and misplaced shadows and lights. The mod always works at the native render resolution
  (DLAA, optionally supersampling).
- The installer copies `bms\cfg\bms_dlss_upscale.cfg` and adds the line `exec bms_dlss_upscale` to
  `bms\cfg\autoexec.cfg`. It only sets the native render resolution at every game start; F4 is no longer bound.
- If F4 is still bound to the old mode from an earlier version, the key does nothing.
  Bind F4 to anything else in the game's keyboard options if you want to use it.
- If the image is blurry (also after uninstalling), type `mat_viewportscale 1` in the game console.

## Recommended settings
- **Image:** DLSS or FSR at native resolution (DLAA). DLSS preset K (the default) has the calmest fences and wires, also with
  frame generation, but smoke and fog look blotchy with it while you move and flowing water looks slower. L and M draw smoke
  and fog better, and their fences ripple more while you move. L costs more.
- **Frame generation:** monitor 144–165 Hz: 2× or Auto. 240 Hz and more: 3×–4× or Auto. A higher multiplier means
  fewer real frames and higher latency – Auto keeps real frames as high as possible.
- **In-game V-Sync: off** – use the mod's FPS cap with G-SYNC / FreeSync. With V-Sync on (or exclusive fullscreen at a
  resolution other than the desktop) frame generation can only be started with a game restart.
- **Game resolution lower than the monitor:** start the game with frame generation on. The mod then switches the
  monitor to the game resolution at the desktop refresh rate and back on Alt+Tab and on exit (`[present]
  FgModeSwitch=1`, default; `0` = off, the game then stays a small window and many frames are skipped).
- **Latency reduction:** keep it on (`[latency] Mode=1`, default).
- **DLSS-G or FSR?** DLSS-G handles fast effects (beams, sparks) better. The mod's FSR generator keeps fences and
  wire mesh calmer when turning and is the way to 3×–6× on cards without multi frame generation.

## Troubleshooting
- **The mod does nothing (no Alt+N menu):** the game was not started with the launch option "DXVK" ("Play DXVK"), or
  a game update restored the original `d3d9.dll` – run `install.bat` again. Also run it after installing or
  reinstalling ReShade (see ReShade below).
- **The menu says DLSS / FSR is not running:** turn off MSAA in the game options. Details are in the logs.
- **Frame generation turned itself off:** the menu (Status line) and the log show the reason. If it only did not start
  in time (slow first start), the mod tries again by itself; turning it off and on in the menu also helps.
- **Frame generation is off after a crash:** if the previous run ended with a crash or a GPU error, the mod starts the
  game once without frame generation. Turn it on again in the menu. `[fg] SafeStart=0` disables this.
- **Game image, menus and mouse in the top-left part of the screen at a resolution above the desktop** (DLDSR / DSR
  chosen in the game video options): fixed since 1.2.8 by the menu item Advanced → Image → "Correct scaling with
  DLDSR" (`[present] DpiAware=1`, on by default). If the image or menus look wrong with it, turn it off and restart
  the game.
- **Bright trail behind the flashlight cone when turning** (DLSS preset K): fixed since 1.2.8, on automatically with
  preset K (`[dlaa] LightHistoryFix=-1`). It costs some FPS while you move with the flashlight on; `LightHistoryFix=0`
  turns it off. See `bms_dlss.ini`.
- **Fences or wire mesh ripple or flicker while you stand still:** fixed for every DLSS preset since 1.3.0 (with L and M
  since 1.2.9) and with FSR since 1.4.4, on automatically (`[dlaa] Stabilize=-1`). After you stop it takes a moment
  (about 18 real frames) to settle. While moving, fences ripple more with DLSS presets L and M than with FSR. See
  `bms_dlss.ini`.
- **Blotchy trail behind the flashlight with DLSS preset L or M (1.2.9):** fixed in 1.3.0. If you first installed the
  mod with 1.2.9 and still see it, update and run `install.bat`: since 1.4.6 it sets `[dlaa] StabilizeMove` back to `0`
  for you.
- **Grey smudges on the wall behind the weapon** (DLSS preset K, mostly with frame generation): fixed since 1.2.9, on
  automatically with preset K (`[dlaa] WeaponTrailFix=-1`; `0` turns it off).
- **Black screen for a moment on Alt+Tab with Windows Auto HDR:** a player fixed it in the NVIDIA app (Black Mesa
  profile) by setting "Vulkan/OpenGL Present Method" to "Prefer layered on DXGI Swapchain". The mod works with this
  setting, including frame generation.
- **Logs:** `bms_dlss.log` (game side) and `bms_dlss_helper.log` (DLSS / FSR / frame generation) in
  `bin\thirdparty\dxvk-windows-x86`, previous run as `.prev`. The menu item "Save a bug report" (Performance section)
  collects them into one folder.
- **Reporting a bug:** on Nexus Mods or GitHub (link below) – describe what you did, your GPU and attach both logs.
  The logs contain your Windows version, GPU, driver and the game folder path (which may include your Windows user
  name).

## ReShade
> **Fixed in 1.2.5:** with ReShade for Direct3D 9 connected in front of the mod, the image in motion was
> worse in 1.2.3 and 1.2.4 (crosshair ghosting, smeared FSR), because DLSS / FSR got no depth. Now it is the same as
> without ReShade.

- **Recommended:** ReShade **6.7.1 or newer** for **Direct3D 9**. In ReShade setup pick `bms.exe` and
  "Microsoft DirectX 9", then run bms-dlss `install.bat` (again). The order does not matter – `install.bat` finds
  ReShade and connects it to the mod: game → ReShade → bms-dlss → DXVK. After reinstalling ReShade or bms-dlss, or
  after a game update, run `install.bat` once more.
- **Check:** after starting the game, `bin\thirdparty\dxvk-windows-x86\bms_dlss.log` must contain the line
  `ReShade: D3D9 chained`. If the Alt+N menu is missing, the chain is not working (see below).
- **Why `install.bat` is needed:** ReShade setup puts its `d3d9.dll` into `bin\`. The game loads it before the mod's
  folder, so on its own ReShade runs the game on Windows' Direct3D 9 – without DXVK and without bms-dlss (no Alt+N
  menu). `install.bat` changes only these keys in the `ReShade.ini` that ReShade reads (normally `bin\ReShade.ini`):
  `[PROXY] EnableProxyLibrary=1`, `ProxyLibrary=…\bms_dlss_d3d9.dll` (a copy of the mod in its folder) and
  `[INSTALL] MaxEffectRuntimes=1` (effects only for the game window – without it ReShade adds `ReShade2.ini` /
  `ReShade3.ini` for hidden windows of the game's menu). Other ReShade settings, presets and shaders stay as they are.
  ReShade older than 6.7.1 ignores `[PROXY]` – `install.bat` warns about it.
- **Result:** the effects are drawn before frame generation, so they are also in the generated frames; the mod menu
  stays on top of the effects; depth-based effects (MXAO, DOF, fog) get the game's depth.
- **Depth:** with the default native resolution (DLAA) the depth fits without any setting. Keep
  `RESHADE_DEPTH_INPUT_IS_REVERSED=0` (ReShade setup sets it for Black Mesa).
  Leave `RESHADE_DEPTH_INPUT_X_SCALE` and `RESHADE_DEPTH_INPUT_Y_SCALE` at 1.
- **ReShade for Vulkan** (installed with the API "Vulkan") works only without frame generation. With frame generation
  its effects are not visible but still cost GPU time; the mod then writes a warning to `bms_dlss.log` and shows a short
  note in the game. Fix: uninstall it in ReShade setup, install ReShade for Direct3D 9 and run `install.bat` again.
- **Performance warning: ReShade costs frame rate, even with all effects off.** In the test (RTX 5080, 2560×1440,
  DLAA) the game went from 146 to 132 FPS (about −10 %) just by having ReShade in front of the mod; that is ReShade's
  own work per frame (0.7 ms without frame generation, 1.7 ms with it), not the mod's. Every effect you turn on costs
  more on top. In the adaptive frame generation modes the generator can then start earlier. ReShade for Vulkan costs
  frame rate too, also while its effects are not visible with frame generation.
- **HUD with FSR frame generation:** since 1.2.6 the mod builds an image without HUD that keeps the ReShade effects
  (`[fg] HudLessReShade=2`, default), so the HUD and crosshair stay sharp in generated frames (FSR 2×–6× and FSR
  adaptive). Effects that change the colour of the HUD differently from the scene (e.g. Daltonize, DisplayDepth with
  blending, depth of field, some colour grading) can leave a faint coloured fringe next to the crosshair. UIMask with a
  widened or blurred mask leaves a faint halo around the HUD. DLSS frame generation does not use this image (as in
  1.2.5) and is not affected. `HudLessReShade=0` = as in 1.2.5 (the HUD ghosts with FSR frame generation).
- **Limitations:** the ReShade overlay (Home) is also in the generated frames. Effects that read depth may shimmer
  slightly (DLSS jitter). Sharpening in ReShade adds to the mod's sharpening (`[upscale]`).
- **Removing:** `uninstall.bat` puts the `[PROXY]` keys back as they were (ReShade then again runs the game on
  Windows' Direct3D 9). With ReShade connected, "Verify integrity of game files" in Steam does **not** remove the mod –
  ReShade keeps loading `bms_dlss_d3d9.dll`. To remove it by hand: in `bin\ReShade.ini` set `EnableProxyLibrary=0`
  and `ProxyLibrary=` (empty), then delete `bms_dlss_d3d9.dll`. If you uninstall ReShade with ReShade setup, bms-dlss
  keeps working; `install.bat` then removes the leftover `bms_dlss_d3d9.dll`.
- **Older versions:** the `uninstall.bat` of bms-dlss 1.2.2 and older does not know this chain – uninstall with the
  `uninstall.bat` of the version that set it up (or newer).

## Known limitations
- I tune and test the mod mostly at maximum graphics settings. At a lower frame rate or with other graphics settings some
  of the problems below can be easier to see: at a low frame rate more changes between two frames, and the upscaler has
  fewer recent frames to work with.
- Frame generation shows a faint halo around the weapon and hands during fast turns (the background behind the
  weapon has to be guessed). Less visible with more real frames. The thin line that DLSS-G drew next to the weapon is
  much fainter since 1.2.9 (`[fg] DlssgWeaponEdge`).
- DLSS: while you move, fences and wire mesh ripple more with presets L and M than with FSR (about 1.5 to 2 times as
  much in an older measurement), mostly when moving sideways and most visibly with frame generation; after you stop they
  take a moment to settle. Standing still they are calm. The fix for standing still (since 1.4.4 also with FSR) uses
  about 300 MB of video memory at 3840×2160 (about 130 MB at 2560×1440) and about 0.25 ms of GPU time per frame at
  3840×2160 while you stand still (`[dlaa] Stabilize=0` turns it off). The part for moving (`[dlaa] StabilizeMove`) is
  off by default since 1.3.0, because it also smears the flashlight light.
- Grass shimmers while you move, with DLSS and with FSR. A blade of grass is often thinner than a pixel, so the upscaler
  rebuilds it from several frames and cannot hold it perfectly still in motion. Lower resolutions, strong sharpening and
  a mip bias below the default -0.5 show it more.
- Thin wires, fences and see-through mesh ripple while you move, with DLSS and with FSR. Since 1.4.6 the see-through
  fences and grates hold together better (before, they could fade, and with preset K whole patches could disappear
  for a moment; I saw that with M too, but not on every run). They are not as steady as when you stand still. Cables, barbed
  wire and most other fences look about the same as in 1.4.5. The elevator cages in Blast Pit are not fixed yet.
- With DLSS, the wire mesh of footbridges over flowing water can blur into one surface.
- DLSS preset K: smoke and fog look blotchy while you move. This comes from the preset. Presets L and M draw them better.
- DLSS preset K: after you move the camera, some surfaces, for example metal grates, can take about two seconds to settle.
  L and M settle sooner.
- DLSS preset K: a wall lit by a rotating red beacon can still look slightly grainy. L and FSR are cleaner there.
- Small glowing dots (sparks, the flies above a corpse, dots around crystals on Xen) fade or disappear with DLSS and with
  FSR.
- Animated surfaces often look slower or softer than without the mod, for example the light patterns that water throws on
  walls, flowing water, the fleshy walls on Xen and the algae in the swamp, most of all with preset K. The upscaler
  averages several frames, and the game gives it no motion for these animations. If the mod tells it to trust the current
  frame more, the animation is quicker but the surface and thin things in front of it flicker. I had to pick one, and I
  picked the calmer image. In my experience FSR and preset K also have trouble with moving particles in games that support
  them officially.
- Bits of debris floating in the air are blurred while you move with FSR and DLSS preset K. L and M keep them much sharper.
- With FSR, some moving computer screens look softer than in the game (only the static on TV sets is sharper since 1.4.6).
  DLSS preset M shows the computer screens well. TV static is softer and less lively than in the game with preset K, and
  blurry with L and M.
- With FSR, the glow of a crystal on the surface of the lake in the basalt cave (Blue Shift) can flicker now and then.
- Energy beams with DLSS preset K can leave faint traces of their last positions, and sparks with FSR faint light lines.
- After you change the game resolution, sunlight can disappear and the ground stays dark. The game does this without the
  mod too. In my test, loading a game saved before the change brought the light back (F7 loads the last quick save).
- FSR softens fast, weak flicker of lights, for example the candle-like red lamps in Interloper: on the wall next to
  one it kept about 40 % of the flicker, DLSS about 90 %. FSR averages several frames, and `[upscale]
  FsrShadingChange` does not change this.
- With DLSS-G the driver uses its own frame generation preset; NVIDIA App / Profile Inspector overrides of the
  frame generation preset may not apply to the mod.
- FSR frame generation 3×–6× blends very fast effects (e.g. the tau cannon beam can appear doubled in generated
  frames).
- **Overlays do not work with frame generation:** RivaTuner / MSI Afterburner (RTSS) on-screen display, DXVK HUD and
  OBS "game capture". With frame generation on, the mod shows the frames itself (`bms_dlss_helper.exe`), not the game,
  so overlays that draw into the game's image are not visible. Instead: for an FPS readout use the mod's own counter
  (menu, or `[menu] FpsCounter=1`), in OBS use window or display capture; a frame rate limit set in RTSS still limits
  the game's real frames. With frame generation off these overlays work as usual. The Steam overlay works since 1.2.6
  (see below).
- The steadier frame pacing needs an NVIDIA GPU and administrator rights (`[fg] GamePresentPriority`). Without them
  frames are shown much as in earlier versions (measured only with a target above the refresh rate).
- At a game resolution other than the desktop, frame generation works only if it is on at game start (turned on while
  playing it starts after a game restart). The screen may go black for up to about a second when the monitor mode
  switches (Alt+Tab, exit).
- If the game image stays on the screen after Alt+Tab, set `[present] DxvkFse=0` in `bms_dlss.ini` and please report
  it with the logs.
- `d3d9.dll` and `bms_dlss_helper.exe` are not code-signed. The menu hotkeys use a keyboard hook limited to the game
  window while the game runs (not system-wide). The mod's own code does not connect to the internet. The DLSS and
  FSR libraries in the zip come from NVIDIA and AMD. Some antivirus programs may still warn; SHA256 checksums of all
  files are in `SHA256SUMS.txt`.
- Tested on one PC only (RTX 5080, 2560×1440, 165 Hz VRR). Not verified: AMD, Intel and other NVIDIA cards, monitors
  without VRR, 4K with the adaptive modes, adaptive modes when the game alone runs just below the target (about
  75–85 % of it), the monitor mode switch with other resolutions or more monitors, Alt+Tab with frame generation at a
  resolution other than the desktop (not checked on screen), a Windows account without administrator rights
  (including the steadier pacing without administrator rights at the default cap). Slow PCs were only emulated (fewer
  CPU cores, paused helper).
- A game that does not respond (long loading) is minimized late after Alt+Tab; its last image stays until then.
- **HDR output is not supported yet.** DXVK HDR-mod: since 1.2.6 DLSS / FSR keep the precision of the upgraded format
  (`[bridge] HighPrecision=1`), so dark areas no longer band. Frame generation still works with 8-bit SDR frames: with
  it on, the shown image is 8-bit again (dark areas can band, values above SDR white are clipped). NVIDIA DLSS frame
  generation cannot produce frames in HDR-mod's scRGB format at all; HDR output for FSR frame generation is being
  worked on. With the back buffer upgrade and Windows HDR off the picture is darker, also without the mod; the
  experimental `[debug] HdrSdrEncode=1` brings it close to normal without frame generation. HDR output was not tested.
- Thin shiny edges (e.g. on the weapon) can shimmer slightly with DLSS / FSR; without them they show aliasing instead.
- Animated water surfaces (other than the flowing water in the next point) are much less smeared since 1.2.6. With DLSS
  they shimmer more than without the mod in some places, and with FSR they are a little softer while you walk (the water
  animation has no motion vectors). Things seen through the water surface (the bottom, submerged parts of plants) get
  little anti-aliasing and can look pixelated, because the upscaler uses few or no earlier frames on the surface (except,
  with DLSS, water with foam or scum on it in Blue Shift). Checked in a few places only. With DLSS, `[upscale]
  WaterDlss=2` (since 1.2.8) keeps the surface from looking grainy when you look at it from under water.
- Flowing water (rivers, canals, waterfalls) is softer with the mod than without it, and in some places it moves visibly
  less. DLSS preset K shows it most. In Gonarch's arena on Xen, at 60 FPS, the water up close changes from frame to
  frame about a quarter as much as without the mod with FSR, and about an eighth as much with K, so it looks slower.
  Under a grate in Blue Shift it changes only about a tenth as much with K. In the canal in Blue Shift I saw no
  difference in speed. 1.4.5 marked the water more strongly. That kept more of its movement, but the grates and railings
  in front of it flickered, and with DLSS the water shimmered in the distance. `[upscale] ScrollReactive=1` (FSR) and
  `ScrollWaterDlss=0` (DLSS) bring the old behaviour back; `install.bat` sets both to their defaults again.
- Flashlight with DLSS preset K: the fix from 1.2.8 (`[dlaa] LightHistoryFix`, automatic with K) makes the trail behind
  the cone much weaker, but not always completely gone (at 3413×1920 about as faint as with preset L, at 2560×1440 roughly
  twice as strong). Since 1.4.6 it runs only while the flashlight is on (`[dlaa] LightFlashOnly=1`). It then costs about
  6–14 % FPS while moving at 2560×1440 and 14–20 % at 3413×1920 (about 1–2.5 % standing still). These numbers are older;
  while you move, 1.4.5 is about 3 % faster than 1.4.4. Fences can shimmer a few percent more while you move. With
  `OutputScale` above 1 only part of the fix runs. Measured on one PC only; `LightHistoryFix=0` turns it off. With the
  flashlight on in daylight, some surfaces look blotchy from certain angles, like compressed video. In the dark the trail
  would be worse without the fix, so it stays on.
- Correct scaling with DLDSR (`[present] DpiAware=1`, default since 1.2.8): if the image or menus look wrong,
  turn it off in the menu (Advanced → Image) and restart the game.
- With ReShade for Direct3D 9 and FSR frame generation, some effects (e.g. Daltonize, DisplayDepth with blending,
  depth of field) can leave a faint coloured fringe next to the crosshair, and UIMask a faint halo around the HUD (see
  "ReShade").
- **Steam overlay with frame generation** (Shift+Tab, since 1.2.6): while the overlay is open the game is shown without
  frame generation, capped at the frame generation output target; frame generation comes back about a second after
  closing it (`[fg] OverlayFallback=1`). Steam notifications and the Steam FPS counter are still not visible with
  frame generation on. The overlay appears about 2 seconds after Shift+Tab (without frame generation about 0.2 s):
  Steam needs that long to start drawing into the game window again. A second Shift+Tab during that wait is ignored,
  and pressing it right after the overlay appears closes it again.
  Steam sometimes closes it again about half a second later; since 1.4.4 the mod then reopens it, so it can blink once.
  With the mod menu open, only Shift+Tab reaches Steam: if you use another overlay shortcut, close the menu first.
- Security-camera monitors: ghost trails behind objects moving in the camera image were reported but could not be
  reproduced; the grain and image changes are fixed in 1.2.5. If you still see trails, please report the place.
- DLSS preset K: laser beams ripple while you move and can leave faint outlines of the walls behind them. This comes
  from preset K itself (the same with `[upscale] LaserFix=0`); presets L, M and FSR look fine there.
- Visible steps in dark grey gradients (e.g. in dark tunnels) come from the game. They look the same with the mod
  switched off (Alt+F8).
- Do not use the mod in multiplayer.

## Changelog
**1.4.6**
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

**1.4.5**
- DLSS and FSR take a little less GPU time, because the mod did some work on every frame that didn't change the image.
  With preset L at 3840×2160 the game went from 90 to 92 FPS, with FSR from 147 to 152 (RTX 5080, standing still, frame
  generation off).
- With FSR, distant crystals and grass in Gonarch's arena no longer shimmer while you stand still. The particle fix from
  1.4.4 caused it, because it also marked the glowing fog in front of them. Fog and smoke are now left alone. Water
  drops, spray, sparks and fire are still marked.
- Energy beams no longer fade with FSR (GitHub #3), most visibly the blue arcs in Office Complex. One of those arcs kept
  about 35 % of its brightness with FSR and about half with DLSS preset K. Now it keeps about 90 % or more with both.
- DLSS preset M no longer smears the pattern inside energy beams. I checked it on the teleport beam in the Vortigaunt
  village in Interloper.
- With DLSS preset K, wire mesh, cages and other thin details shimmer less while you move, and almost not at all right
  after you stop. The fix for the trail behind the flashlight mistook them for a changing light and kept throwing away
  their anti-aliasing history. The trail is still removed, and K runs about 3 % faster while you move.
- If DLSS fails while you play, the mod switches to FSR and tries DLSS again after 15 seconds, then after 1 and 5
  minutes. After that it stays on FSR until you change the upscaler, the preset or the resolution. Before, DLSS stayed
  off until you restarted the game.
- DLSS frame generation no longer turns off until a restart when it takes more than a minute to start, for example on a
  slow PC. The mod tries again after 10 seconds and gives up only after five failures in a row.
- When you change the resolution, the mod waits up to 30 seconds for a frame that is still being processed. It used to
  wait 2 seconds and then turn DLSS / FSR and frame generation off until a restart.
- With a fixed frame generation multiplier the game could stay 2 % below its frame cap. With 2× and a target of 157 FPS
  that was 76.9 real FPS instead of 78.5.
- Fixed: on AMD and Intel cards without queue priority support, frame generation left out a Vulkan extension it needs
  and might not start. I found this in the code and don't have such a card to test it on.
- Enter and Del on a number item in the menu now always go back to the default. Before, nothing happened when the value
  was far from it.
- "All to defaults" in the menu now also resets `[fg] PreferencePct` and the DLSS input of presets K and L. It no longer
  turns the mod back on after you turned it off with Alt+F8.
- Removed a few unused test options. If your `bms_dlss.ini` still has them, the mod ignores them.
- When you update, run `install.bat` again as usual. Don't copy single files by hand.

**1.4.4**
- Waterfalls, spray and other fast particles no longer tear into ragged streaks with FSR (GitHub #3). FSR gets no motion
  for them from the game, so it dragged the drops along. Now the mod marks them and FSR relies more on the current frame
  there. I compared a waterfall in Blue Shift and one on Xen: the drops look much closer to the game without the mod.
  Smoke, sparks and fire are marked too (smoke and fog no longer since 1.4.5). When a scene has more than 64 smoke or
  spray particles at once (the clouds in one menu background have 200), the mod leaves those alone, because marking them
  costs GPU time. `[upscale] ParticleFix=1` (default); `2` = always mark all of them, `0` = as before.
- Electric arcs made of particles (loose cables and electrified water in Blue Shift) stay whole with FSR. In 1.4.3 only
  torn dots were left of them. DLSS preset K dimmed them and lost thin branches; now it keeps about as much of them as
  FSR does.
- Fine patterns in the distance stay calm with FSR while you stand still, for example the striped screens in the main
  menu and wire mesh. DLSS already had this (`[dlaa] Stabilize=-1`), now it runs with FSR too. It uses about 130 MB of
  video memory at 2560×1440 and about 300 MB at 3840×2160.
- Flowing water with DLSS preset K no longer looks slowed down while you stand still (checked in the canal in Blue
  Shift). The same averaging took the moving water for flicker. (1.4.6 changed flowing water again, see Known
  limitations.)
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
- When you update, run `install.bat` again as usual. Files from 1.4.4 do not work together with files from older versions.

**1.4.3**
- Fixed: a decimal comma in `bms_dlss.ini` (`0,75` instead of `0.75`) was not read correctly in a few settings. In
  `[upscale] WaterReactive` it counted as 0 and turned off the water fix for FSR. Both spellings now work there and in
  `[fg] AutoUpHold`, `AutoDownHold`, `AdaptMarginMs` and `[dlaa] Stabilize...`. If `WaterReactive` is empty or not a
  number, the mod uses the default `0.75`.
- With FSR and frame generation, the mod calculated motion vectors twice whenever the game drew water, a laser, a live
  camera monitor or a scrolling texture. Now it does that only when the game draws an electric arc or another beam with
  the same texture. The image stays the same. This saves a little GPU time; I
  haven't measured how much.
- When you update, run `install.bat` again as usual. Files from 1.4.3 do not work together with files from older versions.

**1.4.2**
- Fixed: electric arcs were almost completely smoothed away with FSR and with DLSS preset K, for example at the
  electrified water in Blue Shift (GitHub #3). With FSR and preset K they can still look somewhat fainter than without the
  mod. The default `[upscale] LaserFix=1` now covers them. If you set it to `3` because of this, you can set it back to
  `1`.
- Grilles with thin stripes flicker much less with FSR while you stand still, and about a third less while you walk
  (GitHub #3). FSR mistook the stripes for a change in lighting and kept redrawing them. In exchange, light that switches
  on takes a few frames longer to settle. `[upscale] FsrShadingChange=0.3` (default); `1` = as before.
- Water with FSR shimmers about 40 to 50 % less while you stand still than in 1.4.1. While you walk its fine ripples are
  a little softer. The default of `[upscale] WaterReactive` is now `0.75`
  instead of `0.9`. Updates keep your `bms_dlss.ini`, so the mod reads `0.9` in it as `0.75`. For the old strength set
  `1`.
- Menu: the DLSS preset list no longer shows preset K twice.

**1.4.1**
- Fixed a bug from 1.4.0: on Xen, edges seen through force fields (pipes, grids, cables) shimmered, mostly with FSR
  (GitHub #3). The new scrolling texture fix also marked the see-through force field, and that turned off the smoothing
  for everything behind it. See-through layers are now left alone, as in 1.3.0. If you set `[upscale] ScrollFix=0`
  because of this, you can set it back to `2`.
- "Jitter phases" is no longer in the menu. Fences are less stable with anything other than the default 8. If you
  changed it before, set `[jitter] Phases=8` in `bms_dlss.ini`.

**1.4.0**
- Fixed for the Steam public beta of Black Mesa (build 27526170): motion vectors of moving objects work again, so the
  tram, moving signs and other moving things stay sharp with DLSS (GitHub #1). The beta stores scene depth in a
  different format; the mod now accepts both, so it works on the beta and on the normal branch.
- Fixed: at native resolution (DLAA / FSR Native AA) the floor in the light of lamps and glowing objects could
  flicker with small black spots (GitHub #3). `[upscale] LightJitterFix=1` (default); `0` = off.
- Laser beams (Lambda labs, Xen, tripmines, turrets) keep their look with DLSS and FSR. Before, the upscaler smoothed
  the moving beam and it looked calmer or more smeared than in the game, mostly with presets K and M. DLSS now uses only
  the current frame on the beams and FSR gets them in its reactive mask. Only the bright part of the beam is marked,
  so walls behind the beams keep a clean image. `[upscale] LaserFix=1` and `LaserMaskMin=0.35` (defaults); `LaserFix=0`
  = off. Also works in Black Mesa: Blue Shift, which uses the same beam textures.
- Conveyor belts and other scrolling textures (flowing slime, energy shields on Xen) are no longer smeared with DLSS.
  The mod gives DLSS motion vectors for the moving texture, and the fence fix for standing still skips pixels that
  move on screen, so a running belt stays as sharp as with FSR. `[upscale] ScrollFix=2` (default, needs
  `[mv] ObjectMV=1`). Where that is not possible (the slime river with its wave layer) and with FSR, the surface gets
  the same treatment as water; `ScrollFix=1` does that everywhere, `0` = off.

**1.3.0**
- Fixed: blotchy trail behind the flashlight cone with DLSS presets L and M. It came from the fence fix for moving in
  1.2.9, which also smoothed the moving light. That part is now off by default (`[dlaa] StabilizeMove=0`; `-1` = as in
  1.2.9, L and M only). The fix for standing still stays.
- Preset K: wire fences look fuller and flicker less while you stand still. With preset K, DLSS now gets the image in
  SDR; the flashlight fix works with it as before. `[dlaa] InputModeK=0` (default); `1` = linear HDR as in 1.2.9.
- Preset K: thin wires (chain-link fences, barbed wire) no longer break up into dots when you move sideways in front of
  a distant background; they now stay about as whole as with FSR. `[dlaa] ThinMotion=-1` (default, preset K only); `0` =
  off, `1` = with every preset.
- Preset K: fences no longer flicker in patches at some distances while you stand still. The fence fix for standing
  still now runs with every DLSS preset (`[dlaa] Stabilize=-1`). With preset K it costs about 5 % FPS standing still at
  2560×1440 and about 130 MB of video memory (about 300 MB at 3840×2160).
- Fixed: "All to defaults" in the menu switched preset L to HDR input until the game was restarted.

**1.2.9**
- Fixed: bright / dark halo around the weapon when turning with DLSS preset K, with and without the flashlight
  (GitHub #5). It came from the flashlight fix in 1.2.8; the weapon no longer changes the brightness of the scene around
  it (`[dlaa] LightDemodWeapon=2`, default; `0` = as in 1.2.8).
- DLSS frame generation: the thin line next to the weapon when turning is much fainter. The soft edge of the weapon now
  moves with the weapon in generated frames (`[fg] DlssgWeaponEdge=2`, default; `0` = as in 1.2.8).
- Fixed: grey smudges behind the weapon (faint copies of it on the wall) when turning with DLSS preset K, mostly with
  frame generation. On automatically with preset K (`[dlaa] WeaponTrailFix=-1`, default; `0` = off, `1`–`4` = every
  preset).
- Fixed: uneven motion with the upscaler turned off while frame generation with a fixed multiplier was on. The game now
  keeps the output FPS cap in that state instead of running without a limit.
- Fences and fine wire mesh no longer ripple with DLSS presets L and M while you stand still (`[dlaa] Stabilize=-1`),
  and ripple less while you move (`[dlaa] StabilizeMove=-1`). Default = only with L and M; `0` = off. Costs up to 0.5 ms
  of GPU time per frame and about 300 MB of video memory at 3840×2160 (about 130 MB at 2560×1440).

**1.2.8**
- Fixed: bright, blotchy trail behind the flashlight cone with DLSS preset K when turning or moving (GitHub #5). Where
  the lighting slides over a surface, DLSS drops its old history there, and with DLAA the large-scale lighting is also
  divided out before DLSS. On automatically with preset K (`[dlaa] LightHistoryFix=-1`, default; `0` = off as in
  1.2.7, `1` = every preset). Costs about 6–14 % FPS while moving at 2560×1440, 14–20 % at 3413×1920 (DLDSR), about
  1–2.5 % standing still.
- Correct scaling with DLDSR / DSR, on by default: at a game resolution above the desktop Windows scales the game to
  150 %, so the game image, menus and mouse ended up in the top-left part of the screen. The game now uses the real
  pixels. Menu item Advanced → Image → "Correct scaling with DLDSR" (after a game restart), `[present] DpiAware`
  (`0` = as in 1.2.7).
- `[upscale] WaterDlss=2`: the water surface is handled only from above; seen from under water it no longer looks
  grainy and pixelated with DLSS. The default stays `1`.

**1.2.7**
- Grass and other thin things standing in water no longer shake with DLSS / FSR. The water mask from 1.2.6 now keeps a
  few pixels away from them (`[upscale] WaterEdge=3`, default; `0` = as in 1.2.6).
- Fixed: after Alt+Tab the mouse sometimes stopped turning the camera (the keyboard still worked) until the next
  Alt+Tab. The game window is now minimized without activating another window (`[present] MinimizeNoActivate=1`,
  default; `0` = as in 1.2.6).
- Two test options for the Steam overlay with frame generation (GitHub #3), both off by default:
  `[debug] KeepPresentWindow` and `[debug] HelperNoSteamOverlay`. Nothing changes unless you turn them on.

**1.2.6**
- The Steam overlay (Shift+Tab) now works with frame generation. While it is open, the game is shown without frame
  generation (capped at the frame generation output target); frame generation comes back about a second after
  closing it (`[fg] OverlayFallback=1`, default; `0` = as in 1.2.5). Steam notifications and the Steam FPS counter
  are still not visible with frame generation on.
- Animated water surfaces are much less smeared with FSR (`[upscale] WaterReactive=0.9`, `0.75` since 1.4.2; `0` = as in
  1.2.5) and with DLSS, mostly preset K (`[upscale] WaterDlss=1`, default; `0` = as in 1.2.5). With FSR without frame
  generation this costs about 3 % frame rate.
- DXVK HDR-mod with DLSS / FSR: no more banding in dark areas (GitHub #1). The scene now goes to the upscaler and back
  in 16-bit float instead of 8-bit, for all upgraded formats including `rgba16_unorm` (`[bridge] HighPrecision=1`,
  default; `0` = as in 1.2.5). Nothing changes with the game's own DXVK. Frame generation still gets 8-bit frames.
- ReShade for Direct3D 9 with FSR frame generation (also FSR adaptive while it generates frames): the HUD and
  crosshair no longer leave ghost copies in generated frames, and the ReShade effects stay in them (GitHub #2,
  `[fg] HudLessReShade=2`, new default; `0` = as in 1.2.5). The old value `1` never removed the HUD and is now read
  as `2`.
- With ReShade effects on, the mod no longer mistakes ReShade's own drawing for the game's (this could put the end of
  the scene and the texture sharpness adjustment in the wrong place).

**1.2.5**
- ReShade for Direct3D 9: the image in motion is no longer worse (crosshair ghosting, smeared FSR). ReShade replaces
  the game's depth buffer with its own readable one and the mod did not pass that depth to DLSS / FSR.
- Small glows that the game measures only every few frames are now also smoothed, so they no longer flicker with
  DLSS / FSR (`[upscale] OcclusionSmooth=2`, new default; `1` = as in 1.2.4). A small glow can take up to about 2 s
  to fade out when it gets hidden.
- After a longer time in the game some light glows could lose this smoothing (two lights shared one place in an
  internal table).
- In-game monitors with a live security-camera feed keep the original grain with DLSS / FSR and no longer leave
  traces of the previous image when the feed changes (`[upscale] LiveScreens=1`, default; `0` = as in 1.2.4). This
  also fixes the blurred graphs on the relay screens in Blue Shift (Focal Point) with DLSS preset M.
- Underwater at the dam (Surface Tension) a strip on the horizon no longer flickers with DLSS / FSR. The game cuts
  the image at the water surface and that cut now follows the sub-pixel shift the upscaler needs
  (`[upscale] ClipPlaneJitter=1`, default; `0` = as in 1.2.4).

**1.2.4**
- The experimental F4 power saving modes (lower render resolution, Quality / Balanced) were removed: the image was
  much blurrier than DLAA and lights, shadows and effects did not match everywhere. F4 no longer does anything; use
  DLAA (default) or supersampling (menu: Common → Image → Output (supersampling)).
- With ReShade, keys used in the mod menu (arrows, Enter, Esc) no longer reach the game (the camera turned with the
  arrows).
- Lens flares, the sun glow, lamps and glowing crystals no longer flicker with DLSS / FSR while the light is partly
  hidden (`[upscale] SceneEndSkipModel`, `[upscale] OcclusionSmooth`).

**1.2.3** (pre-release)
- ReShade for Direct3D 9 is connected in front of the mod by `install.bat` (effects also in frames made by frame
  generation; before, ReShade for Direct3D 9 silently ran the game without DXVK and without the mod). See "ReShade".
- ReShade for Vulkan with frame generation: warning in the log and a short note in the game (effects not visible).
- ReShade costs frame rate even with effects off (about −10 % in the test).

**1.2.2**
- Black Mesa: Blue Shift started from the Add-ons menu: the engine restarts inside the running game with a new window,
  and the mod stayed off there and after switching back. The mod now starts the game again as a new process with the
  same options, so DLSS / FSR and frame generation work in both games (`[bridge] RelaunchOnGameSwitch`, default 1).
- Endgame chapter: the background no longer turns black while G-Man speaks.

**1.2.1**
- Switching the DLSS preset (or output size / upscaler) while playing no longer freezes the game: the new DLSS feature
  is created in the background; while the NVIDIA library is busy the image is briefly stretched instead of upscaled.
- Any DXVK 3.x is accepted (3.2 tested); 2.x only with `[bridge] AllowUnknownDxvk=1`.
- DXVK HDR-mod render target / back buffer upgrades (RGBA16F): upscaling and frame generation work, a crash of HDR-mod in
  the game's menu is avoided.

**1.2.0**
- Steadier frame generation (NVIDIA with administrator rights): much more even display intervals with 2×–4× and the
  adaptive modes (about 0.5–2.5 ms more input latency); 5× and 6× trade some real frames for even pacing.
- The automatic multiplier and the adaptive modes go up to 4× (5× and 6× stay as a fixed multiplier).
- Frame cap with a fixed multiplier: after a short slowdown of the game itself it usually (not always after the game's
  Esc menu) comes back at once.
- Frame generation at a resolution lower than the monitor: the mod switches the monitor mode, every frame is shown
  (`[present] FgModeSwitch`).
- Adaptive modes: fixed getting stuck generating from a low frame rate when the GPU counter failed, a short trial with
  real frames only when unsure, fewer lock step changes.
- Menu cleanup (Common / Advanced, Enter = default, "(recommended)", rewritten help texts). Latency reduction stays on
  and is recommended. `[latency] SampleSync` stays off by default and is not recommended (visible stutter with FSR);
  if you turned it on in 1.1.0, turn it off in Advanced → Latency or with `SampleSync=0`.

**1.1.0**
- DLSS-G adaptive (RTX 50), FSR up to 6×, any output target (`TargetFps`, also above the refresh rate).
- `Preference`: when the adaptive modes generate frames and when they show real frames only.
- Without frame generation the image is flipped directly again (FPS above the refresh rate), frame generation can be
  turned on and off while playing without a frozen image, and Alt+Tab shows the desktop in all these states.
- Output without skipped frames when the frame rate reaches the display limit, steadier fractional frame pacing,
  no long slowdown after Alt+Tab.
- Optional lower latency with frame generation: `[latency] SampleSync=1` (off by default).
- Diagnostic overlay (menu, off by default), self-checks written to the log.
- Slow PCs: temporary problems are retried instead of turning frame generation off until a restart.

**1.0.1**
- Fixed: after one GPU device loss (driver reset) frame generation was turned off at every following game start.
- Fixed: the uninstaller could replace a newer DXVK (after a Steam update) with the old backup; running it twice
  is now safe.
- Frame generation start: a longer time limit that ignores loading pauses; if it still does not start in time it can
  be retried from the menu (turn it off and on) instead of staying off until a restart.
- Installer: works when the Steam library path contains accented characters, clear messages instead of PowerShell
  errors, a hint when `install.bat` is run directly from the zip, the previous F4 binding is restored on uninstall.
- `bms_dlss.ini` template in English, menu text fixes, the debug section of the menu is hidden (shown with
  `[keys] DebugKeys=1`), the menu header shows the mod version.
- The helper loads system libraries (Vulkan, version, wintrust, crypt32) only from the Windows system folder.

**1.0.0** – first release.

## Source code and credits
- Source code and build instructions: https://github.com/Crashdown90/bms-dlss (`BUILDING.md`).
- Mod code: MIT License (`LICENSE`), © 2026 Crashdown.
- **NVIDIA DLSS** (DLSS Super Resolution, DLSS Frame Generation) – NVIDIA RTX SDK. **AMD FidelityFX FSR** – AMD
  FidelityFX SDK. **DXVK** (game's Vulkan renderer). Details and license texts: `THIRD_PARTY_NOTICES.md`.
- Unofficial mod, not affiliated with or endorsed by Crowbar Collective, NVIDIA or AMD.

---

# bms-dlss 1.4.6 – DLSS, DLAA, FSR a Frame Generation pro Black Mesa (česky)

Neoficiální mod pro **Black Mesa** (Steam, Windows). Nahradí vyhlazování hry za **NVIDIA DLSS / DLAA** nebo
**AMD FSR** a přidá **generování snímků** (NVIDIA DLSS Frame Generation nebo FSR) – výrazně čistší ploty, dráty
a mříže a plynulé vysoké FPS. Autor: **Crashdown**.

## Známá omezení ve zkratce
Zvenku hry neumím opravit všechno a pár věcí vypadá s modem hůř než bez něj. Tady je to, čeho si nejspíš všimneš. Při
nízkém FPS to může být vidět víc. Celý seznam je v oddílu [Známá omezení](#známá-omezení).

- Animované plochy vypadají pomalejší nebo měkčí než bez modu: tekoucí voda, světelné vzory od vody na stěnách, masité
  stěny na Xenu. Nejvíc je to vidět s DLSS presetem K.
- S DLSS presetem K vypadají kouř a mlha za pohybu jako po kompresi. L a M je kreslí lépe.
- Smetí poletující ve vzduchu je za pohybu s FSR a s presetem K rozmazané.
- Tráva, tenké dráty a ploty se za pohybu pořád chvějí nebo vlní, s DLSS i s FSR. Ploty nejvíc s presety L a M.
- Malé svítivé body (jiskry, mouchy) s DLSS i s FSR slábnou nebo mizí.
- S presetem K může svítilna nechávat slabou stopu a za denního světla s ní některé plochy vypadají z určitého úhlu jako
  po kompresi.
- S Frame Generation je při rychlém otáčení kolem zbraně slabé halo a overlaye jako RivaTuner nebo OBS „game capture“
  nejsou vidět.
- HDR výstup zatím není podporovaný.

## Co umí
- **DLAA** (DLSS v nativním rozlišení) s presety DLSS K, L a M.
- **Supersampling DLSS** (výchozí vypnutý): hra se dál vykresluje v nativním rozlišení, DLSS z ní dopočítá větší obraz
  a mod ho zmenší na velikost obrazovky. Obraz může být ostřejší, ale stojí to víc práce GPU. DLDSR vykresluje samotnou
  hru ve vyšším rozlišení, takže ukáže víc detailu a stojí víc.
- **AMD FSR** pro všechny karty s Vulkanem (nativní vyhlazování).
- **Frame Generation:**
  - **DLSS-G** (NVIDIA RTX 40 a novější): 2×, na RTX 50 až **6×**.
  - **FSR** (všechny karty s Vulkanem, i RTX 20/30, AMD, Intel): 2× (FSR FG od AMD) a **3×–6×** (vlastní generátor
    modu založený na FSR 3.1.4). FSR Frame Generation zatím není vyzkoušené na kartách AMD / Intel – hlášení vítána.
  - **FSR adaptivní** a **DLSS-G adaptivní** (DLSS-G adaptivní: RTX 50): doplní jen tolik snímků, kolik chybí do cíle
    (nejvýš 4×).
  - **Libovolný cíl výstupu:** číslo `TargetFps` platí přesně, i nad obnovovací frekvencí monitoru. Když se nedá
    dosáhnout (pevný násobek až 6×, adaptivní až 4×), zobrazí se celý násobek skutečných FPS.
  - **Kdy generovat** (`Preference`: balanced = v menu „Auto (doporučeno)“, responsiveness, smooth, custom, always):
    adaptivní režimy přestanou generovat, když se hra sama dostane dost blízko k cíli.
  - **Násobek Auto:** volí nejnižší násobek (2×–4×), se kterým se dosáhne výstupních FPS – skutečné snímky mají
    přednost.
  - Strop výstupních FPS (výchozí: obnovovací frekvence monitoru s malou rezervou, funguje s G-SYNC / FreeSync).
  - Rovnoměrné snímky: skutečné i generované snímky jdou na obrazovku v pravidelných intervalech (nejrovnoměrněji na
    NVIDIA s právy správce, viz Známá omezení).
  - **Nižší rozlišení hry než monitor** (např. 1920×1080 na 2560×1440): s Frame Generation zapnutou při startu hry mod
    po dobu hraní přepne monitor na rozlišení hry (dočasně, nic se neukládá), takže se zobrazí každý snímek.
- Pohybové vektory pro pohyblivé objekty a zbraň v ruce (méně duchů).
- Snížení latence podobné NVIDIA Reflex, když brzdí grafická karta (výchozí zapnuto, doporučeno).
- Menu ve hře (**Alt+N**), česky a anglicky: základ na stránce Běžné, zbytek na stránce Pokročilé; Enter vrátí číselnou
  položku na výchozí hodnotu. Nastavení se ukládá do `bms_dlss.ini`.

## Požadavky
- Black Mesa ze Steamu, aktuální verze pro Windows (ve složce hry musí být
  `bin\thirdparty\dxvk-windows-x86\d3d9.dll` – je součástí hry). Jen Windows; Linux / Steam Deck (Proton) není
  podporovaný. Mod běží nad DXVK hry; vyměněné DXVK funguje, pokud je to verze 3.x (např. 3.2 nebo DXVK HDR-mod 3.x).
- Grafická karta s Vulkanem. DLSS / DLAA: NVIDIA GeForce RTX. DLSS Frame Generation: RTX 40 a novější (víc než 2×:
  RTX 50). FSR a FSR Frame Generation: libovolná karta s Vulkanem.
- Windows 10/11, pro DLSS-G zapnuté hardwarově akcelerované plánování GPU (Nastavení > Obrazovka > Grafika).
- V nastavení hry **vypni vyhlazování (MSAA)** – mod ho nahrazuje.

## Instalace
1. Zavři hru.
2. Steam > Black Mesa > Spravovat > Procházet místní soubory. Do této složky rozbal **celý** zip (vznikne `bms-dlss`
   vedle `bms.exe`).
3. Spusť `bms-dlss\install.bat`. DXVK hry ponechá jako `d3d9_dxvk.dll` (záloha `d3d9.dll.original`), vedle něj
   nakopíruje mod a přidá jeden řádek do `bms\cfg\autoexec.cfg` (viz níže).
4. **Hru spouštěj volbou Steamu „DXVK“** (Steam ukazuje „Hrát DXVK“). Když se Steam neptá: Black Mesa > Vlastnosti >
   Obecné > Zvolená možnost spuštění > DXVK. Při výchozí volbě „Hrát Black Mesa“ se mod vůbec nenačte (žádná chyba,
   jen nic nedělá).
5. Ve hře: **Alt+N** = menu, **Alt+F8** = mod zap/vyp (porovnání s původním obrazem).
6. DLSS (nebo FSR na kartách bez DLSS) běží hned. **Frame Generation je vypnutá, dokud ji nezapneš** v menu:
   Běžné → Frame Generation → Režim.

Po aktualizaci hry nebo „Ověřit integritu souborů“ může Steam vrátit původní `d3d9.dll` – spusť znovu `install.bat`
(co máš nastavené v menu, zůstane).

Většina nastavení je v menu. Soubor s nastavením je `bin\thirdparty\dxvk-windows-x86\bms_dlss.ini`; ten ve složce
`bms-dlss` je jen šablona. Když ho upravuješ ručně, smaž `;` před položkou, pokud tam je, a restartuj hru. Když položka
ve tvém souboru není, přidej ji na nový řádek pod její oddíl, třeba pod `[debug]`.

Od 1.4.6 vrací `install.bat` při každém spuštění opravy obrazu a jemné ladění v tom souboru na výchozí hodnoty (ne
když je soubor jen pro čtení). Všechno, co nastavíš v menu, zůstane, klávesy taky. Opravy, které sis změnil ručně
(třeba `LightHistoryFix`, `Stabilize` nebo `WaterDlss`), musíš po každé instalaci nastavit znovu. Když se v souboru
něco mění, starý se uloží jako `bms_dlss.ini.before-<verze>`.

**Odinstalace:** zavři hru a spusť `bms-dlss\uninstall.bat`. Vrátí DXVK hry (když už Steam vrátil novější DXVK, nechá
ho), odebere knihovny modu a jeho řádek v `autoexec.cfg` nahradí řádkem `mat_viewportscale 1` (nativní rozlišení,
můžeš ho smazat). Přiřazení F4, které nahradila starší verze modu, vrátí. Nastavení, logy a záloha `d3d9.dll.original`
zůstanou v `bin\thirdparty\dxvk-windows-x86`; ty a složku `bms-dlss` můžeš smazat ručně.
Nouzově jde mod odstranit i ověřením souborů ve Steamu – řádek modu v `autoexec.cfg` pak zůstane (řádek
`exec bms_dlss_upscale` smaž ručně); se zapojeným ReShade to nestačí (viz ReShade níže).

## autoexec.cfg a odstraněný úsporný režim F4
- Experimentální úsporný režim (F4: Quality / Balanced, nižší rozlišení renderu dopočítané DLSS) byl odstraněn –
  dělal duchy a posunuté stíny a světla. Mod pracuje vždy v nativním rozlišení renderu (DLAA, volitelně supersampling).
- Instalace nakopíruje `bms\cfg\bms_dlss_upscale.cfg` a do `bms\cfg\autoexec.cfg` přidá řádek
  `exec bms_dlss_upscale`. Ten jen při každém startu hry nastaví nativní rozlišení renderu; klávesa F4 se už nenastavuje.
- Když má F4 ze starší verze ještě přiřazený starý režim, klávesa nic nedělá. Jinou akci
  jí přiřadíš v nastavení kláves hry.
- Když je obraz rozmazaný (i po odinstalaci), zadej v konzoli hry `mat_viewportscale 1`.

## Doporučené nastavení
- **Obraz:** DLSS nebo FSR v nativním rozlišení (DLAA). DLSS preset K (výchozí) má nejklidnější ploty a dráty, i s Frame
  Generation, za pohybu s ním ale kouř a mlha vypadají jako po kompresi a tekoucí voda vypadá pomalejší. L a M kreslí kouř
  a mlhu lépe, ploty se s nimi za pohybu víc vlní. L je náročnější.
- **Frame Generation:** monitor 144–165 Hz: 2× nebo Auto. 240 Hz a víc: 3×–4× nebo Auto. Vyšší násobek = méně
  skutečných snímků a delší odezva – Auto drží skutečné snímky co nejvýš.
- **V-Sync ve hře: vypnutý** – používej strop FPS modu s G-SYNC / FreeSync. Se zapnutým V-Sync (nebo s výhradní
  celou obrazovkou v jiném rozlišení než plocha) jde Frame Generation zapnout jen s restartem hry.
- **Rozlišení hry nižší než monitor:** spouštěj hru se zapnutou Frame Generation. Mod pak přepne monitor na rozlišení
  hry se stejnou frekvencí jako plocha a při Alt+Tabu a na konci ho vrátí (`[present] FgModeSwitch=1`, výchozí;
  `0` = vypnuto, hra pak zůstane malým oknem a mnoho snímků se nezobrazí).
- **Snížení odezvy:** nech zapnuté (`[latency] Mode=1`, výchozí).
- **DLSS-G, nebo FSR?** DLSS-G lépe zvládá rychlé efekty (paprsky, jiskry). Generátor FSR v modu drží ploty a pletivo
  při otáčení klidnější a na kartách bez vícenásobného generování je cestou k 3×–6×.

## Řešení potíží
- **Mod nic nedělá (menu Alt+N se neotevře):** hra neběží s volbou spuštění „DXVK“ („Hrát DXVK“), nebo aktualizace
  hry vrátila původní `d3d9.dll` – spusť znovu `install.bat`. Spusť ho znovu i po instalaci nebo přeinstalování
  ReShade.
- **Menu hlásí, že DLSS / FSR neběží:** vypni v nastavení hry MSAA. Podrobnosti jsou v lozích.
- **Frame Generation se sama vypnula:** důvod ukazuje menu (řádek Stav) a log. Když se jen nestihla spustit (pomalý
  první start), mod to zkusí znovu sám; pomůže i vypnout ji a zapnout v menu.
- **Po pádu je Frame Generation vypnutá:** když minulé spuštění skončilo pádem nebo chybou grafické karty, mod hru
  jednou spustí bez Frame Generation. Zapneš ji znovu v menu. `[fg] SafeStart=0` tohle vypne.
- **Obraz hry, menu a myš v levé horní části obrazovky při rozlišení vyšším než plocha** (DLDSR / DSR vybrané
  v nastavení videa hry): od 1.2.8 to opravuje položka menu Pokročilé → Obraz → „Správné měřítko při DLDSR“
  (`[present] DpiAware=1`, výchozí zapnuto). Kdyby se s ní obraz nebo menu zobrazovaly špatně, vypni ji a restartuj
  hru.
- **Světlá stopa za kuželem svítilny při otáčení** (DLSS preset K): od 1.2.8 opraveno, s presetem K automaticky (`[dlaa]
  LightHistoryFix=-1`). S rozsvícenou svítilnou to v pohybu stojí část FPS; `LightHistoryFix=0` opravu vypne. Viz
  `bms_dlss.ini`.
- **Ploty nebo pletivo se ve stoje vlní nebo míhají:** od 1.3.0 opraveno se všemi presety DLSS (s L a M od 1.2.9) a od
  1.4.4 i s FSR, automaticky (`[dlaa] Stabilize=-1`). Po zastavení chvíli trvá (asi 18 skutečných snímků), než se
  uklidní. Za pohybu se ploty s DLSS presety L a M vlní víc než s FSR. Viz `bms_dlss.ini`.
- **Skvrnitá stopa za svítilnou s DLSS presetem L nebo M (1.2.9):** opraveno v 1.3.0. Kdo mod poprvé nainstaloval ve
  verzi 1.2.9 a stopu pořád vidí, ať mod aktualizuje a spustí `install.bat`: od 1.4.6 vrátí `[dlaa] StabilizeMove` na
  `0` sám.
- **Šedé šmouhy na zdi za zbraní** (DLSS preset K, hlavně s Frame Generation): od 1.2.9 opraveno, s presetem K
  automaticky (`[dlaa] WeaponTrailFix=-1`; `0` opravu vypne).
- **Při Alt+Tabu na chvíli černá obrazovka se zapnutým Auto HDR ve Windows:** jeden hráč to vyřešil v NVIDIA app
  (profil Black Mesa) nastavením „Vulkan/OpenGL Present Method“ na „Prefer layered on DXGI Swapchain“. Mod s tímto
  nastavením funguje, i s Frame Generation.
- **Logy:** `bms_dlss.log` (strana hry) a `bms_dlss_helper.log` (DLSS / FSR / Frame Generation)
  v `bin\thirdparty\dxvk-windows-x86`, minulé spuštění jako `.prev`. Položka menu „Uložit hlášení chyby“ (oddíl
  Výkon) je sebere do jedné složky.
- **Nahlášení chyby:** na Nexus Mods nebo GitHubu (odkaz níže) – popiš, co jsi dělal, jakou máš kartu, a přilož oba
  logy. Logy obsahují verzi Windows, GPU, ovladač a cestu ke složce hry (může v ní být jméno uživatele Windows).

## ReShade
> **Opraveno v 1.2.5:** s ReShade pro Direct3D 9 zapojeným před modem byl v 1.2.3 a 1.2.4 obraz v pohybu
> horší (duchy zaměřovacího kříže, rozmazané FSR), protože DLSS / FSR nedostávaly hloubku. Teď je stejný jako bez
> ReShade.

- **Doporučeno:** ReShade **6.7.1 nebo novější** pro **Direct3D 9**. V instalátoru ReShade vyber `bms.exe`
  a „Microsoft DirectX 9“, pak spusť `install.bat` modu (znovu). Na pořadí nezáleží – `install.bat` ReShade najde
  a zapojí ho před mod: hra → ReShade → bms-dlss → DXVK. Po přeinstalaci ReShade nebo modu a po aktualizaci hry spusť
  `install.bat` ještě jednou.
- **Kontrola:** po spuštění hry musí být v `bin\thirdparty\dxvk-windows-x86\bms_dlss.log` řádek
  `ReShade: D3D9 chained`. Když chybí menu Alt+N, řetěz nefunguje (viz níže).
- **Proč je `install.bat` potřeba:** instalátor ReShade dá svůj `d3d9.dll` do `bin\`. Hra ho načte dřív než složku
  modu, takže sám ReShade spustí hru na Direct3D 9 Windows – bez DXVK a bez modu (menu Alt+N chybí). `install.bat`
  změní jen tyto klíče v `ReShade.ini`, který ReShade čte (obvykle `bin\ReShade.ini`): `[PROXY] EnableProxyLibrary=1`,
  `ProxyLibrary=…\bms_dlss_d3d9.dll` (kopie modu v jeho složce) a `[INSTALL] MaxEffectRuntimes=1` (efekty jen pro
  okno hry – jinak ReShade přidá `ReShade2.ini` / `ReShade3.ini` pro skrytá okna menu hry). Ostatní nastavení,
  presety a shadery ReShade zůstanou. ReShade starší než 6.7.1 `[PROXY]` nezná – `install.bat` na to upozorní.
- **Výsledek:** efekty se kreslí před frame generation, takže jsou i ve vygenerovaných snímcích; menu modu zůstane
  nad efekty; efekty z hloubky (MXAO, DOF, mlha) dostanou hloubku hry.
- **Hloubka:** ve výchozím nativním rozlišení (DLAA) sedí bez nastavování. `RESHADE_DEPTH_INPUT_IS_REVERSED=0`
  nech (instalátor ReShade ho pro Black Mesa nastaví sám).
  `RESHADE_DEPTH_INPUT_X_SCALE` a `RESHADE_DEPTH_INPUT_Y_SCALE` nech na 1.
- **ReShade pro Vulkan** (instalace s API „Vulkan“) funguje jen bez frame generation. S ní efekty nejsou vidět, ale
  stojí výkon; mod pak zapíše varování do `bms_dlss.log` a krátce ho ukáže ve hře. Řešení: v instalátoru ReShade ho
  odinstaluj, nainstaluj ReShade pro Direct3D 9 a spusť znovu `install.bat`.
- **Upozornění na výkon: ReShade bere FPS, i když jsou všechny efekty vypnuté.** V testu (RTX 5080, 2560×1440, DLAA)
  klesla hra ze 146 na 132 FPS (asi −10 %) jen tím, že byl ReShade zapojený před modem; je to vlastní práce ReShade
  na každý snímek (0,7 ms bez frame generation, 1,7 ms s ní), ne modu. Každý zapnutý efekt stojí ještě něco navíc.
  V adaptivních režimech frame generation pak může generátor naskočit dřív. Výkon bere i ReShade pro Vulkan, a to
  i ve chvíli, kdy jeho efekty s frame generation nejsou vidět.
- **HUD s FSR Frame Generation:** od 1.2.6 mod skládá obraz bez HUD i s efekty ReShade (`[fg] HudLessReShade=2`,
  výchozí), takže HUD a zaměřovač zůstávají ve vygenerovaných snímcích ostré (FSR 2×–6× i FSR adaptivní). Efekty,
  které mění barvu HUD jinak než barvu scény (např. Daltonize, DisplayDepth s prolnutím, hloubka ostrosti, některé
  barevné úpravy), mohou vedle zaměřovače nechat slabý barevný lem. UIMask s rozšířenou nebo rozmazanou maskou nechá
  kolem HUD slabou svatozář. DLSS Frame Generation tento obraz nepoužívá (jako v 1.2.5) a netýká se jí to.
  `HudLessReShade=0` = jako v 1.2.5 (HUD s FSR Frame Generation duchuje).
- **Omezení:** overlay ReShade (Home) je i ve vygenerovaných snímcích. Efekty z hloubky se mohou mírně chvět (jitter
  DLSS). Ostření v ReShade se sčítá s ostřením modu (`[upscale]`).
- **Odebrání:** `uninstall.bat` vrátí klíče `[PROXY]` do původního stavu (ReShade pak zase spouští hru na Direct3D 9
  Windows). Se zapojeným ReShade **neodebere** mod ani „Ověřit integritu souborů“ ve Steamu – ReShade dál načítá
  `bms_dlss_d3d9.dll`. Ručně: v `bin\ReShade.ini` nastav `EnableProxyLibrary=0` a `ProxyLibrary=` (prázdné), pak smaž
  `bms_dlss_d3d9.dll`. Když ReShade odinstaluješ jeho instalátorem, mod dál funguje; `install.bat` pak smaže
  zbylý `bms_dlss_d3d9.dll`.
- **Starší verze:** `uninstall.bat` z bms-dlss 1.2.2 a starších o řetězu neví – odinstaluj `uninstall.bat` verze,
  která ho nastavila (nebo novější).

## Známá omezení
- Mod ladím a zkouším hlavně na maximálním nastavení grafiky. Při nižším FPS nebo jiném nastavení grafiky mohou být některé
  z vad níže vidět víc: při nízkém FPS se mezi dvěma snímky změní víc věcí a upscaler má méně čerstvých snímků, ze kterých
  skládá obraz.
- Při rychlém otáčení je s Frame Generation kolem zbraně a rukou slabé halo (pozadí za zbraní se musí dopočítat).
  S více skutečnými snímky je menší. Tenká čára, kterou vedle zbraně kreslilo DLSS-G, je od 1.2.9 výrazně slabší
  (`[fg] DlssgWeaponEdge`).
- DLSS: za pohybu se ploty a pletivo s presety L a M vlní víc než s FSR (ve starším měření asi 1,5× až 2×), hlavně při
  pohybu do stran a nejvíc s Frame Generation; po zastavení chvíli trvá, než se uklidní. Ve stoje jsou klidné. Oprava
  pro stání (od 1.4.4 i s FSR) zabere asi 300 MB paměti grafické karty ve 3840×2160 (asi 130 MB ve 2560×1440) a ve stoje
  asi 0,25 ms práce GPU na snímek ve 3840×2160 (`[dlaa] Stabilize=0` ji vypne). Část pro pohyb (`[dlaa] StabilizeMove`)
  je od 1.3.0 výchozí vypnutá, protože rozmazávala i světlo svítilny.
- Tráva se za pohybu chvěje, s DLSS i s FSR. Stéblo je často tenčí než pixel, upscaler ho skládá z několika snímků a za
  pohybu ho úplně v klidu neudrží. Víc je to vidět v nižším rozlišení, se silným doostřením a s mip biasem pod výchozích
  −0,5.
- Tenké dráty, ploty a průhledné pletivo se za pohybu vlní, s DLSS i s FSR. Průhledné ploty a mříže drží od 1.4.6 lépe
  pohromadě (dřív mohly slábnout a s presetem K z nich na chvíli mizely celé kusy; s M jsem to viděl taky, ale ne
  pokaždé). Tak klidné jako ve stoje nejsou. Kabely, ostnatý drát a většina ostatních plotů vypadají zhruba stejně jako
  v 1.4.5. Klece výtahů v kapitole Blast Pit zatím opravené nejsou.
- Pletivo lávek nad tekoucí vodou se s DLSS může slít do jedné plochy.
- DLSS preset K: kouř a mlha vypadají za pohybu jako po kompresi. Dělá to preset sám, L a M je kreslí lépe.
- DLSS preset K: po pohybu kamery se některé plochy, třeba kovové rošty, uklidňují asi dvě sekundy. S L a M je to dřív.
- DLSS preset K: zeď osvícená otáčejícím se červeným majákem může být pořád trochu zrnitá. L a FSR jsou tam čistší.
- Malé svítivé body (jiskry, mouchy nad mrtvolou, body kolem krystalů na Xenu) s DLSS i s FSR slábnou nebo mizí.
- Animované plochy často vypadají pomalejší nebo měkčí než bez modu, třeba světelné vzory, které voda hází na stěny,
  tekoucí voda, masité stěny na Xenu a řasa v bažině, nejvíc s presetem K. Upscaler průměruje několik snímků a hra mu k
  těmhle animacím nedává žádný údaj o pohybu. Když mod upscaleru řekne, ať víc věří aktuálnímu snímku, animace je
  rychlejší, ale plocha a tenké věci před ní blikají. Obojí najednou nejde, vybral jsem klidnější obraz. Podle mé
  zkušenosti mají FSR a preset K s pohybujícími se částicemi potíže i ve hrách, které je podporují oficiálně.
- Smetí poletující ve vzduchu je za pohybu s FSR a s DLSS presetem K rozmazané. L a M ho drží mnohem ostřejší.
- S FSR jsou některé pohyblivé obrazovky počítačů měkčí než ve hře (od 1.4.6 je ostřejší jen zrnění na televizorech).
  Obrazovky počítačů vypadají dobře s DLSS presetem M. Zrnění televizí je s presetem K měkčí a méně živé než ve hře, s L a
  M rozmazané.
- S FSR občas problikne záře krystalu na hladině jezera v čedičové jeskyni (Blue Shift).
- Energetické paprsky s DLSS presetem K mohou nechávat slabé otisky minulých poloh a jiskry s FSR slabé světlé čáry.
- Po změně rozlišení hry může zmizet sluneční světlo a zem zůstane tmavá. Dělá to hra i bez modu. V mém testu se
  světlo vrátilo po nahrání hry uložené před změnou rozlišení (F7 nahraje poslední rychlé uložení).
- FSR tlumí rychlé slabé mihotání světel, třeba červených lamp v kapitole Interloper: na zdi vedle jedné z nich z něj
  zbylo asi 40 %, s DLSS asi 90 %. FSR průměruje několik snímků a `[upscale] FsrShadingChange` na to nemá vliv.
- U DLSS-G použije ovladač vlastní preset generování snímků; přepsání presetu FG v NVIDIA App / Profile Inspectoru
  se na mod nemusí uplatnit.
- FSR Frame Generation 3×–6× velmi rychlé efekty prolíná (paprsek tau kanónu může být v generovaných snímcích
  dvakrát).
- **S Frame Generation nefungují overlaye:** OSD RivaTuneru / MSI Afterburneru (RTSS), HUD DXVK a OBS „game
  capture“. Se zapnutou Frame Generation snímky zobrazuje mod (`bms_dlss_helper.exe`), ne hra, takže overlaye kreslené
  do obrazu hry nejsou vidět. Místo nich: FPS ukáže vlastní ukazatel modu (menu, nebo `[menu] FpsCounter=1`), v OBS
  použij záchyt okna nebo monitoru; limit snímků nastavený v RTSS dál omezuje skutečné snímky hry. S vypnutou Frame
  Generation tyto overlaye fungují normálně. Steam overlay od 1.2.6 funguje (viz níže).
- Rovnoměrnější snímky potřebují kartu NVIDIA a práva správce (`[fg] GamePresentPriority`). Bez nich se snímky
  zobrazují zhruba jako v dřívějších verzích (měřeno jen s cílem nad obnovovací frekvencí).
- V jiném rozlišení hry než plocha jde Frame Generation jen tehdy, když je zapnutá při startu hry (zapnutá za hry
  naběhne až po restartu). Při přepnutí režimu monitoru (Alt+Tab, konec) může být obrazovka až asi sekundu černá.
- Když po Alt+Tabu zůstane na obrazovce obraz hry, nastav v `bms_dlss.ini` `[present] DxvkFse=0` a nahlas to
  prosím i s logy.
- `d3d9.dll` a `bms_dlss_helper.exe` nejsou podepsané. Klávesy menu používají háček klávesnice jen pro okno hry a jen
  za jejího běhu (ne pro celý systém). Vlastní kód modu se nepřipojuje k internetu. Knihovny DLSS
  a FSR v balíku jsou od NVIDIE a AMD. Některé antiviry přesto mohou varovat;
  kontrolní součty SHA256 všech souborů jsou v `SHA256SUMS.txt`.
- Testováno jen na jednom PC (RTX 5080, 2560×1440, 165 Hz VRR). Neověřeno: AMD, Intel a jiné karty NVIDIA, monitory bez
  VRR, 4K s adaptivními režimy, adaptivní režimy, když hra sama běží těsně pod cílem (asi 75–85 % cíle), přepnutí
  režimu monitoru s jinými rozlišeními nebo s více monitory, Alt+Tab s Frame Generation v jiném rozlišení než plocha
  (nekontrolováno na obrazovce), účet Windows bez práv správce (i rovnoměrnější snímky bez práv správce s výchozím
  stropem). Pomalá PC byla jen napodobena (méně jader CPU, pozastavený helper).
- Hra, která zrovna neodpovídá (dlouhé načítání), se po Alt+Tabu minimalizuje pozdě; do té doby je vidět její obraz.
- **HDR výstup zatím není podporovaný.** DXVK HDR-mod: od 1.2.6 si DLSS / FSR zachovají přesnost povýšeného formátu
  (`[bridge] HighPrecision=1`), takže tmavé plochy už nejsou pruhované. Frame Generation dál pracuje s 8bitovými
  snímky SDR: když je zapnutá, zobrazený obraz je zase 8bitový (tmavé plochy mohou být pruhované, hodnoty nad bílou SDR
  se oříznou). DLSS Frame Generation od NVIDIA snímky ve formátu scRGB z HDR-modu vůbec neumí; HDR výstup pro FSR
  Frame Generation se připravuje. S upgradem backbufferu a vypnutým HDR ve Windows je obraz tmavší, i bez modu;
  pokusné `[debug] HdrSdrEncode=1` ho bez Frame Generation vrátí skoro na normální jas. HDR výstup nebyl testován.
- Tenké lesklé hrany (např. na zbrani) se s DLSS / FSR mohou mírně mihotat; bez nich je tam místo toho aliasing.
- Animovaná vodní hladina (kromě tekoucí vody z dalšího bodu) je od 1.2.6 výrazně méně rozmazaná. S DLSS se ale na
  některých místech chvěje víc než bez modu a s FSR je za chůze o něco měkčí (animace vody nemá pohybové vektory). Co je
  vidět skrz hladinu (dno, ponořené části rostlin), je málo vyhlazené a může vypadat rozpixelovaně, protože upscaler na
  hladině používá jen málo starších snímků nebo žádné (kromě vody s pěnou nebo povlakem v Blue Shiftu s DLSS). Ověřeno jen
  na několika místech. S DLSS pomůže při pohledu zpod vody `[upscale] WaterDlss=2` (od 1.2.8), hladina pak není zrnitá.
- Tekoucí voda (řeky, kanály, vodopády) je s modem měkčí než bez něj a místy se hýbe znatelně méně. Nejvíc je to znát
  s DLSS presetem K. V aréně Gonarchy na Xenu je při 60 FPS změna vody mezi snímky zblízka s FSR asi čtvrtinová a s K
  asi osminová proti hře bez modu, takže voda vypadá pomalejší. Pod jedním roštem v Blue Shiftu je s K jen asi
  desetinová. V kanálu v Blue Shiftu jsem rozdíl v rychlosti neviděl. Verze 1.4.5 značila vodu silněji. Držela si tak
  víc pohybu, ale rošty a zábradlí před ní kmitaly a s DLSS se v dálce mihotala. Staré chování vrátí
  `[upscale] ScrollReactive=1` (FSR) a `ScrollWaterDlss=0` (DLSS); `install.bat` obě volby zase nastaví na výchozí.
- Svítilna s DLSS presetem K: oprava z 1.2.8 (`[dlaa] LightHistoryFix`, s K automaticky) stopu za kuželem výrazně zeslabí,
  ale ne vždy úplně odstraní (ve 3413×1920 asi jako preset L, ve 2560×1440 zhruba dvakrát silnější). Od 1.4.6 běží jen při
  rozsvícené svítilně (`[dlaa] LightFlashOnly=1`). V pohybu pak stojí asi 6–14 % FPS ve 2560×1440 a 14–20 % ve 3413×1920
  (ve stoji asi 1–2,5 %). Čísla jsou starší, 1.4.5 je za pohybu asi o 3 % rychlejší než 1.4.4. Ploty se za pohybu mohou
  mihotat o pár procent víc. S `OutputScale` nad 1 běží jen část opravy. Měřeno jen na jednom PC; `LightHistoryFix=0`
  opravu vypne. S rozsvícenou svítilnou za denního světla vypadají některé plochy z určitého úhlu jako po kompresi. Ve tmě
  ale stopa bez opravy vadí víc, proto zůstává zapnutá.
- Správné měřítko při DLDSR (`[present] DpiAware=1`, od 1.2.8 výchozí): kdyby se obraz nebo menu zobrazovaly špatně,
  vypni ho v menu (Pokročilé → Obraz) a restartuj hru.
- S ReShade pro Direct3D 9 a FSR Frame Generation mohou některé efekty (např. Daltonize, DisplayDepth s prolnutím,
  hloubka ostrosti) nechat vedle zaměřovače slabý barevný lem a UIMask slabou svatozář kolem HUD (viz „ReShade“).
- **Steam overlay s Frame Generation** (Shift+Tab, od 1.2.6): dokud je overlay otevřený, hra se zobrazuje bez Frame
  Generation se stropem podle výstupu Frame Generation; Frame Generation se vrátí asi sekundu po zavření
  (`[fg] OverlayFallback=1`). Oznámení Steamu a počítadlo FPS Steamu se zapnutou Frame Generation pořád vidět nejsou.
  Overlay se objeví asi 2 sekundy po Shift+Tab (bez Frame Generation asi za 0,2 s): Steamu tak dlouho trvá, než
  začne do okna hry znovu kreslit. Druhý Shift+Tab během čekání Steam ignoruje a stisk hned po objevení overlay zase
  zavře.
  Steam ho někdy asi půl sekundy po objevení sám zavře; od 1.4.4 ho mod otevře znovu, takže může jednou
  bliknout. S otevřeným menu modu se ke Steamu dostane jen Shift+Tab: když máš pro overlay jinou zkratku, menu nejdřív zavři.
- Monitory bezpečnostních kamer: hlášené stopy za pohybujícími se objekty v obraze kamery se nepodařilo vyvolat;
  zrnění a změny obrazu jsou opravené v 1.2.5. Pokud stopy pořád vidíš, napiš prosím, na kterém místě.
- DLSS preset K: laserové paprsky se za pohybu vlní a za nimi mohou být vidět slabé obrysy stěn. Dělá to samotný
  preset K (stejné je to i s `[upscale] LaserFix=0`); presety L, M a FSR jsou na stejném místě v pořádku.
- Viditelné stupně v tmavých šedých přechodech (např. v tmavých tunelech) jsou ze hry. Stejně vypadají i s vypnutým
  modem (Alt+F8).
- Mod nepoužívej v multiplayeru.

## Změny
**1.4.6**
- `install.bat` při každém spuštění vrátí opravy obrazu v `bms_dlss.ini` na výchozí, takže je mají všichni stejné. Nastavení
  z menu a klávesy zůstanou. Instalátor vypíše, co změnil, a starý soubor nechá jako `bms_dlss.ini.before-1.4.6`.
- Rošty, zábradlí a lávky před tekoucí vodou s FSR kmitají mnohem méně (GitHub #3). Trochu zrnění a za pohybu zubaté hrany
  zůstávají. Tekoucí voda a vodopády jsou s FSR většinou měkčí než v 1.4.5 a místy vypadají pomalejší, i tam, kde před
  nimi nic nestojí. `[upscale] ScrollReactive=1` vrátí stav z 1.4.5.
- Řeka v aréně Gonarchy se s DLSS v dálce už nemihotá. Změna platí i pro další řeky a jezírka a zklidnila také rošt nad vodou
  v Blue Shiftu. Voda je za to měkčí a s presetem K vypadá pomalejší. `[upscale] ScrollWaterDlss=0` vrátí stav z 1.4.5.
- Řasa plovoucí na hladině v bažině v Blue Shiftu se s DLSS ve stoje už nechvěje. S presetem K ale pluje pomaleji než bez
  modu a je o něco měkčí. S FSR je taky klidnější, ale pomalejší a měkčí než v 1.4.5.
- Voda s pěnou nebo povlakem v Blue Shiftu, třeba jezero v čedičové jeskyni, se s DLSS ve stoje v dálce už nechvěje. Je za
  to měkčí a teče pomaleji, nejvíc s presetem K.
- Masité stěny na Xenu v Blue Shiftu blikají mnohem méně, hlavně ve stoje (GitHub #3). S L a M je to ve stoje pořád až asi
  dvakrát tolik co bez modu. S FSR a K se jejich povrch hýbe pomaleji než bez modu a s FSR je za pohybu o něco měkčí.
- Průhledné ploty a mříže, které dřív za pohybu bledly nebo mizely po kusech, drží lépe pohromadě. Dráty a ostatní ploty
  vypadají zhruba stejně jako dřív.
- Některé rostliny ve větru se chvějí méně, nejvíc v Blue Shiftu (GitHub #3). S FSR a s presetem K jsou
  tam o něco měkčí.
- Zrnění na televizorech je s FSR mnohem ostřejší. Okem vypadá prakticky stejně jako bez modu. Ostatní obrazovky se
  nezměnily.
- Lesklé podlahy se ve stoje chvějí mnohem méně. S presetem K jsou za pohybu o něco měkčí.
- S presetem K a zhasnutou svítilnou jsou stěny pod sirénou a v tramvaji za pohybu méně zrnité. Způsobovala to oprava
  stopy za svítilnou. Teď běží a stojí výkon jen s rozsvícenou svítilnou (`[dlaa] LightFlashOnly=0` = pořád jako v 1.4.5).
  Cenou je místy o něco méně jemné kresby na zemi a rostlinách za pohybu.
- Blue Shift mi ve 3 z asi 155 startů spadl hned po načtení mapy. Mod teď vynechává úklid paměti, při kterém hra padala. Pád
  neumím vyvolat schválně, takže nevím jistě, že je pryč.
- Menu už nedoporučuje DLSS preset K. Píše, co který preset umí a co kazí. Výchozí zůstává K.
- Z menu i z `bms_dlss.ini` zmizely `[latency] SampleSync`, „Hloubka pro DLSS“ (`[dlaa] DepthMode`, Alt+F5) a několik dalších
  voleb pro pokusy. Když je ve svém souboru máš, mod je ignoruje.
- Aktualizuj přes `install.bat`, ne kopírováním jednotlivých souborů.

**1.4.5**
- DLSS i FSR stojí o něco méně výkonu grafiky, protože mod dělal na každém snímku práci, která obraz neměnila. S
  presetem L ve 3840×2160 stoupla hra z 90 na 92 FPS, s FSR z 147 na 152 (RTX 5080, ve stoje, bez Frame Generation).
- S FSR se v aréně Gonarchy už ve stoje nemihotají vzdálené krystaly a tráva. Způsobovala to oprava částic z 1.4.4,
  protože označovala i svítící mlhu před nimi. Mlhu a kouř teď mod nechává být. Kapky, tříšť, jiskry a oheň označuje
  dál.
- Energetické paprsky s FSR už neblednou (GitHub #3), nejvíc to bylo vidět na modrých výbojích v kapitole Office
  Complex. Jednomu z těch výbojů zbylo s FSR asi 35 % jasu a s DLSS presetem K asi polovina. Teď si s obojím drží asi 90
  % a víc.
- DLSS preset M už nerozmazává kresbu uvnitř energetických paprsků. Ověřeno na paprsku teleportu ve vesnici Vortigauntů
  v kapitole Interloper.
- S DLSS presetem K se dráty, klece a další tenké detaily za pohybu chvějí méně a hned po zastavení už skoro vůbec.
  Oprava stopy za svítilnou je považovala za měnící se světlo a pořád dokola jim brala vyhlazení. Stopa se dál
  odstraňuje a K běží za pohybu asi o 3 % rychleji.
- Když DLSS za hry selže, mod přejde na FSR a DLSS zkusí znovu po 15 sekundách, potom po 1 a po 5 minutách. Pak zůstane
  u FSR, dokud nezměníš upscaler, preset nebo rozlišení. Dřív zůstalo DLSS vypnuté až do restartu hry.
- DLSS Frame Generation se už nevypne až do restartu, když se spouští déle než minutu, třeba na pomalém PC. Mod to po 10
  sekundách zkusí znovu a vzdá to až po pěti neúspěších za sebou.
- Při změně rozlišení mod počká na rozpracovaný snímek až 30 sekund. Dřív čekal 2 sekundy a pak DLSS / FSR i Frame
  Generation vypnul až do restartu.
- S pevným násobkem Frame Generation mohla hra zůstat 2 % pod svým stropem. Při 2× a cíli 157 FPS to bylo 76,9
  skutečných FPS místo 78,5.
- Opraveno: na kartách AMD a Intel bez podpory priority fronty vynechávala Frame Generation rozšíření Vulkanu, které
  potřebuje, a nemusela se spustit. Našel jsem to v kódu, takovou kartu na vyzkoušení nemám.
- Enter i Del u číselné položky v menu teď vrátí výchozí hodnotu vždy. Dřív se nestalo nic, když byla nastavená hodnota
  od výchozí daleko.
- „Vše na výchozí“ v menu vrátí i `[fg] PreferencePct` a vstup DLSS presetů K a L. Už také nezapne mod, který jsi vypnul
  přes Alt+F8.
- Odstraněno pár nepoužívaných zkušebních voleb. Když je máš ve svém `bms_dlss.ini`, mod je ignoruje.
- Při aktualizaci spusť jako obvykle znovu `install.bat`. Jednotlivé soubory ručně nekopíruj.

**1.4.4**
- Vodopády, tříšť a jiné rychlé částice se s FSR už netrhají na zubaté cáry (GitHub #3). Hra k nim nedává žádný údaj o
  pohybu, takže FSR kapky táhlo za sebou. Mod je teď označí a FSR se tam víc řídí aktuálním snímkem. Porovnal jsem
  vodopád v Blue Shift a jeden na Xenu: kapky vypadají mnohem víc jako ve hře bez modu. Označuje se i kouř, jiskry a
  oheň (kouř a mlha od 1.4.5 už ne). Když je ve scéně najednou víc než 64 částic kouře nebo tříště (mraky na jednom
  pozadí menu jich mají 200), mod je nechá být, protože jejich označení stojí výkon grafiky. `[upscale] ParticleFix=1`
  (výchozí); `2` = označit vždy všechny, `0` = jako dřív.
- Elektrické výboje složené z částic (utržené kabely a voda pod proudem v Blue Shift) zůstávají s FSR celé. V 1.4.3 z nich
  zbyly jen roztrhané tečky. DLSS s presetem K je ztlumovalo a ztrácely se tenké větve; teď z nich zachová zhruba
  stejně jako FSR.
- Jemné vzory v dálce jsou s FSR ve stoje klidné, třeba pruhované obrazovky v hlavním menu nebo pletivo. DLSS to už
  umělo (`[dlaa] Stabilize=-1`), teď to platí i s FSR. Zabere to asi 130 MB paměti grafické karty ve 2560×1440 a asi
  300 MB ve 3840×2160.
- Tekoucí voda s DLSS presetem K už ve stoje nevypadá zpomaleně (ověřeno v kanálu v Blue Shift). Stejné průměrování ji
  totiž bralo jako blikání. (1.4.6 tekoucí vodu změnila znovu, viz Známá omezení.)
- Frame Generation už nezahazuje snímky, když ovladač NVIDIA vede výstup modu přes DXGI. Na mém PC se tak ztrácelo 31
  až 101 z asi 780 snímků každých 5 sekund, takže obraz škubal. Teď jsou to 0 až 4.
- Opraven další případ, kdy po Alt+Tabu myš neotáčela kamerou a klávesnice fungovala. Windows někdy minimalizované
  hře oznámí, že je zase aktivní, a hra pak skutečný návrat přehlédla. Mod to teď pozná.
- Steam overlay zůstává s Frame Generation otevřený (GitHub #3). Steam ho někdy asi 2,5 sekundy po Shift+Tab sám
  zavřel, nebo se overlay pořád dokola objevoval a mizel. Když se zavře sám, mod ho otevře znovu, takže může jednou
  bliknout (`[fg] OverlayReopen=1`, výchozí; `0` = vypnuto).
- Shift+Tab otevře Steam overlay i s otevřeným menu modu a menu už nereaguje na klávesy, které mačkáš v overlayi.
- Při aktualizaci spusť jako obvykle znovu `install.bat`. Soubory z 1.4.4 nefungují dohromady se soubory ze starších verzí.

**1.4.3**
- Opraveno: desetinná čárka v `bms_dlss.ini` (`0,75` místo `0.75`) se u několika nastavení nečetla správně. U
  `[upscale] WaterReactive` platila jako 0 a vypnula úpravu vody s FSR. Teď tam čárka i tečka fungují, a také
  u `[fg] AutoUpHold`, `AutoDownHold`, `AdaptMarginMs` a `[dlaa] Stabilize...`. Když je `WaterReactive` prázdné nebo to
  není číslo, platí výchozí `0.75`.
- S FSR a generováním snímků mod počítal pohybové vektory dvakrát, kdykoli hra kreslila vodu, laser, monitor s živým
  obrazem kamery nebo posouvanou texturu. Teď to dělá jen tehdy, když kreslí elektrický výboj nebo jiný paprsek se
  stejnou texturou. Obraz zůstává stejný. Ušetří to trochu výkonu grafiky, kolik přesně, jsem neměřil.
- Při aktualizaci spusť jako obvykle znovu `install.bat`. Soubory z 1.4.3 nefungují dohromady se soubory ze starších verzí.

**1.4.2**
- Opraveno: elektrické výboje s FSR a s DLSS presetem K skoro úplně mizely, například u vody pod proudem v Blue Shift
  (GitHub #3). S FSR a s presetem K mohou být pořád o něco slabší než bez modu. Výchozí `[upscale] LaserFix=1` je teď
  zahrnuje. Pokud máš kvůli tomu nastavenou `3`, můžeš ji vrátit na `1`.
- Mřížky s tenkými proužky s FSR ve stoje blikají mnohem méně a za chůze asi o třetinu méně (GitHub #3). FSR považovalo
  proužky za změnu osvětlení a pořád je překreslovalo. Světlo, které se rozsvítí, se za to ustálí o pár snímků později.
  `[upscale] FsrShadingChange=0.3` (výchozí); `1` = jako dřív.
- Voda se s FSR ve stoje chvěje asi o 40 až 50 % méně než v 1.4.1. Za chůze má jemné vlnky o něco měkčí. Výchozí
  `[upscale] WaterReactive` je teď `0.75` místo `0.9`. Aktualizace nechává tvůj `bms_dlss.ini` beze změny, proto mod
  hodnotu `0.9` čte jako `0.75`. Původní sílu nastavíš hodnotou `1`.
- Menu: v seznamu presetů DLSS už není preset K dvakrát.

**1.4.1**
- Opravena chyba z 1.4.0: na Xenu se třpytily hrany viděné skrz silová pole (trubky, mříže, kabely), nejvíc s FSR
  (GitHub #3). Nová oprava posouvaných textur označila i průhledné silové pole a tím vypnula vyhlazení všeho za ním.
  Průhledné vrstvy se teď nechávají být, stejně jako v 1.3.0. Pokud máš kvůli tomu nastavené `[upscale] ScrollFix=0`,
  můžeš ho vrátit na `2`.
- Položka „Fáze jitteru“ už v menu není. S jinou hodnotou než výchozí 8 jsou ploty neklidnější. Pokud ji máš změněnou, nastav
  v `bms_dlss.ini` `[jitter] Phases=8`.

**1.4.0**
- Oprava pro veřejnou betu Black Mesa na Steamu (build 27526170): pohybové vektory pohyblivých objektů zase fungují,
  takže tramvaj, pohyblivé nápisy a další pohyblivé věci jsou s DLSS ostré (GitHub #1). Beta ukládá hloubku scény
  v jiném formátu; mod teď přijme oba, takže funguje na betě i na běžné větvi.
- Opraveno: v nativním rozlišení (DLAA / FSR Native AA) mohla podlaha ve světle lamp a svítících předmětů problikávat
  malými černými skvrnami (GitHub #3). `[upscale] LightJitterFix=1` (výchozí); `0` = vypnuto.
- Laserové paprsky (laboratoře Lambda, Xen, laserové miny, věže) si s DLSS a FSR drží svůj vzhled. Dřív je upscaler
  vyhlazoval a paprsek byl klidnější nebo rozmazanější než ve hře, hlavně s presety K a M. DLSS teď na paprscích používá
  jen aktuální snímek a FSR je dostává v reactive masce. Označí se jen jasná část paprsku, takže stěny za paprsky
  zůstanou čisté. `[upscale] LaserFix=1` a `LaserMaskMin=0.35` (výchozí); `LaserFix=0` = vypnuto. Funguje i v Black
  Mesa: Blue Shift, které používá stejné textury paprsků.
- Dopravníkové pásy a jiné posouvané textury (tekoucí sliz, energetické štíty na Xenu) už nejsou s DLSS rozmazané.
  Mod dává DLSS pohybové vektory pro posun textury a oprava plotů pro stání vynechá pixely, které se v obraze hýbou,
  takže jedoucí pás je ostrý jako s FSR. `[upscale] ScrollFix=2` (výchozí, potřebuje `[mv] ObjectMV=1`). Kde to nejde
  (slizová řeka s vrstvou vln) a s FSR se plocha ošetří jako voda; `ScrollFix=1` tak ošetří všechno, `0` = vypnuto.

**1.3.0**
- Opraveno: skvrnitá stopa za kuželem svítilny s DLSS presety L a M. Způsobila ji oprava plotů za pohybu z 1.2.9, která
  vyhlazovala i pohybující se světlo. Tato část je teď výchozí vypnutá (`[dlaa] StabilizeMove=0`; `-1` = jako v 1.2.9,
  jen L a M). Oprava pro stání zůstává.
- Preset K: drátěné ploty jsou ve stoje plnější a méně se chvějí. S presetem K teď DLSS dostává obraz v SDR; oprava
  svítilny s ním funguje jako dřív. `[dlaa] InputModeK=0` (výchozí); `1` = lineární HDR jako v 1.2.9.
- Preset K: tenké dráty (pletivo, ostnatý drát) se při pohybu do boku před vzdáleným pozadím už nerozpadají na tečky,
  drží zhruba jako s FSR. `[dlaa] ThinMotion=-1` (výchozí, jen preset K); `0` = vypnuto, `1` = se všemi presety.
- Preset K: ploty se ve stoje v některých vzdálenostech už nemíhají po skvrnách. Oprava plotů pro stání teď běží se
  všemi presety DLSS (`[dlaa] Stabilize=-1`). S presetem K stojí ve stoje asi 5 % FPS ve 2560×1440 a asi 130 MB paměti
  grafické karty (asi 300 MB ve 3840×2160).
- Opraveno: „Vše na výchozí“ v menu přepnulo preset L na vstup HDR až do restartu hry.

**1.2.9**
- Opraveno: světlý / tmavý okraj (halo) kolem zbraně při otáčení s DLSS presetem K, se svítilnou i bez ní (GitHub #5).
  Způsobila ho oprava svítilny z 1.2.8; zbraň už nemění jas scény kolem sebe (`[dlaa] LightDemodWeapon=2`, výchozí;
  `0` = jako v 1.2.8).
- DLSS Frame Generation: tenká čára vedle zbraně při otáčení je výrazně slabší. Měkký okraj zbraně se teď ve
  vygenerovaných snímcích pohybuje se zbraní (`[fg] DlssgWeaponEdge=2`, výchozí; `0` = jako v 1.2.8).
- Opraveno: šedé šmouhy za zbraní (slabé otisky zbraně na zdi) při otáčení s DLSS presetem K, hlavně s Frame Generation.
  S presetem K automaticky (`[dlaa] WeaponTrailFix=-1`, výchozí; `0` = vypnuto, `1`–`4` = se všemi presety).
- Opraveno: trhaný pohyb, když byl upscaler vypnutý a Frame Generation s pevným násobkem zapnutá. Hra teď v tomto stavu
  drží strop výstupních FPS, dřív běžela bez omezení.
- Ploty a jemné pletivo se s DLSS presety L a M ve stoje už nevlní (`[dlaa] Stabilize=-1`) a za pohybu se vlní míň
  (`[dlaa] StabilizeMove=-1`). Výchozí = jen s L a M; `0` = vypnuto. Stojí to nejvýš 0,5 ms práce GPU na snímek a asi
  300 MB paměti grafické karty ve 3840×2160 (asi 130 MB ve 2560×1440).

**1.2.8**
- Opraveno: světlá skvrnitá stopa za kuželem svítilny s DLSS presetem K při otáčení a pohybu (GitHub #5). Kde se
  osvětlení posouvá po povrchu, DLSS tam zahodí starou historii a s DLAA se navíc před DLSS odečte osvětlení velkého
  měřítka. S presetem K automaticky (`[dlaa] LightHistoryFix=-1`, výchozí; `0` = vypnuto jako v 1.2.7, `1` = se všemi
  presety). V pohybu stojí asi 6–14 % FPS ve 2560×1440, 14–20 % ve 3413×1920 (DLDSR), ve stoji asi 1–2,5 %.
- Správné měřítko při DLDSR / DSR, výchozí zapnuto: při rozlišení hry vyšším než plocha Windows hru škáluje na
  150 %, takže obraz hry, menu a myš skončily v levé horní části obrazovky. Hra teď používá skutečné pixely. Položka
  menu Pokročilé → Obraz → „Správné měřítko při DLDSR“ (platí po restartu hry), `[present] DpiAware` (`0` = jako
  v 1.2.7).
- `[upscale] WaterDlss=2`: vodní hladina se upravuje jen shora; při pohledu zpod vody už s DLSS nevypadá zrnitě
  a rozpixelovaně. Výchozí zůstává `1`.

**1.2.7**
- Tráva a jiné tenké věci stojící ve vodě se už s DLSS / FSR netřesou. Maska vody z 1.2.6 od nich teď drží odstup
  několika pixelů (`[upscale] WaterEdge=3`, výchozí; `0` = jako v 1.2.6).
- Oprava: po Alt+Tabu myš občas přestala otáčet kamerou (klávesnice fungovala) až do dalšího Alt+Tabu. Okno hry se
  teď minimalizuje bez aktivace jiného okna (`[present] MinimizeNoActivate=1`, výchozí; `0` = jako v 1.2.6).
- Dvě pokusné volby pro Steam overlay s Frame Generation (GitHub #3), obě výchozí vypnuté: `[debug] KeepPresentWindow`
  a `[debug] HelperNoSteamOverlay`. Dokud je nezapneš, nic se nemění.

**1.2.6**
- Steam overlay (Shift+Tab) funguje i s Frame Generation. Dokud je otevřený, hra se zobrazuje bez Frame Generation
  (se stropem podle výstupu Frame Generation); Frame Generation se vrátí asi sekundu po zavření
  (`[fg] OverlayFallback=1`, výchozí; `0` = jako v 1.2.5). Oznámení Steamu a počítadlo FPS Steamu se zapnutou Frame
  Generation pořád vidět nejsou.
- Animovaná vodní hladina je výrazně méně rozmazaná s FSR (`[upscale] WaterReactive=0.9`, od 1.4.2 `0.75`; `0` = jako v
  1.2.5) i s DLSS, hlavně s presetem K (`[upscale] WaterDlss=1`, výchozí; `0` = jako v 1.2.5). S FSR bez Frame Generation
  to stojí asi 3 % FPS.
- DXVK HDR-mod s DLSS / FSR: tmavé plochy už nejsou pruhované (GitHub #1). Scéna jde do upscaleru a zpět v 16bitových
  číslech s plovoucí čárkou místo 8 bitů, pro všechny povýšené formáty včetně `rgba16_unorm` (`[bridge] HighPrecision=1`,
  výchozí; `0` = jako v 1.2.5). Se standardním DXVK hry se nic nemění. Frame Generation dál dostává 8bitové snímky.
- ReShade pro Direct3D 9 s FSR Frame Generation (i FSR adaptivní, když generuje): HUD a zaměřovač už ve vygenerovaných
  snímcích neduchují a efekty ReShade v nich zůstávají (GitHub #2, `[fg] HudLessReShade=2`, nově výchozí; `0` = jako
  v 1.2.5). Stará hodnota `1` HUD nikdy neodstranila a teď se čte jako `2`.
- Se zapnutými efekty ReShade si mod už neplete vlastní kreslení ReShade s kreslením hry (mohl tak špatně určit konec
  scény a úpravu ostrosti textur).

**1.2.5**
- ReShade pro Direct3D 9: obraz v pohybu už není horší (duchy kříže, rozmazané FSR). ReShade nahrazuje hloubku hry
  vlastní, čitelnou pro efekty, a mod tuto hloubku DLSS / FSR nepředával.
- Vyhlazují se i malé záře, které hra měří jen jednou za několik snímků, takže už s DLSS / FSR neblikají
  (`[upscale] OcclusionSmooth=2`, nově výchozí; `1` = jako v 1.2.4). Malá záře může po zakrytí dohasínat až asi 2 s.
- Po delším hraní mohly některé záře o toto vyhlazení přijít (dvě světla sdílela jedno místo ve vnitřní tabulce).
- Monitory ve hře s živým obrazem bezpečnostní kamery si s DLSS / FSR zachovají původní zrnění a po změně obrazu na
  nich nezůstávají stopy předchozího (`[upscale] LiveScreens=1`, výchozí; `0` = jako v 1.2.4). Opravuje to i rozmazané
  grafy na obrazovkách relé v Blue Shift (Focal Point) s DLSS presetem M.
- Pod vodou u přehrady (Surface Tension) už s DLSS / FSR nebliká pruh na obzoru. Hra ořezává obraz na vodní hladině
  a tento ořez teď sleduje jemný posun obrazu, který upscaler potřebuje (`[upscale] ClipPlaneJitter=1`, výchozí;
  `0` = jako v 1.2.4).

**1.2.4**
- Experimentální úsporné režimy F4 (nižší rozlišení renderu, Quality / Balanced) byly odstraněny: obraz byl proti
  DLAA výrazně rozmazanější a světla, stíny a efekty neseděly všude. F4 už nic nedělá; použij DLAA (výchozí) nebo
  supersampling (menu: Běžné → Obraz → Výstup (supersampling)).
- S ReShade se klávesy z menu modu (šipky, Enter, Esc) už nedostanou do hry (šipky otáčely kamerou).
- Lens flares, záře slunce, lamp a svítící krystaly už s DLSS / FSR neblikají, když je zdroj světla zčásti zakrytý
  (`[upscale] SceneEndSkipModel`, `[upscale] OcclusionSmooth`).

**1.2.3** (pre-release)
- ReShade pro Direct3D 9 zapojí `install.bat` před mod (efekty i ve snímcích z frame generation; dřív ReShade pro
  Direct3D 9 potichu spustil hru bez DXVK i bez modu). Viz „ReShade“.
- ReShade pro Vulkan s frame generation: varování v logu a krátká poznámka ve hře (efekty nejsou vidět).
- ReShade bere FPS i s vypnutými efekty (v testu asi −10 %).

**1.2.2**
- Black Mesa: Blue Shift spuštěný z nabídky Add-ons: engine se restartuje uvnitř běžící hry s novým oknem a mod tam
  i po návratu zůstal vypnutý. Mod teď hru spustí znovu jako nový proces se stejnými volbami, takže DLSS / FSR a Frame
  Generation fungují v obou hrách (`[bridge] RelaunchOnGameSwitch`, výchozí 1).
- Kapitola Endgame: pozadí při řeči G-Mana už nezčerná.

**1.2.1**
- Přepnutí presetu DLSS (nebo velikosti výstupu / upscaleru) za hry už hru nezasekne: nová DLSS feature se tvoří na
  pozadí; dokud je knihovna NVIDIA zaneprázdněná, obraz se na chvíli jen roztáhne místo upscalingu.
- Přijme se jakékoli DXVK 3.x (testováno 3.2); 2.x jen s `[bridge] AllowUnknownDxvk=1`.
- Upgrady render targetů / backbufferu z DXVK HDR-modu (RGBA16F): upscaling i Frame Generation fungují, pád HDR-modu
  v menu hry je ošetřený.

**1.2.0**
- Rovnoměrnější Frame Generation (NVIDIA s právy správce): výrazně pravidelnější intervaly zobrazení při 2×–4×
  a v adaptivních režimech (odezva asi o 0,5–2,5 ms delší); 5× a 6× dávají přednost rovnoměrnosti před počtem
  skutečných snímků.
- Násobek Auto a adaptivní režimy nejvýš 4× (5× a 6× zůstávají jako pevný násobek).
- Strop FPS s pevným násobkem: po krátkém zpomalení samotné hry se obvykle (ne vždy po menu Esc hry) hned vrátí.
- Frame Generation v nižším rozlišení než monitor: mod přepne režim monitoru, zobrazí se každý snímek
  (`[present] FgModeSwitch`).
- Adaptivní režimy: opraveno uvíznutí v generování z nízkých FPS po selhání čítače GPU, při nejistotě krátká zkouška
  jen se skutečnými snímky, méně přechodů stupně zámku.
- Úklid menu (Běžné / Pokročilé, Enter = výchozí, „(doporučeno)“, přepsané nápovědy). Snížení odezvy zůstává zapnuté
  a doporučené. `[latency] SampleSync` je ve výchozím stavu vypnutý a nedoporučuje se (s FSR viditelně cuká); kdo ho
  v 1.1.0 zapnul, vypne ho v Pokročilé → Odezva nebo `SampleSync=0`.

**1.1.0**
- DLSS-G adaptivní (RTX 50), FSR až 6×, libovolný cíl výstupu (`TargetFps`, i nad obnovovací frekvencí).
- `Preference`: kdy adaptivní režimy generují a kdy zobrazují jen skutečné snímky.
- Bez Frame Generation jde obraz zase přímým flipem (FPS i nad frekvencí monitoru), FG jde zapínat a vypínat za hry bez
  zamrznutí obrazu a Alt+Tab ve všech těchto stavech ukáže plochu.
- Výstup bez zahazovaných snímků u stropu zobrazení, rovnoměrnější zlomkové generování, bez dlouhého zpomalení po Alt+Tabu.
- Volitelně nižší latence s Frame Generation: `[latency] SampleSync=1` (výchozí vypnuto).
- Diagnostický překryv (menu, výchozí vypnuto), samokontroly v logu.
- Pomalá PC: dočasné potíže se zkoušejí znovu, FG se kvůli nim nevypne až do restartu.

**1.0.1**
- Opraveno: po jedné ztrátě zařízení GPU (reset ovladače) se Frame Generation vypínala při každém dalším startu hry.
- Opraveno: odinstalace mohla přepsat novější DXVK (po aktualizaci Steamu) starou zálohou; opakované spuštění je teď
  bezpečné.
- Start Frame Generation: delší časový limit, který nepočítá pauzy při načítání; když se FG přesto nestihne spustit,
  jde ji v menu zkusit znovu (vypnout a zapnout) místo vypnutí až do restartu.
- Instalace: funguje i s diakritikou v cestě ke knihovně Steamu, srozumitelné hlášky místo chyb PowerShellu,
  upozornění při spuštění `install.bat` přímo ze zipu, odinstalace vrátí původní přiřazení F4.
- Šablona `bms_dlss.ini` v angličtině, opravy textů menu, ladicí sekce menu je skrytá (zobrazí ji
  `[keys] DebugKeys=1`), záhlaví menu ukazuje verzi modu.
- Helper načítá systémové knihovny (Vulkan, version, wintrust, crypt32) jen ze systémové složky Windows.

**1.0.0** – první vydání.

## Zdrojový kód a poděkování
- Zdrojový kód a postup překladu: https://github.com/Crashdown90/bms-dlss (`BUILDING.md`).
- Kód modu: licence MIT (`LICENSE`), © 2026 Crashdown.
- **NVIDIA DLSS** (DLSS Super Resolution, DLSS Frame Generation) – NVIDIA RTX SDK. **AMD FidelityFX FSR** – AMD
  FidelityFX SDK. **DXVK** (Vulkan renderer hry). Podrobnosti a licenční texty: `THIRD_PARTY_NOTICES.md`.
- Neoficiální mod, bez vazby na Crowbar Collective, NVIDIA nebo AMD a bez jejich podpory.
