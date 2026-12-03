# Koppile progress log

Read this at the start of every session; update it at the end (what changed, what's broken, next step). `docs/HANDOFF.md` is the source of truth.

## 2026-12-03 (night): ghosting above 30, and the HFR overhaul prompt

**State: done, except even pacing at 144 and uncapped on this PC.** The Plasm Wraith turning black is fixed (below). Summary at the top of `docs/HFR_KNOWN_ISSUES.md`; reasons and findings in `docs/HFR_INVESTIGATION.md`.
- Step 1, ghosting: the replays drew into render targets the game reads again next tick. They're now saved and put back around the replays (notes below). The owner's crisp double image wasn't reproduced here: check the title at 60.
- Steps 2 and 3: the frame loop is recorded. Route 3B (interpolation, logic at 30), because one real dt can't reach this game's integer frame counts. No physics cap is needed.
- Step 4: F1 Frame rate offers 30/60/90/120/144/165/240/Uncapped/Match display. `KOPPILE_TRACE=perf` logs every 120 presents, with the captain's speed and present p99. Speed and clock pass at every rate; even pacing fails at 144 and uncapped on this PC's GPU.
- Step 5: the overlay gained a Pacing row; the rest of the spec was already there.
- Installer rebuilt: `build\package\KoppileSetup.exe` (70 MB). It needs `--nstool`: the earlier package's copy in `build\package\Koppile\toolchain\` works.
- Not looked at on screen: the new Frame rate row in F1 (no screen access overnight). The values were checked in the settings parser.
- Smoke tests: 10 minutes at 60 and 144 in the Story area. No crash, and the clock stayed right.
- **Fixed (owner said to dig in): the Plasm Wraith turning black above 30.**
  - The game writes five cameras to the camera buffer's address each tick. Interpolation blended all of them towards the last tick's first one, so the shadow and reflection passes were drawn from a wrong viewpoint in every in-between frame.
  - Each camera is now paired with its own counterpart from the last tick.
  - Texture handles in constant buffers are no longer blended as floats.
  - All in our `runtime/snxvk/src/nx/gpu/vk/interp_koppile.c`. Details are in `docs/HFR_KNOWN_ISSUES.md`.
- No reference repos were cloned or used, so there are no new third-party notices.

**Note before the change (the Vulkan renderer), a test aid first:** to find the ghosting (a see-through second copy of the 3D scene above 30 FPS, on the title screen), three small additions: `vk.h` gives a surface one more field (which tick, or which replay of it, last drew to it), `surface.c`'s `vk_surf_wrote` fills it in, and `texture.c` logs, while `hfr rtlog <ticks>` is set, each render target a draw samples as a texture with that tag and the current one. Inactive unless the test command is given.

**Second note before the change (the Vulkan renderer), the ghosting fix:** what the log found is that some of the game's passes read a render target drawn in the tick before (its light adaptation, a ping-pong simulation), and the interpolation replays run those passes too, so the next tick read a replay's picture: green light and a see-through second copy of the scene on the title screen. `texture.c` gets one more line at the same place as the test log: it tells our `interp_koppile.c` when the game's own frame samples a render target a replay drew last. Our file then copies those targets before the replays and puts them back after. Only active with motion smoothing on above 30.

## 2026-12-03: 144, the display's rate, and a speed trace (the second FPS prompt)

**Note before the change (the Vulkan renderer):** `snxvk/src/nx/gpu/vk/buffer.c` gets a small hook: while an interpolation replay runs, a vertex or index range the tick's own draws already used is served from the copy made then, not read from guest memory again. The game may already be writing its next tick there (seen as scrambled HUD text in in-between frames when the mission timer changes). The flag and the tick counter live in our `interp_koppile.c`.

**Note before the change (SwitchRecomp):** `main.c`'s help text for `fps_mode` in Koppile.ini gains the new values (90, 144, display). Nothing else in vendored code: the rates, the fractional frames per tick and the `KOPPILE_TRACE=perf` log are in our own files (`runtime/interp_koppile.c`, `runtime/snxvk/src/nx/gpu/vk/interp_koppile.c`, `runtime/perf_koppile.c`).

**State: done.** Step 0 found no central frame step (`docs/HFR_INVESTIGATION.md`), so interpolation stays, logic at 30.
- Frame rate in F1 > Display: 30, 60, 120, 144, Display (the monitor's own refresh rate), Uncapped (240). Koppile.ini takes any rate from 30 to 240. 144 is 4.8 frames a tick, spaced evenly (5, 5, 5, 5, 4).
- `KOPPILE_TRACE=perf` logs every 5 s: game ticks a second, frames shown, and the game's own mission clock against real time. Mission stage 1, 45-60 s each: the clock runs at x1.000 at 30, 60, 120 and 144, with 144.0 frames shown at 144. Story area (Day 35), 2 min at 144: x0.999. This PC fits 60-90 frames there, and shows that many rather than slow the game.
- **Fixed: scrambled HUD digits** in in-between frames on the tick the mission timer changed (seen at 144). Replays now take the vertex and index data the tick's own draws used (the `buffer.c` hook noted above). Checked: 134 frames over 8 timer changes at 144 and 85 frames over 6 at 120, all reading right.
- **Fixed: the frames-a-tick adapter** cost the Story area 2-7% of the game's speed at 144. It stepped up every 20 s, held a few seconds, then slowed the game. Now a level that didn't hold is tried again less and less often (10 s, 20 s, up to 2 min), a 5 s average slower than 29.6 ticks a second counts as behind, and drops during loading don't slow the climb back. Mission stage 1 reaches 144 a few seconds after loading.
- `frame_mode=legacy60` is unchanged behind its flag.
- **Not removed: the SwitchRECOMP startup screen.** SwitchRecomp's licence terms (`recompiler/switchrecomp/NOTICE.txt`, AGPL section 7(b)) require it in every game built with it, shown at startup with the logo and notice unchanged.
- Not checked: Display mode in the game (it reads the window's monitor's refresh rate; not run overnight), and two-player split screen at 144.

## 2026-12-03 (overnight): the performance overlay (Part 2 of docs/settings/FPS_AND_FRAMERATE_PROMPT.md)

**Note before the change (SwitchRecomp and the Vulkan renderer):** the overlay is drawn in our own file (`runtime/perf_koppile.c`, with the menu's rasterizer) on a low-priority thread. Three small hooks in vendored code:
- `snxvk/src/nx/gpu/vk/ui.c`: when only the overlay's rectangle of the UI atlas changed, only that rectangle is uploaded (8 times a second in Detailed), not the whole menu atlas.
- `snxvk/src/nx/gpu/vk/gpuprof.c`: its per-pass Vulkan timestamps also run while the overlay is Detailed, and keep a running total the overlay reads (the GPU ms bar). The log report stays as it was (`vk_gpu_profile=1`).
- `backend_win32.c`: **F7 now cycles the overlay (Off, Compact, Detailed), as the prompt asks; video recording moves from F7 to F9.** The help texts in `main.c` and `input_koppile.c` say so.

**State: Part 2 done (commit 15e855f).**
- F7 cycles Off, Compact, Detailed and saves `show_fps` to Koppile.ini (checked: 1, 2, 0, 1). F1 > Display: Show FPS, Overlay corner, size 75-150%, opacity 40-100%, Include overlay in screenshots (off by default).
- Compact: dot and FPS, green at 95% of the target or more, yellow at 80%, red below. Detailed: FPS with 1% and 0.1% lows over 10 s, a 2 s frame-time graph with the target dashed, KOPPILE (Logic 30 Hz, Game, Graphics, GPU ms from Vulkan timestamps), THIS PC (CPU, GPU, VRAM, RAM; no temperatures).
- Checked in Mission stage 1 at 120 and 60 (screenshots with the overlay composited, Detailed top right and Compact bottom left at 150% / 60%). Logic reads 30 Hz. The target is 30 while a movie is decoding frames and back to 120 right after (the game keeps its decoder alive after a movie, so frames are stamped, not decoders counted).
- Screenshots leave the overlay out while F1 is open.
- Not checked: the overlay as drawn on the live screen and the new F1 rows by eye (no screen access overnight; the screenshot composite uses the same picture). The Story area with the overlay on.
- Test aid: `menu f7` in the SWR_CTRL file does what F7 does. `SWR_PERF_DEBUG=1` logs the frame intervals every 5 s.

**State: Part 1 done. Motion smoothing is on by default at 60 FPS. The game stays at its own 30 ticks a second at every rate, so the day, juice, walking, throws and AI take exactly the real time they take at 30. The frames in between are interpolated on the GPU.**
- Measured, Mission stage 1 turning the camera, 60 s each: 30.0 game ticks a second at 30, 60, 120 and uncapped (every 10 s sample); 60.0 and 120.0 frames shown. The day counts ticks (`docs/research.md`), so its length is the same at every rate. Story area: 30.0 ticks at 30 and 60 (2 min each); at 120, 29.9-30.1 ticks with 60-93 frames shown (fewer in-betweens where the PC can't fit them).
- Smooth at 60/120: the camera, captains, Pikmin, creatures and objects. HUD, minimap and effects made anew each tick still move at 30. All of what's left is in `docs/HFR_KNOWN_ISSUES.md`.
- When the PC can't fit all the in-betweens (the Story area at 120 here), it shows fewer (90, then 60) instead of slowing the game, and tries more again later.
- Camera cuts show the new frame at once (no smear); the check uses the camera's position.
- `frame_mode=legacy60` (the old real 60/120 game steps) still runs: 60.0 presents at 60. `frame_mode=off` is 30 as on the console. F1 > Display: "Frame rate" 30/60/120/Uncapped, "Motion smoothing" Off/On; both change live.
- Also fixed on the way: the log is written by a low-priority thread (`runtime/log_koppile.c`); a slow disk flush had been stalling the GPU thread for up to 270 ms.
- Not done: two-player split screen at 60/120 isn't checked; uncapped shows 120.

**Note before the change, as asked (SwitchRECOMP and the Vulkan renderer):** the new frame mode keeps the game at 30 ticks a second and draws the frames in between by replaying each tick's GPU commands with the matrices interpolated between the last two ticks. That needs a few small hooks in vendored code; everything else goes in our own files (`runtime/interp_koppile.c`, `runtime/snxvk/src/nx/gpu/vk/interp_koppile.c`):
- `snxvk/src/nx/gpu/gpu.c`: one call per 3D method into our capture, and a place between jobs where our replay runs on the GPU thread.
- `snxvk/src/nx/gpu/vk/render.c`: the constant-buffer upload (`cb_get`) asks our code for interpolated contents during a replay.
- `snxvk/build_lib_win.py`: our renderer file added to the list it compiles.
- `svc_vi.c` / `snxvk_glue.c` / `backend_win32.c` / `main.c`: the presents of the in-between frames, the `frame_mode` setting and a test command.
With `frame_mode=legacy60` (today's literal patches) or 30 FPS, none of the hooks do anything.

**Note before a change to SwitchRecomp's `plat.c` (the log):** every log line is written and flushed to `Koppile.log` by the thread that logs it, under one lock. On a spinning drive a flush sometimes takes 100–250 ms, and when the GPU thread logs its stats at that moment the game waits on it (measured: two GPU-thread ticks of 109 and 266 ms at 120, both on a stats line, game ticks dropping to 28–29 a second). The change: `logf_` hands the line to our new `runtime/log_koppile.c`, which keeps it in memory and writes it from a low-priority thread a moment later. Errors and the shutdown line are still written at once (everything before them first), so a crash log is complete. `SWR_SYNC_LOG=1` turns it off. In `plat.c` it is two lines.

**Addendum, more small hooks than first listed** (each a line or two, all inactive unless `frame_mode=interp` at 60/120): `snxvk/src/nx/gpu/maxwell/engines.c` (a replay doesn't write query reports; a tick's syncpoint increments wait until its replays are recorded), `snxvk/src/nx/gpu/vk/renderer.c` (a function to show one of our images the way the game's buffer is shown), `nvdrv.c` (the game waiting on a held syncpoint lets it go at once), `present_koppile.c/.h` (the presenter shows the in-betweens).

## 2026-12-02 (later): settings check, and 60/120 looking sped up

**State: 60 and 120 now run at the game's real speed in everything measured, the camera included. Performance and the settings check out. The game must be rebuilt once (the launcher's build does it), and your installed copy in D:\Downloads\test predates all of the 60/120 work: reinstall from the new setup.**

What looked sped up, and what was done (all in our files unless noted above):
- **The camera turned 2x too fast at 60 and 4x at 120.** The right stick sets the camera's target half a radian ahead every frame, and a smoothing fraction (about 0.15 a frame) pulls the camera toward it, so the turn speed was "per frame". The camera's smoothing comes from 42 groups of named values (`type`, `coefficient`, `coefficient2`, `coefficient3`). `frames_koppile.c` now converts them at 60/120 like the frame counts: fractions per frame become the same per 1/30 s, accelerations are divided by the multiplier squared. Measured (right stick held 0.3 / 0.6 / 1.2 s, Mission stage 1): 60 / 99 / 176 degrees at 30, 60 / 101 / 178 at 60, 60 / 100 / 177 at 120. Same in the Story area at 60. This also covers the camera's following and zooming, which use the same smoothing.
- **Other animations (8 class tables) ran 2x/4x:** their frame step comes through one function (`main`+`0xFCC380`), now scaled when called through a class table. Animation counters now advance about 30 a second at every rate.
- **Particle effects ran 2x/4x:** the frame step handed to the particle system (two `KSCALE` sites, note above) is halved by `patches/fps60.txt` (applied twice at 120). Needs the recompiled game.
- **Size options at 120 did nothing:** the size code only knew a 1/30 or 1/60 s step. Fixed: at 120, 104 Pikmin, 1 captain and 7 enemies resized, as at 30 and 60.

**Checked, fine:** 30.0 / 60.0 / about 119.5 FPS in Mission stage 1, frame times 99% under 10-18 ms. Walking, throwing, timers, Pikmin and creatures at real speed at 60 and 120. Every cheat and silly option applies at all three rates. Screenshots: `build/shots/fps60c/camfixsheet.png` (camera turn before, then at 30/60/120), `storycfsheet.png`, `camfix*`, `storycf*`, `optcf120.png`. Real saves untouched.

**Known limits:** the Story area at 120 reaches about 90 FPS on this PC, so the game runs about 25% slow there (never fast). 120 needs a PC that holds 120. Not measured one by one: small per-frame turn limits in creatures' heads and bodies (e.g. `mNeckJoint_MaxRotDeg`); nothing looked off in play.

**Next step:** reinstall from the new setup and play at 60. Then your call on going public.

**Note before the change, as asked (SwitchRECOMP):** two more sites go into `KSCALE` in the vendored `a32.py` (the list of single-precision values the recompiler multiplies by a patchable factor, 1.0 unless a patch sets it): `main`+`0x8E3868` and `main`+`0x8E3874`, the 1.0 the game hands its particle system as the frame step each frame. `patches/fps60.txt` then sets them to 0.5 (applied twice at 120). It needs the game recompiled once; with no patch the code does exactly what it did. The Vulkan renderer is untouched.

**Second note before the change:** the vendored `main.c` gets one text change: the help line for `fps_mode` in the ini still says some enemies and waits may run fast at 60 and 120. Only the text changes.

## 2026-12-02: the second creature, and the legal side

**State: the legal checklist for going public is done, apart from your go-ahead. The second creature is fixed at 60 and 120.**

**Legal (Milestone 12):**
- **Found and fixed: the SwitchRECOMP startup screen wasn't shown.** Its NOTICE.txt (AGPL section 7 terms) requires the logo and "SwitchRECOMP (c) 2026 MZ Labs" at every start. Only the OpenGL renderer played it, and Koppile uses Vulkan. It is now drawn through the menu's overlay for the first second, the same way the OpenGL renderer plays it (`menu_koppile.c`; our file, the renderer is unchanged). Checked on screen: `build/shots/fps60c/after_startup_screen.png`. The F1 menu still works after it (`after_menu_f1.png`).
- **The setup now carries every license:** besides what it had, the licenses of libopus, libvpx, SPIRV-Cross, texture2ddecoder and Cisco's OpenH264 headers, the two fonts' OFL, SwitchRecomp's LICENSE and NOTICE, and Koppile's own.
- **README:** the status now says Milestone 12, and the features list is current. Credits now cover what the setup bundles (nstool, llvm-mingw, its Python) and the libraries SwitchRecomp vendors.
- **Checked, nothing to change:** the disclaimer is in the README, the launcher's footer and the setup. The license (AGPL-3.0) covers only our code. The art is original, with no Nintendo logos or characters. "Pikmin 3 Deluxe" appears only as the game's name, always next to "not affiliated with Nintendo". Git history: no file over 1 MB and no game, key or binary file ever committed (keys scanned earlier: none).
- **Not done, your call:** making the repository public, and publishing a release. Nothing has been pushed.

**Second creature (class table `main`+`0x1608C80`): found and fixed.** It has a stuck check (`main`+`0x40B680`): every frame it compares how far the creature moved with 0.75 of its speed times one frame, squared, and that frame is written into the code as 1/30 s (the constant 1/900 at `main`+`0x40B778`). At 60 a frame's move is half as long, so a walking creature always looked stuck: after `mFrmRecognizeStuck` frames it gave up the walk and turned back, which is the back-and-forth walking with short stops. `frames_koppile.c` now writes 1/3600 there at 60 and 1/14400 at 120 (only if the constant is the expected one; the log says which).
- **Measured** (Mission stage 1, 90 s, nobody touching anything), its two creatures: at 30, 843 and 1002 units walked, 1.9-2.1 s a walk, rests 5.3-7.2 s. At 60 now 762 and 715, 1.8 s, rests 7.2-8.2 s. At 120 (two runs) 575-1090, 1.0-2.2 s, rests 5.8-13.5 s. Before, at 60 and 120 it walked in chains of up to 8.5 s with short stops, about twice as far. The other movers are unchanged.
- **Tested:** Mission stage 1 and the Day 34 Story area at 60 and 120, both play (`build/shots/fps60c/stuckfix_*.png`). Real saves untouched.
- **Correction to the earlier note:** the flag I took for "arrived" is the walk step's own "finished" mark; the extra loops came from the stuck check ending each walk, not from a late arrival.

**Earlier notes on it, kept for reference:** each walk is a chain of steps, each step one loop of a root-motion walking animation (about 34 units). The creature stops when an arrival check (node `main`+`0x41337C`: squared distance to the target under a value at +0x1964 of its parameters) asks the animation to end after the current loop. At 30 that request lands a frame or two before the loop ends. At 60 it lands a frame or two after the loop restarted, so a whole extra step plays. The creature overshoots by one step, turns, overshoots again, and walks back and forth (recorded: -649 to -717 and back, four times) until something else ends the chain. Why the request is later at 60 isn't found yet: the position used is the plain position, not a prediction. Next: compare the order of the arrival node and the animation update within one frame at 30 and 60.

## 2026-12-01 (later): creatures' rests at 60 and 120

**State: one kind of creature fixed, a second kind still walks too much at 60 and 120.** Default still 30. Only our files changed (`frames_koppile.c`, `memscan_koppile.c`).

- **Cause found and fixed:** the game has a fourth class of whole-number tuning values that the 60/120 scaler didn't know (`main`+`0x15878AC`). Its frame counts were left as at 30: `mWaitFrmMinFull` / `mWaitFrmMaxFull` (a creature's rest between moves: a random 60-120 frames) and `mFrmLive` (240). Now multiplied like the others.
- **Measured** (Mission stage 1, 90 s, nobody touching anything), the creature of class table `main`+`0x15EF88C`: rests 4.9-6.7 s at 30; at 60 now 4.9-6.5 s (was 3.0-3.9); at 120 4.0-6.2 s, mostly 4.0 (was 2.0). Its moves are unchanged.
- **Not fixed: the creature of class table `main`+`0x1608C80`** (two in Mission stage 1). Its long rests are right (about 3-20 s at all rates), but at 60 and 120 it walks in longer chains of steps with short stops: 1.4-8.5 s of walking at 60 against 1.4-2.9 s at 30, so about twice as much walking overall. The chain is run by its behaviour tree (action nodes around `main`+`0x400000`-`0x413000`, chosen by `main`+`0x400668`). The limit isn't a named tuning value, so it is probably in the creature's behaviour-tree data. Per your rule I stopped after three different attempts: searching its memory for frame counters, looking for values that change when a chain starts or ends, and catching writes to its walking-speed value with their callers.
- **Tested:** Mission stage 1 and the Day 34 Story area at 60 and 120. Both play, 60.0 / 119.9 FPS in Mission. Screenshots are in `build/shots/fps60c`. Real saves untouched.
- **New test aids** (live-control file): `agrec obj <addr> <frames> <file>` records an object and what it points to every frame (changed words only); `agrec watch <addr>` logs the code that writes one guest word (hardware breakpoint), with likely callers.

**Next step:** the second creature (needs its behaviour-tree data read), or move on to Milestone 12's polish and the legal side.

## 2026-12-01: speed, true 60 and true 120

**Note before the change, as asked (SwitchRECOMP):** profiled two-player Story: the thread that runs the game's graphics commands is at 95% of a core, and 46% of it is one function, `gmmu_aliases` in the vendored `nvdrv.c`, which goes through every GPU mapping on each question. The renderer it's written for (ScarletNX) expects an index there. `nvdrv.c` gets an include of our new `gmmu_koppile.h` (that index), one call to it, and a flag set when a mapping changes; the old loop stays as the fallback. The Vulkan renderer's code is untouched.

**Second note before the change:** profile-guided optimisation (build flags only, no code). One line in the vendored `switchrecomp.py` adds extra compiler flags to the runtime's build from an environment variable (`KOPPILE_PGO_FLAGS`, empty by default, so nothing changes without it); our own `snxvk/build_lib_win.py` takes the same variable and leaves the profile counters' names alone. The flags come from the new `tools/pgo.py`; its data goes to the git-ignored `build/pgo/`. The renderer's source is untouched.

**Third note before the change:** `fps_mode=120`. In the vendored `main.c`: the option takes 120, its help text says so, and in that mode the 60 Hz frontend loop reads input once more halfway through. In the vendored `svc_vi.c`: the frame pacing's 1/60 s becomes a variable (1/120 s in that mode). The rest is in our files: `patch_koppile.c` applies each line of `patches/fps60.txt` a second time over (every line is a factor of exactly 2 or 1/2), the menu and the launcher offer 120, and the position recorder notes one line per game frame.

**State: two-player Story holds 60, and `fps_mode=120` runs the game at a real 120 for one player.** Default still 30.

- **Speed (this PC: 5800X, RX 9060 XT, 2560x1440, frame rate unlimited):** Mission stage 1 160 → 186 FPS (the first number already with the index), Day 34 Story alone 103 → 128, two-player Story 40 → 75 with the mapping index → 92 with profile-guided optimisation (before the index Story alone wasn't measured unlimited). The index was checked against the old loop on 32 million questions: none wrong. The game's own code needs a quarter of a core; what limits it is the one thread that runs its graphics commands.
- **True 60 and 120, measured** with one recorded line per game frame, the leader walking: every frame holds a new position (60: 59 of 59 in Mission, Story and co-op Story; 120: 119 of 119 in Mission and Story), in equal steps. Frame times: 60 median 16.69 ms, 99% under 17.9; 120 median 8.33, 99% under 9.9 (Mission).
- **Same speed as at 30:** the leader walks 154 / 157 / 159 units/s at 30 / 60 / 120, Pikmin answer the whistle after the same time, throws fly 300-322 far at the same speed, the mission timer runs right (0.00238 of 7 minutes a second at all three; 60 and 120 over 15-17 s), creatures' moves last 1.46 / 1.48 / 1.45 s at the same top speed.
- **Wrong, and more so at 120: creatures rest less between moves.** Recorded for 90 s in Mission stage 1: one lurching creature rests 5.9 s at 30, 3.4 s at 60, 2.0 s at 120; two others 8-10 s at 30 and 3-5 s at 60 and 120. So enemies are busier than they should be. Not the animation events (each fires once) and not the rest timer I followed (scaled correctly, `main`+`0x355D2C`, limit at +0xB4); they run on a behaviour tree whose nodes hold chances and loop counts, per creature. About 3700 places in the code add 1 to a field each time they run, so it has to be found per creature.
- **Two-player Story at 120 reaches 86-92 FPS, so it runs in slow motion (0.72 speed). Use 60 for co-op Story.** One player in Story at 120: 117-120, with single long frames when walking into new parts (269 ms; there's one at 30 as well, 799 ms).
- **Not tested:** 120 in caves, bosses, Bingo, Side Stories, movies and menus by eye; whether the screen really shows 120 (the monitor is 180 Hz, frames are presented immediately); slower PCs. Input is read 120 times a second in that mode.
- **Startup:** 28 boots of the optimised build without a crash. One crash right at the start happened in the slow, counter-filled training build only, and one test run of the optimised build never reached the title for a reason I couldn't see again.
- `tools/pgo.py` makes the profile (git-ignored `build/pgo/`); `pipeline.py` and `make_package.py` build with it when it's there. Without it everything still builds, about a fifth slower.

**Please test:** F1, Display, Frame rate 120, restart: does it look smooth on your screen, and do enemies feel too busy? Co-op Story at 60.

**Next step:** creatures' rests at 60 and 120, one creature at a time, if you want those modes to be the recommended ones.

## 2026-12-01: Milestone 12, two-player co-op

**Note before the change, as asked (SwitchRECOMP):** the test controls in the vendored `backend_win32.c` get two additions, nothing else: `press2` takes the stick bits (40..47, as `press` does) and queues, and `pad2 0|1` plugs the fake second controller in and out while the game runs (`svc_hid.c` reads one new variable for it). They only act with `SWR_CTRL` set. Also, in the vendored `svc_core.c`: the Controller Support answer first calls our new `pads_koppile.c` when the game asks for more controllers than are connected (it now keeps the minimum the game asked for next to the maximum), and `switchrecomp.py` builds that file. And one line in `main.c`: the ini is read once more after it was written out at the start, so options the file didn't have yet show their default in the menu instead of 0. The Vulkan renderer is untouched.

**State: two-player Story, Mission and Bingo Battle play in split screen at 30 FPS, both players fully independent.** Side Stories' co-op menu opens; a co-op day in it wasn't played.

- **Already worked, now checked:** Story Day 35 with two players (player 2 walks, whistles, turns the camera), Mission stage 1 (player 2 whistled 7 and threw 3, player 1 whistled and threw separately), Bingo Battle loads.
- **Fixed: too few controllers.** Choosing "Two" with one controller did nothing at all, and pulling out player 2's controller let the day run on without them. Now the game waits (sound too) and the menu asks: plug in a second gamepad, "Keyboard for P1" (player 1 gets keyboard and mouse, the one gamepad becomes player 2's; it sets `player1_device` and, if needed, `control_scheme`), or Cancel. It goes on by itself when a controller appears. New `pads_koppile.c`.
- **Fixed: menu options showing 0 or nothing** the first time the game starts with a new or older ini (camera sensitivity, control scheme and others). They show their real defaults now.
- **Tested** in `build/sandbox` with a copy of the saves: plug in, cancel and keyboard at the title; unplug, replug and cancel in the field; single-player Story and Mission unchanged. Player 2 was a simulated controller (one real gamepad on this PC); the real gamepad was player 1, and became player 2 with "Keyboard for P1". Screenshots in `build/shots/coop`.
- **Not right: two-player Story at `fps_mode=60` runs at about 40 FPS on this PC, so the game is in slow motion.** Same at 1x resolution, so it's the processor's side (25 ms a frame), not the picture size. At 30 it's a steady 30. Not measured: Mission and Bingo at 60 with two players.
- **Not tested:** two real gamepads, unplugging a real one, two players through the end of a day or a save, co-op Side Stories, mouse aim with player 2 playing, vibration for player 2, cheats with two players.

**Please test:** 1. Two gamepads: choose Two, play a Story day to its end, pull one out and plug it in again. 2. One gamepad: choose Two, "Keyboard for P1". 3. Leave 60 off for co-op.

**Next step:** Story co-op speed at 60 (owner's call), then the rest of Milestone 12's polish and the legal side.

## 2026-12-01: one-file setup (owner: nothing to download besides the NSP/XCI and prod.keys)

**State: `build\package\KoppileSetup.exe` (70 MB) installs everything; a player only brings the game, update 1.1.3 and `prod.keys`.** Made by `tools/make_package.py`; what's inside and how it behaves is in `launcher/README.md`. Local only: nothing was published.

- **Bundled:** launcher, recompiler, the runtime already built (players don't need SDL3, Vulkan SDK or Visual Studio), trimmed llvm-mingw, the small Python llvm-mingw carries, nstool, licenses, our source. Cisco's OpenH264 is still fetched by the build step itself.
- **Picking (changed the same day, owner's decision):** three dialogs in order: base game, update file, `prod.keys`. The player gives all three; the one-dialog version that found the others by itself was removed. The package and the whole git history were scanned for the owner's own key values: none.
- **Tested:** installed into a folder with a space in its name, started with only Windows on PATH and no Koppile, Python or Vulkan variables, picked, verified, built (about 30 minutes) and played: Mission stage 1 and the Day 34 Story area with a copy of the saves (`build\shots\launcher\inst_*.png`). Setup window (install, finish), installing over an older version (old file removed, saves kept, still at Play), refused folders (other files, accents), a damaged setup file (refused before writing), uninstall with a link inside (link removed, its target kept, saves and mods kept). Everything on this PC: **no other PC was tried**, and not Windows 10.
- **Not tested:** the shortcuts and the Apps entry (left out on purpose so the owner's desktop isn't touched), the default folder it suggests, the uninstaller's window.
- **Known:** the setup isn't signed, so Windows SmartScreen warns on the first start (More info, Run anyway); a certificate costs money. WebView2 comes with Windows 11 and with Edge on Windows 10; on a PC without it the launcher says so (bundling it would add well over 100 MB).
- **D: stalled once for several minutes** during the test (14 requests queued, 0 bytes/s, then it recovered by itself; no errors logged, Windows calls it healthy). The drive is a Seagate ST2000DM008, which as far as I know is a shingled model that pauses under heavy writing. Extracting writes about 14 GB.

**Please test:** 1. Run `build\package\KoppileSetup.exe`, use Change folder to put it on D:, build and play. 2. If you can, on another PC that never had any of the tools. 3. Uninstall it from Windows' Apps list.

## 2026-12-01: Milestone 11, the launcher

**Note before the change, as asked (SwitchRECOMP):** mods need one hook in the vendored `runtime/svc_fs.c`: an include of our new `runtime/mods_koppile.h`, one call after the game's romfs folder is listed (`mods_apply`), and the two places that print or report a file's path use `mods_rel`, because a mod's file isn't under the romfs folder. With no `mods/mods.txt` nothing changes. The Vulkan renderer is untouched.

**State: the whole flow works.** `build\launcher\KoppileLauncher.exe` (built by `python tools\build_launcher.py`) hosts `launcher/launcher.html` in WebView2 (owner approved; ticked in the handoff). How it's put together, where files go, the test mode: `launcher/README.md`.

**Tested end to end** from a fresh clone (`build\clean`) with the owner's dump and a copy of the saves, driven through the launcher's own page with its window off screen: pick, verify, Build (44 minutes on this PC's hard drive, about 30 of them extracting), Play, Mission stage 1 and the Day 34 Story area (screenshots in `build\shots\launcher`). A restart went straight to Play in about 2 seconds. After a change to a runtime file it offered Build again and was back at Play in 20 seconds, saves and ini untouched. The only things copied into the clone by hand were the libraries a developer sets up once (SDL3, the Vulkan renderer's dependencies). The real `build\recomp` was then built with the same pipeline: real saves identical before and after (175 files), ini identical, it starts at Play.

- **Pick and verify:** three native dialogs (base, update, prod.keys) plus nstool when it isn't found. Paths are remembered in `build\launcher.txt`, never key values. Clear messages checked: update not picked, base given as update, not a dump, truncated, unusable keys, dump moved away; another update version was forced by changing the expected number. **No Switch 2 update was at hand:** it takes the same "other updates, including the Switch 2 update" path, but a real one wasn't tried. XCI is new: tested with the owner's own dump wrapped in an XCI (with and without key area, and base + update in one); no real XCI was at hand.
- **Build:** real stages and progress from `tools/pipeline.py`. A forced compiler failure shows the compiler's error and Copy log. Closing during a build asks, then stops everything it started.
- **Mods:** `mods\` in the game folder, order and on/off in `mods.txt`, the top one wins. Tested in the game with two mods replacing the same text file (Spanish above French gave Spanish) and one adding a new folder. Code mods (exefs) can't work in a recompiled game; the launcher says so.
- **Saves:** backup, import (Yuzu and Ryujinx folder layouts, made from the copy; not from real emulators), restore (the current save is moved whole into the backups, nothing overwritten), delete (asks, Recycle Bin). Checked by hashing every file. Refused while the game runs.
- **Settings:** the design has no settings button, so the Menu board got a third tab, Settings (F1 in the launcher opens it). It edits the same `Koppile.ini`. This and Copy log are the only additions to the look.
- **Differences from the mockup, on purpose:** "Recompiling ARM32 → C" instead of ARM64 (the game is 32-bit); extra stages "Verifying the dump", "Extracting the game data" and "Compiling the game code" (the real long ones); the button reads "Playing" while the game runs and the launcher minimizes itself; fonts come from `launcher/fonts`; deleting a backup says Recycle Bin instead of "cannot be undone"; the empty list says "No backups yet".
- **Known gaps:** run from the repo, the Build button needs Python, llvm-mingw, nstool, SDL3 and the Vulkan libraries set up (the one-file setup above brings them). A base game that still uses a ticket isn't tested. Movies need the download of Cisco's DLL to have worked. The native file dialogs, message boxes and the real window were not clicked by hand (tests answer them by script).

**Please test:** 1. Start `build\launcher\KoppileLauncher.exe`: it should say Play. Does the window look right, do the leaves and jar move with the mouse, does it resize well? 2. Play: the launcher minimizes and comes back when you quit. 3. Menu: the Mods, Saves and Settings tabs, the folder buttons, a real mod, a real Yuzu or Ryujinx save. Back up first. 4. Select game dump and the file dialogs, only if you want to see them: start it with `--work D:\Koppile\build\try1`. 5. F1 in the launcher, then change something and check it in the game.

**Leftovers you can delete** (git-ignored): `build\clean` (about 9 GB, its `Koppile_data\romfs` is a link to its own dump), `build\ltest`, `build\ltest2`, `build\vtest`, `build\tmp\Koppile_code.dll.before_m11`. Links into the real build were removed from the test folders.

**Next step:** Milestone 12 (co-op, polish, the legal side before anything is public).

## 2026-11-30: 60 FPS, third pass (owner: keep digging)

**State: movement, throws, timers and animations are right at 60 in what was measured; some enemies and waits aren't. Default still 30.** Numbers and addresses: `docs/research.md`, "Frame rate".

- **Root causes found:** 1/30 hidden in `movw`/`movt` immediates (movers, physics world); the old blanket `k30` doubled distances and the Pikmin's own speed; 42 countdown literals of -1/30; animations advance one frame per frame with no time step; the global frame rate mostly converts tuning values and must stay 30.
- **Correction:** the second pass said thrown Pikmin fly at the right speed at 60. That was wrong, it rested on single screenshots. Everything here is measured with a per-frame position recorder.
- **Recompiler changes (note for the owner, as asked):** in the vendored SwitchRECOMP tree `a32.py` (per-site immediates `KIMM_*` and factors `KSCALE`, replacing `swr_k30`), `switchrecomp.py` (exports `swr_kimm`), `runtime/a32.h` (extern). `backend_win32.c` got the new test commands. The rest is in our `*_koppile.c` files. **The game's code DLL must be regenerated and recompiled once** (about 10 minutes); an older DLL skips the `imm` lines and says so. All factors default to the game's own values, so 30 FPS is unchanged (Mission and Story recorded at 30 with the new DLL).
- **Fourth pass, same day:** the game's named frame counts last the right time at 60 (48 in Mission stage 1, data-file ones too; new `runtime/frames_koppile.c`, hook in `a32.py` / `switchrecomp.py` / `a32.h`; needs the code DLL recompiled again, done here), and the hopping creature is right. At 30 the hook is never set and all named values read as before.
- **Fifth pass, same day:** Story Day 34 at 60 went from 46-48 to 59.3 FPS on average. Frames are shown by their own thread (`runtime/present_koppile.c`, both frame rates, Vulkan only), as the console does; the game used to wait for the GPU in the call. Note for the owner: small hooks in the vendored `svc_vi.c`, `main.c`, `nvdrv.c`, `switchrecomp.py`; the Vulkan renderer itself is unchanged. Tested: Mission stage 1 and Story at 30 and 60, bursts of screenshots, minimise and restore, 8 minutes in Story. Not tested: a real F7 recording, movies, bosses, two-player.
- **Not done:** other enemies' accelerations, unnamed counters, the whistle circle. Bosses, caves, Bingo and Side Stories weren't tried at 60. The black-screen boot at 60 was not seen again in about 25 boots.
- **Next step:** owner plays at `fps_mode=60` and says what still feels off; then patch those enemies and the frame-count waits.

## 2026-11-30: the settings menu (F1)

**Note before the change, as asked (SwitchRECOMP and the Vulkan renderer):** the menu is drawn through the overlay list the renderer already has (`ui.c`, filled by our own `menu_koppile.c` instead of the empty stubs in `snxvk_glue.c`). Three things can't be done without touching the renderer, all small: (1) `renderer.c`: the overlay is skipped while the present pass (FXAA, sharpening) runs, so it's drawn after that pass too; (2) `renderer.c`: "Stretch" leaves out the letterbox, one condition; (3) `hdr.c` / `hdr_out.frag`: one brightness value in the present pass. In SwitchRECOMP: hooks in `backend_win32.c` (window messages, F1), `main.c` (frontend tick, audio waits while the game is paused, one getter), `svc_vi.c` (the game waits while the menu is open), `svc_hid.c` (vibration), `switchrecomp.py` (new files). Everything else is in `*_koppile.c`.

**State: the menu works (F1, or hold Minus + Plus), drawn over the game's frame, matching `docs/settings/settings.html`.** Compared side by side at 1280x720 size; small differences: the stage scales past 1.5x on big screens, the list and color popups are our own (the mockup uses the browser's), rows that need a restart say "after restart". Files: `menu_koppile.c` (menu), `menu_draw_koppile.c` (rasterizer), `menu_rows_koppile.c` (tabs), `game_koppile.c` (what changes the game), `menu_fonts_koppile.h` (Fredoka and Nunito, SIL OFL, made by `tools/make_menu_fonts.py`, licenses in `art/fonts/`). While it's open the game and its sound wait (12 s in the menu cost 1 s on a mission timer, the open and close time).

**What each tab does** (live unless it says after restart; all saved in `Koppile.ini` with comments)
- **Display:** windowed / borderless, window size, monitor, 30 / 60 (after restart), VSync, 16:9 / stretch, brightness, FPS counter.
- **Graphics:** render scale and texture filtering (after restart), FXAA, shadows off / default, depth of field, backend (Vulkan).
- **Gameplay:** language (after restart; French checked), pause when the window loses focus.
- **Controls:** keyboard + mouse or controller only, remapping for both with reset, mouse sensitivity, camera speed and inversion, dead zones, vibration, player 1 device. The default stays "Gamepad 1" (the mockup shows keyboard) so one pad still plays as player 1.
- **Cheats:** save backups (a copy into `save/backups`, never overwriting), day length, walk speed, faster carrying, captains can't be knocked out.
- **Silly:** Pikmin, captain and enemy size, low gravity throws. **Extras:** three "coming soon" cards.

**Measured:** day clock 0.000918 a second, 3x 0.000307, Endless about 0; walk 2x: 268 against 129 units/s; carrying a cherry 79 against 65 units/s; low gravity 1.52 s in the air against 0.82; health 150 after 45 s in fire with safety on, 40 after 20 s without. Tiny and Huge Pikmin are thrown and carry as normal. Story at 60 with the menu built in: 59-60 FPS.

**Dropped, and why**
- *Exclusive fullscreen:* borderless does the same here and the renderer has no exclusive mode. *Uncapped:* game speed follows the frame rate. *Ultrawide:* the HUD is laid out for 16:9.
- *SMAA, MSAA, High shadows, texture packs:* the renderer has none. *Draw distance, bloom:* no switch found in the game.
- *Text speed, subtitles, skip seen cutscenes, show / hide timer, radar, squad count:* no switch found; not searched exhaustively. *Pikmin limit:* the game makes exactly 105 slots (100 Pikmin and 5 captains) even with its own limit set to 150, so 100 is the cap and there's no slider.
- *Button prompts:* the game's own textures. *Motion options:* left out as asked. The mouse still aims through the game's pointer mode under the hood (`mouse_aim=gyro` in the ini), as before.
- *Immortal Pikmin, infinite juice and sprays:* found in a second pass and added (below). *Faster plucking:* the `Nuku` state was found but not its animation speed. *Unlock all areas:* it would edit the save; not attempted.
- *Giant fruit:* three attempts, the scale found doesn't reach fruit. *Suit colors, color shuffle, big heads, squeaky voices, rainbow leaves:* these need material, bone or sound work in the game that wasn't found.

**Not tested:** a real gamepad (menu, remap page, vibration), a second monitor, an OpenGL run (F1 shows the old page there), bosses with size or safety cheats, two players, Minus + Plus on hardware. Enemy sizes were checked on two kinds only; a bigger enemy may also reach further.

**Second pass (same day): immortal Pikmin, infinite juice, infinite sprays.** All three work, found through the code that writes the save (it names every field) and the Pikmin's named states.
- *Immortal Pikmin:* the game's removal function is wrapped; when a deadly state or an enemy asks, the Pikmin goes back to its everyday state instead. Drowning: field stays at 50 (44 without), all 7 came back, could be whistled and thrown. Eaten by a Bulborb: 50 (45 without); they beat it and carried its fruit. Not tested: crushing, burning, sinking into the abyss, bosses, going into an Onion or the end of a day with it on (both should pass through).
- *Infinite sprays:* count stays at 4 over three uses, at 1 from zero. The HUD number catches up at the next use. Mission tested; Story and Bingo use their own counts, not tested.
- *Infinite juice:* at the end of a day 64 stays 64 (63 without); the day's report shows 63, counted before the bottle comes back. Tested in `build/sandbox`, a copy with its own save, so the real save copy wasn't written (175 of 175 files identical to the backup).
- *Captains can't be knocked out* now refills to the game's own maximum (object +0x3AC).
- The remap page uses the game's own names for what buttons do.

**Please test:** 1. F1 in a mission and in Story, with your pad too. 2. Remap a button. 3. Back up your save from Cheats, then try a cheat. 4. HUGE enemies against a boss.

## Summary (2026-11-25, after the overnight run)

**Done tonight** (details in the last entry below; all committed locally, nothing pushed)
- **Resolution:** the game now draws at your screen's own resolution by default (2x on a 1440p screen in handheld mode), 3D and HUD alike; text stays sharp and in place. Fixed scales (1, 1.5, 2, 3, 4) still work.
- **Window modes:** borderless fullscreen (default) or a window of the size you set. **Anti-aliasing:** FXAA and sharpening, off by default.
- **One settings file:** `Koppile.ini` next to the exe holds display, graphics, frame rate and now the controls (keys, mouse aim, gamepad), with comments. Your old `bindings.ini` was taken over and renamed `bindings.ini.old`.
- **Movies play:** `python tools\fetch_openh264.py` gets Cisco's prebuilt OpenH264 DLL (checksum-checked, git-ignored, never committed); the opening movie plays with subtitles. Without the DLL, movies are skipped cleanly. README credits Cisco.
- **60 FPS, partly:** the mission timer and the Story day clock are now right at 60, through a recompiler change that turns the game's 322 "30.0" constants into a setting.

**Broken / not done**
- **60 FPS isn't playable yet:** at 60 the Pikmin move about twice as fast. They count whole frames, which no value search or data patch can reach. After three different approaches I stopped, as you asked. **The default stays 30 FPS** (you asked for 60): a steady 30 at the right speed beats a fast 60. `fps_mode=60` is there as an experiment. Uncapped isn't offered: game speed would follow the frame rate.
- **Frame interpolation** (your fallback) isn't done: the Vulkan renderer has no frame generation (its DLSS is upscaling only and NVIDIA-only), and the runtime's LSFG needs Lossless.dll and the OpenGL renderer, which crashes on AMD. Writing one into the upstream renderer is a big change I didn't want to make unattended.
- **Wider than 16:9:** not done (the HUD is laid out for 16:9; ultrawide shows it pillarboxed). Noted for later.

**Settings that exist now** (`Koppile.ini`)
- `[Display]` `fullscreen` (1 borderless / 0 window), `window_width`, `window_height`, `docked`, `language`
- `[Graphics]` `resolution` (native / 1 / 1.5 / 2 / 3 / 4), `anti_aliasing` (off / fxaa), `sharpening` (0-100), `shadows`, `dynamic_resolution`...
- `[Performance]` `fps_mode` (30 default / 60 experimental)
- `[Keys]` one line per button, `[Mouse aim]` `mouse_aim`, `mouse_aim_sensitivity`, `mouse_aim_invert_y`, `[Gamepad]` `gamepad_layout`, `gamepad_deadzone`
- Test switches (environment): `SWR_FAKE_PAD2=1`, `SWR_AUDIO_DIAG=1`, `SWR_K30=0` (at code generation)

**Please test**
1. Start the game normally: check the picture is sharp on your screen, and the controls you use still work (they now come from `Koppile.ini`).
2. Run `python tools\fetch_openh264.py` once (already done on this PC), then start Story > a new file on a spare slot to see the opening movie with sound. I didn't start a new game, so I wouldn't touch your saves.
3. Try `anti_aliasing=fxaa` and say whether you like it.
4. If you're curious: `fps_mode=60` to feel what's still off (fast Pikmin).

**Notes on upstream code** (you asked for a note before SwitchRECOMP / renderer changes): the Vulkan renderer's code is untouched. In the vendored SwitchRECOMP tree tonight: `a32.py` (30.0 immediates as `swr_k30`), `switchrecomp.py` (that export, plus building our new `koppile_settings.c` and `oh264_koppile.c`), `runtime/a32.h` (one extern), `runtime/main.c` (three one-line hooks and option text), `runtime/backend_win32.c` (window size, native resolution). Everything else is in our own `*_koppile.c` files.

**Next step:** your call between (a) more 60 FPS work: find the Pikmin's per-frame movement and AI timers one system at a time, open-ended; (b) motion-vector frame interpolation in the Vulkan renderer, an upstream change with uncertain quality on AMD; (c) leave 60 for now and move on (a human playthrough with the new settings and movies, then the launcher).

## 2026-11-23: Milestone 1, Repo up (private)

**Changed**
- Repo created at `D:\Koppile` (`git init`, branch `main`, local only, no remote). Nothing committed yet.
- Handoff moved from `D:\Koppile-handoff` into `docs/` (`docs/HANDOFF.md`, `docs/launcher/launcher.html`, `docs/art/`).
- `HANDOFF.md` updated with the owner's decision: everything targets **update 1.1.3** (was "base version, record from dump"). The Open decisions item is ticked.
- Layout made: `recompiler/ runtime/ gfx/ patches/ launcher/ tools/ art/ docs/`. `docs/art` copied to `art/`, `docs/launcher/launcher.html` copied to `launcher/` as the design reference.
- `.gitignore` blocks dumps (`*.nsp *.xci *.nca *.nso ...`), keys, `romfs/ exefs/`, raw exefs file names, common Nintendo asset formats, `build/`, `generated/` and recomp output.
- `README.md`: what Koppile is, needs Pikmin 3 Deluxe + update 1.1.3, unofficial / not affiliated / bring your own dump disclaimer, status, no game data, credits (SwitchRECOMP by MZ Labs, SDL3).
- `LICENSE`: GNU AGPL v3.0 (owner's choice, to match SwitchRECOMP), official text from gnu.org.
- CMake project (C17/C++20, Windows x64 only) with SDL3 3.4.20 static, fetched by tag or from a local checkout (`KOPPILE_SDL3_SOURCE`). `runtime/src/main.cpp` is an empty program that starts SDL3, prints its target (title 0100F4C009322000, update 1.1.3) and exits.
- `tools/build.ps1` loads the MSVC environment and builds with Ninja into `build/`.

**Build result**
- MSVC (VS 18 Build Tools) + Ninja, Release: builds and runs, exit 0, `Koppile 0.1.0-dev`, SDL 3.4.20.
- Built offline from a local SDL3 checkout (`-Sdl3Source`). The default path (fetching SDL3 from GitHub on a clean clone) has not been run yet.

**Broken / unverified**
- Clean-clone SDL3 fetch not tested.
- No `.exe` icon yet (needs `art/icon-256.png` turned into an `.ico`).

Committed as `5ff0303`.

## 2026-11-23: Milestone 2, Dump verified (done, committed)

**Changed**
- `tools/verify_dump.py`: reads the NSPs itself (PFS0) and uses the owner-supplied nstool v1.9.2 only to decrypt. It checks the base metadata (title, Application, v0), the update metadata (patch ID, title version 262144), the update contents' SHA-256 against their metadata, control.nacp display version `1.1.3`, and the 1.1.3 exefs SHA-256s + `main` build ID. It writes `build/dump/exefs/` and `verified.json`. `--romfs` merges base + update romfs. Keys are never printed or copied.
- `docs/research.md`: confirmed 1.1.3 facts (IDs, title version, exefs hashes, `main` build ID and section layout).
- `tools/README.md`, README status/usage/credits (nstool), `KOPPILE_MAIN_BUILD_ID` in `version.h.in`.
- Machine paths (dumps, keys, nstool) go in the git-ignored `CLAUDE.local.md`; `.gitignore` blocks it.

**Results**
- Real dump: every exefs/1.1.3 check passes. The owner's pre-extracted `E:\pikmin3\exefs` is byte-identical to the 1.1.3 exefs.
- Wrong inputs are rejected: update given as base, base given as update, a non-NSP file.

- The owner's base program NCA doesn't match its SHA-256 in the base metadata (it still has its rights ID; the NSP has no ticket). nstool's header-signature warnings turned out to be meaningless: they also appear for the pristine update NCA.
- nstool checks the merged romfs against the update's hash tree: 3 flipped bytes in the base made the merge fail. So `--romfs` now accepts a base program NCA with a different whole-file hash and relies on the merge passing that check, plus a locked file count (3413). Details in `docs/research.md`.
- Merge with nstool directly: 3413 files, 6.47 GB, same count and size as the owner's `E:\pikmin3\romfs`; about 30 minutes on D:.
- Full run `verify_dump.py --romfs` on the real dump: all checks pass, 3413 files hash-checked, exit 0, `build/dump/{exefs,romfs,verified.json}` (11.5 min).

**Broken / unverified**
- Only NSPs are supported (no XCI yet).
- Clean-clone SDL3 fetch still not tested. No `.exe` icon yet.

## 2026-11-23: Milestone 3, Recompiles (first a stop, then done; committed)

**Done**
- SwitchRECOMP cloned to `D:\refs\SwitchRECOMP` (outside the repo), v190, commit `713c861`, 2026-11-06.
- Ran it with `--no-build` on the 1.1.3 exefs (`build/recomp/`, with `Koppile_data/romfs` a junction to `build/dump/romfs` so nothing is copied). It found 4 functions / 5 instructions in 26 MB of code.

**Finding: Pikmin 3 Deluxe is a 32-bit ARM (AArch32) program.** Proof is in `docs/research.md`. SwitchRECOMP only translates AArch64, so it can't recompile this game as it is. The handoff's "translate the game's ARM64 code" is wrong.

**Also learned about SwitchRECOMP**
- It isn't just a recompiler: it has a full runtime (Horizon kernel, IPC, HLE services, Maxwell GPU emulation to OpenGL 4.6 with optional Vulkan, audio over waveOut/SDL2) and builds with mingw GCC (or clang/TCC).
- Its NOTICE.txt adds AGPL section 7(b) terms: anything built with it, or derived from it, must show the SwitchRECOMP startup screen (their logo + "SwitchRECOMP (c) 2026 MZ Labs") at start, keep NOTICE.txt, and credit "SwitchRecomp by MZ Labs". Its Vulkan renderer is GPL-3.0-or-later.
- `lz4` isn't installed for Python, so its NSO loader uses a slow pure-Python fallback (works, just slower).

**Owner's decision:** add ARM32 to SwitchRECOMP. That means Koppile uses SwitchRECOMP's runtime and accepts its license terms, including the startup screen.

**Then done**
- SwitchRECOMP vendored into `recompiler/switchrecomp/` (unchanged copy of `713c861`, then Koppile's changes). See `recompiler/README.md`.
- 32-bit loader (Elf32 dynamic/REL relocs, `.ARM.exidx` function starts), A32 translator (`a32.py`), NEON subset (`a32neon.py`), A32 code generator with literal-pool and switch-table handling (`codegen_a32.py`), helpers (`runtime/a32.h`), Q/GE flags in `cpu.h`.
- Result on the 1.1.3 exefs: 120,814 functions, 6,338,594 instructions, 1,175 switch tables, 321 unsupported instructions (0.005%, mostly uncommon NEON in `sdk`; they call `rt->undef` if reached). Analysis about 1 minute, C generation 2.4 minutes (211 files, 453 MB).
- **Compiles and links:** llvm-mingw clang 23 (`D:\Tools\llvm-mingw-...`), `-O2 -ffp-contract=off`, 8 jobs: 3.7 minutes, `build/recomp/Koppile_code.dll` 157.6 MB, exports `swr_module`.
- Commands: `python recompiler\switchrecomp\switchrecomp.py build\recomp\Koppile_data -o Koppile --outdir build\recomp --no-build`, then compile with `--cc <llvm-mingw clang>` (or the scratch driver used here, which calls `compile_all`/`link_module`).

**Not verified yet**
- None of the translated code has run. The translator was spot-checked on about 40 sample encodings, not tested instruction by instruction against real hardware or an emulator. SwitchRECOMP tests its ARM64 side against unicorn; an A32 equivalent would catch translation bugs before the runtime work.
- The runtime is still 64-bit only: it can't start this module yet.

**Next step: Milestone 4, Reaches main**
- Runtime support for a 32-bit process: an `is32` flag in `SwrModule`, the 32-bit SVC calling convention (arguments in r0-r7, 64-bit values split over register pairs), a 32-bit address space (heap, stacks, TLS below 4 GB), 32-bit pointers in IPC, SP in r13 and LR in r14 at thread start. Then build the runtime and run until the first missing service.
- Suggested first: a per-instruction A32 test against an emulator (unicorn has ARM32 mode).

## 2026-11-23: Milestone 4, Reaches main (in progress)

**Translation test (`recompiler/tests/a32_unicorn.py`)**
- Samples distinct encodings from the game's reached code, runs each in unicorn 2.1.4 (ARMv8 aarch32 "max" cpu, installed in `D:\pylib`) and as our C from the same random state, and compares r0-r14, pc, NZCV/Q/GE, d0-d31, FPSCR flags and memory. Only the instruction's page is executable, so a branch's target faults on fetch with the post-branch state.
- Bugs it found and fixed: NEON float ops must flush denormals and use the default NaN (standard FPSCR), including the vmla/vmls product and compares with zero; VRECPE/VRSQRTE must use the architecture's 8-bit estimates; SMLAxy/SMLAWy set the Q flag; VMAX/VMIN of +0/-0.
- Results: 47,483 / 47,483 (40 per class) and 94,019 / 94,020 (100 per class, the one failure fixed afterwards, not re-run yet).
- Its compiler temp files go to `build/a32test/tmp` (C: filled up once from clang's default temp folder).

**Runtime (32-bit process support)**
- Layout below 4 GB when `main.npdm` lacks the 64-bit flag (`mem_layout_32bit`): alias 0x10000000, heap 0x40000000 (2 GB), stacks 0xC0000000, TLS/kernel 0xE0000000.
- SVC adapter `swr_svc32`: turns the 32-bit register layout into the 64-bit one, runs the existing handler, puts results back (table in `docs/research.md`).
- Threads start with SP in r13. The 64-bit-only function replacements and the Elf64 symbol lookup are off for 32-bit games; crash reports show r11/r13/r14 and the stack.
- The runtime builds with llvm-mingw clang (`-Wno-error=implicit-function-declaration` etc. added to the runtime build for clang).

**Runs so far (headless runtime, `build/recomp/Koppile.exe`, `python recompiler/tests/run_until_stuck.py`)**
- rtld runs and relocates all modules; the SDK starts and reads its memory regions through GetInfo.
- The game asked for a 3.16 GB heap (total memory minus used). Fixed: the 32-bit heap region is 2.75 GB at 0x10000000 and the total memory a 32-bit game sees is capped to fit.
- **Milestone 4 reached:** the game runs its startup through sm, lm, applet (IApplicationProxy, window/self controllers), pctl, hid, nvdrv (GPU channel set up) and vi (two 1280x720 framebuffers), with several threads.
- **Milestone 5 reached:** it reads its own files from RomFS (`/CMCmn/system/primitive_drawer_nvn_shader.bin`, `heapsize.txt`, the `/tmp/nvn_font_*` font and shader files).
- Each stop so far was an analysis gap, fixed in general rather than per address: GOT initial values (PLT[0]), the PLT stub pattern, pc-computed callbacks, switch tables with instructions in between, a sweep of the exidx range for functions with unresolved computed jumps (every instruction becomes an entry there), `bx ip` into an unrolled loop (`__aeabi_uidiv`), and relocations against symbols (vtables of exported classes).
- Lesson: the runtime's `.hints` file also records computed jumps into the middle of a routine. Used as function starts they cut the routine apart, so the 32-bit build ignores it and only uses the curated `recompiler/entries_1.1.3.txt`.

**Fallback (owner chose it over closing gaps one by one)**
- Every function also gets a fallback copy `F_..._s`: the same translated code with every instruction an entry (one switch). The runtime's `swr_interp` finds the function holding an address through a sorted run table (`RUN_LO/RUN_HI/RUN_FN` in module.c) and enters that copy. So a jump into the middle of a function runs instead of stopping, and the fast copy keeps its speed. It reuses the instruction-tested translator, so there's no second decoder to keep in sync.
- Code nothing reaches (gaps between functions) is explored as functions too (about 4,300 "gap functions"), so the fallback has a copy of it.
- Cost: about twice the C (1.23 GB in 218 files) and compile time (about 15 min with 8 jobs).
- NEON added from the reached-code survey: VLD2/3/4 and VST2/3/4, narrowing shifts (VSHRN/VRSHRN/VQSHRN/VQRSHRN/VQSHRUN/VQRSHRUN), VQADD/VQSUB, integer VPADD, VSHL/VRSHL by register, VTBL/VTBX. Test: 95,883 / 95,885, the 2 failures being one UNPREDICTABLE encoding (LDRD with its base as a destination and write-back), almost certainly data.

**Where the game gets now:** past startup into resource loading: the agl/NVN resources, shader archives, `font.szs`, `effect_common.szs`, `boot_image.szs`, `loading_icon.szs`, command tables, `USEng/system/message.szs`, the layout archives, rumble patterns and `GROUP_STATIC.bfgrp` (75 MB of audio). Nine threads run.

**Audio abort: fixed.** `InitializeAudioRendererConfig` aborted because the game puts its AudioRendererConfig buffer right behind the renderer work buffer, sized by `audren:u` GetWorkBufferSize. Our runtime returned 0x5C200 (not a page multiple), so the config buffer started at ...200, and an allocation aligned to 0x1000 inside it ran 0x370 bytes past the end. The real service returns a page multiple: `svc_core.c` now rounds up to 0x1000. (Found by instrumenting the generated C of that one function: every call's arguments and results, and which abort branch was taken.)

**Headless (`runtime_win64_headless`): the game runs.** After the fix it got through its boot: audio renderer up, sound effects playing (DSP-ADPCM voices), 7,731 frames presented and 15,463 GPU submits, and it was still loading (the `vs_set` versus files) at the 5-minute mark. Headless has no renderer, so the frames can't be seen.

**Windowed (`runtime_win64_win32`, OpenGL): crashes in AMD's OpenGL driver.** On the owner's Radeon RX 9060 XT (driver 26.10.1), about 2.6 s in, after 5-10 frames: an access violation at `atio6axx.dll+714047`, reading address 0x1001b, on a driver-owned thread (no runtime callers on its stack). The game then waits forever on its GPU fence. Deterministic. Ruled out:
- shader compilation (`SWR_SYNC_SHADERS`, `shader_thread=0`), driver lock (`driver_exclusive=1`)
- the GL queue thread (`SWR_NO_GLQ`), client-side vertex arrays (validated: every enabled attribute has a buffer), an indexed draw without an index buffer (guarded, never hit)
- `SWR_NO_UBO_RING`, `_MULTIBIND`, `_SEP`, `_SSBO_CACHE`, `_COMPUTE`, `_TEXVIEW`, `_CLIPCONTROL`, `_DRAW_WRITEBACK`, `_IMG_LEVEL`, `_TEX_MEMO`
- With `SWR_GL_FINISH=1` the last call before the crash was `glDrawElementsInstancedBaseVertexBaseInstance`.

**Runtime additions this session (debug aids, all off by default):** `SWR_MUTE=1` (no sound device), the crash report names the module a host crash is in, `SWR_GL_FINISH=1` (glFinish after every queued GL call; the crash report names the last one), `SWR_GL_VALIDATE=1` with `SWR_NO_GLQ=1` (checks enabled vertex attributes have buffers), `SWR_RT_MAP=<file>` (linker map for the runtime build), a wider stack dump in 32-bit crash reports. Guards: an attribute whose stream has no buffer is left off, and an indexed draw without an index buffer is skipped (both logged).

## 2026-11-24: Vulkan renderer, title screen and menus (Milestones 6 and 7)

**Owner's decision:** use SwitchRecomp's Vulkan renderer (GPL-3.0, partly ported from yuzu/Eden: a runtime built with it is a GPL-3.0 work, noted in the README).
- Built `libsnxvk.a` on Windows with llvm-mingw (`runtime/snxvk/build_lib_win.py`): glslang 16.6.0 from the installed Vulkan SDK 1.4.363; volk `vulkan-sdk-1.4.363.0`, VulkanMemoryAllocator `v3.4.0` and Vulkan-Headers `v1.4.365` cloned into the git-ignored `runtime/snxvk/deps/`. llvm-mingw can't `ld -r`, so symbols are renamed per object. DLSS left out. Steps in `recompiler/README.md`.
- `renderer=vulkan_native` in `Koppile.ini`. The window must not be minimized when Vulkan starts (no swapchain otherwise, and it falls back to OpenGL).
- **No crash on the Radeon RX 9060 XT.** The first screens render correctly.

**Fixed on the way (in order)**
- Spin loops: the game's threads poll a byte (`ldrb/cmp/beq` to itself) until another thread sets it. In C the compiler could keep the byte in a register, and the game froze at its first dialog. Short backward branches (16 instructions or fewer) now emit a compiler memory barrier (`CBAR()`, no instruction) before jumping back.
- Save data of other titles: `fsp-srv` 51/52/53 ignored the program ID, so the read-only open of the demo's save (`01001CB0106F8000`) opened our own folder and the game kept asking to import "demo save data". Another title's save now answers 2-1002 (not found).
- Switch tables bounded by `cmp #N / bhs` have N cases, not N+1: a subsdk0 table was read one entry too far, the next instruction was taken as data, and the game stopped as the opening movie started. The reader also stops at an "offset" beyond 1 MB.

**What runs now (windowed, Vulkan, muted, scripted input `--script=ms:hex,...`):** "Save data created." -> the 3D title screen (logo, garden scene, "Press L+R") -> L+R -> "How many players? One / Two" -> A -> Story "Select data" with three NEW slots -> A -> the opening movie loads (`/CMCmn/movie/openingMovie.mp4`, 174 MB).

- **After the switch-table fix:** the opening movie runs black (no H.264 decoder in this build) and the game continues; it loads the first area (`map/mapC.szs` 69 MB, `course_arc/mapC_single.szs` 77 MB, the geyser, cutscenes `c00`/`c01`) and the story begins: Charlie's "Calling..." KopPad call to the S.S. Drake. That's the start of Milestone 8 (in game); playing it (controller, mouse aim) is next.

**Open**
- Movies are black: this runtime has no H.264 decoder. SwitchRecomp links OpenH264 (BSD-2) statically when `runtime/oh264/win/libdecoder.a` and `libcommon.a` exist; building or downloading them is the owner's call.
- The game's title music and sound effects play through the audio renderer (muted in test runs with `SWR_MUTE=1`).
- The OpenGL renderer still crashes in AMD's driver; Vulkan is the path on AMD.

**Not verified / open**
- The 94,020-case test pass hasn't been re-run since the last NEON fix (compare with zero).
- The windowed (win32) runtime hasn't been tried yet, only headless.
- Nothing from Milestone 4 is committed yet.

**Careful:** `build/recomp/Koppile_data/romfs` is a junction. Remove it with `cmd /c rmdir` before deleting `build/recomp`, or PowerShell 5.1 may delete the real romfs through it.

## 2026-11-24: Milestone 8, in game: input, mouse aim, free play

**Changed**
- **Input module** `recompiler/switchrecomp/runtime/input_koppile.c` (built into the win32 runtime): SDL3 gamepads mapped to the Pro Controller layout (by position, or `layout = label`), keyboard and mouse from `bindings.ini` (written with defaults next to the exe on first run: WASD move, left click A/throw, right click B/whistle, Q X, F Y, Z L, C R, Shift ZL, Space ZR, Esc Plus, Tab Minus, arrows or 1-4 D-pad, I J K L camera, R AimCenter, the mouse wheel bindable). Without SDL3 it falls back to XInput. Esc no longer quits (Alt+F4 or the window's X does).
- **SDL3** 3.4.20 static, built with llvm-mingw by `tools/build_sdl3.py` into the git-ignored `build/deps/`; the runtime build links it when it's there.
- **Mouse aim (research in `docs/research.md`):** the game aims with the gyro only when *pause menu > Other Settings > Gyro* has Gyro Function **On**; with Cursor Control **Pointer** the cursor follows the Pro Controller's six-axis direction. `aim = gyro` (default) turns mouse movement into that sensor's rotation rate (right = +z, down = +x, about 1 pixel per count), and hid now reports a real delta time, rate, angle and direction matrix. The right stick is only the camera in this game, so stick aim isn't an aiming option. The player has to turn those two game settings on once; they're kept in the save.
- **Test aids:** scripts hold buttons/sticks for a set time, segments start when a RomFS file loads (`SWR_ANCHORS`), the script clock skips blocked presents, `SWR_SHOT_AT` timed screenshots, `SWR_INPUT_LOG`, `SWR_AIM_TEST`, and `SWR_CTRL=<file>` to drive a running game (press, mouse, gyro, recenter, shot). Command-line values are no longer cut at 256 bytes.

**What works (played live through `SWR_CTRL`, Vulkan, muted)**
- Title -> Story -> new save -> opening (movie black, skippable) -> Charlie in the first area: walk, close tutorial cards, whistle the yellow Pikmin (B), throw (A), break the mushroom walls, lock on (ZR), reset camera (ZL), hints (D-pad up), pause menu and Other Settings.
- Mouse aim in pointer mode: the mouse put the cursor on the mushrooms and on the Onion's fruit, the squad was thrown there.
- Charlie's prologue to its end, then Alph's first day: red Pikmin, the Onion landing, plucking sprouts, carrying bridge pieces.
- **Saves:** the settings save (`setting.sav`, the gyro/pointer choice) was written during play and loaded after a restart.
- **Story save round trip, with the owner's own save** (from their console, three slots: Day 33 in progress, Day 20 and Day 22 cleared; copied into the git-ignored `Koppile_data/save/user`, the earlier test save kept in `build/save_backup/`): all three slots show with their dates and difficulty, Day 33 loads with its fruit, juice and Pikmin counts, landed at Twilight River, *pause > End Day* wrote `0single34.sav`, `0gen33.sav`, `0radar3.sav`, `config.sav`, `photo.sav`, `password.sav`, `playreport.sav`; after a restart the slot reads **Day 34**, today's date, juice 65 (one used), and opens. Milestone 8's save item is done.

**Open**
- Loads stall the present for several seconds (`slow present ... bookkeeping 6624 ms` in Vulkan's stats step); the game recovers. Worth a look before Milestone 9.
- *Other Settings* on the title screen's Options does nothing (it works from the in-game pause menu).
- The mouse aim build in `build/recomp` has the final mapping but was only played with the earlier one (same axes, different speed and a clamp that was then removed); retest the feel with a real mouse.
- Movies black (no OpenH264 yet: Cisco's prebuilt DLL at setup, as decided).

**Next step:** try the final mouse feel with a real mouse, then Milestone 9 (60 FPS).

## 2026-11-24: Milestone 9, 60 FPS (started, waiting on the owner)

**Found and fixed: the game was running too fast.** It asks for present interval 2 (30 FPS) and steps its logic once per frame, but the runtime ignored the interval and let it present 40-60 times a second, so play, timers and the day clock ran up to twice as fast (everything played in Milestone 8 was sped up). The runtime now holds each frame for its interval (`svc_vi.c`); the game runs at a steady 30.0 with the right speed. Measured with the HUD's sun clock (`docs/research.md`, "Frame rate").

**60 FPS so far**
- The engine has global constants `kFrameRate` 30.0 and `kFrameTime` 1/30 (`main`+`0x148BAF0`/`F4`, ~170 uses through the GOT).
- New: Koppile game patches. `patches/*.txt` (copied next to the exe) hold groups of `module offset old new` words, checked against 1.1.3 before anything is written, applied right after each module loads (`runtime/patch_koppile.c`). `fps_mode=60` in `Koppile.ini` turns on `patches/fps60.txt`: both constants halved and present interval 1.
- **It isn't enough:** with it the day clock still advances once per frame (it counts frames), so at 60 the game runs fast again. Default stays `fps_mode=30`. A real 60 needs every per-frame system found and fixed; no public 60 FPS patch exists for this game.
- Test aids: the live-control file now also takes `scan <hex> [lo hi]` (find a value in writable guest memory), `peek`, `poke` and `swap <n>`; `vi:` logs the swap interval and presents a second.

**Owner chose real 60 (dig deeper). Done so far:**
- New tools in the runtime (test aids, live-control file): a changed-value memory search (`msnap`, `mfil delta|same|changed|inc|dec|frate|frate2`, `mlist`) and a write watchpoint (`watch <addr>` logs which game function writes there; `runtime/memscan_koppile.c`, `runtime/watch_koppile.c`).
- Found the day clock (a float percentage, 0.00435 a frame) in heap copies; their writers are generic copy routines, so the real clock is still to find.
- Ruled out: the two global frame constants, and all 27 local 1/30 literals. None of them drives the day clock.
- Second pass (owner: keep tracing): added double-precision filters and register logging to the tools. The "day clock" value turned out to be a material's animation time in a shader parameter block; the real day clock wasn't found by any value search (32-bit, double, steady-rate float), nor through the chime sounds (referenced by ID). Next ideas, each a real chunk of work: trace the HUD sun's layout pane back to its source, find the game's per-frame update entry and the time value it hands down, or find the day-end check (the code that ends the day when time runs out).
- Where it stands: the engine counts most game time per frame. Each such system has to be found the way the day clock is being tracked down, then patched in `patches/fps60.txt`. That's open-ended work.

**Earlier choice offered:** between finding every per-frame system for real 60 (long, uncertain), showing 60 from the game's 30 with frame generation (the HANDOFF fallback; the runtime's frame generation needs the owner's own Lossless Scaling `Lossless.dll` and today only works on the OpenGL renderer, which crashes on AMD), or keeping 30 for now and moving on to Milestone 10.

**Owner: park 60 FPS, do Milestone 10.**

## 2026-11-24: Milestone 10, full playthrough (coverage pass; the playthrough itself needs a human)

A real start-to-finish playthrough is hours of play, so this pass checks breadth with the owner's late save (Day 34, three leaders, all fruit types) instead.

**Works**
- Story with the owner's save: landed at Formidable Oak (the final area), Garden of Hope and Twilight River with Alph, Brittany and Charlie, the Onion and the S.S. Drake; day end and save (Milestone 8). No unimplemented services or warnings in the log across these runs.
- The main menu's Side Stories and Mission screens open and navigate (D-pad); Options works from the pause menu.

**Broken: Mission and Side Stories don't start.** Choosing a mission type or a side story plays the decide sound, then the screen stops taking A, B and + (the D-pad still moves the cursor). What happens underneath:
- The game opens the system Controller Support applet (`0x0C`), asking for single-player mode (players 0 to 4, styles Pro/Handheld/dual Joy-Con, hold horizontal). Story mode never does this (it has its own "How many players?" screen).
- The runtime closes that applet at once. It used to answer with all zeros ("nobody confirmed"); it now answers 1 player on controller No.1 (`svc_core.c`). The game then re-fetches the controller style-change events and sets the Joy-Con hold type; those events are now signalled when handed out (`svc_hid.c`, like the console).
- Still stuck after that. Tried without success: answering 4 players, answering the handheld controller (`0x20`), a focus-changed applet message, docked mode, sound on, no vibration. The game code that handles the answer is `main`+`0xDA897C` / `0xDA8C1C` (success needs the answered player count to match what it asked for, and it compares the selected controller with the handheld ID). Test aids: `SWR_CTRL_APPLET=count,npad` overrides the answer; the log shows the request (`applet: controller in-data`).
- **Not tested yet:** Bingo Battle (same player selection, probably the same problem), Tropical Wilds and Distant Tundra (the area map's selection didn't move to them with the stick; they need a controller and a human eye), the final boss and the ending, a full playthrough from a new file.

**Next step:** fix the controller applet flow so Mission and Side Stories start (read how `main`+`0xDA8C1C` validates the answer); then a human playthrough with a controller.

## 2026-11-24: Mission and Side Stories fixed

- **Cause:** the runtime sent every button press to two controllers at once (No.1 and Handheld). The game follows "the last controller used", so each A on those screens switched the active controller, which resets the menu cursor and drops the press. The applet was a side effect, not the cause (details in `docs/research.md`, "Controllers").
- **Fix (`svc_hid.c`):** input goes to one npad: No.1 when the game takes a Pro Controller or dual Joy-Con, Handheld otherwise. The other npad stays connected but idle. Setting the same Joy-Con hold type again no longer signals the style-change events (only a real change does, like the console).
- **Checked:** Mission → Collect treasure → stage 1 (Tropical Forest) loads and plays; Side Stories → Olimar's Assignment Day 4 (Tundra) loads and plays; Bingo Battle opens and says it needs two controllers (correct for one controller); title and main menu navigation unchanged.
- The Controller Support applet answer is now exactly 0xC bytes (the SDK checks the size).
- Test aid: `trace <addr>` on the live-control file now also logs the caller's r4-r7, the first 16 bytes at r1 and a rough backtrace (code addresses on the guest stack).
- **Still not tested:** Bingo Battle itself (needs a second controller: Koppile only drives one today), Tropical Wilds and Distant Tundra, the final boss and the ending, a full playthrough from a new file.

## 2026-11-24: music cut off after a second (fixed)

- **Owner report:** at start the music plays for about a second, then stops. (Test runs use `SWR_MUTE=1`, so this wasn't heard before.)
- **Cause (`audio.c`):** voice entries that aren't in use still carry an id, usually 0, and the mixer reset "their" voice for each of them. That wiped the real voice 0's queue and consumed count every update. The title music streams 6 tracks on voices 0 to 5; the game only loads the next chunk once every track has used its last one, so it waited forever on voice 0 and the other tracks ran dry after their first ~1.5 s.
- **Fix:** an entry that isn't in use no longer touches a voice owned by an entry that is.
- **Checked with sound on:** title music still playing after 35 s (all 6 tracks past 96 chunks), and through the main menu into Mission.
- Test aid: `SWR_AUDIO_DIAG=1` logs, once a second, the loudest mixed and sent samples and the first 8 voices' state; a refused wave buffer is logged (first 24).

## 2026-11-24: second controller (Milestone 12 co-op, pulled forward for Bingo Battle)

**Changed**
- **Two players.** Player 1 (npad No1) is the keyboard, the mouse and the first SDL gamepad; player 2 (npad No2) is the second gamepad. A pad keeps its player until it's unplugged; a third pad is left alone (logged). `input_koppile.c` (`kin_poll2`), `backend_win32.c`, `svc_hid.c`.
- **One device, one npad** (the rule from 1c7b1dc): player 2 only ever gets the second pad's input, player 1 never does. An npad with no device reports nothing (not connected).
- **Controller changes only on plug and unplug:** No2 is attached when player 2's pad is plugged in and detached when it's removed, and an npad's style-set update event now fires only when its style really changes. Before this, every `SetSupportedNpadStyleSet` re-signalled No1. Handing the event out (`hid` 106) still signals it once, as before.
- **Controller Support applet** answers with the controllers connected (1 or 2), within the max the game asked for.
- **Test aids:** `SWR_FAKE_PAD2=1` connects an idle second controller on No2 (for two-player menus with one pad); `press2 <hex> <ms>` on the live-control file holds player 2's buttons; `SWR_INPUT_LOG` also logs player 2.

**Checked (one real gamepad on this PC, so the fake second controller)**
- Bingo Battle gets past "You need two controllers and two players": stage select shows both players' controllers, stage 1 loads in split screen.
- The players are independent: player 2's B (`press2`) whistled only on the right side (squad 5/5, player 1 still 0/5), then player 1's B only on the left.
- The real gamepad is player 1 when the fake second controller is on.
- Single player, no fake: Mission → stage 1 loads and plays.

**Not tested:** two real gamepads, and plugging or unplugging a pad while the game runs (needs the owner's hardware). Co-op Story and co-op Mission/Side Stories with two players.

## 2026-11-25 (overnight, unattended): "better than on Switch" pass

Owner's list, in order: 60 FPS, resolution and image quality, one settings file, movies. Screenshots (before/after) are in the git-ignored `build/shots/` (`fps60/`, `display/`, `movies/`).

**Test route fix first:** the live-control scripts started pressing before the title screen took input (they found the title music in the previous run's log). The boot script now deletes the log first; the title accepts L+R about 20 s after its music starts.

### 1. 60 FPS

- **Mission timer and day clock found and fixed for 60.** Both run in the GameTimerMgr singleton; its per-frame step is `1/(minutes*60*30)`, with the 30 as a `vmov.f32 #30.0` instruction immediate (details in `docs/research.md`, "Frame rate"). First fix: the two 60.0 literals the step multiplies with, patched to 120.0 (commit a5126e5). Measured at 60 FPS in Mission stage 1: 31 timer seconds in 31.2 real seconds (it ran 61 in 31 before).
- **Leader movement is already right at 60** (it uses the engine's frame-time constant, which the fps60 group halves): the same 1.5 s walk moved the view ~470 px at 30 and ~430 px at 60.
- **Pikmin ran about twice as fast at 60:** 0.8 s after a whistle they had reached the leader at 60; at 30 they were just setting off.
- **Recompiler change (note for the owner, as asked before changing SwitchRECOMP code):** immediates are baked into the generated C, so no data patch can reach the 322 `vmov.f32 #30.0` sites. `a32.py` now emits them as `swr_k30`, a float the code module exports (default 30.0, so nothing changes at 30 FPS); `patches/fps60.txt` sets it to 60 with a new `k30` line (`patch_koppile.c`). Files touched in the vendored tree: `a32.py` (the emitter), `switchrecomp.py` (the export in module.c; also builds our two new runtime files), `runtime/a32.h` (the extern). `SWR_K30=0` at generation time turns it off. The game's code DLL had to be recompiled for it.
- **Result with k30 (code DLL recompiled, 9.8 min):** at 60 the mission timer is right on its own (21 timer seconds in 21.0 real seconds), so the two literal patches were dropped again (k30 covers the timer and the day clock). **The Pikmin still run about twice as fast** (0.8 s after a whistle they had reached the leader). So their movement and AI count whole frames, not the 30.0 rate. That was my third approach on 60 FPS (frame constants, timer literals, all 30.0 immediates); per the owner's rule I stopped there. At 30 FPS the new DLL changes nothing: same timer speed (21 in 20.9 s), same Pikmin timing, Story area loads (screenshots `build/shots/fps60/k30*`).
- Untested at 60 with k30: whether any of the 322 sites is a 30 that isn't "per second" (an angle or a distance would now be doubled at 60). Nothing looked wrong in Mission stage 1, but 60 is experimental for that reason too.
- **Decision: the default stays `fps_mode=30`** (the owner asked for 60 as default). Reason: the game counts much of its logic per frame, with integer frame counts that can't be found by value searches or patched as data. Until every such system is found, 60 makes parts of the game run fast, which is worse than a steady 30. `fps_mode=60` stays as an experimental setting with an honest description in the ini. **Uncapped is not offered:** with per-frame logic, game speed would follow the frame rate.
- **Frame interpolation (the owner's fallback) isn't done.** The Vulkan renderer has no frame generation: its only extra is DLSS super-resolution, which is NVIDIA-only (this PC is AMD). The runtime's LSFG frame generation needs the owner's own Lossless.dll and only runs on the OpenGL renderer, which crashes on AMD. Writing a motion-vector frame warp into the upstream renderer is a big, risky change to do unattended, so it's left for a decision (see the summary at the top).

### 1b. 60 FPS, second pass (owner: keep digging)

- **Throw physics fixed for 60:** 22 of the 27 `1/30` literal-pool words are per-frame timesteps; patched to 1/60 in `patches/fps60.txt` (commit d50ccbf). Thrown Pikmin now fly at the right speed at 60 (screenshots `build/shots/fps60b/`: `th30a` at 30, `th60a` at 60 before, `le_th`/`lf_th2` at 60 after). The stage intro and the mission timer are unchanged. **(Wrong: see 2026-11-30.)**
- **Still running fast at 60:** the whistle (it ends in about half the time) and the Pikmin's reaction and run to the leader. They don't go through any of the 1/30 values, so they count frames in their own code. Next: find the whistle's update (its parameters are named, e.g. `mWhistleRadius`, `mWhistleCount`) and the Pikmin follow state (`PikminFSM`), one system at a time.
- One boot at 60 sat on a black screen (game running at ~32 FPS, no title); the retry booted normally. Not seen at 30. Worth watching.

### 2. Resolution and image quality

- **`resolution=native` (new default):** the game draws its 3D and its UI at the screen's (fullscreen) or the window's own height. On this 2560x1440 screen that's 2.00x the handheld 1280x720; a 1600x900 window gives 1.25x. Numbers still work (1, 1.5, 2, 3, 4; above native = supersampling).
- **UI and text stay sharp and in place at every scale:** the game renders its HUD into the same scaled targets, so the timer, counters and minimap come out at full resolution (`build/shots/display/res1_crop.png` vs `res2_crop.png`, `story_native.png`).
- **Window modes:** `fullscreen=1` is borderless fullscreen over the whole screen (that's what the runtime always did; there's no exclusive fullscreen), `fullscreen=0` a window of `window_width` x `window_height` (new). F11 / Alt+Enter still switch.
- **Anti-aliasing:** `anti_aliasing=fxaa` and `sharpening=0..100` use the Vulkan renderer's own present pass (it had them, the runtime just never turned them on). Default off: FXAA softens small text a little, and at native resolution the image is already clean.
- **Wider than 16:9: not done, noted for later.** The game renders a 16:9 frame and its HUD is laid out for 16:9; an ultrawide screen shows it pillarboxed. Widening needs the game's camera aspect and its layout anchors patched (the Fl4sh9174 mod pack does this for 1.1.1, so it's possible).
- Where the code is: `runtime/koppile_settings.c` (ours); `main.c` got three one-line hooks and new table text, `backend_win32.c` the window size and the native call.

### 3. One settings file

- Everything is in `Koppile.ini` next to the exe, with comments: `[Display]`, `[Graphics]` (resolution, anti_aliasing, sharpening), `[Performance]` (fps_mode), and now the controls: `[Keys]`, `[Mouse aim]`, `[Gamepad]` (they used to be in `bindings.ini`). Controls apply live when the file is saved. An existing `bindings.ini` is taken over once and renamed `bindings.ini.old`. The runtime's own mouse-as-stick options are gone from the file (Koppile's input module replaces them).
- Defaults: native resolution, borderless fullscreen, FXAA off, 30 FPS (see the 60 FPS decision above).

### 4. Movies (OpenH264)

- `python tools\fetch_openh264.py` downloads Cisco's prebuilt `openh264-2.4.1-win64.dll` (the version the runtime's headers are for) from `ciscobinary.openh264.org`, checks Cisco's published MD5 and a pinned SHA-256 (the DLL also carries a valid Cisco Authenticode signature), and puts it next to the exe. Git-ignored, never built from source, never committed.
- `runtime/oh264_koppile.c` (ours) forwards `WelsCreateDecoder`/`WelsDestroyDecoder` to the DLL at run time; nothing of OpenH264 is linked.
- Checked: the opening movie plays (718 of 720 decode jobs, 30 FPS, with subtitles; `build/shots/movies/mov1.png`). Without the DLL the log says so once and the movie is skipped (+ skips it, the game carries on; `nomov2.png`).
- README credit added: "OpenH264 Video Codec provided by Cisco Systems, Inc."
