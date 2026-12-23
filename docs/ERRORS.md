# Errors log (own engine)

Every crash, hang, error or warning seen in the engine's logs, validation-layer messages, failed shaders, skipped
draws, wrong pictures, menu glitches and settings that don't do what they say. One line each: **what** - where - how
to reproduce - status. Newest at the bottom of each section. Logs and shots stay local (`build/tmp/tf/`, `captures/`).

## Open

- **Validation warning: a fragment shader writes colour 0 with no colour attachment**
  (`Undefined-Value-ShaderOutputNotConsumed-DynamicRendering`, Story only: depth-only passes) - open, harmless (the write is
  dropped).
- **Smoothing at 180 Hz holds 180 only in some runs** (exclusive / borderless fullscreen, Mission 1) - m_fs1 / m_fs2 -
  open, better (twenty-second run): of 5 runs on the final build 2 held 5 in every measured window (177.6-179.6 a second,
  screen p99 1.18-1.47x) and 1 more at the end; 1 backed off once on a real 1.65x window, 1 never got past 2 (backoffs on
  the title and the load slow the ladder: 20 / 40 s waits). Fixed on the way: the first in-between planned at its own
  cost and up to 3/4 of a frame of latency (slot 1 was ~1 ms short), the pacer judging windows the budget or the
  game-clock guard had mixed (2 and 5: 2-2.5x by construction), the guard stepping down on streaming hitches the game
  didn't wait for. Windowed: the compositor, 2-3x. See "True frames, twenty-second run" in ENGINE_PROGRESS.md.
- **GPU device lost (3 times)** (`[vk] vkQueueSubmit: -4 (frame 384)`, smoothing on the 60 Hz monitor, during the load from
  the title into Mission 1, the matrix's m_i60m1 with the new cassette) - `tf.ps1 -Ini i60m1.ini -Route mission` - open:
  5 re-runs didn't repeat it; the texture-pool fix below came after 2 of them.
  Twenty-second run's table: **twice more** (xm_i60m1 at frame 6755, xm_i120s at frame 7362, both a few seconds into
  Mission 1 with 1-3 in-betweens; the game clock stalls first, so the GPU hangs). Twenty-third run: a device lost now
  logs the driver's fault report (VK_EXT_device_fault: `[gfx] device lost ...` with the faulting address and kind).
  Twenty-fourth run's table: **twice more**, ym_i180 (frame 5469, the Mission menus, a 2.8 s game frame first) and
  ym_i144s (frame 2343, the title, 1 in-between); the fault report is empty (`0 addresses, 0 vendor records`: the AMD
  driver names nothing). **Every device lost so far was windowed with smoothing on** (m_i60m1, xm_i60m1, xm_i120s,
  ym_i180, ym_i144s); none in this run's 17 exclusive / borderless runs at 180 nor any earlier one. **Rate: windowed
  title at 180 with smoothing, no input, 90 s: 1 of 8 runs, and 2 of 16 with the true-frame picture hashing off**
  (`build/tmp/tf/dl.ps1`, local; `dla_*` / `dlb_*`), so the hashing isn't it, and it needs no play: the title's 1-2
  in-betweens are enough. Added: GPU breadcrumbs (VK_AMD_buffer_marker, vk.c `mark`): a device lost now logs the last
  marks the GPU reached and finished (frame start, each pass, cassette play, present, frame end).
  **Where it hangs (3 of 3 with breadcrumbs, `dlc_5`, `dlc_8`, `dld_1`): inside a cassette play** (the GPU finished
  everything before `cassette play N` and never reached `cassette played N`), each time a play that **starts its own
  command buffer** (`frame N`, then at once `cassette play N`: a later in-between of frame N, patched with
  `vkCmdCopyBuffer` into the cassette's ring, then `vkCmdExecuteCommands`), with an earlier play of the same frame just
  before in the previous buffer. Ruled out: the true-frame hashing (2 of 16 with it off) and re-recording the cassette
  while a play was still unsubmitted (a guard for that, kept, never fired in those runs). Next: what in the cassette can
  wait or fault only when two of its plays are in flight at once (SIMULTANEOUS_USE; its ring patched between plays:
  is the copy's barrier against the previous play's reads enough across command buffers? the timestamp query or
  anything else written inside it; textures freed since it was recorded). A cheap test: make each play wait for the
  previous play's submission (`submission_done(g_cas.subno)` in `cassette_play`) and see if the rate goes to 0.
  **Release (2026-12-22): the cassette is off by default** (`KOPPILE_INTERP_CASSETTE=1` turns it on). The wait above was
  tried: 1 of 24 (`rel_*`), the hang inside the first play of a command buffer with no other play in flight, so the
  overlap isn't it; reverted. Cassette off: **0 of 24** (`relnc_*`). The cost: 180 with smoothing goes back to the
  pre-cassette ~111 a second and steps down to 90; 60 / 120 / 144 are as before the cassette. Open: what inside the
  recorded cassette hangs the GPU.
- **Windowed, ~11% of images reach the screen a refresh early / late in pairs** (180 Hz screen, smoothing on;
  hand-off-to-screen 12-24 ms) - `KOPPILE_TRUE_TRACE` + `build/tmp/tf/tran.py` on any windowed smoothing run - open, the
  desktop compositor's (exclusive fullscreen: 2.6 ms, gaps exact).
- **Story area at 30 (smoothing off): p99 1.85x** (the game's own frames hitch: max 67 ms) - s_off - open, not the
  pacing.
- **Two IPC commands are stubbed**: `am ICommonStateGetter` command 66 and `prepo:u` command 10200 are answered with
  success (`[ipc] NOT IMPLEMENTED ... (answered with success)`, once each a boot) - every boot - open, no visible
  effect seen (66 is a performance-mode query, prepo is play reports).
- **On the 60 Hz second monitor, 1 in 6 smoothed images never reaches the screen** (windowed, smoothing on: 600
  presented, ~100 replaced before a refresh, ~50 distinct a second; the screen times sit on a ~5.5 ms grid, i.e. the
  compositor runs at the primary's 180 Hz) - title / Mission 1 on `monitor=1` - `build/tmp/tf` run `t_mon1` - open,
  see "True frames" in ENGINE_PROGRESS.md.

- **Ultrawide: the Mission menus' planet ends in a grey square past the 16:9 edge, and a stage's loading card dims only
  the middle 16:9** (things the game never showed outside 16:9) - `aspect=ultrawide` in a 21:9 window, Mission menu /
  stage list / loading card - `tf.ps1 -Ini uw.ini -Route mission` - open, cosmetic (menus only; play is right).
- **Ultrawide is softer across** (the game's 16:9 image is stretched over the wider window: 1.31x at 21:9) - open, a
  `shortcut:` in vk.c `render_wide_aspect` (non-uniform render scale would fix it).
- **Rare crash loading Mission 1** (`[crash] read of guest address 00000a0c`, guest main thread, lr 08908a0c, just
  after the title movie's decoder stops) - once in about 121 Mission-route test runs (`aud1`, 2026-12-22; smoothing
  off, no setting changed); not repeated in the 4 runs after - open.

## Fixed

- **The picture was soft on any screen above 720p** - the default render scale was 1x: the game drew at 1280x720 and
  was stretched to the window (2x at 2560x1440). The old engine drew at the screen's resolution, so with it removed
  this showed - fixed 2026-12-22: Upscaling has Off, the default: the game is drawn at least at the window's size
  whatever the render scale (`rs_now` in vk.c). Title at 2560x1440: drawn at 2x, visibly sharper; 10 of 10 boots,
  validation 0 messages. Bilinear / Bicubic / FSR 1 still enlarge a lower render scale when picked.
- **Smoothing at 180 with the cassette off stayed at 5 in-betweens while uneven (p99 3-3.8x for minutes)** - Mission 1
  at 180, `frame_mode=interp` - the pacer skipped judging any window whose in-between count changed in over 10% of its
  frames, and without the cassette 145-256 of ~298 frames fell short every window - fixed 2026-12-22: judged when a
  third or more fall short. Mission 1 at 180, 3 runs: backs off to 2 (90 a second, p99 1.40-1.47x) and retries 5
  after 20, then 40 s; 60 Hz unchanged (57 a second).
- **The launcher's Settings page did nothing on the new engine for Render scale, Anti-aliasing, VSync, Frame rate
  and Shadows Off** - it wrote the classic build's keys (`resolution`, `anti_aliasing`, `forced_vsync`, `fps_mode`,
  `shadows=0`), which the engine never reads - fixed 2026-12-22: with the new engine the page shows the engine's own
  rows and keys (`fullscreen` with Fullscreen, `frame_mode`, `render_scale`, `upscale`, `aa`, `tex_filter`, `shadows`
  1 / 2, `vsync`, `show_fps` 0 / 1 / 2); Legacy keeps the classic rows.
- **Crash switching to Borderless (or any window mode / F11)** (`[crash] exception c0000005`, in amdvlk64.dll on the
  window thread; F1 > Display > Window mode, or F11 a few times) - the true-frames present waiter was inside
  `vkWaitForPresent2KHR` on the swapchain being retired by `vkCreateSwapchainKHR(oldSwapchain)` (it must be externally
  synchronized) - fixed 2026-12-22: the swapchain lock is held across the create too. Repro (local, scratch
  `f11.ps1`): crashed after 4 F11 presses; fixed: 3 x 30 presses, 45 real switches each, no crash.
- **Texture-pool slots rewritten while a replay read the pool** (bursts of ~20 consecutive slots at the load from the
  title into Mission 1, every run; an in-between could show the next frame's texture) - a temporary detector in
  objects.c, i60m1 mission route - fixed (twenty-first run): a replay holds the pool lock shared, a registration waits
  for it (`[interp] a texture registration waited for a replay`, 4 a run); the cassette's later plays read no pool.
- **Smoothing at 180 slowed the game** (5 in-betweens: the game's fence after each present waited for all of them,
  7.2 s of every 10 s; clock 0.93) - Mission 1, `KOPPILE_WAIT_LOG` - fixed (eighteenth run): replays from the frame's
  tape, the present done before them; 0 ms waited, clock 1.000.
- **The pacing backoff fell to 1 in-between (60 a second) after a failed try of 5 at 180** (it took the last frame's
  count, not the window's) - fixed (eighteenth run): now 2 (90 a second, even).

- **Validation: a cube lookup got a 2D view** (`VUID-vkCmdDrawIndexed-viewType-07752`, 20 a run): one texture, a 256x256 2D array of 6 layers (target 4, fmt 0x46, 9 levels) the game views as a cube (an environment map in Mission stage 1); vk.c made only cube targets cube-compatible, so the view fell back to 2D (layer 0 read with cube coordinates) - every run with the validation layer - fixed (seventeenth run): square 6n-layer 2D arrays are made cube-compatible; re-run Mission 1 / title / Story: 0 of these (Story: only the depth-only warning below). Shots before / after at Mission present 4300 both look right (local `captures/cube_*.png`; the route is not frame-exact).
- **The game's own image reached the screen a refresh after its in-betweens** (smoothing at 90 a second: 18.5 ms
  hand-off-to-screen against 13; its present carried the next frame's recorded lists, done first by the GPU) - Mission 1,
  `KOPPILE_TRUE_TRACE` - fixed (render_flush, seventeenth run): all images the same spread; exclusive fullscreen 90 a
  second p99 1.23x (was 1.56x), 60 Hz monitor exclusive 60.0 (was 54.0).
- **Smoothing slowed the game** (Mission 1 at 180 with 5 in-betweens: game clock 0.900-0.96; VSync off 0.984) -
  `KOPPILE_GAMECLOCK=1` - fixed (seventeenth run): the budget drops a count when the game's frame gaps average 4% over its
  interval; clock 0.993-1.000 in every smoothing run since.
- **The in-between budget flickered 4 / 5 at 180 Hz** (4 isn't even at 180 / 30, so it became 2: images swinging
  90 / 180) - fixed (seventeenth run): usable counts only, with hysteresis.
- **Validation: image layout changes inside a render pass** (`VUID-vkCmdPipelineBarrier-None-09553`, `-09554`,
  `oldLayout-01181`, `srcStageMask-09556`: a texture first made mid-draw got its UNDEFINED -> GENERAL barrier in the
  open pass) - every run with the validation layer - fixed in 657e41f: vk.c records new images'
  first barrier in a per-frame init command buffer submitted just before the frame's (re-run: 0 of these).
- **Validation: point draws whose vertex shader doesn't write PointSize** (`VUID-vkCmdDrawIndexed-primitiveTopology-10748`,
  `VkGraphicsPipelineCreateInfo-topology-08773`: the size was undefined) - fixed in the same commit: the translator
  writes NVN's default 1.0 when the shader doesn't (re-run: 0).
- **An empty save showed "Save data from the demo version detected. Would you like to transfer this save data?"**
  (fs.c `OpenSaveDataFileSystem` ignored the attribute's program id: the game's look for its demo's save
  (program 01001cb0106f8000) opened our own folder, so any save read as a demo save) - first boot with no save
  (`KOPPILE_SANDBOX` on an empty folder) - fixed in f6f60a9: now "Save data created.", the demo's open logged as not found.
- **The F7 counter counted images handed over, not images shown** (smoothing's in-betweens that blend nothing, e.g.
  the title on a fresh save, counted as new frames: 180 "FPS" for 30 different pictures) - fixed in a86a995 (true
  frames).
- **Captain suit colors: the first press on a swatch seemed to do nothing** (Alph's own blue -> palette blue,
  Brittany's pink -> palette pink, Olimar's red -> palette red: near-identical) - F1, Silly, Enter on a swatch - fixed
  in the Olimar / Louie commit (nineteenth run): a step skips palette colours near the suit's own.

## Not a bug

- **A test run in exclusive fullscreen showed 0 distinct images for 150 s** (m_fs2, seventeenth run): the window lost
  focus at 50 s and the game paused as it should (`[menu] game paused: the window lost focus`); re-run: 84 a second.
- **The title on a fresh save shows 30 different pictures a second with smoothing on at 180 Hz**: nothing there
  blends (`buffers blended 0/f`; what moves is drawn as UI), so its in-betweens are copies of the frame. The F7 shows
  30 (red against 180), which is the truth.
