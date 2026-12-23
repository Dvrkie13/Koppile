# Own engine: progress log

The plan is `docs/settings/KOPPILE_OWN_ENGINE_PLAN.md`; how the engine is built is `docs/ENGINE_ARCH.md`. Newest
entries at the bottom of each milestone. Numbers are from the player's 1.1.3 exefs (main build ID d467f5ad…).

**Settings pass (2026-12-22, evening):** **the Borderless crash fixed** (switching window mode or F11: the
true-frames waiter was inside `vkWaitForPresent2KHR` on the swapchain `vkCreateSwapchainKHR` was retiring; the lock
now covers the create; 4 presses crashed it, 3 x 30 after don't). **Upscaling** (Graphics: Bilinear / Bicubic /
FSR 1, live) when the game's image is drawn larger: bicubic Catmull-Rom, FSR 1 EASU + RCAS from AMD's algorithm (MIT,
THIRD_PARTY.md); anisotropic filtering was already there (Texture filtering, 2x-16x, at the next start: log line
checked). **Settings audit** with the new `KOPPILE_TEST_SET` hook (a change as an F1 click makes it): Mission 1, 184
live changes over every live row, twice, no crash / device lost, clock 1.000, 98 screenshots (sizes follow the window
and mode; brightness, timer, squad count, enemy size, render-scale detail, upscaling visibly change). Start-time rows
each started once: smoothing on, legacy 120, AF 16x, texture packs, monitor 2, German (title "Drücke L+R"), Xbox
prompts and the controller scheme start without errors (prompts not seen: the title has none of the picture-font
glyphs). **The launcher's Settings page** wrote the classic build's keys, which the new engine ignores; it now shows
the engine's own rows (shot and ini checked in its test mode). README: smoothing is off by default on the new engine.
20 of 20 boots (`boots_rel2`). FSR 1 at 180 with smoothing measured against bilinear: no cost of its own, but it
showed the pacer (bilinear did the same) holding 5 in-betweens at 3-3.8x with the cassette off: fixed (ERRORS.md, `Fixed`).
Open: a rare guest crash loading Mission 1 (1 in ~121 runs, ERRORS.md).
**Release check (2026-12-22):** the windowed device lost is the cassette's: the planned wait between plays still lost
1 of 24 (the hang inside a play with none other in flight; reverted), the cassette off 0 of 24. **The cassette is off by
default for the release** (`KOPPILE_INTERP_CASSETTE=1` turns it on), so 180 with smoothing is back to ~111 and steps down
to 90 (60 / 120 / 144 unaffected). On this build: 20 of 20 sandboxed boots (`boots.ps1 -Tag rel`, sandbox `boots_rel`); validation layer
(`VK_KHRONOS_VALIDATION_LOG_FILENAME`, the layer's own file: stdout loses a short report when a run is killed): title 0,
Mission 1 0, Story only the known depth-only warning (10 times). Scripted Mission / Story runs need the window focused
(unfocused, the game ignores the script's presses even with `KOPPILE_NO_FOCUS_PAUSE=1`). README: the launcher's own-engine renderer, the Releases link. `main` merged
(`-s ours`: its Launcher v2 is superseded by 14b8f48) and pushed to GitHub (private).
**Next run: start with** what in the recorded cassette hangs the GPU (the breadcrumbs: the hang starts at a play
that opens its command buffer), then turn the cassette back on for 180.
**Twenty-fourth run (2026-12-17):** Start state: tree clean (only the owner's untracked prompt / tool files), exe =
HEAD's engine code. The prompt's A description (111 a second, no command reuse) predated the cassette, so A went to the
pacer's decisions. **A: 180 with smoothing now holds in exclusive / borderless** (8 of 8 runs since the load rule at
177.6-179.2 a second, clock 1.000, F7 = `[true]`, a 24-image dump with no ghosting; p99 under 1.5x in every window in
4 of 8, the rest with one 1.6-2x window): the game's own hitches aren't judged, a borderline window needs a second, a
load resets the ladder and settles 2 windows, the clock guard averages ~100 frames. Full table re-run: nothing that
passed fails, borderless 180 now passes (see "True frames, twenty-fourth run" before "M7 prep"). B: **Aspect Ultrawide
un-greyed** (sead's projection rebuild wrapped, the image stretched; proven in a 21:9 window; limits in ERRORS.md).
Faster plucking not tried (no time box left after the device lost; plan below). C: **the windowed device lost
located**: GPU breadcrumbs (VK_AMD_buffer_marker) show the hang inside a cassette play, 3 of 3 (details and next test
in ERRORS.md); rate 1 in 8 windowed title runs, hashing ruled out. 20 of 20 sandboxed boots on a filled sandbox
(`boots.ps1 -Tag n24` + `n24r`; the first 3 on an empty sandbox waited at the first-boot save prompt, as expected).
Validation layer with smoothing at 180 (`val24.ps1`): title 0 messages, Mission 1 0, Story only the known depth-only
warning (10 times).
**Next run: start with** the device lost: in `cassette_play`, wait for the previous play's submission before the next
play's patch copy (`submission_done(g_cas.subno)`), then `build/tmp/tf/dl.ps1 -Tag x -Count 24` (windowed title, 90 s
each; ~3 losts expected before the fix); if that cures it, find the cheaper real fix (the barrier between plays in
different command buffers). Then Faster plucking: no save has sprouts; a new game starts in Charlie's tundra and the
first pluck is the next captain's tutorial (the Onion plants a seed), so a screenshot-driven new-game route
(`build/tmp/tsrun.ps1`'s `ach_new` sandbox) past Charlie's section is the most direct way to a sprout.
**Twenty-third run (2026-12-17):** Start state: HEAD had the twenty-second run's 180 work and Text speed, but that
run ended before writing up its 180 work and table (only `docs/ERRORS.md` was changed, uncommitted): written up from
its commit and logs ("True frames, twenty-second run" before "M7 prep") and committed with ERRORS.md. Its table had **two
rows die with `vkQueueSubmit: -4` (device lost)**, xm_i60m1 and xm_i120s, a few seconds into Mission 1 with 1-3
in-betweens (a GPU hang: the game clock stalls first). Not repeated in 4 re-runs, so a device lost now logs the
driver's fault report (VK_EXT_device_fault: kind, address, vendor records; on for this AMD driver). A: not re-run
(only the fault logging and an off-by-default research scan changed the drawing code). B: **Faster plucking** stays
Coming soon (the Side Story start has no sprouts; the sprout's AI action and who makes it are under "Blocked").
**Ultrawide** got far: the GPU's 3D projection is sead's cached `PerspectiveProjection` matrix, and writing a wider
m00 into the cache widens the 3D picture and pulls the HUD to the centre (shown on screen); the rebuild main+0x10E6E3C
reads the aspect at +0xAC (under "Blocked", with the plan). C: 20 of 20 sandboxed boots good (`boots.ps1 -Count 20
-Tag n23`, sandbox `build/sandbox/boots_n23`); validation layer, smoothing at 180: title 0, Mission 1 0, Story only
the known depth-only warning (`val4.txt`).
**Next run: start with** Ultrawide: the `dispatch_override` wrapper on main+0x10E6E3C (steps under "Blocked"), then
the wider render targets / present (non-uniform render scale). If a device lost shows up in any run, read its `[gfx]
device lost` lines first. Faster plucking needs a save with sprouts (or the planting path under "Blocked").
**Twenty-first run (2026-12-17):** Start state: tree clean (only the owner's untracked prompt / tool files), exe = HEAD.
A (4-hour box, used): **the cassette** (each frame's first in-between recorded once into a secondary command buffer,
the others replayed with only the blended uniforms copied in: render-thread time per in-between 4.3 -> 1.3 ms) and a
backoff that also asks the screen. **180 with smoothing in exclusive / borderless fullscreen: 179 a second, screen p99
1.17-1.27x, clock 1.000, F7 = `[true]`, no ghosting in a 24-image dump**, but not every run holds it (3 of 7; the rest
back off to 90 after one uneven window); windowed stays compositor-bound. Nothing that passed before fails (full table
in "True frames, twenty-first run" before "M7 prep"). The known risk was real (texture-pool slots rewritten during a
replay at loads): replays now hold the pool lock. One device lost (m_i60m1, once in 6 runs, in ERRORS.md). B: Draw
distance closed as "no such distance" (under "Blocked"). C: validation layer re-run with smoothing at 180 (the
drawing code changed): title 0 messages, Mission 1 0 (the cassette ran at 111-141 in-betweens a second in two
windows), Story only the known depth-only warning; 20 of 20 sandboxed boots good (`boots.ps1 -Count 20 -Tag n21`,
sandbox `build/sandbox/boots_n21`). Text speed, Faster plucking and Ultrawide not started tonight.
**Next run: start with** Text speed (`KOPPILE_WATCH` on the letter's animation frame, steps under "Blocked"), then
Faster plucking (make a save with sprouts), Ultrawide (the GPU's projection uniform). For 180 later: record the
cassette while the frame's own lists are walked (one pass, not two) so slot 0 / 1 stop being late; watch for the
device lost in ERRORS.md. Build with `python -I engine/build.py --gamecode`.
**Twentieth run (2026-12-17):** Start state: tree clean, exe built from HEAD's code (the prompt's `gameopts.c` change
didn't exist, fourth night). A: not re-run; the eighteenth run's matrix is still this engine's (only the suit colours
in `gameopts.c` changed since). The one failure left, 180 with smoothing, needs the replay re-architecture written
there (the sampled profile's top address is 6%: nothing small to trim), so the night went to C instead of a fourth
measurement. C: **Text speed** got a third box with a new research aid, a write breakpoint (`KOPPILE_WATCH`, see "Write
breakpoint" before "M7 prep"); it stays Coming soon (under "Blocked": the nineteenth run's "letter objects" were an
effect pool, the letters are pooled panes animated by the layout, and their start is still not found). Faster plucking
not tried (no save with sprouts). B: 20 of 20 sandboxed boots good (`boots.ps1 -Count 20 -Tag n20`); no new errors.
Ultrawide got 35 minutes: the camera object the fifteenth run wrote is never written or read again (under "Blocked").
**Next run: start with** Ultrawide from the GPU side: the guest address of the 3D pass's projection uniform, then
`KOPPILE_WATCH` on it (steps under "Blocked"). Then Faster plucking (a save with sprouts, made by hand once), Draw
distance. `watch.c` now also logs a failed VirtualProtect.
**Nineteenth run (2026-12-17):** Start state: tree clean, exe = HEAD (the prompt's `gameopts.c` change didn't exist,
third night running). A: not re-run (no engine change since the eighteenth run's matrix, validation runs and boots);
180 with smoothing needs the replay re-architecture written there (record each list's Vulkan commands once, re-bind
blended uniforms by dynamic offset): the profile has no single hotspot. C: **Olimar / Louie in Captain suit colors
done** (suit textures hashed from the romfs, proven on screen in Olimar's Assignment; see its entry before "M7 prep");
**Text speed** got its second 2-hour box and stays Coming soon (under "Blocked"). B: one menu glitch fixed (a swatch's
first step looked like no change), 20 of 20 sandboxed boots good (`boots.ps1 -Count 20 -Tag n19`).
**Next run: start with** Faster plucking: the day-35 save copy (`build/sandbox/tf_story_base`) has Side Stories
unlocked and `KOPPILE_INPUT=50:l+r;56:down;58:a;64:a;68:a;72:a;76:a;80:a;84:a;88:a` puts Olimar on the ground in
Olimar's Assignment at ~present 4400, next to an Onion (a route with Pikmin to pluck may start there; the wrapper is
in "Blocked"). Then Text speed's write breakpoint, Draw distance, Ultrawide (both under "Blocked" / earlier notes).
Build with `python -I engine/build.py --gamecode` (without it the exe has no game code).
**Eighteenth run (2026-12-17):** A only (C not started: A took the night's time box). Start state: tree clean, exe =
HEAD (the prompt's gameopts.c change didn't exist). Found why 180 with smoothing slowed the game: its fence after each
present waited for all 5 in-betweens (7.2 s of every 10 s). Now replays run from a copy of the frame's commands (a
tape) and the present counts as done before them: the game's clock stays 1.000 with 5 in-betweens, Mission 1 at 180 up
from 71 to 111 distinct a second (windows of 135-168), still not even enough to pass; the backoff now falls to 90, not
60. See "True frames, eighteenth run" before "M7 prep".
**Next run: start with** C as asked (Text speed, Faster plucking: next steps under "Blocked"; Draw distance, Ultrawide,
Olimar / Louie suits; 2 hours each). For 180 after that: fewer Vulkan calls per replayed draw (`KOPPILE_SAMPLE` shows
where the time goes).
**Seventeenth run (2026-12-17):** A and B worked; C not started. Start state: tree clean (the Text speed scan was
saved last night). A (see "True frames, continued" before "M7 prep", table there): the budget now steps between usable
counts with hysteresis; the game's own image no longer waits on the GPU behind the next frame's lists (`render_flush`:
exclusive fullscreen 90 a second p99 1.23x, 60 Hz monitor exclusive now passes at 60.0 / 1.33x); a guard keeps the game
clock at 1.000 (5 in-betweens at 180 had taken it to 0.90). 180 with smoothing still doesn't pass: Mission 1 holds 90
even with stretches of 180 (71-104 a second). The cause is the render thread's replay cost; windowed misses are the
desktop compositor's (per-image trace, `KOPPILE_TRUE_TRACE`). B: the cube-view validation error fixed (title / Mission 1
/ Story re-run under the layer: only the known depth-only warning left), 20 of 20 boots good (sandboxed).
**Next run: start with** C as asked (Text speed, Faster plucking: next steps under "Blocked"; Draw distance, Ultrawide,
Olimar / Louie suits; Big head mode is already done, twelfth run), 2 hours each at most. For 180 later: cheaper replays
(record each list's Vulkan commands once, re-play with the blended uniforms).
**Sixteenth run (2026-12-17):** goals A and B done as far as they go tonight; C (the Coming soon rows) not started. Start
state: the uncommitted `gameopts.c` change was the Text speed research scan (`KOPPILE_TYPESCAN`, half done): saved as
`build/tmp/research/typescan_gameopts.diff` and the file restored. A: the F7 counter now counts true frames (distinct
images the screen showed, from VK_KHR_present_id2 + present_wait2, proven by picture hashes; see "True frames" before
"M7 prep", with the 21-run table). Passes: 30 and Legacy 60 at the title and Mission 1, and 60 with smoothing in exclusive
fullscreen on the 60 Hz monitor. Fails, with causes found: 180 with smoothing (60-90 a second: the backoff judges on
hand-off gaps, the budget flips 4 / 5), windowed 60 on the 60 Hz monitor (the compositor drops 1 in 7), and 120 / 144
(they can't be even on a 180 Hz screen). B: `docs/ERRORS.md` started; fixed: an empty save read as the demo's (transfer
prompt), the F7 target following the backoff, two validation-layer problems (barriers inside a render pass, point size);
20 of 20 boots good.
**Next run: start with** 180 smoothing on Mission 1, the steps in "True frames" (budget steps between usable counts
5 / 2 / 1 with hysteresis, then the backoff on the screen's numbers: `build/tmp/research/pacing_truejudge_ladder.diff`),
measured with `build/tmp/tf/tf.ps1 -Name x -Ini i180.ini -Route mission` (local scripts: `matrix.ps1` + `table.py` for the
table). Then C as asked: Text speed, Faster plucking (their next steps under "Blocked"), Big head mode, Draw distance,
Ultrawide, Olimar / Louie suits, 2 hours each at most.
**Fifteenth run (2026-12-16):** Ultrawide probed (stays Coming soon, now under "Blocked" with the cameras found: the
game rebuilds their aspect every frame from an upstream value, so writing it does nothing). KoppileSetup.exe clean
install done (see "M7 prep: KoppileSetup.exe on a clean folder": package's own toolchain, 30 minutes, both engines
start, the Pikmin limit's new sites made). M7 step 1 done: the launcher plays the new engine by default, Legacy
(classic) on request (see "M7: switch over"). The clean install stays at `build\clean_install` (9.8 GB, git-ignored;
delete it if D: needs room).
**Next run: start with** what's left, smallest first: rebuild the package (`tools/make_package.py`) so the setup
carries the new launcher; Play from the launcher in test mode on the clean install (Engine New, the game starts with
`--game`); then Ultrawide's next step (find the code that stores the cameras' aspect, see "Blocked"), or Text speed /
Faster plucking (their next steps are under "Blocked"). M7's second step (deleting SwitchRECOMP / snxvk, relicensing)
is for the owner to start: tonight's rules keep the classic build buildable.
**Fourteenth run (2026-12-16):** Pikmin limit un-greyed, 100 to 200 (see "Pikmin limit (fourteenth run)" before
"M7 prep"): the Onion menu's cap is a constant in its code (now patchable), and four 105-sized pools are raised (one
needed a new hook site); 250 crashed in the physics contact lists, so the slider stops at 200. Coming soon now: Text
speed, Faster plucking (both Blocked, next steps written there), Draw distance (no cull / LOD distance found),
Ultrawide (projection + HUD), Olimar / Louie suits; Extras' three cards on purpose.
**Next run: start with** the KoppileSetup.exe clean install and M7 (the earlier plan). The player's gamebuild must
regenerate the game code for the Pikmin limit (new constant and hook sites; gen.py does it from `patches/`): check
the install's log shows `10 Onion menu constants` and the free-list line with a limit above 100.
**Thirteenth run (2026-12-16):** no row un-greyed. Pikmin limit taken to its 2-hour box and put under "Blocked": the
game's own caps (`mMaxPikminNum*`, found in memory by name) raised to 150 with 155 slots, and the Onion menu still
stops at 100, so the menu's cap is another value. Built for it: a closed-loop route that opens the Onion menu every
time (`build/tmp/onion.ps1` + `research/isonion.py`, local). Fixed: the F1 menu reopens on the row last used, and F3
works with the menu open (the last run's change, tested and committed). Tested: overlay in screenshots at 120, mouse
on the suit swatches (see "Settings test, thirteenth run" before "M7 prep").
**Next run: start with** the KoppileSetup.exe clean install and M7 (the earlier plan): every row left is either
Blocked (Text speed, Faster plucking, Pikmin limit: each has its next step written there) or needs work the game
doesn't offer (Draw distance: no cull / LOD distance found; Ultrawide: projection + HUD; Olimar / Louie suits). If a
run wants one more try at the limit: the Onion menu's own compare (watch the Field number's int while stick-down is
held with `onion.ps1`, find the code that stops it at 100).
**Eleventh run (2026-12-16):** Captain suit colors, Pikmin color shuffle and Rainbow leaves un-greyed (texture
recolours at first draw; see "Silly colours" just before "M7 prep"); Olimar / Louie suits and rock / winged /
purple / white Pikmin colours not found, so not offered. Settings test continued (see "Settings test, continued"):
fixed button rows not working from keys / pads, Escape on a remap page closing the menu, window-mode switches
repeating, and the test pad's presses counting as held. Ultrawide probed (16/9 floats are particle records only).
Coming soon now: Draw distance, Text speed (Blocked), Pikmin limit, Faster plucking, Big head mode, Aspect
Ultrawide, Olimar / Louie in the suit row; Extras' three cards on purpose.
**Next run: start with** Faster plucking (sixth-run leads) or Big head mode: the draw trace now names each texture a
draw samples (`KOPPILE_VK_TRACE=<present>`, `tex stage s unit i: ... hash`), which tells the captains' and Pikmin's
draws apart quickly; a head joint might show up as a separate draw or a skinning matrix. If both stay stuck for the
2-hour box, do the KoppileSetup.exe clean install and M7. Remaining step 3 items: Mission stage 1 with cheats +
sizes, mouse clicks on the suit swatches, overlay + screenshots at 120.
**Tenth run (2026-12-16):** no Coming soon row un-greyed (Faster plucking / Big heads / Draw distance / Ultrawide /
colour rows stayed stuck on game research; this run did step 3 instead). Settings test and two fixes, see "Settings
test, and a shared-ini fix" (just before "M7 prep"): Shadow quality now stores 1 / 2 (it wrote `high`, which turned
the classic build's shadows off), and Texture filtering no longer speckles decals and light discs (anisotropy raised
only for uploaded 2D textures with mips). The title blur flicker and the Onion "patch" from "Visual check" no longer
show / match the classic build. **Next run: start with** the rest of step 3: the Story area (day-35 sandbox copy)
with cheats + sizes, Remap pages and Reset to defaults driven by keys, the test pad through the menu
(`KOPPILE_TEST_PAD_PRESS`: Start+Back opens it), drop-down rows (Space opens them; Right doesn't change them), window
modes switched back and forth, render scale + smoothing at 120. Then the KoppileSetup.exe clean install and M7.
Menu driving: `build/tmp/menutest.ps1 -Steps "45:F1;47:Right;..."` with `KOPPILE_INI` on a scratch copy; check
`[menu] key=value` lines in the log.
**Ninth run (2026-12-15):** no row un-greyed. Text speed is now under "Blocked" (the dialogue boxes are
MsgWindow_00's `Pa_Message_00 / 01`; no letter count in the box, its tag processor or anything they point to). The
colour rows were looked at with uniform traces (`KOPPILE_VK_TRACE=<present>` + `KOPPILE_VK_TRACE_UBO=64`, parsed by
`build/tmp/research/ubodraws.py`, local; day-35 area at present 4400, Mission stage 1 at 4000):
   - The captains' lit draws (vs_817e5100 with fs_82c89400 / 82c8d100 / 82ccee00; shader names are guest addresses
     and stay the same between runs) carry **no per-captain colour** in any uniform: the suits come from each
     captain's own textures. Captain suit colours therefore means recolouring those textures (texpack.c already
     hashes and replaces textures: a per-captain hash list plus a hue shift limited to the suit's pixels), not a
     uniform.
   - Each captain also has a flat-colour pass (vs_2ba04f00 / fs_4b765b00, output = fragment uniform slot 0, 7-8
     meshes each, depth test on, no write): Alph (0, 0.355, 0.386), Brittany (0.593, 0.069, 0.187), Charlie (0.277,
     0.494, -0.009), alpha 0.239. That is the see-through silhouette, not the suit.
   - Pikmin (Mission stage 1, red only on screen): the lit draws (vs_5c1cfd00 / fs_82ca6f00, 33 draws, and
     vs_5c1c7d00 / fs_82c79200, 20) have no red-ish uniform either, so the fifth run's "tinted by material values"
     guess looks wrong: Pikmin colour shuffle / rainbow leaves are texture work too (needs a route with two Pikmin
     types out to compare their textures).
   - A draw's mesh is matched across passes by its position buffer (`attr 0 ... buffer <addr>`).
**Next run: start with** Faster plucking (sixth-run leads), Big head mode, Draw distance, Ultrawide, then the colour
rows as texture work (above); then step 3's full settings test (the most useful thing left if the rows stay hard).
**Eighth run (2026-12-15):** Skip seen cutscenes done (see its entry at the end of "Coming soon rows wired"):
Deluxe lets every cutscene be skipped, so Koppile keeps its own list of played ones and presses the game's skip for
those. Text speed looked at, not done: no named value, no romfs parameter (lyt_text_anim.szs is the banner texts);
the message window strings (`MsgWindow_00` main+0x147644B) only lead to name getters. Found with a temporary trace
in gameopts.c's Pane::Draw wrapper (taken back out): the dialogue is MsgWindow_00.bflyt's part `Pa_Message_00`
(part layout PaTextType_14), its TextBox `T_TextType_00` (class vtable main+0x170A290); on the new-game route "Ugh..."
types one letter a game frame (a heap near the box makes one allocation a frame, 6 for its 6 letters: the sead heap
vtable main+0x17445E0, +0x4C / +0x84, is bookkeeping, not the timer), then waits 90 frames before "What happened?".
The 20 other `T_TextType_00` panes drawn with it have ui2d's own pane vtable (main+0x1740434, loaded only near
Pane::Draw), so they aren't letter objects. Next: find the code that adds the letter (the caller of that per-frame
allocation: log lr in a heap-alloc wrapper while the box types, or xref the TextBox vtable slot main+0x175B5CC) and
its letters-a-frame / wait values; Slow / Fast then scale those.
**Seventh run (2026-12-15):** only the Pikmin limit tried; it stays Coming soon (slots raised to 155 and the game
ran, but the field cap wasn't found and more than 100 out wasn't seen: see "Pikmin limit: still Coming soon" at the
end of "Coming soon rows wired"). Nothing else changed. The overnight prompt still arrived cut at `...make every Coming`
(the quoting issue below); this run read the whole of `tools/overnight_prompt.md` itself.
**Sixth run (2026-12-15):** Squeaky voices and Subtitles done (see their entries at the end of "Coming soon rows
wired"). Still Coming soon: Text speed, Pikmin limit, Faster plucking, Captain suit colours,
Pikmin colour shuffle, Rainbow leaves, Big head mode, Draw distance, Aspect Ultrawide. Sixth-run leads:
   - Faster plucking: `DoNuku` (main+0x14257D5) is the name getter (slot +0x1C) of a Pikmin AI action class, vtable
     main+0x16EAF54 (slot +0x4C main+0xC3CD04 reads its actor at +0x5C); `NukuAI` / `PluckAI` getters sit at
     main+0xC33DFC / 0xC350A8 (vtables hold them at main+0x16E4860 / 0x16E6F94). Next: the captain's pluck state and
     its animation rate. Testing needs sprouts: the new-game route below reaches area C's first sprouts.
   - New-game route (input `build/tmp/sub_input.txt`, sandbox copy of `build/sandbox/ach_new`): title, opening movie
     (captions at presents ~2500-3100), "Exploration Day 1", the first dialogue, area C; it then stops on the Hints
     window (A doesn't close it: add the close button to the script to go further).
   - Audio: `build/tmp/research/bfsar.py` names every sound, bank, wave archive and wave (CarrotAudio.bfsar +
     group files); audio.c can pitch voices by wave range (`audio_squeaky`). Wave buffers can be logged by address.
   - Layouts: `build/tmp/research/allpanes.py <names>` lists each pane's layout and parent in romfs lyt/: check it
     before hiding a pane by name (generic names repeat).
   - Test runs move screenshots out of `captures/`: move only the run's own (by time), older shots belong there.
**Next run: start with** tools/overnight_prompt.md's Coming soon list, from where "Coming soon rows wired
(2026-12-15)" (end of M6) stopped. Done there: Anti-aliasing, Open save manager, Remap buttons, Texture packs, Button
prompts, Giant fruit, (third run) Unlock all areas / missions (missions proven in the game's menu; Story areas
opening on a closed file not seen), (fourth run) Show timer / radar / squad count, and (fifth run, 2026-12-15) Bloom,
Render scale and Shadow quality (see their entries; render scale is live from the menu and holds 30 at 4x here).
Fifth-run leads:
   - agl parameters are live objects (vtable, crc32 name hash, next, value): `KOPPILE_GAMEOPTS_HASH=<hex>` finds them
     and `build/tmp/research/aamp.py <szs> <file>` names an AAMP file's hashes. Bloom used it; depth of field
     (dof_default.bagldof) and the multifilters (*.baglmf) can be reached the same way.
   - Draw distance: no single far value found. Fog per light set is text (romfs aglparam.szs
     default_game_light_setting*.txt FogParam mStartDist / mEndDist, also per map in CMCmn/map/<map>_text.szs
     game_light_setting_00.txt); map pieces cull by spheres (cull_info_*.txt: name, x, y, radius). Pushing fog out is
     not draw distance; leave the row Coming soon unless a cull or LOD distance turns up.
   - Colour rows (suit colours, colour shuffle, rainbow leaves): a Mission 1 texture dump (`[Graphics]
     texture_dump=1`, 573 textures) holds no per-type Pikmin colours: the 3D Pikmin are tinted by material values, so
     these rows need the material's constant buffer (find a Pikmin draw's uniform that differs red vs yellow with
     `KOPPILE_VK_TRACE_UBO`), not a texture swap. The coloured Pikmin in the dump are 2D icons.
   - Ultrawide: render scale's machinery can make wider targets, but the game's projection (camera aspect) and the
     ui2d layout's 1280x720 space would both have to follow; not started. **For the owner:** `tools/overnight.ps1` passes the prompt to `claude -p`
unquoted, so Windows PowerShell 5.1 cuts it at the first `"` (runs only saw `...make every Coming`); passing it
through a file or with `$prompt -replace '"', '\"'` would fix it (not changed here: tools/ is the owner's). Next, in this order:
1. Text speed, Pikmin limit, Faster plucking (HUD rows done 2026-12-15, fourth run: see their entry). Leads from that
   run (`KOPPILE_GAMEOPTS_NAMES=1` in the Story area: 5,596 values noted, none for these or for bloom):
   - Plucking: strings `PluckAI` (main+0x14629DA), `NukuAI` (0x1447E81), `DoNuku` (0x14257D5): xref.py them to the
     captain's pluck state, then its animation rate or wait frames.
   - Text speed: `MsgWindow_00` (0x147644B), `MsgWindow_00_Message00_TextType00` (0x14286AC): xref to the message
     window class and its per-frame letter count.
   - Bloom: programs `bloom_reduce` / `bloom_gaussian` / `bloom_compose` (0x143AB74 / 0x14603DA / 0x146DADC) and
     romfs `CMCmn/system/aglparam.szs` blm_default.baglblm (AAMP, hashed names): xref to the bloom pass and its
     enable flag; vk.c names shaders only by guest code address, so the pass has to be found from the game's side.
   - HUD panes by name (ui2d Pane: name +0x88, parent +0x0C, flags +0x40; Pane::Draw main+0xFDC708 wrapped in
     gameopts.c) may also serve other 2D rows.
   Tools that help: `KOPPILE_GAMEOPTS_CLASSES=1` (owner classes of every other mover), `KOPPILE_GAMEOPTS_NAMES=1`
   (named values), texture dumps (`[Graphics] texture_dump=1`, `KOPPILE_TEX_RAW=1` for the raw bytes), the vtable
   sibling trick (compare first 120 entries in `build/dump/exefs/main` with engine/tools/nso.py; how fruit was found).
2. The rest of Silly (suit colours, colour shuffle, rainbow leaves, big heads, squeaky voices) and Bloom / Shadows /
   Draw distance / Render scale in the NVN translation; Aspect Ultrawide.
Research scratch (local, never commit): `build/tmp/research/` (szs.py reads SZS / SARC, sheet.py decodes the picture
font sheets, fonthash.py reproduces texture hashes from files; strs.py / xref.py / callers.py / imm.py / movw.py
find field names, string users, callers and offset users in main).
After the whole list (and step 3's testing): a full KoppileSetup.exe install on a clean folder (the owner: Build,
then Settings > Engine > New (preview), then Play), then M7 itself. Recomp Achievements are in (2026-12-14, see "Recomp Achievements" at the
end; docs/achievements/). M7 prep is done (2026-12-14): Build makes koppile_engine.exe on the player's
PC and the launcher has the choice (see "M7 prep: the engine built on the player's PC" at the end). The pink frames are closed: our dump reader rotated the colours, the game's
images never were (see "Pink frames: the dump reader, not the engine" at the end of M6). The title logo no longer
scrambles in interpolated images (see "Title logo scrambled in the in-betweens" at the end of M6). Done on
2026-12-09 (fourth run): M5 item d, the F1 menu's CRT open / close animation, tab icons, the accent colour picker,
Motion smoothing / legacy frame rate rows and the Extras tab (see "F1 menu: CRT animation, icons, accent picker,
Extras" at the end of M5). Done on 2026-12-09 (third run): the ghosting check with the camera
turning (`rstick=` in the input script), which found and fixed two things that turned interpolation off while turning;
and the game thread's `rec` (records packed per page): see the last two entries. M6's checklist now has 95%+ matched,
clock 1.000, even pacing and no ghosting all measured (Story area and Mission stage 1, simulated 60/120/144; real
120/144 Hz screens still need the owner). Done on 2026-12-09: Mission stage 1 interpolated, and 144 / 180 Hz paced evenly (see "Mission stage 1,
and displays that aren't a whole multiple of 30"). Render-thread budget and
interpolation pacing are done: see "Render-thread budget, and interpolation at 120" at the end (2026-12-09).
Done in M5: the engine plays from the old build's game folder (`--game`, its ini and save) and the launcher can start it (`KOPPILE_ENGINE`). Done in M5: the F7 overlay, the F1 menu in the settings.html look with Display and Controls tabs, gamepad navigation, the game paused while it is open (see the M5 entries at the end). Test-pad presses are seconds since the window opened; menu navigation's starting row varies between runs (check
the log, not the expected row). Done in M4: audio, movies, keyboard,
pads, Koppile.ini remapping, mouse aim, saves both ways, vibration. M4's "30-minute session feels the same" needs the owner (sound, pad
and mouse feel), so it is listed for them, not blocking. Movies play (see
"Movies played" at the end: the stage page preview in correct colour; a 3D-LUT render-target bug fixed on the way). Audio output is done (see "M4: Audio output" at
the end: proven by a WAV dump and the game's Aux counters; how it sounds needs the owner's ears). M3 is closed: see
"M3 close-out". The two intermittent boot hangs are fixed (see "Boot hangs fixed" at the end). How to
run things:
- Build: `python engine/build.py --gamecode` (without `--gamecode` the exe has no game code).
- Runs: `build/tmp/run.ps1 -Name x -Seconds 160 -Env 'A=1|B=2'` with `KOPPILE_INPUT` set first. Mission stage 1:
  `50:l+r;56:l+r;62:down;64:left;66:a;70:a;80:a;95:a;105:a` (stage at ~present 3500). Story: see M3 step 5.
- The input script is wall-clock: check a run reached the stage (draw counts, a dump) before reading results.
- Many boots: `build/tmp/boots.ps1 -Count 50 -Parallel 5 -Seconds 40 -Tag x -Env 'KOPPILE_HEADLESS=0'` (good = some
  present drew >= 500 draws, i.e. the title came up). `KOPPILE_THREAD_DUMP=30[,34...]` logs every guest thread (SVC,
  wait object and its word, registers, frame chain) at those seconds: the aid for any future hang.

## M0: skeleton, build, differential test harness

- `engine/` tree with its own CMake + Ninja build through `engine/build.py` (llvm-mingw clang; the engine needs
  clang for `musttail`). `python engine/build.py` builds `build/engine/koppile_engine.exe`, which reserves the guest's
  4 GiB and reports no modules (no game code linked).
- `engine/tools/nso.py` reads all four modules: `.ARM.exidx` function starts main 55,158, sdk 17,159, subsdk0 7,584,
  rtld 22 (the same as `docs/research.md`).
- Differential test against Unicorn 2.1.4 (`engine/tests/difftest.py`): the game's 1,032,692 distinct instruction words
  are sorted into classes by the lifter; per class, up to 2,500 encodings (game words plus random variants, each
  checked to be valid in Unicorn) each run from random states with pseudo-random memory, in Unicorn and as lifted C,
  and every register, flag, FPSCR bit (except the cumulative exception flags), D register and changed memory byte is
  compared. Instruction forms the lifter handles but the game never uses (parallel add/subtract, SEL, SMLAD, USAD8,
  NEON long and pairwise forms, VCVT fixed point and half precision, ...) are seeded from the Arm ARM so they are tested
  too.
- What the test found and fixed in the lifter: UNPREDICTABLE encodings with pc (halfword multiplies, MLA/MLS ra=15,
  long multiplies, CRC32, QADD, MRS/CLZ, PKH, SMMLS, BFI, SEL, USAD8) are now refused instead of guessed; NEON
  load/store with bit 20 set and VTRN/VUZP/VZIP with d == m refused; VSHLL size 64; VCVT to fixed point now
  sign-extends a signed 16-bit result and extends the double form to 64 bits; NEON f16 conversions use the FPSCR's AHP
  bit (the "standard FPSCR" keeps it); VCVT f64 -> f32 flushes to zero on the value before rounding, as Arm does.
- Smoke run (`--per-class 200 --words 60`): 22,636 samples compared, 0 mismatches.
- Full run (`--per-class 10000 --words 2500`, December): 238,419 encodings, 1,351,398 samples compared, 1,351,187
  equal, 211 mismatches, 67,187 skipped (Unicorn could not run them: memory past 4 GiB or unmapped). The mismatches
  were all forms the Arm manual makes UNDEFINED or UNPREDICTABLE, or edge cases the game cannot reach:
  - 207: VLD1 to all lanes from d31 with two registers (d32 doesn't exist). Now refused.
  - 1: LDRD (register) whose offset register is also a destination (UNPREDICTABLE). Now refused.
  - 3: word, halfword and doubleword accesses at 0xFFFFFFFF that wrap past the top of the 4 GiB space (the lifted code
    doesn't wrap; the game never does this).
  - 1: VFNMS.F64 in flush-to-zero mode whose exact result is tiny but rounds to the smallest normal number: Arm flushes
    it to zero (tininess before rounding), the lifted code keeps the normal number. Left as is (one sample in 12,500).
  Rechecking the five classes after the two refusals: 68,901 of 68,902 equal (the remaining one is a wrapping store).

## M1: the A32 lifter and generator

- `engine/tools/gen.py` generates C for all four modules in about 45 s: functions from exidx, symbols, relocation
  targets, every BL, then a fixpoint over branch targets; code is followed from each entry, so literal pools and
  switch tables are never lifted as code; switch tables in three forms (`add pc, pc, rI, lsl #2` branch tables,
  `ldr pc, [pc, rI, lsl #2]` address tables, and `adr / ldr / add pc` offset tables) become C `switch`es.
- First full generation:

  | module | functions | instructions reached | of text words | refused | switch tables | unresolved indexed jumps |
  |---|---|---|---|---|---|---|
  | rtld | 39 | 1,627 | 90.8% | 2 (data in rtld's start code) | 2 | 0 |
  | main | 74,600 | 4,155,341 | 93.3% | 0 | 630+ | 9 |
  | subsdk0 | 13,587 | 939,834 | 96.5% | 0 | 330+ | 13 |
  | sdk | 34,838 | 1,327,300 | 94.5% | 36 | 544+ | 32 |

  Total 6,424,102 instructions reached, 6,424,064 lifted (99.9994%). The rest of each text is literal pools, tables,
  padding and some code nothing refers to (checked by hand for one sdk run: no relocation, pointer or branch points
  at it). The full list with reasons is `build/engine/coverage.txt` (made by gen.py).
- Refused, all in sdk apart from rtld's 2: 30 Crypto Extension instructions (AESE/AESD/AESMC/AESIMC, SHA1/SHA256;
  the lifter's NEON decoder reports them as unknown NEON forms) and 6 data words reached as code. The crypto ones are
  in sdk's crypto code; listed as missing for now, to be added (Unicorn has them, so the difftest can check them).
- Unresolved indexed jumps (the bound check or table address is further away than the pattern looks) go through
  `rt_dispatch` and would stop with a logged address if one is reached; listed in `coverage.txt`.
- Later generation changes: PLT[0] (the JUMP_SLOT initial value) and each module's entry at offset 0 (`b start`; rtld's
  is where the main thread starts) are seeds too; the frame-loop hook (main+0x8CD8, checked against the original word)
  is in. main 74,601 functions, sdk 34,839; coverage unchanged.
- Whole-function test (`engine/tests/fntest.py`): the game's modules are linked as the loader links them, and 200
  functions (the 60 hottest from a CPU profile of the old build, then the most-called by BL count) each run from 50
  start states in Unicorn and as recompiled C; registers, flags, FPSCR, D registers and every changed byte compared.
  Result: **4,320 samples compared in 135 functions, 0 mismatches**. 5,679 samples were skipped because Unicorn could
  not finish them on its own (2,990 left the game code through a pointer in the made-up memory, 1,530 reached an SVC
  or trap, 1,087 hit the 300k-instruction / 2 s limit, 72 Unicorn errors); 65 functions had no sample that finished.
  These start states are made up (pointers into pseudo-random memory).
- **Recorded inputs** (after M2): the engine records real start states of the same 200 functions while it boots the
  game to the title screen (`KOPPILE_RECORD`, `runtime/fnrec.c`): registers plus whole pages of memory around the
  stack, the arguments and what they point to, the TLS block and the module data each function reaches (found from
  its literal pool, then learned from replays). `fntest.py --recorded` replays them with only the recorded pages as
  memory. Three rounds (90, 90, 150 s of play, 16 samples per function): **1,151 recorded samples compared in 101
  functions, 0 mismatches**. 578 skipped because the replay reached memory the recording didn't have (357 heap
  objects deeper than the recorder follows, 102 module data, 89 next to recorded pages or registers) or an SVC (23).
  139 of the 200 functions ran during the recording; the other 61 aren't called before gameplay starts, so they get
  recorded once the engine gets that far (M3/M4). About 55 MB per recording, in `build/engine/fnrec/`.
- Code reached only through pointers made at run time (found while booting in M2):
  - rtld hands its init callback to the SDK as `bl next; .word off; ldr rX, [lr]; add rX, rX, lr`: such addresses
    are seeds now.
  - compiler-rt's `__udivsi3` jumps into its unrolled steps (`adr ip, end; sub ip, ip, r3, lsl #2; sub ip, ip, r3,
    lsl #3; bx ip`): a fourth switch form, targets every 12 bytes back from `end`.
  - SDK allocator callbacks with no symbol, relocation or visible address computation: after the fixpoint, each run of
    text that no function reached and that isn't known data becomes a function (repeated until nothing new; only
    after a function's last reached instruction, so holes inside functions are left alone). This adds 1,139 functions
    in main, 3,966 in subsdk0 and 9,914 in sdk. Some of those runs are data (tables the analysis doesn't know); their
    words are lifted as code that never runs, which is why the refused count rose from 38 to 636. Coverage is now
    6,464,908 instructions reached, 6,464,272 lifted (99.990%).

## M2: loader, kernel, services

Goal: the game reaches its frame loop (main+0x8CD8) and calls nvnBootstrapLoader, with the unimplemented SVCs and
services on the way logged.

- `koppile_engine.exe --exefs build/dump/exefs` loads the player's exefs: LZ4, build IDs checked against the generated
  code, segments mapped as Horizon maps them (text RX Code, rodata R, data+bss RW CodeData), the npdm read (main thread
  priority 44, core 0, 1 MiB stack, title 0100F4C009322000, address space type 2: 32-bit without an alias region).
- Kernel: guest threads are host threads; SVCs for memory (SetHeapSize, Map/UnmapMemory, QueryMemory, permissions),
  threads, mutexes and condition variables (ArbitrateLock/Unlock, WaitProcessWideKeyAtomic, SignalProcessWideKey),
  address arbitration, events, WaitSynchronization, GetInfo, CreateTransferMemory, Break and OutputDebugString.
  `KOPPILE_TRACE_SVC=1` logs every SVC; the first failures of each SVC are always logged. A host crash or Break logs
  the guest's registers and the return addresses on its stack.
- IPC in process: CMIF with domains (a cloned domain session shares its domain), control commands; unknown services
  and commands are logged once and answered with success.
- Services so far: sm:, fsp-srv (RomFS served straight from the dump's romfs/ folder through a RomFS layout copied from
  LAS Recomp; saves and the SD card in build/sandbox/engine), appletOE (application proxy, message queue starting with
  "focus changed", common state, self/window controllers, application functions), apm, lm (game log lines into our
  log), pctl, aoc:u (no add-on content), vi (display service, layers as a native-window parcel, empty parcel replies)
  and nvdrv (device files numbered, ioctls answered; nvmap handles and GPU addresses made up so the driver's checks
  pass). Rendering itself is M3.
- Heap: the SDK sets its heap to total memory - used memory, and the game then takes a 0x60900000-byte block from it,
  so the kernel reports total memory such that the heap fills the 2 GiB heap region.
- More services: hid (the controller shared memory, empty: no controller yet), set (language list, US English,
  region Americas), acc:u0 (one local user, "Player", with a fixed id so saves stay put; also handed to the game as
  the preselected user through the applet's launch parameter), time:u/a/s (the PC's clock and local time zone, and
  the shared clock memory filled when the game maps it).
- Stand-in NVN (`runtime/nvn_stub.c`): nvnBootstrapLoader and nvnDeviceGetProcAddress hand out our own procedures,
  which log their first call and answer like a driver with nothing to draw: API version 53.312, Initialize and
  SetShaders succeed, memory pools, buffers and textures report the game's own memory as their storage and address,
  texture storage sizes are 8 bytes a texel (enough for RGBA8/RGBA16F; the game keeps its 1280x720 targets in a 16 MB
  heap, so 16 bytes a texel made an allocation fail). `KOPPILE_NVN=game` runs the game's own NVN instead (it stops
  early, with no GPU behind nvdrv). M3 replaces the stand-in with a real renderer.
- **Done: the game reaches its frame loop.** Boot: rtld relocates every module and starts the SDK; the SDK sets up its
  heap, threads, the applet, the file system (RomFS image of 3,413 files / 6.9 GB laid out in 0.2-5 s, the first time
  from a cold disk), nvdrv and vi, calls nvnBootstrapLoader("nvnDeviceInitialize") from main+0x10bb81c, sets up its
  graphics through the stand-in, opens its save data for the user, and reaches main+0x8CD8. It then runs the loop
  (5,000+ passes in a minute's test, the first ones while it loads) until it asks for the audio renderer.
- Kernel result codes fixed: InvalidState is 0xFA01 (description 125; an address arbiter whose value changed answers
  it, and the game Breaks on anything else), InvalidCurrentMemory 0xD401, TerminationRequested 0x7601.
- Then (after the commit above): the game asked for audren:u and stopped on a null read.
- audren:u (`runtime/audio.c`): a silent renderer. It answers RequestUpdate in the layout the SDK checks (memory pools
  attached, voices, effects and sinks acknowledged; LAS Recomp's reply layout) and signals the renderer's event every
  audio frame (240 samples at 48 kHz, 5 ms) from a high-resolution timer thread. The game opens one renderer: 96 voices,
  14 effects, 30 mix buffers, revision REV7. Mixing and output to the speakers come later.
- Cores: GetCurrentProcessorNumber answered 0 for every thread. The game gives each worker thread a core (with
  SetThreadCoreMask, ideal core "don't care" and a one-core mask), stores core + 1 in a TLS slot at thread start and
  keeps one graphics context per core, so every worker shared core 0's context and two threads crashed on it at once.
  Each thread now keeps its core (CreateThread's, or the mask's when the ideal core is "don't care"), and
  GetCurrentProcessorNumber / GetThreadCoreMask answer it. Host threads still run anywhere.
- Controller input (`runtime/input.c`): the SDK's `nn::hid::GetNpadStyleSet` and `GetNpadState(s)` are replaced (LAS
  Recomp's approach: no shared memory layout involved). Player 1 is a Pro Controller (docked); its buttons come from a
  test script, `KOPPILE_INPUT="20:a;26:plus"` (seconds: buttons), until M3 brings a window and the keyboard. hid's
  rumble interfaces answer (silently), six-axis commands are accepted. `loader_find_symbol` finds an sdk function by
  name in the loaded module's dynamic symbol table.
- With a controller connected the game started its rumble and motion sensor set-up, then failed to allocate a
  1280x720 render target from its texture pool: the stand-in's 8-bytes-a-texel estimate doubled its targets. Texture
  storage sizes now come from the format and the Tegra block-linear layout, as the console's driver reports them
  (`runtime/nvn/formats.c`, `tegra.c`, copied from LAS Recomp; also needed by M3's renderer).
- **Now:** the game boots, reaches its frame loop and keeps running with the test script pressing A and Plus (90 s
  runs, twice, no crash). It records and submits command buffers every frame (draws, instanced draws, uniform updates,
  present, fence waits): about 80 loop passes a second while it works (thousands a second while idle, since nothing
  waits for a display yet). What is on screen is unknown until M3 draws it.
- hid's activation and set-up commands are now handled explicitly (no-ops; the hold type is remembered, and 121 is
  GetNpadJoyHoldType, which was wrongly on 122).
- **M2 check (the plan's bar):** the game reaches its frame loop (main+0x8CD8) and calls nvnBootstrapLoader, and a
  60 s run with input logs no unimplemented service command, no failed SVC, no Break and no crash. The services on the
  path: sm:, fsp-srv, appletOE, apm, lm, pctl(:a/:s/:r), aoc:u, vi:m/s/u, nvdrv(:a/:s/:t), hid, set, acc:u0,
  time:u/a/s, audren:u. **M2 done.** Silent or stand-in for now: audio output (M4), the display and drawing (M3),
  keyboard and pads (M4; a test script drives player 1).
- Debugging aids: `KOPPILE_WATCH=addr,addr` logs the arguments of calls to those guest functions (through the generated
  code's function-entry hook; `KOPPILE_WATCH_DUMP=<hex bytes>` adds the memory at r0, 1 meaning 0x80;
  `KOPPILE_WATCH_MAX` the calls logged per function, 64 by default). `KOPPILE_RECORD=<dir>` records start states for
  the whole-function test instead (`KOPPILE_RECORD_N` samples per function, 16; see `engine/tests/fntest.py`).
- Note for later: the RomFS layout is built on the game thread the first time the game opens its RomFS (up to 5 s on a
  cold disk). It should move to a background thread at start-up or be cached, so no disk scan blocks a game thread.
  **Done 2026-12-08**: `fs_start` (main.c, before the game starts) builds it on its own thread; the first open waits
  only for what is left (warm disk: done in ~450 ms, before the game's main thread starts).

## M3: NVN graphics

- Step 1, the window (`runtime/gfx/gfx.c`): an SDL3 window on its own thread, which owns the Vulkan device (loaded at
  run time through SDL, the first discrete GPU that can present), the swapchain (FIFO) and presenting. The game's
  `nvnQueuePresentTexture` wakes it and each wake shows one frame; presents that arrive while a frame is shown
  collapse into one. Nothing is drawn yet: the frame is a plain colour that changes with the frame count. Checked: a
  40 s run on an RX 9060 XT showed 1,200 frames while the game ran its loop. `KOPPILE_HEADLESS=1` opens no window.
  Closing the window ends the process. SDL3 comes from the static build the old build's tools make in
  `build/deps/sdl3-mingw` (its source's Vulkan headers too).
- Step 2, the NVN object layer (`runtime/nvn/objects.c`, `cmdbuf.c`, adapted from LAS Recomp's; `abi.c`, `exec.c`):
  devices, queues, syncs, memory pools, buffers, textures, samplers, texture and sampler pools, programs, the window
  and the state objects are real objects now, and command buffers record real commands.
  - The 32-bit calling convention: hard-float AAPCS-VFP. Floats arrive in s0.. (SetLineWidth's r1 holds junk); 64-bit
    arguments (buffer addresses, texture handles, command handles, timeouts) take an even register pair or 8-aligned
    stack (BindVertexBuffer: cmd r0, index r1, address r2:r3, size on the stack); size_t and ptrdiff_t are 32-bit.
    Each procedure is declared with a signature string ("iiLL") and its arguments decoded into LAS Recomp's shape (a
    list of integer arguments and one of floats), so its procedure bodies carry over. Pointer arrays in arguments and
    structs (render targets, window textures) are 4 bytes an entry; NVNshaderData and the Ext form are both 16 bytes a
    stage here (LAS's 64-bit Ext is 24: that difference crashed the first run).
  - Command memory: the game hands each command buffer a slice of a ring sized for NVN's compact commands, and LAS's
    whole records (80 bytes and up) ran it out within a minute. Each command now takes an 8-byte token in the game's
    memory, and its record lives on the host, found by the token's address.
  - Presents keep the console's pace: the window's present interval (2 here: 30 FPS) in 60 Hz frames, by a
    high-resolution timer; when the game falls behind the schedule restarts (no catching up).
  - Checked: 90 s runs with the test script, no crash, no out-of-memory, 27-30 presents a second. The game submits one
    list a frame with 1 to 9 draws so far (`[nvn] present` lines; `KOPPILE_NVN_LOG_MAX=1` logs each busiest frame,
    `KOPPILE_NVN_LOG_MEM=1` each command memory hand-over). Worker threads record bigger lists (instanced draws) that
    no submitted list reaches yet: to follow once frames are visible.
  - Procedures not written yet still answer neutrally; the first call of one is logged with "not implemented yet"
    (none on the way to the title screen so far).
- Step 3 (in progress), the Vulkan renderer (`runtime/nvn/vk.c`, `vkshader.c`; `maxwell/translate.c`, `shader.h`
  copied from LAS Recomp): Vulkan 1.3 with dynamic rendering and a per-frame ring; each submitted list is recorded
  into the frame's command buffer, the window texture scaled into the swapchain at present. Textures are deswizzled
  from guest memory (tegra.c); Maxwell shaders go to GLSL through LAS's translator, then to SPIR-V through shaderc
  (loaded at run time). Textures over the same guest memory with the same shape share one image.
  - Worker command lists are submitted now: the game skips lists whose control memory used is 0, and ours always was.
  - Index conversion no longer reads back write-combined memory (1.4 s a frame down to about 30 ms).
  - Debug aids: `KOPPILE_VK_DUMP_RT` (render targets to files), `KOPPILE_VK_DUMP_SHADER`, `KOPPILE_VK_PROFILE`, a
    slow-frame log and a fuller `KOPPILE_VK_TRACE`.
  - State at commit 1ac2a01: the G-buffer and the lit scene render; the tone-map composite after them writes black.
    Ruled out so far: the input image, exposure and constants, triangle coverage, culling and depth clamp.
  - **Black tone-map fixed.** Every pass that sampled the lit scene (1280x720 R11G11B10F at 02bbfe00) without
    blending wrote black, and the blended ones only looked right because they kept what was there. A debug pass that
    starts each target magenta showed the copies did run and write 0; making the copy shader output its UV showed the
    UVs were right; even `texelFetch` read 0. Cause: the game registers the texture in its texture pool and then
    finalizes the NVN texture object. On the console the pool slot is a copy of the descriptor, so it stays valid; we
    marked the object dead (`target = ~0u`) and bound the 1x1 dummy texture (0,0,0,1) in its place. A finalized
    texture now keeps its fields (`finalized` flag) and pool slots keep sampling it. Dumps of present 200: the
    half-size copies, the tone-map (rt 043, 0..3.5) and the final window image are no longer black.
  - RenderDoc isn't installed on this PC, so the checks were done with our own aids instead (and the Vulkan validation
    layer from the SDK, `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation`): it reports image barriers inside a dynamic
    rendering instance (a new image made between draws) and point lists without PointSize; neither caused this.
  - Bloom: still black, and that may be right for this frame. Its bright pass (fs 2af98100) weights each pixel by
    `saturate(dot(min(rgb, 20), (0.598, 1.17, 0.229)) - 6 * alpha) * 4`, alpha is 1 (R11G11B10 with an R,G,B,ONE
    swizzle, the same on hardware), and our scene peaks near 3, so nothing passes. The old build's title is hazier
    and its water lighter, so the scene's HDR values are probably too low: 50 draws a frame are still skipped (the
    shaders with the unknown 0xdf58 instruction, step 3) and shaders that read global memory get zeros.
  - Out of GPU memory after ~200 presents (`vkAllocateMemory` -2): the game re-creates its transient render targets
    every frame over the same memory (finalize, then a new texture of the same shape), and each got a new image:
    9,700 images / 11 GB by the crash. A new texture now takes over the image of a finalized one with the same
    shape and format at the same place (re-uploaded from guest memory unless the GPU wrote it). Textures in a pool
    with no guest storage are matched by pool and offset. A 90 s run made 99 images in all and reached present 900+.
  - `nvnCommandBufferBind{Vertex,Uniform,Storage}Buffer`: the size is a 32-bit `NVNsizeiptr` here; it was read as 64
    bits, with a junk high word (harmless only because every use clamps it).
  - Debug aids added: `KOPPILE_VK_PROBE=1` (passes start magenta), `KOPPILE_VK_PROBE_TEX=<hex address>` (with
    `KOPPILE_VK_DUMP_RT`: dumps that texture each time a draw samples it), `build/tmp/override/<shader>.glsl`
    replaces a translated shader, and the trace now names each dumped render target's pass, each draw's shader
    modules, texture bindings (view, swizzle, sampler, levels), texture clears and newly made images.
  - Title screen (present 900, 30 FPS): `docs/engine_shots/title_m3s3_present900.png` (local, not in git). Against the
    old build's title: same layout and logo; missing the haze/bloom, the water is deep blue instead of clear, and
    "Press L+R" isn't up yet at present 900.
  - TMML added to the translator (`emit_tmml`, marked as Koppile's in the copied file). The words the title hit,
    `df580200eff7xxxx`, are opcode `1101 1111 0101 1` with Rb = RZ and a texture index (0x20) in bits 36-48, so the
    non-bindless form (decoder tables disagree on which of 0xdf58 / 0xdf60 is the bindless one; the fields decide it).
    Fields as TEX (Rd, Ra, array 28, target 29-30, mask 31-34); here cube maps. Result per enabled component: x the
    clamped level, y the raw LOD, both 8.8 fixed point (`textureQueryLod * 256`); zero outside fragment shaders.
    LAS Recomp's translator has no TMML (and no other LOD query), so there was nothing of its to check against.
    Result: a 60 s title run translates all 120 shaders (0 failed, 0 draws skipped; before: 8 shaders, about 23,000
    draws by present 600). No other unhandled instruction on the title screen. The picture barely changes (the TMML
    shaders pick cube-map reflection levels); the water and the missing bloom are not from this.
  - Global memory (shader LDG): reads returned 0 always: the translator checks each address against
    `maxwell_gmem_size`, which was never set. Now global memory is the frame ring: for a shader that uses it, each
    bound storage buffer is copied into the ring and the driver's storage-buffer table (cbuf 0) holds the copy's ring
    offset as the address; the ring is bound as the global-memory buffer (base 0, size the ring's 192 MB). Stores go to
    the copy and are lost (marked `shortcut:` in vk.c; LAS Recomp imports the guest heap instead, for when a shader
    needs stores). On the title one vertex shader (vs_4b773000, 8 draws a frame) reads it, and it was most of what
    was missing: the water is clear and green now instead of deep blue, "Press L+R" shows, and the Pikmin on the stump
    appear. `docs/engine_shots/title_m3s3_present600_gmem.png` (local).
  - Title against the old build's 30 FPS shot: layout, logo, prompt, water and Pikmin match; ours is less bright and
    hazy. Bloom is still empty: its bright pass keeps `2 * luma - 6 * alpha`, alpha is ONE by the view's own swizzle,
    so only luma above 3 blooms and our scene peaks just above 3. Open: whether our HDR highlights are too low (to
    check against a hardware capture or the old build's targets).
  - Speed on the title: 12 presents a second. Present pacing (exec.c `pace`) restarted a late schedule at now + one
    period, so every late frame slept another 33 ms: now a late present doesn't wait. 19-20 a second after it. Of the
    ~50 ms a present, recording is 10-12 ms and the GPU wait 0; the rest is the game's own work (about 1.3 M NVN calls
    in 10 s). New aids: `[vk] presents N:` every 100 presents (rate, recording, GPU wait, presenting), and
    `KOPPILE_NVN_PROFILE=1` (time and calls per NVN procedure, top 12 every 10 s).
  - Main menu (L+R on the title) draws right: Story, Mission, Side Stories (locked), Bingo Battle, the help box.
  - Frame dumps (`KOPPILE_VK_DUMP`) read the mapped image once instead of per pixel: 2.7 s a frame to a few ms, so
    timed input scripts stay in step.
  - Intermittent: once in about 6 boots the game stayed on its black loading screen (7 draws a present) after the
    audio threads started. Not reproduced since; not looked into.

## M3 step 4: Mission stage 1 (2026-12-07)

- Route from the title (`KOPPILE_INPUT`): L+R, L+R, down, left (Mission), A, A (Play Mission mode), A (Collect
  treasure: Tropical Forest), A on Start, more A presses. The menus all draw right (main menu, the Mission mode
  notice, the stage select, the stage page).
- Fixed: **a timed-out condition-variable wait kept the mutex** (kernel.c `svc_wait_cv`). Horizon returns 0xEA01
  without it and the SDK locks it itself (as libnx's `condvarWaitTimeout` does); since we had already taken it, the
  SDK's own lock waited on its own thread forever. This hung Mission mode's movie thread, so Start did nothing.
  Found with the SVC trace (now tagged with the thread) and a log of threads yielding in a loop.
- Fixed: **switch tables reached by a branch** (engine/tools/gen.py `_bound`). `cmp rI, #N ; bls T` with the table's
  `adr ; ldr ; add pc` block at T after an unconditional branch: the case count is now read at the one branch into
  the block. Unresolved indexed jumps: main 26 -> 3, sdk 73 -> 24, subsdk0 31 -> 29. Two of them were on the path
  into the stage (a movie routine in subsdk0, then main+0x1010ee4).
- The audio renderer now reports each voice's progress through its wave buffers (played samples, buffers consumed;
  LAS Recomp's voice walk without decoding), still silent. Added while chasing the hang; the hang turned out to be
  the condition variable, and nothing shows yet that the game needed this (kept: it is what the console reports).
- **Mission stage 1 runs**: the stage loads, the timer counts down in real time at 30 presents a second, ~1100 draws
  a present, 0 skipped. Against the old build at the same spot (`build/shots/proof/mission1_120.png`): layout, HUD,
  Onion, Pikmin, lighting and bloom match. Differences: the captain isn't drawn after the first seconds, and the dark
  puddle by the Pikmin is missing. `docs/engine_shots/mission1_m3_present3400.png` (local).
- The stage page's preview movie shows the game's rainbow "Movie" stand-in: nvhost-nvdec gets no decoder yet (M4:
  OpenH264 as in the old build).
- Title load takes ~45 s against ~4 s in the old build (not looked into yet). Update, same day: measured again, the
  title was up at ~11 s, but ran at 19.5 presents a second; see "Title at 30" below.
- New aids: `KOPPILE_PEEK=<hex addr>` (logs a guest word when it changes, checked each present), the SVC trace's
  thread tag, `[kernel] thread N yields in a loop from <lr>`.

### Mission stage 1 differences (2026-12-07; both fixed by 2026-12-08)

- **Captain**: fixed, see "Captain fixed" below. As first written up: intermittent. In some runs he vanishes 10-20 s into the stage, in others (same input) he stays to
  present 4400; neither the A press, a traced frame's stall nor idling triggers it reliably. When he is gone, his
  draws (index counts 3660/4146 body, 672, 420, 1140) are still submitted to the shadow pass (depth only) but not to
  the 1280x720 colour pass: the game's camera culling drops him, decided on the CPU (no GPU readback: no copies to
  buffers, NVN counters are timestamps only). Recorded inputs through the stage (`KOPPILE_RECORD`, 170 s) replay with
  **1,318 samples in 113 functions, 0 mismatches** (`fntest.py --recorded`), so the hot functions lift correctly; a
  thread race or an HLE answer is the likelier cause. Next: find the culling test (the camera frustum check that
  feeds the colour pass list) and watch its inputs with `KOPPILE_PEEK`.
- **Puddle**: fixed, see "Screen-linear inputs" in M3 step 5 (it is the Onion's landing-spot ground decal, not the water grid; "Puddle explained" below was wrong). The first write-up: Drawn by pass "rt 033/035" of the frame (two 11x11 grids, 600 indices, `vs_80dd5000`, fragments
  `80dd5600` / `80db0700`; addresses move a little between runs) into a 640x360 RGB10A2 mask cleared to white. The
  fragment shader does its own depth test: 4 raw taps of the scene depth (format 0x34, the main pass's depth image,
  same `VkImage`) times `cb1[0][0]` (0.9999) against the water's depth. Ours keeps the water over the whole grid (a
  straight edge across the screen instead of a puddle shape). Checked and fine: the depth taps (a debug override
  read d ≈ 0.9988, varying), the image is the scene depth, `cb1` = compiler constants (0.9999, 0.01), the model
  matrix (slot 4: scale 6.5, at (-445, 22, -430)). Left: the water's own depth term and the shader maths after the
  taps (a translation error is possible).
- Fixed on the way (no visible change here): a plain texture lookup now gets its sampler with depth compare off
  (Maxwell compares only in depth-compare lookups; Vulkan leaves the other case undefined).
- Noticed: the game uses virtual memory pools (`nvnMemoryPoolMapVirtual`, a stub). Textures in them get address
  0 + offset, so several (1280x720 and 854x480 depth, 1280x720 colour) share key 0 as separate images. Harmless for
  the puddle (checked), unknown elsewhere.
- `fntest.py` now finds numpy and Unicorn in `D:\pylib` as `difftest.py` does.
- Aids: `KOPPILE_VK_TRACE=n,m,...` traces several presents; the trace shows all 18 uniform slots, the depth target of
  each render-target set and each draw's `cb1` (compiler constants).

### Captain fixed (2026-12-07)

- Cause: the gyro. Each frame the game calls `nn::hid::GetSixAxisSensorState` into a stack struct and builds a
  rotation from its `direction` (3x3 at +0x34, `f_08cafedc` -> `f_08cb81b0`). We replaced the Npad state calls but
  not the six-axis ones, so the SDK read hid's empty shared memory and left the struct as it was: stack garbage
  (old pointers and return addresses). Most frames the garbage happened to be harmless floats; when it held large
  values, squaring overflowed, a normalisation made NaN, and the NaN reached the captain's joint matrices
  (`f_08fc29d0`). His bounding sphere's centre went NaN, the camera test (`f_088a4318`, through `f_08897104`) set his
  hidden-in-viewport-0 bit every frame from then on, and the shadow pass (other viewport) still drew him. That is
  why it was intermittent: it depended on what an earlier call left on the stack.
- Fix: `input.c` replaces `GetSixAxisSensorState` / `GetSixAxisSensorStates` and writes a controller lying still
  (identity direction, zero rates, connected). `shortcut:` no gravity and no motion until there is real input.
- Checked: 3 Mission runs with the earlier debug wrappers, no NaN and the hidden bit never set to present 5500; a
  clean build's run shows him at presents 3600 and 5000 (`docs/engine_shots/mission1_fix_present5000.png`, local).
- Found with: a wrapper on the hidden-bit setter (caller and its sphere), a hardware data breakpoint on his matrix
  (the writer), unmasked SSE invalid-operation traps with host stacks (where the NaN is born), then an entry/exit
  dump of that function. These were temporary and are not kept. Kept: `KOPPILE_NVN_DRAW_STACK=<index count>`
  (with `KOPPILE_NVN_DRAW_STACK_MAX`, default 64) logs who recorded indexed draws of that count.

### Title at 30 (2026-12-07)

- The title ran at 19.5 presents a second with 12 ms of Vulkan recording, so the game's own threads were the limit:
  `KOPPILE_NVN_PROFILE=1` showed ~12 s of NVN calls per 10 s across threads, ~30,000 recorded commands a present at
  ~0.6 us each. Every command took one global lock (all recording threads), a 64 MB hash table probe, a `calloc` and
  a `free`.
- Now (`cmdbuf.c`): a lock-free table, one slot per 8-byte token in 64 KB pages made on first use, and a token written
  again reuses its old record when it is big enough (the same commands come back each frame). ~0.13 us a command.
- Result: title **29.9 presents a second** (was 19.5), the picture unchanged; the title is up at ~7-9 s (was ~11 s;
  the old build ~4 s). Mission stage 1: 30 a second, recording 5.7 ms a present (was 6.4). The timed input script
  reaches the stage later in present numbers now (the stage runs from ~present 3500).

### Puddle explained (2026-12-08): WRONG, see "Screen-linear inputs" in M3 step 5

The disc is the Onion's landing-spot decal (`c3_pod_spot_ground_loop`), which our translator broke. The water-grid
measurements below are right but are about a different draw; kept for the record.

- What the old build shows under the Onion: a dark disc with light grid lines and reflections, partly over the Onion's
  shadow. Ours shows the plain shadow there.
- The water layer is rt 035 (640x360 RGB10A2, cleared to (1,1,1,0)), composited over the scene with
  SRC_ALPHA / ONE_MINUS_SRC_ALPHA, so its mask is its alpha. Measured with debug shader overrides (alpha and
  intermediate values written as colour, then `KOPPILE_VK_DUMP_RT`):
  - Of the two 600-index grid draws only the second (`fs_80db0700`) reaches the target: the two grids are the same
    11x11 plane with opposite winding (decoded half-float vertices), the first faces down and is culled from above,
    as it would be on hardware (cull back, front CCW; the 558 other cull-back draws of the frame render right).
  - The second writes alpha 0 over its whole footprint: all four scene-depth taps are in front of the water and the
    depth fade is 0. The earlier note "keeps the water over the whole grid" was read from RGB dumps without alpha.
  - Linearised scene depth (n 1, f 10000 from cb6[1]) against the water's own view depth: the ground is 10-20 units
    in front of the water plane everywhere the grid is drawn, and the depth image is the real scene (terrain and
    vines visible in it). So the shader's test is right to hide the water there.
  - Where the grid is: world position written as colour. Model matrix (stage 0 slot 4) scale 6.5, centre
    (-445, 22, -430); vertices -50..50, so cells of 65 units. On screen only the grid's far edge shows (relative
    z +101..+325, lower right of the screen); its centre is off-screen toward the camera and the spot under the Onion
    lies beyond the far edge. The old build's disc is outside this footprint and its cells are about 6x smaller.
- Conclusion: with the game's own matrix and vertices (both from lifted code; the recorded-input replay has 0
  mismatches), this grid can't reach the Onion, and where it does reach the water is correctly hidden. The old build's
  disc can't be this grid drawn with these numbers.
- **Proof**: the old build's own later shot of the same spot (`build/shots/proof/s144_10.png`, Mission stage 1 at
  144 FPS, timer 06:38) has no disc either: just the Onion's shadow, as ours draws it. So the disc in
  `mission1_120.png` is the old build's (intermittent) artifact, and **Mission stage 1 has no open difference left**
  (captain fixed, puddle explained).
- New aid: a shader override can be named by the FNV-1a hash of its translation, `build/tmp/override/<hash>.glsl`
  (`KOPPILE_VK_LOG_SHADERS=1` logs each shader's hash), so it survives the shader moving between runs. Hash the
  translation with LF line ends (`KOPPILE_VK_DUMP_SHADER` files are written with CRLF).
- Seen again tonight: the intermittent boot that stays on the black loading screen (7 draws a present), 1 run in 9.
  And the wall-clock input script landed differently once (3,222 draws, black frame at present 4000): runs that use
  `KOPPILE_INPUT` routes should check where they ended up before reading dumps.

## Blocked

- **Faster plucking (Cheats; twelfth run, 2026-12-16, 2-hour box; stays Coming soon).** Found: the captains run
  the Pikmin FSM (same owner class), and its state `Nuku` (name getter main+0xC71408, vtable main+0x16EDF08) is the
  captain's pluck: exec (slot +0x4C) main+0xC554BC returns to the everyday state (main+0xC4E158) once byte
  state+0x121 is set, so the pluck's length is the captain's `nuku` / `nuku3` motion (romfs player/pikminAll.szs,
  piki_all_motion), not a wait count. A temporary wrapper of the exec (local `build/tmp/research/nuku_hook.c`: logs
  each call and every actor float that steps by the same amount on three calls, which would name the motion's frame
  and rate) never fired: no scripted route reaches a sprout. Mission stage 1's glowing "sprouts" next to the start are
  idle Pikmin (B gathered 5 into the squad, A threw them); the new game's first area is Charlie's, with no Pikmin.
  Next: a save with sprouts near the start (a day in the Story where an Onion has just spat seeds: make one by hand
  once, then copy it into sandboxes), turn the wrapper on, find the motion frame step, and scale it while the state
  is Nuku. `build/tmp/research/statenames.py <lo> <hi>` lists every class name getter in a vtable range (2,188 in
  main+0x16D0000..0x1760000).
  **Twenty-third run (40 minutes):** the Side Story start (day-35 copy, route `50:l+r;56:down;58:a;64:a;...;88:a`,
  shots at presents 4400-6200) has an Onion and 47 idle Pikmin (Squad 0 / Field 47) but no sprouts. The sprout is an
  AI action, not only an FSM state: `PikminNinjin` (vtable main+0x16ED9CC, GOT entry main+0x17593A4) is made by
  main+0xC7D7A4 (`new` 0xA4 bytes, action id 0x34 in r1), called only from main+0xC62F4C, which stores it as the
  Pikmin's current action (state +0x44, owner back-pointer at +0x48); that is reached from main+0xC62484 when the
  state's byte +0x10C is set (main+0xC62F4C first checks actor+0x81C and, if set, goes to state 0x1B instead). So a
  test hook could plant a Pikmin by calling that path for one idle Pikmin, but what the action needs first (its
  position on the ground, the leaf, the captain's pluck search) wasn't found in the box. Local helpers:
  `build/tmp/research/blcallers.py` (bl callers), `xref2.py` (also GOT loads), `dis.py`.
- **Draw distance (Graphics; twenty-first run; stays Coming soon: there is no such distance to change).** The game's
  strings name only these LOD / cull values, each traced to the code that registers it (local
  `build/tmp/research/pstrs.py <lo> <hi>` lists the parameter names a function makes pc-relative): `mLodDist1` /
  `mLodDist2` / `mLodDist1_2P` / `mLodDist2_2P` (default 1200, range 0-10000) are `ConveyorClassParams`, the conveyor
  gimmick's (with its `mAnimSpeedFactor`, `mMinAcc`, `mMaxAcc`, `mNoSERatio`); `mCullRadius` is the light bulb
  object's; `mDisableCulling` is a cutscene cast parameter (with `mCastType`, `mCameraID`); `calcFrustumCulling` is a
  profiler label. Map pieces cull by their own spheres against the camera's frustum (`cull_info_*.txt`, fifth run) and
  fog is per light set. So there is no far clip or LOD distance for the world: the frustum decides what is drawn, and
  pushing fog out is not draw distance. The row stays Coming soon; only a wider frustum (Ultrawide's work) would draw
  more.
- (Was here:) Aspect Ultrawide, done in the twenty-fourth run: see "Aspect Ultrawide (twenty-fourth run)" before
  "M7 prep" (the research notes are in git history, `git show f5aa76f:docs/ENGINE_PROGRESS.md`).
- (Was here:) Text speed, done in the twenty-second run after four boxes: see "Text speed (twenty-second run)" before
  "M7 prep" (the earlier findings are in git history, `git show 684ac81:docs/ENGINE_PROGRESS.md`).
- (Was here:) Pikmin limit, done in the fourteenth run: see "Pikmin limit (fourteenth run)" before "M7 prep".
- (Before:) nothing was blocked. (The title's idle movie crash found on 2026-12-14 is fixed: see "The title's idle
  movie, and a new game to the first area" under Recomp Achievements.)
- (Before:) the pink frames that were here were never in the game's images: see "Pink frames: the dump reader,
  not the engine" at the end of M6.

## M3 step 5: the Story area (2026-12-08)

- Route: a copy of the old build's save (`build/sandbox/Koppile_data/save/user/*`, 176 files, as they are) in
  `build/sandbox/engine_story/save/1_000000000000000131656c69706f704b/`, run with
  `KOPPILE_SANDBOX=build\sandbox\engine_story` and `KOPPILE_INPUT='50:l+r;56:l+r;62:a;70:a;78:a;86:a;95:a;105:a;115:a'`
  (Story is the main menu's default; the A presses go through the save select, day select, Start, the ship and the
  KopPad's Land). The originals are untouched.
- **The old build's save loads**: day 35, the day select's totals, the ship scene, the KopPad map, then the landing at
  Formidable Oak (presents ~3600 on), 30 presents a second, ~1,600 draws a present, 0 skipped. (One direction of M4's
  "saves load both ways".)
- Compared with the old build's 30 FPS shots of the same spot (`build/shots/launcher/clean_story.png`,
  `display/story_native.png`, `fps60/k30story2.png`): layout, HUD, both Onions, the ship, Pikmin, lighting match.
- **Fixed: the radar was black inside** (no blue grid, no yellow sweep rings). The radar's explored-area mask is a
  768x768 RGBA8 texture the game draws into every frame with blend equation MIN (a 64x64 brush), so it can only get
  darker; the game fills it beforehand in memory. Our render targets started as new zeroed images (`target_view`
  marked them GPU-written without reading guest memory), so the mask stayed 0. Now a colour target with guest
  storage is uploaded from guest memory the first time it is drawn into (not depth: raw Z24S8 doesn't fit Vulkan's
  layout; not virtual pools: no storage). Proof: the radar shows the grid, the rings and the paths like the old
  build (`docs/engine_shots/story_radar_fix.png`, local). Mission stage 1 after the change: same picture, 30 a second,
  5.7 ms recording a present.
- Explained: the Master Onion's rainbow is animated (its pattern differs between our own runs, and between the old
  build's three shots).
- **The cursor's bright double ring** (the white-blue ellipse around the throw cursor) was in all three old shots and
  never in ours, in Story and in Mission stage 1: fixed, see "Screen-linear inputs" below.
- The first stencil calls of the run come as the area loads (SetStencilValueMask/Mask/Ref, depth bounds); stencil is
  implemented, but nothing on screen has been checked against them yet.
  Checked 2026-12-08: the effects pass's depth target is format 0x32, DEPTH16 (no stencil), so the effects' stencil
  state does nothing there, as on hardware.

### Screen-linear inputs (2026-12-08): the cursor ring and the landing-spot disc fixed

- **Cause** (`maxwell/translate.c`, copied from LAS Recomp): the shader program header's input map (SPH byte 0x18 + n,
  2 bits a component: unused / constant / perspective / screen linear) was never read; `noperspective_mask` existed
  but stayed 0. Every fragment input was interpolated perspective-correct, and IPA "pass" was translated as
  `v * gl_FragCoord.w` (right for perspective inputs: attr/w). The game's ground decals (36-index boxes, half-size
  effects pass) send a screen UV their vertex shader has already divided by w, as a screen-linear input; the
  fragment shader reads it with IPA pass, which on hardware is the plain value. Ours multiplied it by 1/w (about
  1/400), so the UV was ~(0, 1) everywhere: the decal read the depth of one corner pixel, reconstructed every
  position outside its box and discarded all of it.
- **Fix**: screen-linear inputs are declared `noperspective` and IPA (pass and multiply) reads them without the
  `pos.w` factor. Marked as Koppile's in the copied file.
- **Proof** (local shots, not in git): Mission stage 1 at present 4500 shows the cursor's blue ring and, under the
  Onion's shadow, the landing-spot disc with its grid, as the old build's `mission1_120.png`
  (`docs/engine_shots/mission1_noperspective_present4500.png`); the Story area at present 5000 shows the bright double
  ring as the old build's `clean_story.png`, the rest unchanged (`story_noperspective_present5000.png`); the title
  still renders, 120 shaders (0 failed), 0 draws skipped (`title_noperspective_present900.png`; it looks hazier than
  before, closer to the old build: not measured). Mission 28.8 and Story 29.0 presents a second.
- So "Puddle explained" (M3 step 4) was wrong: the disc is the Onion's landing-spot decal (`c3_pod_spot_ground_loop`,
  its name is in the draw's uniform slot 6), and the old build's later shot without it is the effect not playing at
  that moment, not an artifact.
- How it was found: the cursor's 9 quads (a 3D layout: projection + 3x4 matrix, panes 6-36 units, rotated only in
  the screen plane) hold no ellipse, so the ring had to be a ground decal. Solid-colour overrides of the decal
  fragment shaders showed their boxes rasterise; outputs of the shader's own intermediate values (depth read, decal
  UV, inside-box flag, then the screen UV against `gl_FragCoord`) showed the UV was constant.
- Aids added: `KOPPILE_VK_PROBE_TEX` takes a comma list; `KOPPILE_VK_TRACE_UBO=<words>` traces each bound uniform
  block past the first 12 words (as floats). Known limit: `KOPPILE_VK_DUMP_RT` / `PROBE_TEX` dumps of
  block-compressed textures (BC4 here) are not valid (the blit to the float scratch doesn't happen; the dump shows
  whatever the scratch held).
- Boot hangs seen tonight (16 runs: 14 Mission, 1 Story, 1 title): 2 stayed on the black loading screen after the audio
  renderer started (7 draws a present; the good boots go on to open `prepo:u`), 1 made no present at all with
  `[kernel] thread 8020 yields in a loop from 088fc658`. Not looked into.

### M3 close-out: pixel diffs against the old build at 30 FPS (2026-12-08)

Tool: `engine/tests/pixdiff.py OURS OLD [--out]` (both scaled to 1280x720; whole frame and 8x4 tiles: mean absolute
difference, share of pixels within 8 / 24 levels, brightness, colour shift; writes ours | old | diff). Frames from
`KOPPILE_VK_DUMP`; old shots in `build/shots/` (2560x1440 window captures) and new ones taken with the old build's
`SWR_SHOT_AT` (ini set to 30 FPS, no frame generation, windowed for the run, then restored byte for byte).

- **Mission stage 1: matches.** The first diff (our present 4500 against `t30c.png`) said ours was 13% brighter, but
  the old build's own shots disagree with each other by as much (93.7 to 122.9 mean). Cause: the stage's exposure
  adapts over the first ~70 s (ours: 88.0 at 06:59 rising smoothly to a plateau of ~122 by 05:15, one dump every 60
  presents; the timer moves exactly 2 s every 60 presents). Diffed at the same timer value:

  | old shot | timer | ours | mad | within 24 | brightness ours / old |
  |---|---|---|---|---|---|
  | launcher/clean_mission | 06:47 | p3660 06:47 | 4.6 | 96.8% | 94.2 / 93.7 |
  | display/t30c | 06:42 | p3780 06:43 | 6.9 | 92.5% | 96.2 / 96.9 |
  | proof/s144_10 | 06:38 | p3960 06:37 | 5.5 | 95.2% | 99.4 / 98.6 |
  | proof/mission1_120 | 05:44 | p5580 05:43 | 6.6 | 95.0% | 120.2 / 122.9 |

  The HUD matches as drawn (gauge mad 4.5). What is left in the diff images is things that move: Pikmin, the
  Onion's rotor, the landing-spot disc's animation, swaying plants, and edge noise from scaling the old 2560x1440
  captures down. The 120/144 FPS shots are ~2% brighter on the plateau (not looked into: HFR is M6).
- **Story area: matches.** Present 5000 against `clean_story`, `story_native`, `k30story2`: mad 8.3-8.5, 66% within
  8, 90-91% within 24, brightness +1.5 to +3.0 of 255; the brightness transfer per level band is within 3.
- **Title: layout, logo and camera match; brightness can't be judged against the old build.** The title's camera path
  is the same frame for frame (an old-build title run at 30 matched our dumps one to one, 4 s = 120 presents).
  But the old build's title lighting changes between boots: two boots minutes apart gave a green daylight scene
  (mean ~101) and a warm evening one (~85, the look of `coop/after_title_splash.png`), and its older menu shot
  `coop/b1.png` is green at ~134 (masked background, corrected for the menu's ~3% dimming, measured in ours). Ours
  was green in every run so far, ~122, inside the old build's own spread; ours shows the light shafts and haze the
  ~101 boot lacks and `b1` has. To settle the title's exact brightness needs a hardware capture or a log of the
  game's lighting choice in both builds (left for later; not a rendering bug shown by anything here).
- **M3 done** by the plan's check (title renders; Mission stage 1 and the Story area compared at 30 FPS, pixel diff,
  differences explained). Diff images: `build/shots/diff/` (local).

## M4: audio, input, movies, saves

### Audio output (2026-12-08)

- `runtime/audio.c` is now a mixer (LAS Recomp's, modelled on Ryujinx's AudioRenderer; MIT, credited in
  THIRD_PARTY.md): voices decode PCM16 / DSP ADPCM / float wave buffers (guest addresses checked mapped when the game
  hands them over, so the mixer thread can't fault), resample to 48 kHz (4-point Hermite), run their two biquads, mix
  into their mix's buffers with ramped volumes per channel resource; the sub mix routes into the final mix; the device
  sink's six inputs are downmixed to stereo. Output: `runtime/gfx/audio_out.c`, an SDL3 stream (WASAPI here: 48 kHz,
  2 channels, 480-frame periods), engine only; test hosts keep weak silent stand-ins (as with `render_*`).
- Pacing: with a device, a frame is mixed whenever the device's queue drops below 1,200 samples (two periods and a
  frame), so the device's clock paces the game's audio thread; without one (`KOPPILE_NO_AUDIO=1`, no device), the
  old 5 ms real-time clock.
- **Aux effect** (Koppile's own; the interface read from the old build's notes, not its code): the game opens 4 Aux
  slots on sub mix 1 (buffers 6, 7 in and out) and runs its own reverb on them. Each Aux has a send and a return ring
  in guest memory (a header for the game and one for the renderer, 0x40 bytes each, then int32 samples planar per
  frame; ring 1,920 samples): we write the mix's buffers to the send ring and replace them with what the return ring
  holds, moving only our own offsets. No other effect type is used by the game (logged per type if one appears).
  Splitters: 0 opened.
- **Proof** (Mission stage 1 route, 160 s, `KOPPILE_AUDIO_WAV=build/tmp/aud3.wav`; stage reached, 30.0 presents a
  second as before):
  - The WAV (what was sent to the device) has sound in every 20 s window from the renderer's start to the end of the
    run: rms -29 to -34 dBFS per channel, peaks 0.17-0.37, 0 clipped samples, both channels. 153 s of audio in a
    160 s run (the renderer opens a few seconds in), so the device clock keeps real time.
  - The game runs its side of the Aux exchange: every 30 s `[audren] aux slot N at frame F` shows the game's own
    ring offsets in step with ours (0 / 1440), and the slots with sound return samples at the size of what was sent
    (sent peak 2839 -> returned 3458, 1595 -> 1817, 1379 -> 1671, ...; PCM16 units).
  - Not proven: that it *sounds* the same as the old build (needs a listener; the old build has no audio dump to
    diff against). For the owner: run Mission stage 1 in both and listen for missing sounds, pitch or reverb.
- Aids: `KOPPILE_AUDIO_WAV=<file>` (float stereo WAV of what is played), `KOPPILE_NO_AUDIO=1`, `KOPPILE_AUDIO_GAIN`;
  `engine/tests/wavstat.py <wav> [seconds]` prints the level per window.
- Next in M4: movies (nvhost-nvdec / OpenH264: the stage page's preview shows the "Movie" stand-in), then the
  keyboard and real pads (hid), then saves both ways (old -> engine is done: M3 step 5).

### Movies: findings and the chosen approach (2026-12-08; done, see "Movies played" below)

- The romfs has 146 movies, all MP4 (H.264 + AAC presumably; `CMCmn/movie/`, e.g. `HowToOperate/*.mp4`).
- main imports the SDK's `movie::` library (in subsdk0: Android NuPlayer/stagefright, FDK AAC, Hantro `h264bsd*`, and
  NVIDIA's TVMR/NVDEC path): `movie::Extractor(ContainerType, CacheSize)`, `movie::Decoder(DecoderType,
  DecoderOutputFormat, DecoderMode, int)`, `movie::Buffer`, `movie::MediaData`, `movie::SetAllocator`.
- On the Mission stage page (`KOPPILE_WATCH`, subsdk0 at 09ebe000): `Extractor` C1 (0a009f08) from main 08d928fc
  with (this, 1, 1); `Decoder` C1 (0a007f44) from main 08d92df4 with **type 1 (AVC), output format 4, mode 1**.
  `DecoderImpl::IsOutputFormatSupported` (0a00448c) read from the generated C: mode 1 accepts video types 1-3 with
  formats 2 or 4 and audio types 4-5 with format 1, mode 2 only format 3. So **mode 1 is the CPU-output mode**
  (there is no software/hardware switch to flip). Underneath, the library opens `/dev/nvhost-nvdec`, maps buffers
  and submits jobs (ioctls 40044801, 40040007, c01c0009, c0080002, c01c000a...), which our nvdrv answers with
  success and no decode, so the game shows its rainbow "Movie" stand-in.
- **Decision: HLE at the `movie::` API level (LAS Recomp's `runtime/hle/movie.c` design, MIT, with its vtable slot
  list), decoding with Windows Media Foundation** (`IMFSourceReader` on the romfs file: demux, H.264 and AAC in
  one, part of Windows, nothing to download or ship). Why not the old build's way (nvhost-nvdec + VIC emulation with
  OpenH264): it needs host1x command parsing, NVDEC picture structs, SPS/PPS rebuilt from them and a VIC copy, and
  is AGPL code we may not copy. Why not FFmpeg as LAS does: a large new dependency. Risk: Windows "N" editions
  lack Media Foundation without the Media Feature Pack; then log it once and leave the game's stand-in (as now).
- First steps for the next run: dump the 32-bit layouts the game uses (Extractor/Decoder objects are game-owned
  with a vtable at +0: watch the vtable calls from main 08d92xxx), find what output format 4 is (NV12 or ABGR:
  read the `MediaData` keys the game asks for after `GetOutputFormat`), then hook the 24 imports through
  `engine/tools/patches.py` HOOKS / `rt_hook`. Proof: a frame dump of the stage page preview against the old
  build's (which plays it through its NVDEC path).

### Movies played (2026-12-08)

- `runtime/movie.c`: `movie::Decoder`'s constructor is replaced (`dispatch_override`); an AVC decoder gets our vtable
  (19 slots, read from subsdk0) and a host slot; everything else (Extractor demuxing, AAC, MediaData, Buffer) stays the
  game's. Decoding: Windows' H.264 MFT (`CLSID_CMSH264DecoderMFT`, low latency), NV12 out, packed to stride = width with
  UV at width * height (what the game's `GetOutputFormat` keys say). The stream has no SPS / PPS of its own, so the
  avcC box is read from the MP4 named in `Extractor::SetDataSource` (also hooked) and put before the first input.
  Missing Media Foundation (Windows N) is logged once; the game keeps its "Movie" stand-in.
- How the game shows a frame: it copies our NV12 out of its own heap buffers (345,600 bytes for 640x360) into two
  block-linear textures with `CopyBufferToTexture` (Y R8 640x360, UV RG8 320x180 at +0x3C200 in its virtual pool),
  converts to RGBA in a draw (cb 1.164 = BT.601), then runs a screen effect that samples an **8x8x8 colour-grading LUT**.
- The bug that made the preview blue/red: the game draws each LUT in one pass with **8 colour targets, one depth slice
  of the 3D texture each** (view min_layer 0..7, pool flags 0xa1: GPU only). We gave every target the whole-volume 3D
  view, so the LUT stayed uninitialised memory (0xffffffff, 1, 0x200...). Fix (`nvn/vk.c`): a 3D image as a target is a
  one-slice 2D-array view (`2D_ARRAY_COMPATIBLE` was already set); sampling a 3D image is always a 3D view.
- Also in: `nvnMemoryPoolMapVirtual` maps a physical pool at virtual offset 0 onto its storage (the movie planes and
  many render targets live in the 47.5 MB virtual pool; other mappings are logged); `FlushMappedRange` re-uploads CPU
  textures in the range. Trace aids: `KOPPILE_VK_TRACE` now prints copies (`copy buffer ... -> texture`, copy strides)
  and texture flags / stride.
- **Proof** (stage page route `50:l+r;56:l+r;62:down;64:left;66:a;70:a;80:a;95:a`, dumps at presents 3060 / 3200):
  the MisPoko_00 preview plays in correct colour with the game's faint scanline effect, and moves between dumps (vines
  at 3060, the gold nugget and Pikmin at 3200). `KOPPILE_VK_DUMP_RT` + `KOPPILE_VK_PROBE_TEX=276fd000,27739200`
  showed the Y and UV planes and the converted RGBA frame clean before the fix, which located the bug in the LUT pass.
- **No regression in play** from the 3D-target change (in-game grading LUTs are drawn the same way, ~3,000 LUT textures
  made by the time the stage page opens): Mission stage 1 diffed against the old build at the same timer value:
  p3780 (06:48) vs `clean_mission` (06:47) mad 5.8, 94.5% within 24, brightness 93.5 / 93.7; p3960 (06:42) vs `t30c`
  (06:42) mad 6.0, 94.5%, 96.6 / 96.9. Brightness is now within 0.3 (at close-out 0.5 and 0.7). The Story area was
  not re-diffed.
- Not checked: movie audio (AAC is the game's own decoder through the audio renderer; not listened to), the other
  145 movies (only `MisPoko_00` was played), the old build's preview frame for a side by side.

### Input (2026-12-08)

- `runtime/input.c`: player 1 is the keyboard and mouse buttons, the first gamepad and the test script; player 2 is the
  second gamepad (GetNpadStyleSet reports player 2 only while that pad is plugged in). Keys and pads count only while
  the window has focus; the test script always does.
- Controls are read from **Koppile.ini**, the file and key names the old build writes, so a player's remapping carries
  over: `KOPPILE_INI=<file>`, else `Koppile.ini` in the current folder, else the old build's defaults. Read: [Keys]
  (up to 4 keys a button, Windows virtual keys, wheel notches held 0.1 s), `gamepad_layout` (position / label),
  `gamepad_deadzone`, `deadzone_right`, `pad_<button>` ([Gamepad buttons]), `control_scheme`, `player1_device`,
  `camera_sensitivity_x/y`, `camera_invert_x/y`. The engine does not write the file (F1 settings are M5). Rewritten
  from the old build's documented format, not moved (plan rule for Koppile files in the SwitchRECOMP tree).
- `runtime/gfx/gfx.c`: SDL3 gamepads opened / closed on the window thread (hot-plug; a later pad moves up when one is
  unplugged), read by the game thread under a lock as buttons by position; window focus and the mouse wheel from
  SDL's events. The right stick's directions now also set hid bits 20-23, as the left stick's set 16-19.
- Test aid: `KOPPILE_TEST_PAD=1` plugs in an SDL virtual gamepad, `KOPPILE_TEST_PAD_PRESS="<s>:<SDL button>;..."`
  presses it (0.3 s). `build/tmp/keytest.ps1` (local) focuses the window (Alt + SetForegroundWindow) and holds keys
  with keybd_event.
- **Proof** (logs; this PC also has a real XInput pad, so the test pad was gamepad 2 = player 2):
  - with the old build's `build/recomp/Koppile.ini` (50 settings read): keys Q, W, Enter gave player 1 `0x4` (X),
    `0x20000` (left stick up, from MoveUp) and `0x1` (A); the test pad's East, South, Start gave player 2 `0x1` (A),
    `0x2` (B), `0x400` (Plus).
  - with an ini of `gamepad_layout=label` and `pad_Plus=Back`: East `0x2` (B), South `0x1` (A), Start nothing,
    Back `0xc00` (Plus and Minus both listen to Back).
  - the test script still drives the game with the window unfocused (`0xc0` at 50 s and 56 s).
- Not done yet: mouse aim (the old build turns mouse movement into the six-axis sensor's angular velocity, or moves
  the right stick; needs our SixAxis HLE to integrate it), AimCenter, vibration (SendVibrationValue), and whether a
  real pad feels right in play (needs the owner).

### Saves both ways (2026-12-08)

- Old build -> engine was shown in M3 step 5 (the owner's day-35 Story save loads and lands).
- **Engine -> old build:** a fresh copy of that save (`build/sandbox/engine_endday`), Story route, landing, then
  *pause > End Day > Yes* (`140:plus;150:down;156:a;162:a`, then A every 7 s through the sunset and the day's
  summary). The engine's fs wrote `0single36.sav`, `0gen35.sav`, `0radar4.sav`, `config.sav`, `password.sav`,
  `photo.sav`, `playreport.sav` (the set the old build writes at End Day, docs/progress.md Milestone 8).
- Those 178 files went into a separate copy of the old build (`build/oldsave/`: exe, code dll, ini, shader cache;
  `Koppile_data/exefs` and `romfs` are junctions to `build/recomp/Koppile_data`: remove them with `cmd /c rmdir`
  before deleting the folder). The owner's own save folder was not touched. Old build run with
  `--script=50000:c0,56000:c0,62000:1,68000:1,76000:1,84000:1` and `SWR_SHOT_AT`: the save select shows slot 1 as
  **Day 36, 2026/12/08 06:49** (the engine's End Day time; slots 2 and 3 unchanged), the day select opens at Day 36,
  "Exploration Day 36" plays and the ship's KopPad shows Day 36 at Formidable Oak (local shots
  `build/oldsave/captures/`).
- The engine names the user folder `save/1_<user id>/`, the old build `Koppile_data/save/user/`: the files inside are
  the same and are copied as they are. The launcher / KoppileSetup integration (M5) should point the engine at the
  old build's folder rather than copy (not done: the engine's saves still go to its sandbox).

### Mouse aim (2026-12-08)

- `[Mouse aim]` from Koppile.ini: `mouse_aim` gyro / stick / off, `mouse_aim_sensitivity` (0.1-10),
  `mouse_aim_invert_y`; `AimCenter` (key R by default) puts the sensor back to straight ahead. While mouse aim is on and
  the window has focus, SDL's relative mouse mode holds the mouse (hidden, raw counts); Alt+Tab or losing focus lets it go.
- **gyro**: the six-axis HLE (`six_fill`) now integrates. Per sample, mouse counts become rates around x (down) and z
  (right) at sensitivity / (360 x 59) revolutions a count (docs/research.md, "Measured axes"), summed into the angle
  and turning the direction matrix in the controller's own frame (Rodrigues, rows re-orthonormalised); acceleration is
  gravity seen from the controller. Several calls within 0.5 ms share one sample. Only player 1's handles move (the
  game's handle is 0x20003: npad byte 0); others read as a controller lying still.
- **stick**: mouse counts move the right stick (about full tilt at 250 counts in 1/60 s), when the pad's stick is idle.
- **Proof** (local dumps; `build/tmp/aimtest.ps1` focuses the window and sends relative `mouse_event` moves):
  - the owner's save has the game's Gyro option off, so the cursor didn't move (as on hardware). With the old
    Koppile test save's `setting.sav` (Gyro On, Pointer; `build/save_backup/user_test`, copied into a test sandbox
    only) the game draws its pointer cursor, and three moves 4 s apart (+300 x, +200 y, -600 x -400 y counts) move it
    right (~216 px at 1280x720; it is a point on the ground, so not 1:1 with counts), then down, then up-left onto
    the Onion, in step with the moves (presents ~3850, ~3950, ~4050).
  - `mouse_aim=stick`: the camera turns right and back left with +1200 / -1200 x counts.
- Not checked: invert, sensitivity values other than 1, AimCenter in play, and how it feels (owner).

### Vibration (2026-12-08)

- `hid.c`: SendVibrationValue (201) and SendVibrationValues (206, handles and values in two X buffers) go to
  `input_rumble` (`input.c`); GetVibrationDeviceInfo now answers a linear resonant actuator, left or right by the
  handle's side (it answered type 0 before).
- `input_rumble`: the handle's npad byte picks the player (0 or handheld 0x20 = player 1, 1 = player 2); the two sides
  join (the larger amplitude wins: a pad has one strong and one weak motor); low amplitude -> the strong motor, high
  -> the weak one, times `vibration_strength` / 100 (`vibration=0` turns it off; the old build's defaults 1 and 70).
  Sent when it changes, else every 100 ms with 200 ms duration, so a stopped game stops the pad. `gfx_rumble` calls
  `SDL_RumbleGamepad` on that player's pad (`player1_device=keyboard` moves the first pad to player 2, as for buttons).
- Test pad: `KOPPILE_TEST_PAD` now logs the rumble it receives (`[input] test pad rumble lo hi`); the first rumble to
  each pad is logged with SDL's answer.
- **Proof** (Mission stage 1 route plus throws and whistles, `build/tmp/rumble1.log`): right after the title's L+R at
  50 s the game vibrates player 1 at 0.13 / 0.08; the real XInput pad got 5936 / 3598 (= x 0.7 x 65535), SDL said ok.
  The test pad (player 2, plugged in) then received 369 changing values (e.g. 1754 9340, 3343 4972, back to 0 0).
  With an ini of `vibration=0` (`rumble2.log`) the same trigger sends nothing to either pad.
- Not checked: how it feels on a real pad (the owner), handheld/joy-con style handles (the game uses FullKey).

## M5: Koppile features on the new engine

### F1 menu, Controls tab (2026-12-08)

- Dear ImGui 1.91.9 (MIT, from LAS Recomp's copy; `engine/third_party/imgui`, credited in THIRD_PARTY.md) with its
  SDL3 and Vulkan backends. The engine now builds C++ for it (`clang++` from the same llvm-mingw; libc++ linked
  statically, so the exe needs no new DLL: checked with llvm-objdump).
- `runtime/ui/menu.cpp`: F1 opens and closes it (Escape and the window's X close it too). SDL events arrive on the
  window thread (`ui_event`); the frame is built and recorded on the renderer's thread (`ui_draw`, called from
  `render_present` after the game's image is blitted: dynamic rendering into the swapchain image, which now has a view
  per image). One lock keeps ImGui on one thread at a time. While it is open (and until the key or click that closed
  it is released) the game gets no keys, mouse or mouse aim (`gfx_focused`, the relative-mouse grab).
- Controls tab: control scheme, player 1 device, mouse aim mode / sensitivity / invert, camera sensitivity and invert
  X / Y, both dead zones, vibration and its strength: the options the engine already uses. A change is applied at once
  (`input_setting` -> the same parser that reads the file) and written to Koppile.ini (`runtime/ini.c`: the key's line
  is replaced where it is, or added to its section; written through a temp file). The old build's other tabs are left
  out until their features exist in the engine (only options that really work are listed, as in the old menu).
- **Proof** (local window screenshots and logs, `build/tmp/menutest.ps1`: focuses the window, sends keys with scan
  codes, captures the client area):
  - the menu draws over the running game with the values from the old build's Koppile.ini (`menu1_3.png`); keyboard
    navigation walks the rows (`menu4`).
  - F1, Down x12, Up, Space (Vibration off), Down, Space, Left x5, Space (`menu5`): the log shows `vibration=0` and
    `vibration_strength=69..65`; `diff` against the original ini shows exactly those two lines changed.
  - applied live (`menu6`): vibration turned off in the menu at 56 s; the game's vibration after L+R at 80 s
    (`the game vibrates (player 1, 0.13 0.08)`) reached neither pad (in `rumble1` the same trigger did).
  - the Escape that closes the menu no longer reaches the game as Plus (it did in `menu4`: `buttons 0x400` right
    after `closed`).
- Not done: gamepad navigation of the menu, pausing the game while it is open (the old build waits in vi), the
  Display / Graphics / Gameplay / Cheats / Silly tabs, key remapping pages, the old menu's look (docs/settings/
  settings.html), a Mission stage 1 diff after the change (the menu is not drawn while closed; the swapchain gained
  only image views).

### F1 menu, Display tab (2026-12-08)

- `gfx.c` places the window from Koppile.ini at start and whenever the menu changes a display key: `fullscreen`
  (borderless at the desktop mode), `window_width` / `window_height` (the inside of the window, centred in the
  monitor's work area), `window_native` (window as large as the monitor) and `monitor` (0 = primary, then the others,
  numbered as the old build does). F11 or Alt+Enter switches fullscreen for the run without saving it (as the ini's
  comment says). With no Koppile.ini nothing changes: a 1280x720 window, as before (test runs keep their window).
- Menu: a Display tab (first) with Window mode, Window size (Native / 1280x720 ... 3840x2160; a size not in the list
  shows as it is) and Monitor (the connected monitors). Window calls stay on the window thread: the menu pushes an SDL
  event and the window thread re-reads the ini. A drop-down row type (`SEL`) was added for them.
- **Proof** (`build/tmp/menutest.ps1` with a copy of the old build's ini set to windowed 1600x900; local shots
  `disp1_*`, `disp2_*`; this PC has a 2560x1440 primary and a 1920x1080 second monitor):
  - start: `window: windowed on monitor 0, 1600x900 pixels`, swapchain 1600x900.
  - F11: `borderless fullscreen on monitor 0, 2560x1440`, swapchain 2560x1440; F11 again: back to 1600x900.
  - menu Monitor -> Monitor 2: `windowed on monitor 1, 1600x900` (the window moved); Window size -> 1280x720:
    `windowed ... 1280x720`, swapchain 1280x720; Window mode -> Borderless: `borderless fullscreen ... 2560x1440`
    (`disp2_3`: the title screen fills the monitor). `diff` of the ini shows only those keys changed.
- Not done: Alt+Enter's Enter also reaches the game (the game reads keys itself; the old build had the same).

### F1 menu: gamepads, and the game paused while it is open (2026-12-08)

- Start+Back on any pad opens and closes the menu (the old build's combination; once per press, though SDL reports
  both buttons held on both button-down events). While it is open the d-pad or left stick moves, A changes, B closes
  a drop-down or else the menu. Pad events reach ImGui as its keyboard-navigation keys, from the window thread (ImGui's
  own pad support would open the pads on the renderer's thread, and its SDL backend clears its gamepad flag every frame
  when it owns no pad). The game reads no pad while the menu is open, or until the button that closed it is released
  (`read_pad` gets an idle pad; `ui_open` now also waits for pad buttons).
- Pause: the game's presenting thread (`backend_present`, exec.c) keeps showing its last frame under the menu until it
  closes, about 60 times a second, so the game's frame loop stops (the old build waited in vi the same way). Audio keeps
  playing what the game had queued.
- Test pad fix: `vpad_tick` set each scripted press in turn, so a later press of the same button released an earlier
  one in the same tick; only the last press of each button ever happened. Presses are now ORed per button.
- **Proof** (test pad, `build/tmp/menutest.ps1`, local shots `pad1_*`, `pad4_*`, `pad5_*`):
  - Start+Back: `[menu] opened`, `[menu] game paused`; presents drop to 0 draws at 62 a second; two shots 3 s apart
    while open are pixel-identical (title screen water stands still), two shots after closing differ.
  - d-pad Down x2 + A + Down + A: `[menu] monitor=1`, `window: windowed on monitor 1` (pad5; the starting row varies
    between runs: pad4 ended on the Controls tab's sensitivity slider); A on the Display tab's Window size row after
    two Downs opened its list (pad4_2).
  - B: `[menu] closed`, `[menu] game resumed (the paused frame shown 767 times)`.
- Not done: the menu's look (docs/settings/settings.html), key remapping pages, the other tabs.

### Boot hangs fixed (2026-12-08)

- Both intermittent hangs (the black loading screen with 7 draws a present after the audio renderer starts, and
  `thread 8020 yields in a loop from 088fc658` with no present) were one bug: **the game's graphics lock leaked its
  mutex**. Reproduced only with a window (30 headless boots: 0 hangs; windowed, 5 at a time: 3 of 30).
- `KOPPILE_THREAD_DUMP` (new, kernel.c) on the hung boots: thread 8020 in ArbitrateLock on `4af06fa4`, word
  `40008001` (held by the main thread, waiters bit set), while the main thread ran its loading-screen loop holding
  nothing. The mutex belongs to the lock object `4af06f68` (MutexType at +0x2c).
- The lock (main+0xa2d108) reads a mode word (+0x40) to pick a spinlock (mode 1, +0x10) or the mutex (+0x1c); the
  unlock (main+0xa2d158) reads the word again to pick what to release; the switch (main+0xa2d094; 3 calls a boot:
  0, 1, 0, from one thread) changes the word while holding the current mode's lock. A thread that was *waiting* on
  that lock during a switch is handed it with the new mode in the word, and its unlock then releases the other lock:
  the mutex stays held for good. On the console the two threads share core 0 at the same priority, so the switch's
  lock / set / unlock never interleaves with another lock; here every guest thread is a host thread.
- Fix: the lock is patched (engine/tools/patches.py PATCHES, first instruction) to `game_gfx_lock` (hooks.c), which
  takes the lock the mode names, re-reads the mode, and if it changed releases that lock and goes again. Once held, the
  mode can't change (the switch needs that lock), so the game's own unlock matches. Logged as `[hooks] graphics lock:
  mode A -> B while waiting for it` (first 8). Game addresses in `game_addresses/patches_v1_1_3.h` (GFX_LOCK...).
- **Proof:** an A/B with the race window widened (a test-only 300 us hold after taking the lock, since removed):
  without the re-check 3 of 10 boots hung, all with the same dump; with it 20 of 20 came up and the retry fired 12
  times. Then the committed build, normal: **50 windowed boots in a row (5 at a time), 0 hangs**, and in 1 of them the retry fired on its own (a boot
  that would have hung); an earlier build of the fix also went 50 of 50.
- `engine/tests/fntest_host.c` stubs `rt_hook` and `game_gfx_lock` (the patched function pulled hooks.c, and with it
  the kernel, into the test host: duplicate `rt_svc`).

### F7 performance overlay (2026-12-08)

- `runtime/ui/overlay.cpp`, drawn with the menu's ImGui (background draw list: under the F1 menu) to the design in
  `docs/settings/fps-overlay.html`, its pixels at 1280x720 times window height / 720 times `overlay_size`. F7 cycles
  Off / Compact / Detailed and saves `show_fps`; the Display tab has Performance overlay, corner, size, opacity.
- Compact: status dot and FPS (green >= 95% of the target, yellow >= 80%, red under). Detailed: FPS, 1% and 0.1% lows
  over 10 s, the frame-time graph of the last 2 s against the dashed target, then KOPPILE: Game (presenting thread's
  busy time minus recording), Graphics (recording), GPU (Vulkan timestamps around a frame's commands); THIS PC: CPU %
  and GPU % as 10 s sparklines (GetSystemTimes; the "GPU Engine" 3D counters), VRAM (DXGI, against the budget), RAM.
  The target is 60 / the game's present interval. A log line every 10 s carries the numbers it shows.
- Fonts: Fredoka 600 and Nunito 800 (OFL; the old build's `menu_fonts_koppile.h`, included where it is) now load into
  ImGui at 2x and are drawn at the display scale; the F1 menu uses Nunito too.
- **Proof** (local shots `build/tmp/ovt_*`, `ovu_*`, title screen at 1280x720, a scratch ini): F7 -> compact card top
  right (`30 FPS`); F7 -> detailed, 284 x 367 px as designed, numbers matching the log line (`30 FPS (target 30),
  lows 25 / 24 ... game 20.8, graphics 9.0, GPU 2.0 ms; CPU 38%, GPU 13%, VRAM 0.57 GB`); F1 draws over it; F7 -> off
  and `show_fps=0` in the ini.

### F1 menu: the settings.html look (2026-12-08)

- `menu.cpp` draws the design in `docs/settings/settings.html` at its 1280x720 pixels times the largest 16:9 box in
  the window: the dimmed game, the handheld (cream body, accent trim, bezel, LED, grille, notch), the screen (gradient,
  26 px grid, scanlines), the "Settings" banner, tabs (Display, Controls), the panel of 48 px rows (segmented choices,
  switches, sliders with their value, drop-downs as the design's boxes with a styled list), and the footer (accent
  swatches, key hints F1 / Q E / Esc). Fredoka / Nunito as in the design.
- Accent: `[Settings menu] accent=#rrggbb` (the old build's key); the swatches set it. `ini.c` now ends a value at
  `#` or `;` only after a space (it cut `#3ad8ff` to nothing).
- Keys and pads: each row is one stop (`ImGuiButtonFlags_EnableNav`; ImGui 1.91.9 leaves invisible buttons out of
  navigation): Up / Down row by row, Left / Right change a choice, slider or switch (the focused row owns the arrows),
  Space / A flips a switch, steps a choice or opens a list. Q / E or the shoulder buttons change tab. Opening the menu
  or changing tab focuses the first row, so a key script always starts at the same row now.
- **Proof** (`build/tmp/menutest.ps1`, scratch ini, local shots `mlook*`, `mkeys5_*`, `mring_1`): F1, Down x3, Right x2,
  Down, Space, Down, Space, E, Left, Down x4, Space, Down, Right x2 gives in order `show_fps=1`, `show_fps=2`,
  `overlay_corner=2`, `control_scheme=controller`, `mouse_aim_invert_y=1`, `camera_sensitivity_x=11`, `=12`, and the
  ini holds exactly those; the overlay moved to bottom left under the menu. `accent=#ffb347` recolours the whole menu.
- Not done: the CRT open / close animation, tab icons, the custom accent colour picker, the tabs whose features don't
  exist yet (Graphics, Gameplay, Cheats, Silly, Extras), key remapping pages. Pad shoulders / A / d-pad were not run
  with a real pad this time (same paths as the keys).

### Launcher integration: the engine plays from the old build's game folder (2026-12-08)

- `koppile_engine --game <folder>` (the launcher's `build\recomp`): works in that folder, so it reads its `Koppile.ini`
  (the same file the old build and the launcher's Settings page write), loads `Koppile_data\exefs` and `romfs`, and
  the account save is `Koppile_data\save\user` itself (no copy; `fs.c` `g_user_save_dir`). The SD card and system
  saves go to `Koppile_data\engine`. The log is `koppile_engine.log` there (unless `KOPPILE_LOG_FILE`).
  `KOPPILE_SANDBOX` still wins, for tests.
- Launcher: `KOPPILE_ENGINE=<koppile_engine.exe>` makes Play start it with `--game <game folder>` (and the "closed by
  itself" message names koppile_engine.log). A switch for testing: players have no engine in the package yet.
- **Proof** (on `build/oldsave`, a copy of the old build's folder; the owner's own save not used): the engine took the
  ini's 2560x1440 fullscreen and showed the Story save select with slot 1 **Day 36, 2026/12/08 06:49**, slots 2 and 3
  Day 20 / Day 22, the old build's save as it is (local shot `build/tmp/game2_1.png`); the 178 save files have the
  same md5 after both runs. Launcher test mode (`KOPPILE_LAUNCHER_TEST`, work folder whose `recomp` is a junction to
  that copy, `postMessage('play')`): it started `koppile_engine.exe --game "...\recomp"`, which opened that save.
- Not done: KoppileSetup does not ship the engine (its game code is built from the player's dump by `engine/tools/gen.py`
  and `engine/build.py` with MSVC; the package's pipeline only knows the old build's llvm-mingw path), so the page has
  no engine choice yet. That is the M7 switch-over work. Saving through the engine into the old build's folder was
  shown with a copy earlier ("Saves both ways"), not again here.

### Game patches: 60 / 120 FPS the old way (frame_mode=legacy60) (2026-12-08)

- `engine/runtime/patch.c` reads the same `patches/fps60.txt` as the old build (`frame_mode=legacy60` in Koppile.ini;
  `fps_mode=120` applies the group twice over). Every old word is checked first, one mismatch skips the group.
  - `main` lines (80): words in memory (the generated code reads literal pools at run time, so writing them works).
  - `imm` lines (60): constants built into the code. `engine/tools/patches.py imm_sites()` lists them from
    `patches/*.txt` and gen.py emits, after each site's instruction, a run-time value `rt_imm[k]` (0 = the game's):
    vmov.f32 #imm takes the new value, movt the new top half, vldr s is multiplied by a factor. gen.py stops if a
    site is any other instruction; patch.c decodes the constant each site has before setting it.
  - `swap 1`: presents every 1/60 s (1/120 s at 120: `g_pace_hz` in nvn/exec.c). The F7 overlay's target follows.
  - `frames 2`: `engine/runtime/frames.c` (new code, from the behaviour written down in docs/research.md and
    docs/progress.md): a hook on the named tuning value constructor (GA PARAM_CTOR) notes objects; a thread
    multiplies the integer frame counts (x2 / x4), converts the camera smoothing coefficients, divides the step of
    animations called through class tables (GA ANIM_CTRL, by `dispatch_override`), and sets the creatures' stuck
    check to 1/(900 mul^2). Addresses in game_addresses/patches_v1_1_3.h.
  - Any other `frame_mode` (`interp`, the owner's current one) is not on the engine yet (M6): 30, and the log says so.
- **Checked:** the group applies whole at 60 and 120 (all 140 old words matched, so the constant decoding is right);
  11 named frame counts multiplied at the title. Headless (no renderer): 58-59 presents a second at 60, 30.0 at 30.
  10 of 10 normal boots good after the regeneration (`boots.ps1 -Tag reg60`).
- **Not good enough yet: speed.** Windowed at 60: 32-38 presents a second; headless at 120: about 50. The game's
  thread does the game's update and then records the frame's Vulkan commands (about 10 ms at the title), one after the
  other; and the game's NVN calls cost about 15 ms a frame across threads (`KOPPILE_NVN_PROFILE=1` at 120:
  ~15,000 BindUniformBuffer and ~15,000 BindBlendState a frame). Recording on its own thread and cheaper NVN
  procedures are M6's budget work. Below the target rate the game simply runs slow (each step is 1/60 s of game time).
- **Not measured:** game time against wall time at 60 (leader speed, mission timer, creatures' rests) as
  docs/progress.md did for the old build. The words are the old build's, but frames.c and the imm path are new code.
  Measure once the engine holds 60.
- `[nvn] N presents a second` is logged every 10 s now (for runs nobody watches).

### Frame budget: drawing on its own thread (2026-12-08)

- **Sampling profiler:** `KOPPILE_SAMPLE=<file>` (kernel.c) samples every guest thread's host instruction pointer each
  millisecond; `python engine/tools/samples.py <file>` names the functions (llvm-nm on the exe; game code is
  `f_<guest address>`). At 60 on the title, the game's main thread: `walk` + `draw` + the AMD driver about 28%
  (recording the frame's Vulkan commands), `raw_rec` 8% (recording each NVN command), `nvn_proc` 7% (the call thunk),
  then the game's own functions, none over 4%.
- `nvn_proc` did a locked increment on a shared counter at every NVN call (only to log each procedure's first call):
  now read first. 35 -> 36.6 presents a second.
- **Render thread** (`nvn/exec.c`): submitted lists and presents go into a queue that one thread draws in order, as the
  console's GPU does (the game builds frame N+1 while N is drawn). A fence (`nvnQueueFenceSync`, and the sync of
  `nvnWindowAcquireTexture`) is the queue position when placed; `nvnSyncWait` (with its timeout) and `nvnQueueFinish`
  really wait for it now. A present lets one frame be in flight; pacing stays on the game's thread. The F1 menu waits
  for the queue before showing the paused frame. `raw_rec` no longer frees a record it outgrew (the render thread may
  still read it; kept, see the shortcut note). `KOPPILE_RENDER_THREAD=0`: the old way, for comparing.
- **Measured** (windowed, presents a second from the log): title at legacy 60: 36 -> **59**. Story area (sandbox copy
  of the day-35 save): legacy 60 holds **57-60** (dips to ~50 while loading), normal 30 holds 30, legacy 120 about
  **70**. Frames dumped by the renderer (title, Story area after landing, local only) look right.
  **30 of 30 windowed boots good** (`boots.ps1 -Tag rthr -Env KOPPILE_HEADLESS=0`).
- Not checked: the F1 menu with the render thread (needs key presses into the window while the owner uses the PC);
  120's remaining limit (next: sample again at 120 in the Story area).
- **Game time = wall time at legacy 60** (`KOPPILE_GAMECLOCK=1` logs GameTimerMgr's clock, elapsed fraction x minutes,
  every 5 s; instance through the GOT slot GA GAMETIMER_GOT). Story area, day clock (18 min), windowed: at 30,
  **1.000** game s a real s; at legacy 60 (59.7-60.1 presents a second), **0.990-1.000**. Not measured on the engine:
  the leader's and creatures' speeds, and 120 (it runs about 70 there, so its clock runs at about 0.6).
- Sampled again at legacy 120 in the Story area: the render thread records for 12.8 ms a present (120 needs under
  8.3: `draw` per call, about 7 us for 1,800 draws); the game's thread is about 78% busy, the biggest single item
  `rec` (each NVN command's record: scattered heap records, about one cache miss each) at 11%.

### Launcher v2 (2026-12-08)

- `launcher/launcher.html` now has the approved v2 look (`docs/launcher/LAUNCHER_V2_PROMPT.md`): wooden tiles, a sign
  on ropes for Mods / Saves / Settings, local fonts, the status pills (game files, build, last save slot and day from
  `files.cpp`). New icon `art/icon-flat.svg` -> `art/icon.ico` (`tools/make_icon.py`, 16-256 px) on the launcher,
  the setup (`make_package.py` uses `build_launcher.icon`), the old build's exe (`pipeline.py`) and the engine's exe.
- **Checked:** `tools/build_launcher.py` builds; in test mode the page loads with 4 tiles and the real pills ("Game
  files: found", "Build: ready", "Last save: Slot 1 · Day 35"), and the Settings sign drops with the real settings.
  Before/after shots in `build/shots/launcher_v2/` (local).
- **Not re-checked tonight:** a full pick-files -> build -> play run (hours on this PC), controller navigation with a
  real pad, and the icon on the taskbar / shortcuts (needs an install).

### F1 menu: CRT animation, icons, accent picker, Extras (2026-12-09)

- **CRT open / close** as settings.html's keyframes (crtOpen 0.55 s, crtShut 0.4 s, the line and its glowing centre,
  the device's 0.35 s slide / scale and 0.25 s fade, the dim's 0.3 s fade), each segment eased with the design's CSS
  cubic-bezier curves. Done on the built ImGui frame: the dim and the device go to the background draw list, the CRT
  line to the foreground list, and after `ImGui::Render` the window lists (the screen's content) are squashed toward
  the screen's middle and brightened (CSS `brightness()` on vertex colours), then everything moves and fades with the
  device (vertices and clip rects). Closing keeps drawing for 0.73 s while the game already runs again; open lists
  and the picker close with it.
- **Tab icons**: the design's seven SVG icons as ImGui paths (lines, cubic Béziers, arcs), plus the three Extras card
  icons.
- **Accent picker**: the colour box after the six swatches opens ImGui's colour picker above it (hue bar, RGB fields
  for keys / pad); the menu recolours live, and `[Settings menu] accent=#rrggbb` is written once when the picker closes
  (not on every drag: the ini is on a spinning disk).
- **Display tab**: Motion smoothing (Off / On / Legacy = `frame_mode` off / interp / legacy60) and Legacy frame rate
  (`fps_mode` 60 / 120; another value in the ini shows as it is), where settings.html puts frame rate and smoothing.
  Both are read once at start (interp.c, patch.c), so the tab's note says they apply when the game is started again.
- **Extras tab**: the three "Coming soon" cards (Multiplayer, 3D Gallery, VR Mode), no input, as in the design.
- **Left out on purpose:** the Graphics, Gameplay, Cheats and Silly tabs. The engine has none of their features yet
  (render scale, AA, filtering, text speed, HUD toggles, Pikmin limit, cheats, sizes): a tab of switches that do
  nothing would be faking it (the settings prompt's rule). They come with the features. Key remapping pages also not
  done (the ini's [Keys] / [Gamepad buttons] are named in the Controls note).
- **Proof** (`build/tmp/menutest.ps1`, now with `click=x,y` steps; scratch inis; local shots `crt_*`, `pick_*`,
  `pick3_*`; 2560x1440 borderless):
  - shot 0.2 s after F1: content mid-open (stretched, brightened, the line across the middle); 1.5 s: settled. 0.15 s
    after Escape: the bare screen with the line; 0.4 s: content a sliver, device starting to move.
  - Q -> Extras shows the cards; E, Down x3, Right: `[menu] frame_mode=interp` and only that line changed in the ini.
  - click the colour box, click in the picker: the menu recolours; Escape: `[menu] accent=#29b9dd`, the only ini change.
  - a crash found on the way and fixed: `ImGui::ClosePopupToLevel(0)` with no popup open reads past its stack
    (closing during the open animation hit it; now called only when a popup is open). Then five open / close cycles,
    three of them closed 0.05-0.3 s into the open animation, one with the picker open (saved `#58909e`): no crash.

### M5: settings v2 (2026-12-09)

The F1 menu redrawn to `docs/settings/settings.html` (`runtime/ui/menu.cpp`, ImGui draw lists, 1280x720 logical,
scaled): cream device with KOPPILE, LED, slots and side buttons; accent bezel, dark line and arc recoloured through the
design's `frameVars` maths; the strawberry emblem (`art/icon-flat.svg`) drawn as paths in a glossy button; grid,
scanlines, glare and vignette over the screen. Fonts are baked again for each window scale at the CSS em sizes (the
font's head/hhea ratio), so text is crisp at 720p, 1080p and 1440p. F1, Esc, Q/E, LB/RB, Start+Back, the pause, the CRT
animation and the six accents are as before. New ini keys are written with a comment the first time
(`ini_set_note`); no existing key renamed or moved.

Wired (work now):

| Tab | Row | Key | Applies |
| --- | --- | --- | --- |
| Display | Window mode (Windowed / Borderless / **Fullscreen**: new, exclusive, closest display mode) | [Display] fullscreen 0/1/2 | now |
| Display | Window size, Monitor | as before | now |
| Display | Aspect ratio 16:9 / **Stretch** (the present blit fills the window) | [Display] aspect (old build's key) | now |
| Display | **Brightness** 0-100 (the old build's curve c^(2^(-0.8 b)), a small present pass; 50 = the plain blit) | [Display] brightness | now |
| Display | **VSync** (on: FIFO; off: mailbox, else immediate) | [Display] vsync, default 1 | now (swapchain remade) |
| Display | Motion smoothing, Legacy frame rate, overlay rows | as before | as before |
| Gameplay | **Pause when window loses focus** (only after it once had focus; `KOPPILE_NO_FOCUS_PAUSE=1` for test runs) | [Gameplay] pause_unfocused, default 1 | now |
| Graphics | Graphics backend: Vulkan (the only one) | - | - |
| Controls | Control scheme, Player 1 device, mouse aim, camera, dead zones, vibration | as before | as before |

Coming soon (greyed, can't be changed; what each needs):

| Row | Needs |
| --- | --- |
| Aspect: Ultrawide | the game's projection and HUD widened (a patch), not just a stretched image; the cameras' aspect is found but rebuilt every frame from an upstream value (see Blocked) |
| Include overlay in screenshots | the screenshot path to grab after `ui_draw` |
| Render scale, Anti-aliasing, Texture filtering | render targets made at a scale (M6 resolution work); an AA pass; a sampler override in `vk.c` (anisotropy comes from the game's sampler today) |
| Shadow quality, Draw distance, Depth of field, Bloom | game patches (finding the parameters) or skipping the passes in the NVN translation |
| Texture packs | a texture hash and a replace path in the upload code |
| Text speed, Subtitles, Skip seen cutscenes, HUD toggles, Pikmin limit | game patches |
| Language | `misc.c` GetLanguageCode is fixed to en-US; it needs the ini read there and a restart (old build key `language`, numeric) |
| Remap buttons | remapping pages (the ini's [Keys] / [Gamepad buttons] already work by hand) |
| Button prompts | the game draws its own glyph textures: needs texture replacement |
| Cheats tab, Silly tab, Open save manager | game patches each; the save manager is the launcher's |

Proof (`build/tmp/menutest.ps1`, scratch inis in `build/tmp/v2/`, shots local):
- Side by side with `settings.html` rendered headless (Edge) at 1280x720: Display (cyan), Cheats (pink) match in
  layout, sizes and colours; the differences are on purpose (Coming soon tags, our wired values).
- All six swatches clicked: `[menu] accent=` each, frame, arc, side buttons and emblem recoloured.
- Keyboard: Down/Right on Display: `aspect=stretch`, `brightness=70` (image brighter after closing, stretched),
  `vsync=0` then `swapchain ... immediate (no vsync)`.
- Focus: the Windows key: `window lost focus`, `game paused: the window lost focus`, resumed on focus.
- Test pad in the Story area: Start+Back opens, RB x2 to Gameplay, D-pad moves (greyed rows skipped), B closes.
- Mission stage 1 (yellow accent): Silly tab, F1 closes, the stage runs on.
- 1920x1080 and 2560x1440: text and shapes crisp. `fullscreen=2` at 1920x1080: `exclusive fullscreen on monitor 0`.

## M6: High frame rate the LAS way

### Frame interpolation on the engine (frame_mode=interp) (2026-12-09)

- `engine/runtime/nvn/interp.c` / `.h` are LAS Recomp's `runtime/nvn/interp.c` (MIT, Peiikai; ReTri has the same
  file), adapted: `KOPPILE_INTERP_*` switches, Windows locks, Koppile.ini `frame_mode=interp`. vk.c gives it each
  draw's key (program, arguments, target size), its uniform buffers (`ubo_copy`: logged with the frame, blended copies
  in a replay), the frame's lists to replay from the state at its first list, and GPU times by kind; objects.c holds
  pool and program frees off a running replay. The game steps at 30; in-betweens are the frame's lists run again
  with blended uniforms, into the game's own targets.
- **Presenting (exec.c), not LAS's way:** LAS's adaptive latency (`interp_schedule`) assumes a presenter thread of its
  own. Ours is the render thread, so its sleeps delayed the next frame's lists and the latency it learnt only grew
  (79 ms, the game dragged to 16 a second). Now: each image (the frame's own and its in-betweens) is copied into a
  ring of 6 held images (vk.c `render_hold`) and shown at its time by the render thread between queue items and
  between a replay's lists (`show_due`, `pace_poll`), so it keeps drawing meanwhile. In-betweens at
  s + E + m D/(n+1), the frame's own image at s + D + E (s: the game's present, D: its interval). n is the most the
  budget allows whose slots a replay (measured) can reach. When the display is a whole multiple of the game (60, 120,
  180, 240 Hz), n + 1 divides it, so every image is on a vsync. E is extra latency for all images alike, from the
  render thread's smoothed lag behind the game: up at once, down after 2 s, at most half a game frame. With
  interpolation on, the game has two presents in flight. `[pace]` logs the gap median / p99 between images handed to
  the window every 10 s; `KOPPILE_PACE_TRACE=n` logs n shows; `KOPPILE_INTERP_HZ=<hz>` pretends a refresh rate.
- **Proven, Story area (day-35 save, windowed, this PC's 180 Hz display):** draws matched **99.9%** (1,600 a frame, 0
  cuts; `measure` mode the same). The game holds **30.0** a second, game clock **1.000** (`KOPPILE_GAMECLOCK=1`),
  60 images a second (1 in-between a frame), gap median **16.67 ms, p99 1.13-1.17x**, max 20.5 ms. At
  `KOPPILE_INTERP_HZ=144`: clock 1.000, median 16.65, p99 1.16x. Dumped images (landing cutscene; the Story area
  with the camera turning, local only) show in-betweens sitting between their neighbours with no doubled edges.
- **Not met yet:**
  - **More than 1 in-between:** the budget allows 1. The render thread is ~15 ms behind the game's present (still
    drawing the frame's 1,600 draws) and a replay costs 11-13 ms of render-thread CPU (GPU only 2.2 ms).
  - **60 Hz is borderline:** at `KOPPILE_INTERP_HZ=60`, lag 16.6 + replay 13.3 ms is right at the limit, so the budget
    flips 0/1 and p99 is 2.1x.
  - Both need item c, the per-draw cost (render thread under 8 ms a frame).
  - **Not checked:** a real 60/120/144 Hz monitor (only the slot counts are simulated; the display is FIFO at 180),
    true display times (we time when images are handed to the window), and Mission stage 1.
- **Regression check, interpolation off (same Story route, 3 runs):**
  - 2 runs reached the area at 30.0 with clock 1.000.
  - 1 run stopped presenting at about present 3000, in the ship scene (the log goes on: clock lines and no presents).
    It had no thread dump, and the 2 reruns with `KOPPILE_THREAD_DUMP=150` didn't hang.
  - Unknown whether it is new: with interp off, the new code only adds `pace_note_present` and an `interp_wanted()`
    call on the game thread.
  - **Next run:** repeat that route about 10 times with `KOPPILE_THREAD_DUMP` (and once with `KOPPILE_INTERP=on`)
    before building on it.

### Render-thread budget, and interpolation at 120 (2026-12-09)

- **The interp-off stall from last night:** the Story route with interpolation off, 12 more runs (3 at a time, each
  with its own sandbox copy, `KOPPILE_THREAD_DUMP=125,150`): **12 of 12** reached the Story area (about 1,600 draws a
  present, clock 1.000). With the 2 reruns before, 1 stall in 15 runs, not reproduced since. Left as a watch item; a
  thread dump is the next step if it shows up again.
- **Where the render thread's time went** (`KOPPILE_VK_PROFILE=1` now logs the draw parts and the MB copied every 100
  presents). Legacy 120 in the Story area, before: 10.1 ms recording a present, 83 presents a second; of it, copying
  guest data into the ring took the most: vertices 2.8 ms, indices 2.0 ms (40 MB a present), then descriptors 1.4 ms
  and Vulkan calls 1.4 ms.
- **Changes (vk.c), each measured on its own:**
  - Sampler lookup hashed (was a linear `memcmp` scan for every texture of every draw); the pipeline key hashed a word
    at a time (byte-wise FNV over 512 bytes). 10.1 -> 9.7 ms.
  - u16 / u32 indices copied as they are (Vulkan's restart index is all ones, as ours), once a frame per (address,
    count, type), with the lowest / highest vertex found in the same pass. That pass vectorizes now (masked min / max:
    clang refused the conditional form). Reading the guest's cold index memory was the cost, not writing the ring:
    halving the bytes alone made it slower (2.4 ms). Indices 2.0 -> 0.4 ms; 9.7 -> 8.1 ms.
  - Dynamic state, the pipeline and the zero vertex buffer set only when they change in the command buffer (every
    pipeline has all of it dynamic). Calls 1.55 -> 1.0 ms; 8.1 -> 7.2 ms.
  - **Geometry for the whole game frame:** vertices and indices go into one of 3 geometry rings (64 MB each), kept
    from a game frame's own draws through its in-betweens (`render_geo_next` after each game present). The frame's
    draws share copies across command buffers, and a replay copies no geometry. Replays also draw the frame's own
    vertices now, not whatever the game wrote since. A ring is reused only after the GPU has done the last submission
    that could read it (submission numbers per frame slot); if that submission isn't made yet, the frame copies as
    before (logged). 7.2 -> **6.4 ms**, 18 MB copied a present.
  - Result at legacy 120, Story area: **6.4 ms recording a present (target under 8), 110 presents a second (was 83)**,
    0 draws skipped. A Story-area frame at 30 against the old exe: the same picture (4% of pixels differ: the
    animated Onion, rain, small character and camera offsets; local shots `build/tmp/cmp_*.png`).
- **Interpolation pacing (exec.c):** with replays at ~4.5 ms, 120 Hz got its 3 in-betweens, but p99 was 2.1-2.3x:
  the first in-between of each frame came 4-7 ms late (`KOPPILE_PACE_TRACE`, now with `KOPPILE_PACE_TRACE_FROM=<present>`
  to start in the area). It was queued only after all 3 replays, and the third ends after its slot. Now each
  in-between is queued as its replay ends (`pace_pend`), and a due image goes out between draws, not only between lists.
- **Proven, Story area (day-35 save, windowed on this PC's 180 Hz display, `KOPPILE_INTERP_HZ` for the slot count):**

  | display | images a second | in-betweens | gap median | p99 | max | clock | matched |
  |---|---|---|---|---|---|---|---|
  | 60 | 60 | 1 | 16.63 ms | 1.12-1.14x | 26 ms | 1.000 | 99.9% |
  | 120 | 120 | 3 | 8.34-8.38 ms | 1.26-1.36x | 17.6 ms | 1.000 | 99.9% |
  | 144 | 120 | 3 (the cap) | 8.34-8.37 ms | 1.27-1.41x | 16.4 ms | 1.000 | 99.9% |

  The game holds 29.9-30.1 a second; 0 late, 0 skipped; a replay 4.1-5.2 ms of render-thread CPU, 1.3-1.9 ms GPU.
  Five images in a row dumped at 120 (local): each differs from the next by a similar amount (no repeated image, no
  single jump), and no doubled edges, but the camera was nearly still.
- **Not checked:** a real 120/144 Hz monitor (the display here is FIFO at 180; we time when images go to the window),
  Mission stage 1, ghosting with the camera moving, the F1 menu with interpolation on, the game thread's `rec` (11%
  of the game thread at legacy 120 last time; legacy 120 now runs 110 a second, so that thread is the limit there).
- Testing note: `build/tmp/storyruns.ps1 -Exe <exe> -Count n -Parallel k -Tag t -Env 'A=1|B=2'` runs the Story route
  windowed. Variables set with `-Env` stay set for the next run in the same PowerShell call (a `KOPPILE_VK_DUMP` left
  over overwrote a dump once), so give each run every variable it needs or use separate calls.


### Mission stage 1, and displays that aren't a whole multiple of 30 (2026-12-09)

- **Mission stage 1 with `frame_mode=interp`** (the Mission route, windowed, `KOPPILE_INTERP_HZ=120`, 2 runs): draws
  matched **99.9%** (1,125 a frame), the game at 30.0, clock **1.000** (the stage timer running: 1.2 of 7 min at 190 s),
  120 images a second, gap median 8.26-8.29 ms, **p99 1.22-1.31x**. At 60: p99 1.09-1.12x. So it holds outside the
  Story area too.
- **144 Hz was not really even:** 3 in-betweens gave 120 images a second, timed on a 120 grid. A real 144 Hz screen
  shows that as one image held for 2 vsyncs in every 5 (judder); our hand-off times couldn't show it. Now (exec.c
  `interp_present`), a display that isn't a whole multiple of the game gets images on a fixed grid of its vsyncs
  (every k-th one, k as small as the budget allows), each blended at its own place in the frame's window; each grid
  point is used once, so drift neither skips nor repeats a vsync; the frame's own image is shown only when a point falls
  on it. 144 Hz at 30: 4 or 5 in-betweens a frame (k = 1, 144 a second) or 2-3 (k = 2, 72 a second). Whole multiples
  (60, 120, 180, 240) keep the old path. Up to 5 in-betweens now (was 3), so the held-image ring is 16 (was 6).
- **The budget flickered** at 180 Hz: its per-frame estimate went 4/5/4 (173 changes in 200 s), each flicker one frame
  at half the images. A change now has to hold: down after 8 frames, up after 60 (interp.c). Then 19 changes, all at
  loads. The render thread's share of the budget is 80% of the frame now (was the GPU's 85/92%).
- **The pacing's own try/backoff** (exec.c, every 10 s `[pace]` window): over 1.6x p99 takes one in-between off
  (windows with a gap over 50 ms are loads or hitches and don't count); one more is tried after 20 s clean, the wait
  doubling after each failed try up to 480 s; for whole multiples it skips counts that change nothing (180 Hz: 1, 2, 5).
  Needed because 5 in-betweens at 180 Hz fit the budget's estimate but were late in clumps on this PC (GPU-bound: 0.8 ms
  waiting for it a present; p99 2.5-2.9x with all 180 images made).
- **Proven, Mission stage 1, one game at a time** (two at once share the GPU and aren't a fair test):

  | display | settles at | images a second | gap median | p99 | clock | matched |
  |---|---|---|---|---|---|---|
  | 60 (simulated) | 1 in-between | 60 | 16.64 ms | 1.09-1.12x | 1.000 | 99.9% |
  | 120 (simulated) | 3 | 120 | 8.33-8.40 ms | 1.25-1.27x | 1.000 | 99.9% |
  | 144 (simulated) | 5 when it fits, else 2-3 | 144 / 72 | 7.04 / 13.90 ms | 1.26x / 1.08-1.16x | 1.000 | 99.9% |
  | 180 (this PC's display) | 2 (5 tried, too uneven here) | 90 | 11.09 ms | 1.14-1.20x | 1.000 | 99.9% |

  Decision (no one to ask tonight): even pacing beats more images. 72 even on a 144 Hz screen (every image 2 vsyncs)
  instead of 120 that judders; 90 even at 180 instead of 180 in clumps. The retries pick the higher rate on a PC where
  it fits.
- **Not checked:** real 144 Hz and 60 Hz screens (the counts are simulated on the 180 Hz FIFO display, timed at hand-off),
  ghosting with the camera moving (next), the F1 menu with interpolation on. For displays that aren't whole multiples
  the retry steps by one even when that changes nothing (144: 4 is the same as 3), so a retry there takes one extra wait.

### Ghosting check with the camera moving (2026-12-09, partly done)

- 12 images in a row at 120 Hz in Mission stage 1 with the captain walking (`lstick` held, `KOPPILE_VK_DUMP`, local
  `build/tmp/ghost/`): the in-betweens sit between their neighbours with no doubled edges. But the camera only moved a
  little over those 100 ms, and the first 5 images were pink frames (above, not interpolation's), so this isn't the full
  check yet. Mean change between images varies (6-25 of 255), worth a look once the pink frames are fixed.
- Debug aids added (vk.c, all off by default): `KOPPILE_VK_LOG_3D=1` (each 3D-texture lookup once a present),
  `KOPPILE_VK_LOG_LAST=1` (each present's last fragment shader), `KOPPILE_VK_NO_DEDUPE=1` (every uniform copy fresh).
  Scripts (local): `build/tmp/ghost/tint.py <dir>` (mean colour per dumped image, flags pink), `sheet2.py`, `half.py`.

### Ghosting check with the camera turning, and two fixes it found (2026-12-09)

- The input script takes `rstick=<x>/<y>` now (`runtime/input.c`, as `lstick=`). Route: the Mission route plus
  `115-400:lstick=0/32767;118-400:rstick=32767/0` (the captain walks while the camera turns all the time).
- **Found: turning the camera turned interpolation off.** 410 "camera jump" cuts in 30 s (almost every frame from the
  moment the right stick went on), and the pacing's backoff took the in-betweens down to 0 (30 images a second). The
  camera's translation moved steadily (elem 3: -456.6, -420.6, -381.3, -339.2), but a jump is "moved further than
  2.5x the frame before", and draws whose partner was new last frame (objects coming into view while the camera
  turns: 40-140 a frame) have no "frame before": their copy of the camera block counted as a jump, and one is enough
  for a cut. **Fix (interp.c):** a shared block's (slots 0-1: camera, pass, light) jump counts only with history
  (`snap` 2 = jumped without history, then cleared); without history the copy follows its light class or blends like
  the others. A real cut still jumps in every draw that has history. Turning: 410 cuts in 30 s -> 12-16 in 2 min.
- **Found: a try of more in-betweens was judged on its own ramp.** The budget steps its count up only after 2 s, so
  the first 10 s `[pace]` window after "trying 3" was partly at 1 in-between; those 16.7 ms gaps read as 2.08x of the
  8.4 ms median (max gap 19 ms, 0 late) and the try was backed off. **Fix (exec.c):** a try's first window is not
  judged. (First tried: not judging any window where the budget's count changed. At 144 Hz that is every window, so
  the backoff never ran: replaced.)
- **Proven, Mission stage 1, camera turning, one game at a time:**

  | display | images a second | gap median | p99 | max | clock | matched | cuts while turning |
  |---|---|---|---|---|---|---|---|
  | 120 (simulated) | 120 (3 in-betweens) | 8.33 ms | 1.22-1.24x | 11.6-13.1 ms | 30.0 game frames/s | 99.5-99.8% | 16 camera, 10 load/hitch in 2 min |
  | 144 (simulated) | 86-91 (grid 144 / 72) | 13.6 ms | 1.09-1.13x | 19.7-29.4 ms | **0.993-1.000** | 99.5-99.8% | 15 camera, 1 hitch in 2 min |

  Ghosting: 16 images in a row at 120 Hz dumped while turning (local `build/tmp/ghost/turn/`, sheet `turn_sheet.png`):
  each differs from the next by a similar amount (sampled mean abs difference 10.7-10.9 for 9000-9003, then 18-25 as
  the turn sped up; no repeated image, no single jump), and the 8-image sheet (centre crops) shows no doubled edges on
  the leaves, stems, Pikmin or cursor ring. Script: `build/tmp/ghost/seqdiff.py <dir>` (local).
- Those 120 Hz runs had the first version of the try-judge fix. Rechecked with the final version (and the record
  slabs below), 120 Hz, 260 s turning: 3 in-betweens from the start of the stage to the end, **1,195-1,202 images per
  10 s, p99 1.21-1.29x**, clock **0.997-1.000**, 99.5-99.8% matched, 0 late. That run never needed a try, so the
  final rule ("a try's first window is not judged") hasn't been seen judging a real try yet: the 2.08x case it fixes
  is the earlier run's. The pink frames (Blocked) showed up again in this run at presents 11003-11014, so they are not limited
  to 3600-3660: 6 of 16 dumped there.
- The remaining camera-jump cuts while turning (about 1 every 8 s) weren't looked at one by one: real camera
  recentres (the game snaps the camera behind the captain) are expected.

### The game thread's `rec`: command records packed per page (2026-12-09)

- Each NVN command's host record was its own `calloc`, found through the token's slot: consecutive commands sat far
  apart in host memory (about one cache miss each). Now (`nvn/cmdbuf.c`) each 64 KB page of the game's command memory
  has a slab of 128-byte record slots, one per 8-byte token, so a list's records lie in order like its tokens. A record
  over 128 bytes (header 80) is a heap record as before; reuse in place is unchanged (the same tokens come back each
  frame), so the render thread's reading is unchanged too. 32 pages, **34 MB** of host memory (logged at powers of two:
  `[nvn] n pages of command records`), no growth over a 260 s run.
- **Measured**, legacy 120 (`KOPPILE_INI=build\tmp\fps120.ini`, interpolation off), Story route, one game at a time,
  `KOPPILE_SAMPLE` on (it pauses every thread each millisecond, so presents a second are lower than without it):
  game thread `rec` / `raw_rec` **11.3% -> 6.8-6.9%**, ntdll (the heap calls among it) 23.1% -> 15.6-15.8%; presents a
  second in the Story area 82-87 (no slabs) -> 85-88 (slabs). The game thread's profile is whole-run (title
  included). One baseline run stopped before the Story area (6,800 presents, at the loading); not looked into, a watch
  item with the interp-off stall above. Pictures: the Mission runs above draw with the slabs (99.5%+ matched, the
  sheet looks right).
- Not done: the render thread's 12.8 ms at legacy 120 from the old measurement was cut to 6.4 ms earlier (see "Render-
  thread budget"); the game thread is the limit at legacy 120 now (`rt_dispatch` 6.4%, `nvn_proc` 4.7%, the game's
  own functions next).

### Pink frames: the dump reader, not the engine (2026-12-09)

The owner saw a green flash on the title at 30 FPS with interpolation off, and the "pink frames" (Blocked) were taken
to be the same bug. They aren't. **The pink frames were made by the local script that read the dumps.**
`build/tmp/ppm2png.py`'s `read()` (used by `tint.py`, `rtcmp.py`, `seqdiff.py`, `sheet*.py` and `half.py`) found the
pixels with `split(maxsplit=4)`, which treats any run of whitespace as the end of the header. When the first pixel's
red byte was 9-13 or 32, that byte was eaten as well, the data moved by one byte, and the whole image read as
(G,B,R). Two such bytes gave (B,R,G). The files on disk were right all along: old "pink" frame 4146 starts with
byte 32 and means (113, 122, 72) read properly, against (121, 72, 112) through the old reader. Frame 4143 starts with
31 and was never flagged. That explains everything in the old entry: both rotations, the HUD rotated too, clusters at
the same presents every run (a dark top-left pixel near 32 for a stretch of the walk), and A/B changes in the engine
that made no difference. It also covers the small bloom targets (`rtcmp.py` used the same reader).

- **Fix:** `read()` now matches the header (`P6 w h maxval` plus exactly one whitespace byte) and slices the data from
  there (local script, not in git).
- **Proof:** the old dump folders recounted with the fixed reader: `pinkoff` 0 of 300 (11 before), `pbase` 0 of 300
  (15), `pink` 0 of 202 (16), `plast` 0 of 300 (19), `p3d` 0 of 300 (22), `pnodd` and `prt0` 0 of 300 each, the
  120 Hz turning run's 11000-11015 0 of 16 (6). New runs, interpolation off, counted by a separate reader
  (`build/tmp/tb/tint2.py`, plus `flash2.py`: a present far from both neighbours, per pixel): **title 0 of 2,251
  presents** (150-2400, windowed) and **0 of 2,251** fullscreen 2560x1440 from a copy of the old build's folder
  (`--game build\oldsave`, the owner's way); **Mission stage 1 0 of 101 at 3600-3700 and 0 of 101 at 11000-11100**
  (one 400 s run, both in the stage), plus 0 of 301 at 3500-3800 and 0 of 201 with the old slow readback.
- **The owner's green flash itself is not reproduced.** Their title scene is warm and autumn-coloured with sun shafts.
  Ours is always the cool green one (moving the clock by -10, -6, +2 and +6 hours changed nothing; the old build's
  Day 36 save neither). In their picture the "bad" frame is a depth-of-field-blurred shot, and the green-yellow glow is
  sunlight through leaves in the sharp one. Neither looks like a channel rotation. Next step: the owner's save (the
  scene may follow story progress) or a recording of the flash, to see whether it is a real one-frame fault.
- Engine changes (test aids, off unless set): `KOPPILE_VK_DUMP` takes ranges (`150-2400`) and
  `KOPPILE_VK_DUMP_STEP=n` (every n-th pixel each way: 230 KB a frame at 4). Dumps are read back when their frame
  slot comes round again (its fence already waited) instead of waiting each present, and readback buffers are in
  host-cached memory. Reading uncached BAR memory took 110 ms a present, so a dump run went at 8.5 presents a second
  and changed the timing it was meant to observe. Now it holds 30. `KOPPILE_TIME_OFFSET=<seconds>` moves the game's
  clock (time.c).

### Title logo scrambled in the in-betweens (2026-12-09)

The owner saw the PIKMIN 3 DELUXE logo's flower letters fly apart into a jumble and snap back with
`frame_mode=interp` (`docs/engine_shots/owner_logo_garbled.png`). Reproduced on the title at 60 Hz: with the old
pairing, **300 of 302** dumped images had a garbled logo (every in-between). The shot matches the owner's.

- **Cause.** The logo is about 1,500 draws in 5 keys (161-387 draws each: one flower mesh, a 3x4 matrix per flower,
  each flower spinning a little every frame). They were paired by object identity (frame parity: a draw's per-object
  buffer address two frames back). For the logo that doesn't hold: the address belongs to another flower by then.
  From an `KOPPILE_INTERP_DUMP` of two frames (`build/tmp/tb/twin.py`, local): **1,271 of 1,454** flowers were paired
  with a neighbour, a median 9 units away and up to 28, while each had itself within 0.37. The cut check allows 5% of
  the value (about 12 units at x = 250), so those pairs blended. Occurrence order is no fallback: the game draws them
  in a different order every frame (69 different shifts in one key). The "rotations switched" count (about 430 an
  image) was these wrong pairs too: two different flowers' turns past 100 degrees. With the fix it is 0-15, so the
  half-way switch isn't firing on the 2D / UI matrices (item 4 of the owner's list).
- **Fix** (`interp.c` `pair_crowd`): a key drawn more than 64 times a frame (a crowd) skips identity and pairs each
  draw with its nearest draw of the previous frame. It pairs only when that draw is clearly the nearest (under half
  the next nearest's distance) and within the cut distance. Otherwise the draw shows as this frame draws it, never
  blended into another. The search runs on the crowd's two most telling per-object floats: the widest-spread one and
  the widest of the rest that isn't a copy of it (correlation under 0.9). For the logo that is the x and y position.
  The previous draws are sorted on the first and scanned outward with an exact bound. Only where those two floats
  can't tell (flowers overlapping in pairs, turned differently) does the whole draws' distance decide. Groups of 64
  or fewer are paired as before (`pair_nearest`, the old code moved into a function).
  `KOPPILE_INTERP_CROWD=0` gives the old pairing back (research).
- **Cost.** The first version used whole-draw distances for every candidate: match_all 2.8-3.9 ms a frame against
  0.27 ms before, on the render thread, and at 120 Hz the pace check backed in-betweens off (p99 1.6-1.9x). The final
  version measures about 2.1 ms. At 120 Hz over 80 s on the title it held one in-between a frame with p99
  **1.51-1.53x** (old pairing: 1.42-1.48x), no back-off, and the render thread 1.4 ms further behind.
- **Proof.** Title, `KOPPILE_INTERP_HZ=60`: **0 garbled of 302** images (presents 1200-1501), in-betweens on
  throughout. `KOPPILE_INTERP_HZ=120`: **0 of 301** (2400-2700, one in-between a frame). The old pairing in the same
  setup: 300 of 302. 100.0% of draws matched (97.6% before). Pairing log: the flowers' largest per-frame change is
  0.41 (was up to 19), and partners sit at the true 0.37. About 0.4% of pairs (overlapping flowers) pick a
  differently-turned twin at the same spot: at worst a small in-place spin glitch. Detector: `build/tmp/tb/logo.py`
  (local): an image whose logo area is far from both neighbours while they are close to each other. **Mission
  stage 1** at 120 Hz, walking: 99.9-100.0% matched, the same as the old pairing on the same route (it has no
  crowds). **Story area** at 120 Hz: 99.9% matched with both, and its only crowds are HUD quads, never blended. So
  neither place changed and no new ghosting is possible there. The image check of the stage was weak: the captain
  stood at a wall.
- Also: `KOPPILE_INTERP_DUMP` counted presents with a variable the engine never sets (from the LAS port), so it never
  wrote anything. It now counts game frames like the new `KOPPILE_INTERP_LOG_PAIRS=<frame>[:<n>]`, which logs each
  crowd draw's pairing (how, partner, largest change).
- Not done: the title at a real 120 / 144 Hz display (simulated only); the image check on a moving camera in the stage.

### F7 performance overlay v2 (2026-12-14)

- The new look from `docs/settings/fps-overlay.html` (v1 kept as `fps-overlay_v1.html`); what it measures, F7, the
  ini keys and the F1 rows are unchanged. The page's boxes were measured in headless Edge and drawn at those
  positions: the accent frame (the menu's frame maths, `ui_frame_colours`, now shared; `ui_overlay_shell` in menu.cpp
  draws the frame and screen with the menu's shape helpers), the navy screen with grid, scanlines and glare, a drop
  shadow. FPS green / yellow / red at 95% / 75% of the target (the page's 57 / 45 at 60). Detailed: lows, frame-time
  bars against the dashed target (over 1.5x orange), 14-segment meters for Game / Graphics / GPU against the frame's
  budget and CPU / GPU / VRAM (budget) / RAM (installed). Compact: the number and FPS.
- Fonts: DotGothic16 (numbers) and Silkscreen (labels), SIL OFL 1.1, in `engine/runtime/ui/fonts/` with their OFL
  texts, built in with `#embed`; each size made for the overlay's scale (window height / 720 x overlay_size), so the
  glyphs are never scaled.
- Cost on the renderer's thread (`overlay_draw`, the 10 s log line now says it): before, detailed 0.038 ms on
  average, 2,840 vertices. After: detailed 0.078 ms on average, 0.22 ms at most, 14,506 vertices (1440p at 150%);
  compact 0.02-0.03 ms. The shell's shaded shapes are drawn once and their vertices copied after that (0.196 ms
  without the copy).
- Proof (local shots `build/tmp/ovm_*`, `build/tmp/ov/matrix.ps1`): every run compact -> F7 detailed -> F7 off,
  `show_fps` saved; 720p top left 100% 90% cyan; 1080p top right 150% 100% mint; 1440p bottom left 75% 40% orange;
  4K top left pink; 720p bottom right lilac with smoothing at 60; 1080p yellow at 120; 1080p 150% 40% at 144. Next to
  the page's own shots (same mode, corner, accent): the same layout; the glyphs sharp at 2.25x and 3x. The 120 and
  144 runs showed 61 / 120 and 31 / 144 in red: the overlay's colours are right; reaching 144 is not part of this.
- "Include overlay in screenshots" is still Coming soon: unchanged.

### Visual check (2026-12-14)

The engine's own images (`KOPPILE_VK_DUMP`, local in `build/tmp/vis/`; no screen capture): the title (300 presents
at 30 FPS, 300 with smoothing at 60), the menus and mission select, Mission 1 walking and turning (30 and 60), the
Story day-35 save at the Formidable Oak, the mission's start animation (200 presents at 60).

- **Bug: near-camera blur flickers on the title.** Foreground objects (the fern at the right edge, a winged Pikmin
  flying past the logo) are sharp in most frames and blurred in single ones, then sharp again: presents 910, 967, 988,
  1024, 1066, 1086, 1113, 1176 at 30 FPS with smoothing off (every 1 to 2 s), and 2013 with smoothing at 60. In 1086
  the Pikmin is a washed-out green blur with a hard edge, between two sharp frames. It looks like depth of field
  applied in some frames and not others; which of the two is the game's intended look needs a reference (the classic
  build or hardware). The blurred objects sit where their motion puts them, so it is that frame's picture, not an
  old one; but it was seen in dumps, not yet on screen (the pink frames were a dump-reader fault once).
- **Suspect: a blue-purple patch on the ground** near the Onion at the Formidable Oak (day-35 save, presents 4500 and
  5000, not in 4560): soft-edged and tinted where a shadow would be grey. It may be the game's own (rain, the Onion's
  light); compare with the classic build at the same spot.
- Re-checked, fine: the title logo (0 scrambled frames in 300 with smoothing at 60), the green flash (0 in 300 at 30),
  Mission 1 and the Story area (no missing or broken objects, HUD right, no skipped draws or failed shaders in the
  logs), the "Ready..." letters (they fly in on purpose), the Onion turning blue (it is multi-coloured and turns).
- Not covered: the F1 menu (opening it needs a key press, and the screen was in use), the new game's first area.

### The F7 counter, and Coming soon rows that work now (2026-12-14)

- **F7 counts what is really shown.** The big number was the frames in the last second plus one, clamped to the
  target (so 30 could never read 31, and a missed target hid behind the clamp). Now: images shown a second, from the
  span of the intervals in that second, not clamped (1% / 0.1% lows no higher than the average). With Motion smoothing
  on, "real 30" (the game's own frames, `g_game_frames` once a second) stands after "FPS". Matches the `[pace]` lines:
  30 / 30 smoothing off, 60 (real 30) at 60, 120 and 75 Hz.
- **Smoothing at 144 Hz gave 30, not 60.** On a display that isn't a whole multiple of 30 the in-betweens sit on a
  grid of vsyncs that needs 2 or more a frame; when the render-thread budget allowed 1 (it does, at about 5.5 ms a
  replay) no grid fitted and none were made. Now the in-betweens are then spaced evenly (each on the vsync after its
  time): 60 images a second at 144 (`[pace]` 633 in 10 s).
- **Settings check.** Every wired row's key is read where it acts (`gfx.c`, `vk.c`, `input.c`, `interp.c`,
  `patch.c`, `overlay.cpp`); the menu applies display, vsync, picture and controls at once, Motion smoothing /
  Legacy frame rate / Language / Texture filtering at the next start (the tabs say so). Brightness 80, Stretch and
  16:9 in a 1024x768 window checked in F3 screenshots. The menu's key paths were last driven on 12-08 (no key
  presses this time: the PC was in use).
- **Cheats, Silly, depth of field** (`runtime/gameopts.c`, written from docs/research.md "What the settings menu
  changes"): day length (Story only: game data mode 0; the mMinutesPerDay values are freed once an area is loaded),
  walk speed, immortal Pikmin, faster carrying, infinite juice / sprays, captains can't be knocked out, Pikmin /
  captain / enemy size, low gravity throws, depth of field off. A cheat on in the ini at start marks the session
  casual for Recomp Achievements, as the menu does. Proof (`KOPPILE_GAMEOPTS_LOG=1`, dumps): Mission 1 with Pikmin
  huge, captain big and depth of field off (the Pikmin twice the size and sharp, local dumps `vis/omis`); Story:
  sprays held at 1, the day step 3.09e-05 -> 1.54e-05 at 2x, a mission's timer untouched; 102 Pikmin, 3 captains,
  7 enemies found (a whole-memory pass every 10th time, about 0.3 s on the options thread every 15 s, found the
  enemies the narrow window missed); the Pikmin removal wrapped. Not seen happen: a Pikmin saved, juice put back,
  a captain's health held (nothing hurt them in the scripted runs).
- **Language** (`[Gameplay] language`, the console list's index, read at start by GetLanguageCode and am
  GetDesiredLanguage): French shows "Histoire / Missions / Duel bingo" on the title. The menu had Deutsch and
  Italiano swapped (4 is Italian in the list); fixed to 3 / 4.
- **F3 screenshots** (the old build's key) to `captures/screenshot_<date>_<time>.png`, written on a thread;
  `overlay_in_shots=1` includes the F7 overlay (never the F1 menu). `KOPPILE_SHOT=n` takes one at present n (tests).
- **Texture filtering** `[Graphics] tex_filter` af2..af16: mipmapped, filtered samplers raised to that anisotropy
  (`[vk] texture filtering: anisotropic 16x`).
- `KOPPILE_GAMEOPTS_NAMES=1` logs every named tuning value as it is made (research): 375 names in the Story area, none
  for bloom, shadows or draw distance, so those rows need render-side work.

Still Coming soon: Render scale, Anti-aliasing, Shadow quality, Draw distance, Bloom, Texture packs, Aspect
Ultrawide; Text speed, Subtitles, Skip seen cutscenes, Show timer / radar / squad count, Pikmin limit; Remap buttons,
Button prompts; Faster plucking, Unlock all, Open save manager; Captain suit colours, Pikmin colour shuffle, Rainbow
leaves, Giant fruit, Big head mode, Squeaky voices. Each needs research in the game (or, for the graphics ones, the
NVN translation). (2026-12-15: Anti-aliasing, Open save manager, Remap buttons, Texture packs, Button prompts and
Giant fruit done, see the next entry.)

### Coming soon rows wired (2026-12-15)

The engine-side rows first (no game research needed). Wired now:

| Tab | Row | Key | Applies |
| --- | --- | --- | --- |
| Graphics | Anti-aliasing: Off / FXAA | [Graphics] aa = off / fxaa | now |
| Cheats | Open save manager (the warning's button) | - | now |
| Controls | Remap buttons: Controller... / Keyboard... / Reset to defaults | [Keys], [Gamepad buttons] pad_* | now |
| Graphics | Texture packs | [Graphics] texture_packs = 0 / 1 (dumps: texture_dump = 1) | next start |
| Controls | Button prompts: Xbox / PlayStation / Nintendo / Keyboard | [Controls] button_prompts = xbox / ps / nintendo / keyboard | next start |
| Silly | Giant fruit | [Silly] giant_fruit = 0 / 1 | now |
| Cheats | Unlock all areas / missions (asks twice, backs up the saves) | - (game memory; saved by the game) | now |
| Gameplay | Show timer / Show radar / Show squad count | [Gameplay] show_timer / show_radar / show_squad = 1 / 0 | now |
| Graphics | Bloom | [Graphics] bloom = 1 / 0 | now |
| Graphics | Render scale: 1x / 1.5x / 2x / 3x / 4x / Window | [Graphics] render_scale = 1 / 1.5 / 2 / 3 / 4 / window | now |
| Graphics | Shadow quality: Default / High | [Graphics] shadows = 1 / 2 (was default / high: see the tenth run) | now |
| Silly | Squeaky voices | [Silly] squeaky = 0 / 1 | now |
| Gameplay | Subtitles | [Gameplay] subtitles = 1 / 0 | now |
| Silly | Big head mode (twelfth run) | [Silly] big_heads = 0 / 1 | now |

- **Anti-aliasing** (`vk.c` bright_pass, now "the present pass"): with aa=fxaa the game's image goes through a small
  FXAA (luma contrast, edge direction, a short search along the edge; written here from Lottes' idea, no copied code)
  instead of the blit, together with Brightness. It sees the finished image, so the game's HUD is smoothed too.
  SMAA and MSAA are no longer listed: no pass exists for them and the game's targets aren't multisampled; the select
  can't grey single options, and showing them would fake a setting. Proof: Story day-35 save copies, F3 shots at
  present 5000 with aa=off and aa=fxaa (local): the Onion's yellow legs and the white beam lose their stair steps,
  the ground texture stays sharp; `[vk] anti-aliasing: FXAA` in the log. Also checked on the demo-save dialog text.
- **Open save manager**: the launcher registers nothing new; it answers the registered window message
  `KoppileShowSaves` (`launcher/src/main.cpp` wnd_proc: restore, come forward, send the saves list, the page's
  `on.open` shows Saves). The engine (`menu.cpp` open_saves) finds the `KoppileLauncher` window, allows it the
  foreground and posts the message; with no launcher, the warning shows the saves folder's full path for 8 s
  (`Koppile_data\save\user` with --game, else the sandbox's `save`). Proof: launcher test mode answered
  `Saves|false` (title, board shown) after the engine's button was pressed with Up + Enter, and after a message posted
  from Python; without a launcher the shot shows `No launcher open. Saves: D:\Koppile\build\sandbox\aa0\save`.
  The page is the old build's game folder's saves (the ones the engine plays with --game); a sandboxed test run's
  saves aren't on it.
- **Remap buttons** (`input.c` input_remap_*, `menu.cpp` remap_page / remap_event): Keyboard... lists the 25 targets
  (A..Minus, the D-pad, MoveUp.., CamUp.., AimCenter) with their keys; choosing one waits for a key, mouse button or
  wheel (the new key goes first, the others stay); Controller... lists the 16 buttons and waits for a pad button or
  trigger (with gamepad_layout=label the face buttons are swapped back, since read_pad swaps before the map). Escape
  or 6 s cancels; key releases still reach ImGui (else Enter would stick). Reset to defaults asks twice ("Press
  again") and writes the old build's [Keys] defaults and pad_<button> = the same button. Proof (`menutest.ps1`,
  scratch `build/tmp/remap.ini`): A became `G, MouseLeft, Enter` in the file and on the page; Escape left B as it
  was with the menu open; Back returned; Reset wrote all 25 + 16 keys. **Not proven:** the Controller page with a
  real pad (none on this PC; SDL pad events can't be faked by KOPPILE_TEST_PAD); the owner should try it once.
- Fixed on the way: "Controller..." / "Keyboard..." / "Unlock for this file..." drew "?" (the menu font has no
  U+2026); they use three dots now.

- **Texture packs** (`nvn/texpack.c`, `pack_bk` in `vk.c`; folder layout and rules in docs/TEXTURE_PACKS.md): a 2D
  texture the CPU filled, first sampled by a draw and not sharing memory with a render target, is hashed (its guest
  bytes, every level, plus size and format); a PNG named with that hash anywhere under `texture_packs\` next to
  Koppile.ini replaces it: RGBA8 (sRGB if the game's is) at the PNG's size, mipmaps blitted when the game's has them,
  one image per hash, never re-uploaded from guest memory. `texture_dump=1` (or `KOPPILE_TEX_DUMP=1`) writes each
  new texture's level 0 as PNG (RGBA8 / BGRA8 / R8 / RG8 / BC1-5 decoded here; BC7, BC6H, ASTC, float only logged).
  The title uses RGBA8, BC1 / BC3 sRGB, BC4, BC5 and BC5 signed (normal maps): 110 textures, 109 decoded.
  Proof (scratch ini `build/tmp/tp`, local): the dumped fern leaf `595d1a17c1df31a8` (512x659 BC3 sRGB), recoloured
  and at 1024x1318, replaced it on the title in an F3 shot at present 1000 (the right-hand ferns magenta, nothing
  else changed); the same hash in a second run; title pacing as without (median 33.4 ms). Ships no packs.

- **Button prompts** (`ui/prompts.cpp`, called from texpack.c): the game draws every button glyph (menus, HUD, text)
  from two picture fonts in romfs `system/font.szs` (`picture_font_S.bffnt` 512x1024 and `picture_font.bffnt`
  1024x1024, one BC3 sheet each, the same in every language; texture hashes d7cc6783b92582b8 / 7976da65eae535d4,
  reproduced in Python from the file's BRTD data). When the game first draws with one, its texels are decoded and the
  cells of A B X Y, L R ZL ZR, + and - (and on Keyboard the sticks) are cleared and painted with our glyphs: shapes
  from signed distances and Fredoka letters (the menu's OFL font, through ImGui's stb_truetype), nothing from any
  pad maker's art. Pads follow the Switch button's own pad button (`input_prompt_name`: [Gamepad buttons] and
  gamepad_layout, so with the default position layout Switch A shows Xbox B / PS circle); Keyboard shows the first
  key of each [Keys] target (WASD / IJKL for the sticks when they are letters). D-pad, the face-button diamonds,
  sticks on pads, HOME and SL / SR stay the game's. Sheet facts: cells of (w+1) x (h+1) from the top of the upright
  sheet, stored upside down, so in memory the grid starts h - rows * (ch + 1) + 1 down (17 / 24 px; the first try
  without it showed the next row's glyph edge). Proof (scratch inis `build/tmp/bp_*`, local): the small sheet
  repainted (11 glyphs on pads, 13 on keyboard; the painted sheets saved beside the dumps) and the mission menu's
  "Title / Options" prompts in F3 shots: Xbox A + menu bars, PS cross + bars, RMB + Esc key caps; the Controls tab
  shows the row live (menutest window shot). **Not seen in the game:** the large sheet (not drawn on the title-to-
  Mission route; the same code and a checked grid) and the HUD's prompts in an area.

- **Giant fruit** (`gameopts.c` is_fruit, the size rules' mover path): fruit have movers like creatures; their
  owners are 24 sibling classes main+0x163DE58 .. 0x1648718, 0x6C0 apart. Found with `KOPPILE_GAMEOPTS_CLASSES=1`
  (the report lists the owner classes of the other movers: 35 in Mission 1), then scaling halves of them in Mission 1
  until the cherries' class (0x163DE58, 24 movers) was alone, then its siblings in the binary (117 of the first 120
  virtual functions the same; nothing else above 116). Scale 2 (2.5 clipped more). Proof: Mission 1 F3 shots at
  present 4200, off and on: the cherries and the lemon twice the size, Pikmin, captain, ship and plants unchanged;
  28-86 fruit movers in the reports (the scan window varies). **Not seen:** Story (the day-35 area has no fruit left:
  0 found) and Pikmin carrying a giant one (whether their carry points follow the scale is not checked).

- **Unlock all areas / missions** (`gameopts.c` gameopts_unlock, `menu.cpp` unlock_all): the button asks "Press
  again", copies the save folder to `<folder>_backup_<date>` beside it (nothing is unlocked if that fails), then ORs
  in what the owner's finished day-35 save has: MissionParams (game data +0x31D4; main+0xDF703C names its fields)
  rule flags 0x58, Collect treasure / Battle enemies / Defeat bosses stage bits 0x7FFF / 0x7FFF / 0x3F (a new save:
  0x18 / 0x1F / 0x1F / 0); OpenAreaFlag 0x1F (a new save 0x01; bit k = area A..E). Missions are shared
  (`mission.sav`), so they open at any time, also at the title; Story areas only once a Story course has loaded
  (achievements' `g_course_ready`, else memory holds defaults). Marks the session casual. The game writes the values
  at its own next save (browsing the mission menu writes nothing; a finished mission or day does). The row keeps its
  name: the areas are per file, the missions for every file (the message says which were done).
  Proof (sandbox copies of `ach_new` and the day-35 save; shots local): on a new save the Mission menu has no
  Defeat bosses and Collect treasure 6-10 locked; after Unlock, Defeat bosses is there and all 15 Collect treasure
  stages are open, each NEW (`[gameopts] unlock all: missions (no Story file loaded); ... 00007fff 00007fff 0000003f`,
  `[ach] casual: cheats`, the backup folder made). In the day-35 Story area: "missions and Story areas".
  **Not seen:** Story areas opening on a file that has them closed (the new-game route to a KopPad map wasn't
  scripted; the day-35 save has them all already), and whether opening every area early can strand a file's story
  (the backup is there for that). `KOPPILE_GAMEOPTS_LOG=1` now also logs the area and mission flags.

- **Show timer / radar / squad count** (`gameopts.c` HUD table, draw_wrap): the HUD is ui2d layouts from romfs
  `CMCmn/lyt/common.szs` (HUDCommon.bflyt: `Pa_SunMeter_00` under `N_T_00`, the Story day; `Pa_Timer_00` under
  `N_RT_00`, a mission's time left; HUD.bflyt: `Pa_MiniMap_00` under `N_RDSplit_01`, the radar) and parts.szs
  PaPikChange.bflyt (`N_pikAll_00` under `N_Born_01`: the Squad / Field numbers; the bubble with the Pikmin to throw
  stays). Live Pane objects: vtable +0, parent +0x0C, child list +0x10, flags +0x40 (bit 0 visible), name +0x88
  (found by scanning memory for the names; the copies without a vtable 0x88 before are the files). `Pane::Draw`
  (main+0xFDC708, vtable slot +0x50, children drawn through the same slot) is wrapped once any of the three is off: a
  listed pane under its listed parent isn't drawn (the parent check keeps DRCmenu's own `Pa_Timer_00`). Live, no
  game state changed. Proof (scratch inis `build/tmp/hud0.ini` / `hud1.ini`, F3 shots local): Story day-35 area at
  present 4800, all three off: no sun meter, radar or Squad / Field, everything else as with the defaults; Mission
  stage 1 at present 4300: no 06:31 timer and no Squad / Field (the score bar stays; missions have no radar).
  **Not done:** toggling them through the F1 menu (the rows use the same live path as the other Gameplay rows) and
  the 2-player / Bingo HUD (`Pa_GrabNum_00_2P`, HUD_VS layouts: not covered).

- **Bloom** (`gameopts.c` bloom_find / bloom_apply): agl keeps each bloom object's AAMP parameters (romfs
  `CMCmn/system/aglparam.szs` blm_default.baglblm, names matched by crc32 against main's strings with
  `build/tmp/research/aamp.py`) live as Parameter objects: vtable, name hash, next, value (+0xC). A bloom object is
  found by its `ex_iteration` (cf0276b7) followed by `enable_depth_clamp` (fcbbdd44, giving the bool vtable); its
  `enable` (f3a0c832) lies within 0x400 and is held at 0 while the row is off (the game's value put back when on).
  Rescanned every 3 s while off (an area makes new ones): 2 objects on the title, 8 in the Story area. Live.
  Proof (day-35 Story sandbox copies `blms0` / `blms1`, scratch inis `build/tmp/blm0.ini` / `blm1.ini`): with bloom off
  the area draws 214 render-target sets a present instead of 232, steady over presents 4200-5400 (the bloom chain no
  longer runs), ~30 fewer draws; in F3 shots at present 4500 the Onion's beam, the landing ring and the "2" lose their
  soft glow and end sharply (`build/tmp/blm_crop.png`, local). Research aid added: `KOPPILE_GAMEOPTS_HASH=<hex>` logs
  every word equal to it in writable memory (skipping AAMP file entries) with 8 words each side, every 10 s with
  `KOPPILE_GAMEOPTS_LOG=1`; the same trick can reach depth of field's or other filters' agl parameters.

- **Render scale and Shadow quality** (`vk.c` "render scale": want_scale, fit_scale, the rscale table in stage_set):
  the translator from LAS Recomp already reads fragment positions (`rscale[0]`), texel fetches and size queries
  (`rscale[1 + slot]`) through a scale table that was all ones. Now: a render target is drawn `sc` times larger
  (`TexBk.sc`) when the game first renders into it at a setting that wants it (images start at the game's size; a
  setting change re-makes them on the next pass, the old colour blitted in, the old image destroyed FRAMES + 1
  command buffers later: the engine's first image destruction). Which: render_scale scales 2D targets that are 16:9
  within 4% (1280x720, 854x480 (the Story area's 3D), 640x360 ... the 20x11 luminance chain; found by logging every
  target in the Story area: the 512x512 / 256x256 / cube / 1x1 targets stay); shadows=high scales the 1024x2048
  DEPTH16 target (the sun's shadow map, the only one of that shape) to 2048x4096. Viewports and scissors are scaled
  by the pass's scale, copies' explicit regions by each image's; a draw whose target or textures are scaled gets its
  own table from the frame ring (rscale[0] = (sc, sc, 0, 0)). `window` = the window's height / 720.
  Proof (day-35 Story sandbox copies, scratch inis `build/tmp/rs2.ini`, `rs4.ini`, `shh.ini`, `rs15.ini`, shots local):
  2x: the targets log `drawn at 2x` (1280x720 -> 2560x1440, 854x480 -> 1708x960, ...), no pass with mixed scales, the
  F3 shot at present 4500 matches 1x in layout, HUD, bloom and lighting, and the ship's outline and panel lines lose
  their stair steps (`build/tmp/rs_crop.png`); 4x (5120x2880) still 30 a second here, no GPU waiting; Mission 1 at
  1.5x with Motion smoothing at 60: right picture and HUD, 601 images in 10 s; the title menu's blurred background
  right at 1.5x. Live through the F1 menu (`menutest.ps1`: F1, E, Down, Up, Right, Right): `[menu] render_scale=1.5`,
  `=2`, the ini written, and after closing the targets re-made at 2x mid-game with the picture right (`rsm_2.png`).
  Shadows high: the map made at 2048x4096; shadows sit where they did, same shapes; the gain is small in shots (the
  game softens its shadows), so it isn't proven to look better, only to work. **Not done:** constant texel offsets
  (textureOffset) stay in the larger image's texels (blurs reach 1/sc as far: no visible harm seen); CPU copies into
  a scaled image are skipped with a log line (none seen); `window` not tried on a window taller than 720.
  Checked on the way: the all-ones table puts 1 in `rscale[0].zw`, which the shaders subtract from fragment positions
  (a pixel up-left by the formula); alternating it 1 / 0 every present in one run moved nothing (best alignment 0,0
  between neighbouring shots), so it was left as is.

- **Squeaky voices** (`gameopts.c` squeaky_apply, `audio.c` audio_squeaky): the voices are waves in the sound
  archive's wave archive 0 (romfs `CMCmn/audio/audiores/CarrotAudio.bfsar` file 349, inside `GROUP_STATIC.bfgrp`,
  3,897 waves, loaded whole). `build/tmp/research/bfsar.py` (local) reads the bfsar's string tree, sound / bank /
  wave archive / file tables, the groups' file lists, each bfwsd's note -> wave table and each bfbnk's wave table:
  a wave counts as a voice when only voices play it (sounds on PLAYER_PKVOICE* / PLVOICE* / MESSAGE_VOICE, or named
  Player[A-E]Vo / Pikmin*Vo / *MessageVoice, since cutscene lines play on PLAYER_DEMO_SE; plus the voice banks);
  enemies' voices are left out. 1,456 waves in 21 index ranges (numbers in gameopts.c, nothing from the files). At
  run time the archive is found in writable memory by its header and wave count, the ranges become guest addresses
  through its INFO table, and the mixer plays a voice 1.5 times higher while one of its buffers lies in them (on
  top of the game's own pitch). Live. Proof (day-35 Story sandbox copies `sq0` / `sq1`, scratch inis
  `build/tmp/sq0.ini` / `sq1.ini`, WAV dumps local): first try by player only pitched nothing (the route's only
  voices were the landing cutscene's `WSD_Demo_Player[A-C]VoRocketOut`, on the demo player: found by logging every
  wave buffer in the archive and mapping it back to its sound); with the names added, `[gameopts] squeaky voices:
  archive 546d1600, 265 voice frames pitched up` (1.3 s: the three lines), music, the ship and the effects
  untouched (their waves logged outside the ranges), pacing as before; off: no ranges, nothing pitched.
  **Not proven:** how it sounds (the music hides the lines in a spectrogram; needs the owner's ears), Pikmin and
  captain voices in play (this route has none: no whistle or throw scripted), and the menu toggle (the same live
  path as the other Silly rows).

- **Subtitles** (`gameopts.c` HUD table, bit 3 of the same Pane::Draw wrapper): movie captions are GameMovie.bflyt
  `TextBox_00 / 01` under `Null_00`, cutscene lines MessageDemo_01.bflyt `Pa_Text_00..02` under `N_Text_00` (romfs
  lyt/common.szs). The holders can't be used: `N_Text_00` / `Null_00` under RootPane are also the fruit-collect,
  captain-down, Bingo chance-time and staff-roll text (`build/tmp/research/allpanes.py` lists every layout's pane
  and parent in romfs lyt/; a first try with the holders was caught by it). The draw filter now also looks at panes
  starting with T. Live. Proof (new game on copies of the `ach_new` save, `sub0` / `sub1`, scratch inis
  `build/tmp/sub0.ini` / `sub1.ini`, F3 shots every 60 presents over the opening, local): on, the opening movie
  carries its lines ("Galactic date: 20XX.", "The planet's name: Koppai.", ... "which they name PNF-404."); off,
  the same frames have none and are otherwise the same (`[gameopts] HUD parts shown 7, 7390 pane draws skipped`).
  Left alone on purpose: the story's dialogue window ("Ugh... What happened?", waits for A) is the game's message
  box, not a subtitle. **Not seen:** a MessageDemo_01 line (none on this route), the epilogue's CaptionWindow_00
  (not covered: its TextBox_00 under RootPane is the staff roll's too) and the side-story movies.

- **Pikmin limit: still Coming soon (seventh run, 2026-12-15; tried for the 2-hour box).** Found: the Pikmin and
  captains share one slot array of 0xE30-byte objects made by `main+0xC163E0(pool, heap, count)` (header (0xE30,
  count) just before the first slot; the only constructor main+0xBF6418 is called from its loop; main+0xC0CF9C returns
  slot i). It is reached by a tail jump from the virtual `main+0xC0CF58(manager, heap, count)` (pool = manager+0xBC;
  in the vtables at main+0x16E36E0 / 0x16E4014), so `dispatch_override` must wrap 0xC0CF58, not 0xC163E0 (wrapping
  0xC163E0 never fired: the tail jump calls it directly). Story asks 105 (100 Pikmin + 5 captains). Wrapping
  0xC0CF58 and adding 50 made 155 slots (`slot array at 66780880: 155 slots` in the day-35 area, the area ran on at 30).
  **Not found:** the field cap. `mMaxPikminNumEasy / Normal / Hard` (strings main+0x142674B / 0x146DCCA / 0x143AD81) have
  no code or data reference in main, and they are not among the 5,596 named values made on the Story route, so they
  can't be raised the named-value way (research.md's 100 / 100 / 60 came from the old build). **Not proven:** whether
  more than 100 can come out with the extra slots: the Onion menu wasn't reached by script (below). The code was
  taken back out; the row stays Coming soon. Next: open the Onion menu by hand or by a working route, raise the
  slots as above, and see whether the menu stops at 100 (then look for the constant near the menu's Field number,
  layout `OnyonWindow`) or at the slots.
  Route notes for the day-35 area (`build/tmp/plroute.ps1 -Keys ... -Shots ...`, a fresh sandbox copy per run): the
  captain can walk from about 128 s (`lstick=-32767/-15000` for 1.0 s ends just behind the Onion's beam); the first A
  in the area opens the Hints window (a Rock Pikmin page), which ignores B for several seconds: B held
  1 s about 10 s after it opened closed it, B 3 s after did not; + opens the pause menu. `$Input` can't be a
  PowerShell script parameter (it is the pipeline variable; the first route script lost its presses that way).

- **Skip seen cutscenes** (eighth run, 2026-12-15; `[Gameplay] skip_cutscenes`, hooks.c + gameopts.c `gameopts_demo`,
  live). The demo player (one big state function, state at +0x7B8) reads the skip button with `bl main+0xDA9968`
  (mask 0x400, +) and keeps the result in r5 (`mov r5, r0` at main+0xA591C8); with it pressed it fades (10 frames)
  and skips, unless the game-data manager's `DemoSkipFlags` (main+0x1EA24BC -> +0x9C30, a 12 x 256-bit set; +0x34
  looks the demo's 3-letter name up, 0 = skippable) says no. That set is all ones on every file seen (day-35 and new
  game, 3,072 bits) and the name isn't in its table, so Deluxe lets every cutscene be skipped (the "+ Skip" prompt is
  there on a new game's first scene too): the game keeps no "seen" record. So Koppile keeps one: a checked hook site
  at main+0xA591C8 (patches.py `DEMO_SKIP_BTN`, word E1A05000; needs the game code regenerated) passes the demo's
  name (`*(r4 + 0xC0)`, "" when none plays: `z00` the day's landing, `c00` the new game's first scene) to
  gameopts.c, which notes each name in `koppile_seen_cutscenes.txt` next to Koppile.ini when it ends (option on or
  off) and, with the option on, reports the button pressed for a noted name; the game then skips as for a press.
  Movies (the opening) don't go through the demo player: untouched. Proof (sandbox copies, scratch folders
  `build/tmp/nA`, `sB`, `sC` with their own ini and list, F3 shots local in `build/tmp/sk/`): skip off, the landing
  plays with the game's "+ Skip" prompt at present 3480 (`sk0b_3480`); new game with the option on and an empty list:
  "Ugh... What happened?" still plays (`nA_6400`, nothing skipped); Story with it off noted `z00`; Story with it on
  and that list: `[gameopts] skip seen cutscenes: z00 seen before, skipped`, a black frame at 3465 and the area
  playing at 3480 (`sC_3480`). **Not proven:** the menu toggle driven by keys (same live path as the other rows),
  other demos than z00 (c00's end wasn't reached by script), a skip mid-demo after the option is turned on.
  Limit: only cutscenes played with Koppile count (a fresh install skips nothing until each has played once).

Not done tonight and why: the rest of the list needs game research (text speed, Pikmin slots, fruit /
heads / colours, voice pitch at the sound's source rather than all audio) or new render work (bloom / shadow /
draw-distance passes found in the NVN stream, render targets at a scale). Squeaky voices was not done as a pitch of
all audio in audout.c: that would raise music and effects too, not the voices, so it would be a different setting.
Step 3's full settings test and the two "Visual check" items (title blur flicker, the Formidable Oak patch) are
still open.

### Settings test, and a shared-ini fix (tenth run, 2026-12-16)

- Static check: every wired row's key is read by the engine outside menu.cpp (gfx.c, vk.c, overlay.cpp, texpack.c,
  prompts.cpp, input.c, gameopts.c, patch.c, interp.c, misc.c); the "applies next start" notes match the keys read
  once (frame_mode / fps_mode, tex_filter, texture_packs, button_prompts, language).
- Menu driven by keys on the title (`build/tmp/menutest.ps1`, scratch ini `build/tmp/st.ini`, shots local in
  `build/tmp/st/`): Right then Down over every row of the six tabs wrote 36 keys, each logged as `[menu] key=value`
  and in the ini (toggles already on and drop-downs don't move with Right: as designed). Restarted on the same ini:
  render scale 1.5, legacy 60 (`[patch] [fps60]`), texture packs, anisotropic 16x, detailed overlay all came back;
  Left / Right over the Graphics tab wrote each row both ways. Combination checked: legacy 60 + render scale 1.5 +
  overlay in screenshots, F3 saved 2560x1440 with the overlay, 60 FPS. The menu looked like settings.html in
  borderless fullscreen (Display and Graphics tabs).
- **Fixed: Shadow quality broke the classic build's shadows.** Both builds share Koppile.ini, and the classic one
  reads `[Graphics] shadows` with atoi (0 = no shadow maps; its menu: Off / Default = 0 / 1). The engine wrote
  `shadows=high`, which the classic build read as 0: picking High in the engine turned shadows off in the classic
  build. The row now stores 1 / 2 (both "on" to the classic build); `high` from earlier engine builds still reads as
  High (vk.c, and the menu shows it as High). Proof: the restart above loaded `shadows=high` as High (`render target
  1024x2048 ... drawn at 2x`), the menu then wrote `shadows=1` and `shadows=2`.
- **Fixed: Texture filtering speckled the picture.** With `tex_filter=af16` (the owner's ini has it) Mission stage 1
  showed dark and white dots on the Onion's landing-spot disc, around pebbles and the whistle light, at any render
  scale; an empty ini didn't (bisected: defaults clean, defaults + af16 alone speckled). Cause: vk.c raised every
  sampler with a mip filter, also when it was bound to a single-level texture or a render target (the decals' and
  effects' screen-space lookups, whose derivatives jump at depth edges). Now the raise is decided per lookup (a
  `raise` flag in the sampler cache): only 2D / 2D-array textures with mip levels that the game uploaded (not drawn
  by the GPU), the rule the yuzu family and Ryujinx use (and the classic build: read, not copied). Proof (Mission
  stage 1, present 4400, shots local in `build/tmp/st/`): edge energy on the disc 33.4 defaults, 40.8 af16 before,
  32.6 af16 after; far ground 21.6 defaults, 22.8 af16 after (still sharper).
- **Visual check, re-done (tenth run).** Title blur flicker: not seen on today's build. Measure: edge energy of the
  right-hand fern strip, a frame counted when it drops below 85% of its two neighbours. The Dec 14 dumps
  (`build/tmp/vis/t30`, presents 900-1200) have 16 such frames (910, 924, 933, 967 ...); today's
  (`vis/t30b`, same presents, empty ini) have 0, and so does smoothing at 60 (`vis/t60b`, 1850-2150). Depth of field
  on and off (`vis/dof1`, `vis/dof0`, 880-1000) both have 0. It looked like a whole-frame depth-of-field blur (frame
  910: near fern and background both soft between two sharp frames); which commit between the Dec 14 dumps and now
  removed it isn't known (not bisected). The blue patch at the Onion (day-35 dumps `vis/ostory` 4500 / 5000): the
  soft cyan disc under the Onion is its beam's landing glow, and the classic build's `build/shots/launcher/
  clean_story.png` draws the same disc in the same place; no other tinted patch was found in those frames.
- Other shared keys checked against the classic parser (recompiler/switchrecomp/runtime): fullscreen, aspect,
  brightness, frame_mode, fps_mode, overlay_*, depth_of_field, the size and cheat rows use the same values; no other
  clash.

### Silly colours: suit colours, colour shuffle, rainbow leaves (eleventh run, 2026-12-16)

Three Coming soon rows un-greyed: **Captain suit colors** (`[Silly] suit_alph / suit_brittany / suit_charlie`,
rrggbb or `default`), **Pikmin color shuffle** (`color_shuffle`) and **Rainbow leaves** (`rainbow_leaves`). All read
at start (the Silly tab's note says so). texpack.c recolours the game's own textures when they are first drawn (the
path Button prompts use: decode, repaint, upload as RGBA8 with mips made by blits); nothing is written to disk.
- Found by texture dumps (day-35 Story area, 747 textures; only 4 not decoded) and a new trace line: with
  `KOPPILE_VK_TRACE=<present>` every texture a draw samples is logged with its hash (`tex stage s unit i: addr wxh fmt
  hash`), so a shader pair from the ninth run's uniform traces leads to its textures.
  - Suits: Alph `fab3db433e18e5b8` (256x512, blue #2091cd), Brittany `0a10d55e3300e4f0` (341x683, pink #e65f73),
    Charlie `77873aa3d271c4cc` (512x1024, green #318d00); one hue a suit, buttons and dials other hues. A scratch
    texture pack painting Alph's solid magenta changed his suit in the Story area and Mission stage 1.
  - Pikmin bodies (draws fs_82c79200, unit 8): 64x64 atlases red `adc210bc144c32a2` / `a92fe7ba7fff0400`, yellow
    `4b296a88a11c5d3b`, blue `f391594a100cec90`: eye, white, stem, and the body colour in the column x 24-37 of the
    top half. Leaves (fs_82ca6f00, unit 8, 33 draws, nothing else samples it): `b71e9209f9177ca2`.
  - Not Pikmin: the 128x128 flower atlases (`1b199b00...` red, `36278b7b...` yellow, `3bfa7f9c...` purple,
    `26924483...` white; petals, honeycomb centre, leaf) didn't change the Pikmin when painted (probably Candypop
    Buds); the 64x64 flower icons (`01653f7f...` etc.) are the HUD's.
- Recolour: pixels within 25 degrees of the source hue (saturation > 0.2) take the target's hue, saturation and
  brightness as ratios of their own (shading kept), 10-degree soft edge. Shuffle: red looks yellow, yellow blue, blue
  red (looks only), body column only. Rainbow: the leaf's greens get a hue by x.
- Menu: the suit row shows Alph / Brittany / Charlie; Left / Right picks one, Enter / A (or a click) steps it through
  the game's own colour and ten others (red, orange, yellow, green, cyan, blue, purple, pink, white, black).
- Proof (sandbox copies; scratch ini `build/tmp/sc1/Koppile.ini`; shots local in `build/tmp/sc2s`, `sc3s`):
  Mission stage 1 at present 4300: Alph's suit red, the red Pikmin yellow, their leaves rainbow; Story area at 4000:
  Alph red, Brittany white (hair still pink), Charlie blue. Log: `[texpack] <hash> recoloured (Silly colours)` for
  all 7 textures. Menu by keys on the title (`build/tmp/mc.ini`): `[menu] suit_alph=e53935`, `suit_brittany=e53935`
  then `fb8c00`, `suit_charlie=e53935`, `color_shuffle=1`, `rainbow_leaves=1`, in the ini, swatches shown in the
  picked colours (`mc_1.png`).
- **Not done:** Olimar and Louie (in settings.html's row) are not offered: their suits weren't in any dump (late Story
  / Mission mode with them). Rock, winged, purple and white Pikmin keep their colours under shuffle (their textures
  weren't found; they aren't in the routes we can script). First version stepped the body by the top 26 rows only and
  gave striped bodies; now the top half. Not live: a texture's image is made once at first draw.

### Settings test, continued (eleventh run, 2026-12-16)

- **Fixed: button rows couldn't be used from the keyboard or a pad.** Remap buttons (Controller... / Keyboard... /
  Reset to defaults) and Unlock all areas / missions only answered the mouse: their buttons sit inside the row, which
  is the navigation stop, and the row's own press did nothing for buttons. Now Left / Right picks the button (focus
  ring on it) and Enter / A presses it, as the suit row does. **Fixed: Escape / B on a remap page closed the whole
  menu**; it now goes back to the Controls list with the Remap buttons row focused (before, nothing had focus after
  Back, so keys did nothing). Proof (title, scratch ini `build/tmp/rm.ini`, `build/tmp/menutest.ps1`, shots local
  `rm_*.png`): Controls, Down x2, Right, Enter opened the Keyboard page; Down, Enter, K: `[input] remap: LStick = K,
  Ctrl`; Escape: the list, Remap row focused, menu still open; Right, Enter, Enter: `[input] remap: keyboard reset to
  defaults`, `gamepad reset to defaults`, the ini's [Keys] / [Gamepad buttons] back to the defaults (LStick=Ctrl).
  Not handled: a key given to two actions (K was also CamDown) isn't warned about.
- **Fixed: stepping Window mode back from Fullscreen wrote it 7 times and re-made the window 11 times.** The mode
  switch stalls frames, so ImGui counted the arrow key as held and repeated it; `gfx_fullscreen()` (what the row
  shows) changes only when the window thread has applied the mode, so each repeat wrote again. Left / Right now repeat
  on sliders only. Proof (`build/tmp/dd.ini`): Windowed > Borderless > Fullscreen > Borderless > Windowed > Borderless
  > Windowed by keys gives one `[menu] fullscreen=` and one `[gfx] window:` line per press (borderless 2560x1440,
  exclusive 1280x720, windowed 1280x720). Drop-downs by keys: Space opened Window size, Down x2, Enter wrote
  `window_size=1920x1080` (window 1920x1080); Aspect ratio by keys wrote `aspect=stretch`.
- Test pad through the menu (`KOPPILE_TEST_PAD=1`, `KOPPILE_TEST_PAD_PRESS` with SDL button numbers: 0 South / A,
  1 East / B, 4 Back, 6 Start, 10 RB, 12 d-pad down, 14 d-pad right; scratch `build/tmp/pad.ini`): Start+Back
  opened it, RB x5 to Silly, d-pad down x3 to the suit row, A: `suit_alph=e53935`, right + A:
  `suit_brittany=e53935`, down + A: `color_shuffle=1`, B closed it. The test pad held each press 0.3 s, longer
  than ImGui's 0.275 s navigation repeat, so every d-pad press moved two rows (the first try walked onto the accent
  bar and A changed the accent); it now holds 0.15 s, a tap.
- Combination in the Story area (day-35 sandbox copy, `build/tmp/combo.ini`: endless day, walk 2x, immortal Pikmin,
  faster carrying, infinite sprays, captains safe, huge Pikmin, big captains, huge enemies, giant fruit, low gravity,
  Alph purple, rainbow leaves): ran 175 s, no crash; `[ach] casual: cheats`; day step 1.54e-08 (endless); Alph
  purple. "0 changed" named values is right: the Dec 14 ini gives 8 only through depth of field off (rerun today:
  same 8); walk speed and carrying go through the movers and their own values.
- Render scale 2 + FXAA + smoothing at a simulated 120 Hz (`KOPPILE_INTERP_HZ=120`, Story area, `build/tmp/rs120.ini`):
  no crash; the pacing steps down as designed (3 in-betweens uneven, then 1, then 0: 30 FPS, render thread ~12 ms
  behind the game's presents). Four times the pixels is more than this PC's GPU does at 120; at 1x 120 holds (M6).
- Ultrawide probe: the float 16/9 (3fe38e39) in the Story area's memory (`KOPPILE_GAMEOPTS_HASH`) is only in
  particle-emitter records (40 hits, same layout), not a camera. Stays Coming soon (see the table's reason).

### Big head mode (twelfth run, 2026-12-16)

**Big head mode** un-greyed (`[Silly] big_heads = 0 / 1`, live). vk.c, "Big head mode" before `draw()`.
- How: a draw trace in the day-35 area (`KOPPILE_VK_TRACE=4000`) shows each captain's head drawn as its own meshes
  (face, and for Brittany hair and a clip) with fs_82c8d100, sampling the captain's face texture (Alph
  `da74dfedc243059f`, Brittany `53ec738a2536eea5`, both 256x256, Charlie `a2351f3e5dd18464` 128x256, fmt 0x46);
  position stream of its own: float3 (fmt 0x22, stride 12) in model space, y up, with two bone indices / weights
  (attributes 4 / 5), so the skinning reads bind-pose positions. A draw sampling a face texture (hashed once per
  image) has its positions scaled 2x in guest memory about the neck (the lowest point of that model's head meshes,
  x / z centre of the biggest); the skinning then carries the big head as before. Meshes are grouped per captain and
  per model (the cutscene captains are other models, elsewhere in memory); a group's meshes are scaled again when a
  later mesh lowers its neck. Off puts the bytes back (only where the memory is still mapped and still holds what was
  written: an area change frees it). Tables start again when full (64 meshes / 16 heads, after many area loads).
- First try also scaled the captain's other float3 meshes above the neck: the helmet's 97-vertex antenna bulb flew
  off (it hangs on a full-height mesh that isn't scaled), and Brittany's hair got its own neck. Now faces only, one
  neck per model.
- Proof (sandbox copies; shots local `build/tmp/nk/`): Story area at present 4000, `[bighead] captain 1..3 head ...`
  for 10 meshes (field and cutscene models), the three heads twice the size, turning with the bodies (`bhcrop.png`);
  live from the F1 menu by keys (`menutest.ps1`, `bh3` / `bh4`): Silly, Down x7, Enter: `[menu] big_heads=1`, heads
  big after closing; from an ini with 1, Enter: `big_heads=0`, heads back to normal size. Mission stage 1 with big
  heads + big captain + huge Pikmin + giant fruit + rainbow leaves + Alph red + walk 2x + immortal + endless + sprays
  (`build/tmp/bhm.ini`): ran 160 s, all of them seen together (`bhm.png`).
- **Not done:** the helmet glass and antenna stay their size (the head pokes through: part of the joke); Olimar /
  Louie (faces not in any dump); Pikmin (their head is part of the body atlas mesh). Shadows: the head meshes aren't
  in the shadow pass, so nothing to change there. Seen on the reopened menu: the F1 menu opens on the tab's first row,
  not the row last changed (a second Enter in the script changed Pikmin size instead; menu behaviour, left).

### Settings test, thirteenth run (2026-12-16)

- **F3 with the F1 menu open** now saves a screenshot (before, the open menu took every key, so F3 did nothing): the
  key is handled before the menu's, and the shot is the game's picture without the menu (`[shot] saved ... the game
  only`). Proof (title, `build/tmp/f3.ini`, `menutest.ps1`): F1, F3, Escape, F3 gave two shots of the title, the
  window capture taken between them shows the menu open.
- **Fixed: the F1 menu reopened on the tab's first row**, not the row last used (the twelfth run's second Enter changed
  Pikmin size instead of Big head mode). Each tab remembers its focused row; opening the menu again on the same tab
  focuses it, another tab still starts on its first row. Proof (title, `build/tmp/fo.ini`, shots local `fos/`): F1,
  Down x3 (Aspect ratio), Escape, F1: Aspect ratio focused; Down: Brightness.
- Overlay + screenshots at a simulated 120 Hz (`KOPPILE_INTERP_HZ=120`, smoothing on, `show_fps=2`,
  `overlay_in_shots=1`, `build/tmp/ov.ini`, title): F3 with the menu closed: `with the overlay` (the Detailed panel in
  the shot); with the menu open: `the game only` (as the row's note says); after F7 turned it off: `the game only`.
  Pacing as designed at 120 (3 in-betweens wanted, 1-3 allowed). One menu-open shot was blurred behind the logo; a
  rerun with four shots (menu open and closed) was sharp each time, so it was the title camera passing a near leaf
  (the game's own near blur, the "Visual check" item the tenth run found matching the classic build), not the shot.
- Mouse on the suit swatches (Silly, `build/tmp/sw.ini`): clicking Brittany twice wrote `suit_brittany=e53935`, then
  `fb8c00`; clicking Charlie wrote `suit_charlie=e53935` (each click steps the colour; the ini keeps them).
- Onion route for tests (`build/tmp/onion.ps1`, local; see Pikmin limit under "Blocked"): the day-35 sandbox reaches
  the Onion menu every time now and takes Pikmin out (100 red out, Squad 100 / Field 100).

### Pikmin limit (fourteenth run, 2026-12-16)

**Pikmin limit** un-greyed (`[Gameplay] pikmin_limit = 100..200`, default 100; takes effect when an area loads).
gameopts.c, "Pikmin limit"; the code sites in `patches/pikmin_limit.txt`.
- The Onion menu's cap (the thirteenth run's open question) is no value: its five "how many more" checks
  (main+0xBC3D00..0xBC4800) compute `100 (60 on the hardest difficulty) - every count` from constants built into the
  code. Found from the menu's own "NumError" sound: the game's sound-name table (main+0x16AC4DC) puts
  `OnyonWindow_00/SysNameCall/NumError` at index 0x2B7, and `movw r1, #0x2b7` sits in the menu's add-one function
  (main+0xBC1ADC), whose check main+0xBC4238 holds the 100 / 60.
- gen.py can now make `mov` / `movw rd, #imm` sites patchable (`rt_imm`, like the fps60 constants); the ten sites are
  listed in `patches/pikmin_limit.txt` (a group the engine never applies itself: gameopts.c sets the values live).
  The classic build doesn't read that file.
- With only the menu changed, 133 asked gave 102 out: everything a Pikmin needs is sized 100 + 5 (the captains).
  Logging every pool an area makes through the shared virtual main+0x99DC88 (count in r3) found three of 105 (the
  Pikmin / captain slots, vtable main+0x16E35FC, and two per-Pikmin parts, main+0x162FB9C / 0x162FCB0); raising those
  to 155 then **crashed** at the 106th: a singleton's free list of 105 items (0x78 bytes each, made at main+0xA40780,
  capacity `mov r1, #0x69` at main+0xA40BA4) is popped with no empty check (main+0xBF7800). A new hook site on its
  capacity store (`GA_PIKI_POOL_CAP`, main+0xA40BA8) links our own items (mapped once, 0x5000 bytes) after its last
  one. The game's caps mMaxPikminNum* (the thirteenth run's) are raised too.
- The menu constants and caps follow the limit the area's pools were made with (`g_parea`), never the live setting:
  raising the limit inside an area would otherwise let the Onion hand out Pikmin there's no room for (the crash).
- **Why 200 at most:** at 250 (133 red + 117 rock out) the game wrote through null in its physics workers' contact
  lists (main+0xE9FB00: 0x2800 records of 0x58 bytes per worker, no full check; the add is main+0xEA01E4). Pikmin
  leaving the Onion stand in one pile, about n^2/2 contacts over 3 workers: 250 is ~31,000 against 30,720, 200 is
  ~20,000. Raising those lists would need an `add rd, rn, #imm` site in gen.py (the init loop's end) and wasn't tried.
- Proof (day-35 sandbox copies, `build/tmp/onion.ps1`, shots local `build/tmp/pl150e/`, `pl200/`, `pl250b/`):
  - limit 150: the menu goes to Field 133 (all red), OK: **Squad 133 / Field 133**, 29 a second, ran on 90 s.
  - limit 200: red 133 + rock 67: **Squad 200 / Field 200**, 29 a second (8.8 ms recording, 3,250 draws), ran on.
  - limit 250: Field 250 in the menu, then the contact-list crash above (so the slider stops at 200).
  - limit 100 (default, a research build that logged every pool): all three pools stayed 105, no caps or menu
    constants written (that run's route missed the Onion, so the menu itself wasn't seen at 100 this run).
  - F1 menu by keys (`menutest.ps1`, scratch ini): Gameplay, last row, Right: `[menu] pikmin_limit=191` with its
    ini note; after a restart from 191, Right x15 stops at `pikmin_limit=200`.
- Not tested: the hardest difficulty (its cap is 60 % of the limit), Missions / Bingo with more than 100, a day's end
  with more than 100 out (the sunset count), more than 200 by other routes (sprouts plucked past the limit).
- `onion.ps1` (local) now nudges in four directions between tries (it only nudged toward the camera and missed the
  beam three runs in a row) and takes `-All` (take out the selected type, A, the next one, twice).

### True frames (sixteenth run, 2026-12-17)

**What counts now.** gfx.c asks the driver when each image reached the screen: VK_KHR_present_id2 + present_wait2
(this AMD RX 9060 XT driver has only the v2 extensions, no present_id / present_wait v1, no GOOGLE_display_timing; no
PresentMon on this PC, so no second opinion). Each present gets an id and a content tag (vk.c: the game frame's serial,
+1..5 for its in-betweens); a waiter thread notes each id's screen time. An image whose next one reached the screen
under half a refresh later was replaced before it was shown. Every 10 s a `[true]` log line: presented, shown, replaced,
shown again (same content), distinct a second, gap median / p99 / max, hand-off-to-screen latency. With
`KOPPILE_TRUEFRAMES=1` vk.c also hashes a 480x270 copy of each image (the game's picture, no menu / overlay) and the line
counts a distinct image whose picture equals the one before: the independent proof. The F7 counter's FPS and lows now
come from the distinct images' screen times; its target stays the display's rate (it followed the backoff's cap and
showed green at 60 while aiming for 180); red under 97% of the target. Smoothing's in-betweens that blend nothing
(`interp_frame_blends() == 0`) carry the frame's own tag, so they don't count.

**Proven:** the hashes found no distinct image equal to the one before in any run below (column "same-picture"), and
"shown again" is 0: what the counter counts are different pictures. Before the content tag, the title on an empty save
(the demo prompt) counted 180 for 30 different pictures (1,495 of 1,794 repeats in 10 s). The F7 number matches the
`[true]` count (its own 1 s window against the 10 s one: e.g. 60 / 60 / 60 against 61.2, 29 against 30.1).

**Results** (`build/tmp/tf/matrix.ps1` + `table.py`, local; each line the last 3-5 windows of 10 s; t_ = the title on a
saved game, m_ = Mission stage 1 walking with the camera turning, s_ = the Story area from the day-35 save copy walking
and turning; i = Motion smoothing, leg = Legacy, m1 = the second monitor, 60 Hz; s = `KOPPILE_INTERP_HZ` simulated on
the 180 Hz screen; vs0 = VSync off, rs15 = render scale 1.5, fs1 / fs2 = borderless / exclusive fullscreen; windowed
unless fs):

| test | presented/s | distinct/s | replaced | shown again | gap median | p99 | max | same-picture | F7 FPS (real) | target | clock |
|---|---|---|---|---|---|---|---|---|---|---|---|
| t_off | 30.1 | 30.1 | 0 | 0 | 33.37 | 1.24x | 65.0 | 0 | 29/29/29 (30/30/30) | 30 | - |
| t_i180 | 61.2 | 61.2 | 0 | 0 | 16.69 | 1.71x | 30.1 | 0 | 60/60/60 (31/30/30) | 180 | - |
| t_leg60 | 59.9 | 59.9 | 0 | 0 | 16.69 | 1.46x | 28.2 | 0 | 60/59/60 (59/58/59) | 60 | - |
| t_i60m1 | 60.1 | 49.3 | 322 | 0 | 21.95 | 1.81x | 46.7 | 0 | 49/47/50 (30/31/30) | 60 | - |
| m_off | 30.1 | 30.1 | 0 | 0 | 33.36 | 1.21x | 43.9 | 0 | 29/29/29/29/29 (30/30/30/30/30) | 30 | 1.000-1.000 |
| m_i180 | 70.9 | 70.9 | 1 | 0 | 16.68 | 1.68x | 24.9 | 0 | 60/60/60/90/90 (31/30/30/30/30) | 60/90 | 1.000-1.000 |
| m_i60m1 | 60.1 | 51.2 | 446 | 0 | 17.32 | 1.75x | 32.7 | 0 | 51/51/52/51/52 (30/30/30/30/30) | 60 | 1.000-1.000 |
| m_i120s | 106.1 | 105.7 | 17 | 0 | 8.01 | 2.17x | 28.3 | 0 | 60/120/118/120/119 (30/30/30/30/30) | 90/120 | 1.000-1.000 |
| m_i144s | 58.1 | 58.1 | 0 | 0 | 16.72 | 1.40x | 31.5 | 0 | 60/60/60/60/48 (29/30/30/30/30) | 60/90 | 1.000-1.007 |
| m_leg60 | 60.1 | 60.1 | 0 | 0 | 16.69 | 1.34x | 23.9 | 0 | 60/60/60/60/60 (60/60/60/60/60) | 60 | 1.000-1.000 |
| m_leg120 | 119.0 | 118.7 | 15 | 0 | 8.70 | 1.87x | 18.0 | 0 | 117/120/120/120/119 (119/118/119/119/119) | 120 | 0.980-0.997 |
| m_vs0 | 106.7 | 106.0 | 37 | 0 | 11.04 | 2.93x | 22.2 | 0 | 90/91/160/89/90 (30/30/28/30/30) | 90/150/180 | 0.984-1.000 |
| m_rs15 | 70.9 | 70.8 | 3 | 0 | 16.68 | 1.70x | 24.6 | 0 | 60/60/60/89/90 (29/30/30/30/30) | 60/90 | 1.000-1.000 |
| m_fs1 | 70.9 | 70.9 | 4 | 0 | 16.87 | 1.58x | 34.3 | 0 | 60/60/60/90/90 (29/30/30/30/30) | 60/90 | 1.000-1.000 |
| m_fs2 | 71.3 | 71.3 | 0 | 0 | 16.88 | 1.56x | 33.5 | 0 | 60/60/60/90/90 (30/30/30/30/30) | 60/90 | 1.000-1.007 |
| m_fs2m1 | 54.1 | 54.0 | 4 | 0 | 16.66 | 1.48x | 38.6 | 0 | 29/60/60/60/60 (31/30/30/30/30) | 30/60 | 1.000-1.000 |
| s_off | 30.0 | 30.0 | 0 | 0 | 33.35 | 1.85x | 67.4 | 0 | 29/29/29/29 (30/30/30/30) | 30 | 0.990-1.000 |
| s_i180 | 51.9 | 51.9 | 0 | 0 | 16.78 | 2.62x | 69.0 | 0 | 29/60/60/59 (29/30/30/30) | 30/60 | 0.993-1.000 |
| s_i60m1 | 37.2 | 34.8 | 99 | 0 | 33.25 | 2.09x | 71.1 | 0 | 47/29/29/29 (30/30/31/30) | 30/60 | 0.993-1.000 |
| s_i120s | 44.6 | 44.6 | 0 | 0 | 24.97 | 2.36x | 66.2 | 0 | 58/61/29/29 (29/30/30/30) | 30/60 | 0.993-1.000 |
| s_leg60 | 58.0 | 58.0 | 0 | 0 | 16.70 | 2.70x | 47.7 | 0 | 58/58/58/58 (58/57/58/58) | 60 | 0.963-0.970 |

| target | verdict |
|---|---|
| 30 (smoothing off) | **pass** at the title and Mission 1 (30.1, p99 1.21-1.24x). Story: 30.0 but p99 1.85x: the game's own frames hitch there (max 67 ms = one frame twice), not the pacing |
| 60, smoothing, real 60 Hz monitor | **fail windowed**: ~1 image in 7 replaced (51 distinct of 60; the compositor runs on the 180 Hz primary's clock: screen times sit on a 5.5 ms grid). **Exclusive fullscreen on it: 60, p99 1.48x** (m_fs2m1, after its first window) |
| 60, Legacy | **pass** at the title (59.9, 1.46x) and Mission 1 (60.1, 1.34x). Story: 58.0, clock 0.963-0.970: the game can't hold 60 there (known) |
| 120, smoothing (simulated) / Legacy 120 | can't be even on this PC: 120 doesn't divide 180, so images alternate 1 and 2 refreshes (p99 1.87-2.17x). Legacy 120: 118.7 distinct, clock 0.980-0.997. Needs a 120 / 240 Hz screen |
| 144 (simulated) | can't be even on a 180 Hz screen; the backoff took it to 60 |
| 180, smoothing | **fail**: the pacing backs off to 2 or 1 in-betweens (60-90 a second, p99 1.56-1.70x windowed, borderless, exclusive, render scale 1.5 alike); Story 52, title 61 (see below) |
| Legacy 144 / 180 | don't exist (Legacy is 60 / 120) |
| VSync off (180 aim) | 106 distinct, p99 2.93x: fail |

**Why 180 fails, found tonight (not fixed):**
- The title on a saved game is CPU-bound for smoothing: ~2,100 draws, a replay ~9 ms of render-thread time, so the budget
  allows 1 in-between (60 a second).
- Mission 1 can do it: one window showed **178.6 distinct a second, p99 1.37x** with 5 in-betweens (replays ~3-4 ms),
  but the backoff judges on hand-off gaps, which looked uneven (2.56x) because the swapchain's queue takes up hand-off
  jitter; and with 1 or 2 in-betweens (60 / 90 a second) the reverse holds: hand-offs 1.18x, screen 1.65-1.9x (an
  image meant for 2 or 3 refreshes misses one now and then). So judging on the screen's numbers (tried: diff in
  `build/tmp/research/pacing_truejudge_ladder.diff`) only took it lower (the ladder 0, 1, 2, 5 stopped at 1); going
  straight to 5 on a try then ran into the render-thread budget flipping 4 / 5 allowed (4 isn't usable at 180 / 30, it
  falls to 2), so the images swung between 90 and 180. Reverted: the shipped pacing averaged best (Mission ~71).
- Hand-off-to-screen is at least 12.3 ms windowed (the compositor adds ~2 refreshes), and the spread at 60 a second is
  8 ms (12.4 to 20.4). Snapping hand-offs to the middle of a refresh (with and without that 12.3 ms phase) was tried on
  the title and didn't help there (CPU-bound); never tested on Mission 1 at 2 in-betweens.

**Next steps for 180:** (1) the budget: at a whole ratio, step between usable counts only (180 / 30: 5, 2, 1) with
hysteresis, so 4 / 5 doesn't flicker; (2) then judge the backoff on the screen's numbers (gfx.c's window p99, the diff
above) and try the full count first; (3) refresh-aligned hand-offs for 1-2 in-betweens (deadline = screen time less the
shortest hand-off-to-screen time), tested on Mission 1; (4) for the title, cheaper replays (a replay re-walks every
command list: ~4 us a draw).

**Not checked tonight:** a ghosting dump sequence (no target passed at 180 to dump), the game clock at the title (no
timer runs there). Everything else in the table ran with `KOPPILE_GAMECLOCK` (1.000 except where noted).

### True frames, continued: 180 Hz pacing (seventeenth run, 2026-12-17)

Start state: the tree was clean (last night's `gameopts.c` change was already saved as
`build/tmp/research/typescan_gameopts.diff` and restored); the exe was built before the last commit.

**What changed** (exec.c, interp.c, vk.c, gfx.c):
- **The budget steps between usable counts only, with hysteresis.** At 180 / 30 only 5, 2 and 1 in-betweens are even;
  the estimate sat at the 4 / 5 line and every 4 became 2 (images swinging 90 / 180). Now the count is rounded down to
  one that divides the ratio, made within 85% (GPU) / 80% (render thread) of the interval and kept within 92% / 88%.
- **The game's own image no longer waits behind the next frame's lists.** A per-image trace (`KOPPILE_TRUE_TRACE=<csv>`:
  id, content, hand-off ms, screen ms; `build/tmp/tf/tran.py` reads it) showed at 90 a second the hand-offs exactly 2
  refreshes apart (299 of 299) but the game's own image reaching the screen ~5.5 ms later than its in-betweens (18.5 ms
  against 13): its present carried everything the render thread had recorded of the next frame meanwhile, and the GPU did
  that first. Now `render_flush` sends the recorded work as a submission of its own when a held image is due within
  3 ms (its GPU time added to the game frame's). After: all images the same hand-off-to-screen spread.
- **A guard for the game's clock.** With 5 in-betweens at 180 Mission stage 1 ran at 27-28 game frames a second
  (clock 0.900-0.96: the render thread's replays starve the game thread; each frame only ~37 ms, under the 50 ms
  "late" line). Now when the game's frame gaps average 4% over its interval (not in a level's first 5 s, hitches over 2
  intervals left out) the budget drops one usable count at once and doesn't step up for 10 s
  (`[interp] the game's frames late with in-betweens`).
- Tried and taken back out: hand-offs aligned to the middle of a refresh from the screen's times (no change windowed:
  the misses there are the compositor's, below).

**Windowed vs exclusive, found with the trace:** windowed, hand-off-to-screen is 12-24 ms and ~11% of images land a
refresh early / late in compensating pairs, at any hand-off phase: the desktop compositor (DWM), not our pacing. In
exclusive fullscreen the same route shows 90 a second with 290-297 of 299 gaps exactly 2 refreshes, hand-off-to-screen
2.6 ms; 180 a second 281-296 of 299 exactly 1.

**Results** (same routes and columns as the sixteenth run's table; rows marked * ran before the clock guard: the
guard only lowers counts, so those are upper bounds; `-` clock at the title: no timer runs there):

| test | distinct/s | p99 | F7 FPS (real) | clock | vs sixteenth run |
|---|---|---|---|---|---|
| t_off | 30.1 | 1.24x | 29/29/29 (30) | - | same: pass |
| t_i180 | 40.1 | 1.97x | 29/29/60 (30) | - | 61: the guard saw the game late (replays 9.7 ms each), back to 60 at 1.49x at the run's end |
| t_leg60 * | 60.0 | 1.44x | 60/60/60 (60) | - | same: pass |
| t_i60m1 * | 47.7 | 2.11x | 40/52/47 (30) | - | ~same: compositor |
| m_off * | 30.1 | 1.26x | 29 x5 (30) | 1.000 | same: pass |
| m_i180 | 70.9 | 1.99x | 60/60/60/90/88 (30) | 0.997-1.000 | ~same average; without the guard 111.4 but clock 0.900 |
| m_i60m1 | 54.2 | 1.73x | 54/54/56/56/56 (30) | 1.000 | 51.2: compositor |
| m_i120s (simulated) | 81.4 | 2.05x | 60/60/60/120/117 (30) | 0.993-1.007 | 105.7 (without the guard 118.9); can't be even on 180 Hz |
| m_i144s (simulated) | 50.9 | 1.38x | 60/48/48/48/48 (30) | 1.000 | 58.1; can't be even on 180 Hz |
| m_leg60 * | 60.1 | 1.37x | 60 x5 (60) | 1.000 | same: pass |
| m_leg120 * | 117.2 | 1.81x | 114-119 (116-119) | 0.967-0.990 | ~same: 120 isn't even on 180 Hz |
| m_vs0 | 97.4 | 1.80x | 87-169 (28-30) | 0.993-1.000 | 106.0 at 2.93x, clock 0.984 |
| m_rs15 | 92.5 | 1.79x | 89-90 (30) | 0.993-1.000 | 70.8 at 1.70x |
| m_fs1 | 104.0 | 2.31x | 89-175 (29-30) | 0.993-1.000 | 70.9 at 1.58x |
| m_fs2 | 84.1 | 1.57x | 60/90/90/90/90 (30) | 1.000 | 71.3 at 1.56x |
| m_fs2m1 * | 60.0 | 1.33x | 60 x5 (30) | 1.000 | 54.0 at 1.48x: **pass** (60 Hz monitor, exclusive) |
| s_off * | 30.0 | 1.87x | 29 x4 (30) | 0.993-1.000 | same (the game's own hitches) |
| s_i180 * | 51.9 | 2.43x | 29/60/60/58 (30) | 0.993-1.000 | same |
| s_leg60 * | 58.1 | 2.47x | 58 x4 (58) | 0.963-0.970 | same: the game can't hold 60 there |

Every run: "shown again" 0 and the hashes found no distinct image equal to the one before (except m_i144s: 1), so the
F7 number is distinct pictures; it matched the `[true]` count as before.

**Verdict:** 30 and Legacy 60 pass (title, Mission 1); 60 with smoothing passes on the real 60 Hz monitor in exclusive
fullscreen (now 60.0, p99 1.33x from its first window); windowed on that monitor fails (the compositor runs on the 180 Hz
screen's clock). **180 with smoothing doesn't pass on this PC:** the render thread can't make 5 replays a game frame
in Mission stage 1 without slowing the game (clock 0.90), so it holds 2 (90 a second, even: exclusive p99 1.23-1.27x
in the trace runs) and tries 5 again after a wait. 120 / 144 need a 120 / 144 Hz screen (simulated on 180 they can't
be even). Legacy 144 / 180 don't exist. Story at 180: 52 (CPU-bound, as before).
**Next for 180:** cheaper replays (a replay re-walks every command list, ~4 us a draw: record each list's Vulkan
commands once and re-play them with the blended uniforms only), then 5 fits the budget. No ghosting dump: no 180 run
held 5 long enough to dump a sequence.

### True frames, eighteenth run: the game no longer waits for the in-betweens (2026-12-17)

Start state: tree clean, the exe matched HEAD (the prompt's "uncommitted gameopts.c change" didn't exist: it was the
sixteenth run's, already saved). Goal A again: 180 with smoothing.

**Found** (two research aids, both off by default): `KOPPILE_SAMPLE=<file>` samples the render thread's instruction
pointer during replays (exec.c; resolved with nm, local `build/tmp/prof/sym.py`); `KOPPILE_WAIT_LOG=<n>` logs the game
thread's long waits for the render thread. The `[pace]` line now says how long the game waited (fences / presents).
- With 5 in-betweens the game thread waited **7.2 s of every 10 s** on a fence (0 with 2). The game presents, does its
  update, then waits on a fence placed right after that present before recording the next frame; that present's item
  included all 5 replays (~25 ms), so the game ran at 27 a second (the clock 0.93, the seventeenth run's guard then
  dropped the count).
- A replay's CPU: AMD driver 29-33%, our walk of the records 16%, draw 13%, stage_set 10%, waits 8% (slot sleeps, GPU
  fences); Vulkan's own descriptor calls only 0.26 ms a present (`KOPPILE_VK_PROFILE` now splits allocation / writes).

**What changed** (vk.c, exec.c):
- **The frame's tape.** As the frame's own lists run, every command is copied in order into a tape (and the storage
  bytes the one global-memory shader reads, `gmem_snap`); its replays run from the tape, not the game's command memory
  (the game rewrites its records for the next frame). Over 96 MB, or `KOPPILE_INTERP_TAPE=0`: as before.
- **The present counts as done before its in-betweens** when the tape holds the frame (`present_done_early`): the
  game's fence is satisfied, it records its next frame while the in-betweens are made; the render thread draws that
  frame after them, in order. Safe because the game can't get two frames ahead (its next fence waits for those), its
  uniforms are double-buffered by frame parity, geometry is copied a game frame at a time, textures are never freed and
  pools / programs take the replay lock. Known limit: a texture-pool slot the game re-registers in that time, or a
  CPU texture copy's source rewritten, shows the next frame's texture in an in-between (not seen).
- **The backoff steps to the next usable count** below the most the window made (it took the last frame's count: a
  failed try of 5 at 180 dropped to 1 = 60 a second when that frame made 2; now 2 = 90).

**Results** (`build/tmp/tf/matrix.ps1`, same routes and columns as before; 0 "shown again" and 0 repeated pictures in
every run; F7 FPS matched the `[true]` count):

| test | distinct/s | p99 | F7 FPS (real) | clock | seventeenth run |
|---|---|---|---|---|---|
| t_off | 30.0 | 1.23x | 29 x3 (30) | - | 30.1: pass |
| t_i180 | 59.9 | 2.03x | 60 x3 (30) | - | 40.1 |
| t_leg60 | 60.0 | 1.44x | 59-60 (59-60) | - | 60.0: pass |
| t_i60m1 | 51.9 | 1.84x | 48-53 (30) | - | 47.7 (compositor) |
| m_off | 30.0 | 1.24x | 29 x5 (30) | 1.000 | pass |
| m_i180 | 110.7 | 2.88x | 90/148/146/90/89 (30) | 1.000 | 70.9 |
| m_i60m1 | 55.4 | 1.81x | 52-60 (30) | 1.000 | 54.2 (compositor) |
| m_i120s (simulated) | 80.8 | 2.26x | 60 x3, 116, 115 (30) | 0.997-1.000 | 81.4 |
| m_i144s (simulated) | 58.1 | 1.49x | 60 x4, 48 (30) | 1.000 | 50.9 |
| m_leg60 | 60.0 | 1.38x | 60 x5 (60) | 1.000 | pass |
| m_leg120 | 117.6 | 1.88x | 116-119 (117-120) | 0.960-0.997 | 117.2 (120 isn't even on 180 Hz) |
| m_vs0 | 109.9 | 2.97x | 88-148 (30) | 1.000-1.007 | 97.4 |
| m_rs15 | 109.3 | 2.77x | 87-154 (30) | 0.997-1.000 | 92.5 |
| m_fs1 | 115.6 | 2.96x | 90-165 (30) | 1.000 | 104.0 |
| m_fs2 | 101.2 | 2.90x | 90 x4, 168 (30) | 1.000 | 84.1 |
| m_fs2m1 | 60.1 | 1.34x | 60 x5 (30) | 1.000 | 60.0: pass |
| s_off | 30.0 | 1.85x | 29 x4 (30) | 0.993-1.000 | same (the game's hitches) |
| s_i180 | 44.6 | 2.61x | 29-60 (30) | 0.993-1.000 | 51.9 (CPU-bound there, as before) |
| s_i60m1 | 40.1 | 2.42x | 28-48 (30) | 0.993-1.000 | - |
| s_i120s (simulated) | 51.7 | 2.68x | 29-60 (30) | 0.993-1.000 | - |
| s_leg60 | 58.1 | 2.47x | 58 x4 (58) | 0.963-0.970 | same |

**Verdict:** still passing: 30, Legacy 60, and 60 on the 60 Hz monitor in exclusive fullscreen. 180 with smoothing
still doesn't pass, but it now gets there part of the time: with 5 in-betweens Mission 1 shows 135-168 distinct a
second at clock 1.000 (it was 0.90), so the 10 s windows the try keeps average 110 (was 71). It backs off because
those images aren't even (p99 2.5-3x): the render thread now runs ~16 ms behind the game's presents, and 5 replays of
~4.3 ms plus the frame's own lists don't fit a game frame with room left. 120 / 144 still need a real 120 / 144 Hz
screen; Legacy 144 / 180 don't exist (Legacy is 60 / 120).
**B (errors):** the validation layer on Mission 1 at 180 with this change (`VK_ADD_LAYER_PATH` = the SDK's Bin, as
the earlier runs): 0 messages; with the layer the render thread is too slow for most replays (frames reach it late, so
in-betweens are skipped as designed): one 2 s window ran them at 79 a second, also 0 messages. 20 of 20 sandboxed
headless boots good (`build/tmp/boots.ps1 -Count 20 -Tag n18`, `KOPPILE_SANDBOX` on a copy of the title save,
`KOPPILE_INI` a scratch copy).
**Next for 180:** fewer Vulkan calls a draw in a replay (the driver is a third of it): descriptor sets kept across
replays (uniform buffers as dynamic offsets), vertex buffers bound in one call, then 5 should fit.

### Olimar and Louie in Captain suit colors (nineteenth run, 2026-12-17)

Start state: tree clean, exe = HEAD (the prompt's "uncommitted gameopts.c change" didn't exist, third night running).
**A this run:** no engine change since the eighteenth run's full matrix, validation runs and 20 boots, so they weren't
re-run. 180 with smoothing stays the one failing target; last night's render-thread profile (`build/tmp/prof/`, local)
has no single hotspot (AMD driver 33%, draw 14%, stage_set 10.5%, exec_rec 8%, ntdll 10%, ucrt 6%), so the fix is
the re-architecture already written down (record each list's Vulkan commands once, re-bind blended uniforms by dynamic
offset), not a one-night change. Decided: go to C.

**What changed** (texpack.c, menu.cpp): the suit row now has five swatches, Alph, Brittany, Charlie, **Olimar**,
**Louie** (`[Silly] suit_olimar`, `suit_louie`, rrggbb or default, read at start like the others).
- Found offline: the five suits are `playerA..E_body` in romfs `player/pikminAll.szs` (one BFRES; the BNTX inside
  read by local `build/tmp/research/bntxls.py`). texpack_hash over each texture's bytes, with NVN format 0x48 (BC3),
  gives Alph's, Brittany's and Charlie's known hashes exactly, so Olimar `458e09fab6e26b8a` (playerE_body, own colour
  #e64029 red) and Louie `6412e2305b625684` (playerD_body, #005dcd blue) are the same method. The cutscene copies
  (`demo_share/playerD_demo`, `playerE_demo`) have the same bytes. The letters are not the captain order: the first
  try had them swapped, and a shot showed it.
- The suit's own colour: the median of the most common hue among the BC3 blocks' end colours (the same method gives
  Alph's #2091cd and Charlie's #318d00 exactly).
- Menu fix: a step skips palette colours near the suit's own (Olimar's red, Alph's blue and Brittany's pink used to
  step to a palette colour that looked the same: the first press seemed to do nothing; in ERRORS.md).

**Proof** (sandbox copies of the day-35 save, which has Side Stories unlocked; route `KOPPILE_INPUT=50:l+r;56:down;
58:a;64:a;...;88:a` = main menu, Side Stories, Olimar's Assignment, solo; shots at presents 4400 / 4700 / 5000;
local `build/tmp/ol/`, `captures/`):
- `suit_olimar=43a047`, `suit_louie=00acc1`: Olimar (the one with the cursor, red bubble on the HUD) in green, Louie in
  cyan; the same presents with no suit settings: Olimar red, Louie blue (`build/tmp/ol/cmp.png`). Log:
  `[texpack] 458e09fab6e26b8a / 6412e2305b625684 (512x1024) recoloured (Silly colours)`.
- Menu by keys on the title (F1, E x5, Down x3, Right / Left, Enter): `[menu] suit_olimar=fb8c00`, `suit_olimar=fdd835`,
  `suit_alph=e53935`, `suit_louie=e53935`, written to the scratch ini; five swatches drawn in the chosen colours.
**Not done:** `playerD2_body` (`b897c5bcdf98763b`, a second Louie / special-scene body) isn't recoloured (not seen on
screen).

### Write breakpoint for research (twentieth run, 2026-12-17)

`engine/runtime/watch.c`, off by default: `KOPPILE_WATCH=<guest addr hex>,<bytes hex>,<ms>[,<unit hex>]` makes the host
pages holding that guest range read-only `<ms>` after start; a vectored handler logs each write inside the range as
`[watch] +<offset> written by main+<fn> ... now <value>, <ms>; from <callers>` and steps over it with the trap flag.
The writer is the recompiled function nearest below the faulting host code; the callers come from unwinding the host
stack (guest calls are host calls), so the chain is the guest call chain. `<unit>` logs once per (writer, offset /
unit), such as one line per writer per pooled object; at most 400 lines. Limits: another thread writing the page
while it is open for one write is missed; writes done by a host helper (memcpy in the runtime) name the nearest guest
function, not the real one. It slows the game (two exceptions a write) on pages written every frame. Used for Text
speed (see "Blocked"); meant next for Ultrawide's aspect value.

### True frames, twenty-first run: the cassette, and a screen-side judge (2026-12-17)

Start state: tree clean (only the owner's untracked prompt / tool files), exe = HEAD. Goal A: 180 with smoothing.

**What changed** (vk.c, exec.c, gfx.c, interp.c, objects.c):
- **The cassette.** A frame's first in-between replays the tape as before, but into a secondary command buffer
  (`SIMULTANEOUS_USE`) with a ring and descriptor pool of its own (`g_cas`, `FRC` picks them while it records). Its
  other in-betweens don't replay: `interp_prepare` blends for their t, the blended uniform copies (`g_patch`: ring
  offset + the log's copy index, `interp_last_cb` now also names the replayed copy) go into the frame's ring and one
  `vkCmdCopyBuffer` puts them over the cassette's, then `vkCmdExecuteCommands`. Only uniform buffers differ between a
  frame's in-betweens (geometry, texture entries, storage snapshots are the frame's), so that is all a play rewrites.
  A held image due mid-record goes out as before (`replay_poll` steps out of the cassette for it). Falls back to the old
  replay when the cassette's ring / pool fills, when an image was replaced since it was recorded (render-scale change),
  or with `KOPPILE_INTERP_CASSETTE=0`.
  Render-thread time per in-between at 180 in Mission stage 1: **avg 1.3 ms (max ~4), was ~4.3**; the first one (it
  records) ~4 ms, the plays ~0.5 ms.
- **The backoff also asks the screen.** `gfx_true_p99x()` gives the screen's own gap p99 / median over the pacer's
  window (present_wait2 times); a window counts as uneven only when the hand-offs **and** the screen are over 1.6x.
  With the cassette, exclusive fullscreen showed 178 a second at 1.27x on screen while the hand-offs read 2.7x (the
  swapchain's queue takes up the jitter), and the old judge backed off. New `[pace]   on screen: p99 ..x` line.
- **The known risk, checked:** a temporary detector (game-thread `register_texture` writing a slot while a replay
  read the pool) **fired**: bursts of ~20 consecutive slots at the load from the title into Mission 1, each run. Now a
  replay holds the pool lock shared, so a registration waits for it (`[interp] a texture registration waited for a
  replay`, 4 a run, at loads only). The cassette's plays read no pool at all, so the exposure is the first in-between
  only. Copy buffers: a replay's buffer-to-texture copies read guest memory when recorded; plays repeat the GPU copy
  from the cassette's ring (the same bytes), so a source the game rewrites meanwhile doesn't reach them.
- Tried and taken back out: planning the latency on the first in-between's own cost (it records) rather than the
  average (two exclusive / borderless runs then backed off from 5 both times).

**Proof, Mission stage 1 at 180 (walking, camera turning):**
- Exclusive fullscreen (`fs2.ini`), once 5 held: **179.2 / 179.6 / 179.4 / 178.5 distinct a second, screen p99
  1.17-1.27x**, 0 shown again, the hashes found no repeated picture, game clock 1.000, F7 `180 FPS (real 30)`
  matching `[true]`. Borderless (`fs1.ini`): 178.5-179.6 at 1.16-1.26x for 40 s in one run.
- Ghosting: 24 images in a row dumped at presents 17000-17023 (exclusive, 5 held; local `build/tmp/ghost/cas180/`,
  sheet `cas180_sheet.png`): mean change image to image 13.0-13.3, then 16.5-16.8 as the turn sped up, the same within
  a game frame as across frames; no repeat, no jump; the sheet shows no doubled edges (leaf, mushrooms, captain).
- Per-image trace (`KOPPILE_TRUE_TRACE`, borderless): the few late images are the game's own (slot 0) and the first
  in-between (the one that records): 9-17 of ~3,500 per 20 s.
- **Not stable yet:** of 7 exclusive / borderless runs, 3 held 5 to the end; in the others a window after the try read
  2.2-3.0x on screen (151-174 a second; one exclusive run had 33 images replaced in it) and it backed off to 2 (90 a
  second, 1.2-1.4x) for 20-40 s. The trace of such a run (`m_fs2g.csv`): the replaced and late images are again mostly
  slot 0 (the game's own) and slot 1 (the in-between that records). Windowed stays
  compositor-bound (30-42 images replaced per 10 s at 5: screen 2.1-3.0x), as found before.

**The full table again** (`matrix.ps1`, same routes and columns; last windows of each run, so the 180 rows average in
the 90 ramp before the try; 0 shown again and 0 repeated pictures everywhere):

| test | distinct/s | p99 | F7 FPS (real) | clock | eighteenth run |
|---|---|---|---|---|---|
| t_off | 30.1 | 1.19x | 29 x3 (30) | - | 30.0: pass |
| t_i180 | 60.0 | 1.71x | 60 x3 (30) | - | 59.9 (CPU-bound title, as before) |
| t_leg60 | 60.0 | 1.39x | 60 x3 (59-61) | - | 60.0: pass |
| t_i60m1 | 56.8 | 2.01x | 51-60 (30) | - | 51.9 (compositor) |
| m_off | 30.0 | 1.19x | 29 x5 (30) | 0.997-1.000 | pass |
| m_i180 | 118.9 | 3.05x | 90 x3, 173, 153 (30) | 0.997-1.000 | 110.7 (windowed: compositor) |
| m_i60m1 | 57.1-60.0 | 1.33-1.5x | (re-runs, see below) | 1.000 | 55.4 |
| m_i120s (simulated) | 81.4 | 2.59x | 60/118/119/60/60 (30) | 1.000 | 80.8 |
| m_i144s (simulated) | 71.2 | 1.39x | 72 x5 (30) | 1.000 | 58.1 |
| m_leg60 | 60.1 | 1.32x | 60 x5 (60) | 1.000 | pass |
| m_leg120 | 118.9 | 1.35x | 116-120 (117-120) | 0.985-0.997 | 117.6 at 1.88x |
| m_vs0 | 119.9 | 2.92x | 89-176 (30) | 1.000 | 109.9 |
| m_rs15 | 112.6 | 3.06x | 89-157 (30) | 1.000 | 109.3 |
| m_fs1 | 156.7 | 2.36x | 89, **180 x4** (30) | 1.000 | 115.6 |
| m_fs2 | 157.5 | 2.34x | 90/164/177/**180/180** (30) | 1.000 | 101.2 |
| m_fs2m1 | 60.1 | 1.09x | 60 x5 (30) | 1.000 | 60.1 at 1.34x: pass |
| s_off | 30.0 | 1.70x | 28 x4 (30) | 0.997-1.000 | same (the game's hitches) |
| s_i180 | 43.0 | 2.39x | 28-60 (30) | 0.993-1.000 | 44.6 (CPU-bound) |
| s_i60m1 | 36.8 | 2.34x | 29-56 (30) | 1.000 | 40.1 |
| s_i120s (simulated) | 37.3 | 2.33x | 28-58 (30) | 0.993-1.000 | 51.7 |
| s_leg60 | 58.1 | 2.70x | 58 x4 (58) | 0.963-0.973 | same |

m_i60m1 in the matrix ended at 17 s with **`vkQueueSubmit: -4` (device lost)** during the load into Mission 1; 5
re-runs (with and without the pool lock) didn't repeat it (in ERRORS.md, open). Its re-runs: 60.0 a second at
1.33x, and 57.1 with 20-31 replaced per 10 s (the compositor, run to run).

**Verdict:** everything that passed still passes (30, Legacy 60, 60 on the 60 Hz monitor in exclusive fullscreen, now
1.09x). **180 with smoothing passes in exclusive and borderless fullscreen when 5 holds** (179 a second, 1.17-1.27x,
clock 1.000, F7 = `[true]`, no ghosting), but in half the runs one uneven window still backs it off to 90 for a while;
windowed it doesn't pass (the compositor). Story stays CPU-bound (its own lists). 120 / 144 still need such a screen.
**Next for 180:** find what makes the odd uneven window (the trace's late images are slot 0 and 1: the frame's own
lists plus the cassette's record share one game frame; recording the cassette while the frame's own lists are walked,
the same pass, would take the record's ~4 ms off), and the device lost if it shows again.

### True frames, twenty-second run: steadier 180 (written up by the twenty-third run, 2026-12-17)

The twenty-second run committed this (2a7a986) and re-ran the table but ended before writing it here; this is from its
commit, its ERRORS.md note and its logs (`build/tmp/tf/n22*.log`, `x*.log`, local).

**What changed** (exec.c, interp.c, vk.c):
- The first in-between is planned at its own cost (it records the cassette: ~3.5 ms against ~2 for the plays), with up
  to 3/4 of a game frame of latency at a whole multiple (the half-frame cap left slot 1 ~1 ms short); 20 images are held
  (13 waiting for that latency).
- The pacer judges only steady windows: a try's window counts once its count was made, and a window whose count the
  budget or the game-clock guard changed for 10% of its frames isn't judged (2 and 5 mixed read 2-2.5x by construction
  and had backed 5 off for 20-40 s).
- The game-clock guard steps down only when the game spent half its lateness waiting for the render thread (streaming
  hitches had tripped it about once a minute).

**Proof, Mission stage 1 at 180, exclusive / borderless:** of 5 runs on the final build, 2 held 5 in-betweens in every
measured window (177.6-179.6 a second, screen p99 1.18-1.47x), 1 more by the end; 1 backed off once on a real 1.65x
window; 1 never got past 2 (backoffs on the title and the load slow the ladder). Clock 1.000.

**The table again** (`matrix22.txt`, rows prefixed x; same routes as the twenty-first run's table): everything that
passed still passes **except two rows that died with `vkQueueSubmit: -4` (device lost)**: xm_i60m1 (60 Hz monitor,
windowed) at ~127 s and xm_i120s (simulated 120) at ~130 s, both a few seconds into Mission 1, with 1-3 in-betweens,
the game clock stalling first (a GPU hang, not a bad call). Their clock column (0.000) is that crash, not pacing.
Other rows: xm_fs2 142.7 a second (180 x1, 178, then backed off to 90), xm_fs1 121.0, xm_fs2m1 60.1 at 1.32x, xm_leg60
60.1, xm_leg120 119.0, xt_off / xm_off 30, the Story rows as before (CPU-bound). See the twenty-third run's entry for
the device lost.

### True frames, twenty-fourth run: 180 holds (2026-12-17)

The prompt's description of 180 (111 a second, no reuse of recorded commands) was older than the code: the cassette
(twenty-first run) already records each frame once and replays it. With it, 5 in-betweens hold 177-179.7 a second at
p99 1.2-1.5x **when the pacer keeps them**; the 22nd run's logs (`n22o`-`n22s`) showed why it often didn't, so this run
fixed the decisions, not the drawing (exec.c `pace_note_present`, interp.c's game-clock guard):
- **The game's own hitches aren't judged:** a window that's uneven while the game's own frames were late (over 1.35x
  its interval, 3 or more) and it waited for the render thread less than half that lateness (the clock guard's test)
  is the game's (n22s: a 3.1x window after the load with 58 ms waited took 2 down to 1, then 40 s at 60 a second).
- **A borderline window needs a second:** the screen at 1.6-2x backs off only if the window before was uneven too
  (n22r: one 1.65x window between 1.3x ones cost 20 s at 90). Over 2x backs off at once as before.
- **A load resets the ladder and settles:** a window with a gap over 500 ms puts the cap back to 5 (backoffs earned on
  the title or a menu had left Mission stage 1 at 2, climbing a step per 20 s), and the next 2 windows aren't judged
  (every Mission stage 1 run reads 4.7-6x while the level streams in, the game waiting too).
- **The game-clock guard averages over ~100 frames, not ~30:** a one-second stall tripped it (5 -> 2 for 10 s) with the
  clock at 1.000 and the game waiting 1.5-4% of the time; the 0.90-0.96 clocks it is for still trip it in seconds.

**Proof, Mission stage 1 at 180 (`tf.ps1 -Route mission`, walking and turning; `build/tmp/tf/m24.txt`, the measured
windows, last 50 s):**

| run | mode | distinct/s | screen p99 | F7 (real) | clock |
|---|---|---|---|---|---|
| n24d | exclusive | 179.2 | 1.23x | 180/180/179/177/180 (30) | 0.997-1.000 |
| n24h | borderless | 178.8 | 1.33x | 180 x5 (30) | 0.997-1.000 |
| n24j | exclusive | 178.5 | 1.49x | 180/180/178/179/180 (30) | 0.997-1.000 |
| n24k | borderless | 177.9 | 1.99x (one window) | 175/180/180/179/180 (30) | 1.000 |
| n24l | exclusive | 178.0 | 1.45x | 167/180/180/177/180 (30) | 0.993-1.000 |

All within 3% of 180 (174.6); 4 of 5 under 1.5x in every window. The final build's three runs (j, k, l) held 5 from the
first judged window after the load to the end; the misses left are single windows at 1.7-2x (once a run or less), which
the strike rule rides out. A 12-run sequence on the way (n24a-i) showed each fix's effect in turn (n24f backed off on
two uneven windows in a row: the intended behaviour). **Ghosting:** 24 images dumped at presents 17000-17023
(`KOPPILE_VK_DUMP`, exclusive, 5 held; local `build/tmp/ghost/n24/`, sheet `n24_sheet.png`): image-to-image change
14.2-14.8, a little higher every 6th (the game's frame), no repeat, no jump, no doubled edges (leaf, mushrooms,
captain, cursor). The texture-pool risk is covered by the twenty-first run's pool lock (`[interp] a texture
registration waited for a replay` 4 times a run, as then; the drawing code is the same). No device lost in this run's
17 smoothing runs.

**The table again** (`matrix24.txt`, rows prefixed y, same routes as the twenty-second run's; local
`matrix24_out.txt`):

| test | distinct/s | p99 | F7 (real) | clock | against the 22nd run |
|---|---|---|---|---|---|
| yt_off / ym_off / ys_off | 30.1 | 1.19x / 1.18x / 1.70x | 29 (30) | 1.000 | same |
| yt_leg60 / ym_leg60 / ys_leg60 | 60.0 / 60.0 / 58.2 | 1.38x / 1.35x / 2.40x | 60 / 60 / 58 | 0.963-1.000 | same (Story CPU-bound) |
| ym_leg120 | 118.1 | 1.75x | 119 | 0.965-0.999 | same |
| **ym_fs1** (borderless 180) | **178.1** | **1.43x** | 180/180/177/180/176 | 0.997-1.000 | **passes** (was 121.0) |
| ym_fs2 (exclusive 180) | 103.7 | 2.70x | 90 x4, 178 | 1.000 | fails (was 142.7): below |
| **ym_fs2m1** (60 Hz monitor, exclusive) | **60.1** | **1.08x** | 60 | 1.000 | passes (was 1.32x) |
| ym_i180 (windowed 180) | 73.8 | 2.52x | ... 0 | - | **device lost** at frame 5469 (was 120.4) |
| ym_i144s (simulated 144) | 61.3 | 3.12x | 0/80/65/60 | - | **device lost** at frame 2343 (was 72.1) |
| ym_i60m1 (60 Hz monitor, windowed) | 58.5 | 1.73x | 59-60 | 1.000-1.007 | up (device lost then) |
| ym_i120s (simulated 120) | 118.6 | 2.53x | 116-120 | 0.997-1.000 | up (device lost then) |
| ym_vs0 / ym_rs15 (windowed 180) | 137.8 / 149.1 | 3.1x | 90-180 | 1.000 | up (119.8 / 91.9): the compositor |
| yt_i180 / ys_i180 | 80.8 / 61.4 | 2.16x / 2.36x | | | title: nothing blends; Story CPU-bound |
| yt_i60m1 (60 Hz monitor, windowed) | 38.2 | 2.01x | 54/29/29 | - | down (54.4): the compositor drops 1 in 6 there, the pacer backed off to 0 (failed before too) |

Nothing that passed before fails. ym_fs2: the level streamed in for 30 s with the game really waiting for the render
thread (0.5-1.3 s a window, screen 2.8x), so backing off was right, but the retry still waited 40 s from a failure on
the title (the load reset only a lowered cap): now every load resets the retry wait to 20 s. Re-run exclusive three
times on that build (`m24b.txt`): n24m 177.6 a second (worst window 1.64x), n24n 179.0 (1.24x), n24o 178.4 (1.67x),
F7 180 in 14 of 15 windows, clock 1.000; each held 5 from the load to the end. The two device losts (windowed again,
fault report empty) are in ERRORS.md.

**Where 180 stands:** the rate passes in every exclusive / borderless run since the load rule (8 of 8: 177.6-179.2 a
second, within 1.4% of 180); the screen's p99 is 1.15-1.45x in most windows, with one window at 1.6-2x in about half the
runs (a render-thread stall: the game waits 200-400 ms in it), so "p99 under 1.5x in every window" holds in 4 of 8. The
remaining lever is the render thread's own cost (record the cassette while the frame's lists are walked, one pass not
two: the twenty-first run's note). Windowed 180 stays the compositor's (137-149 a second).

### Text speed (twenty-second run, 2026-12-17)

**Done: the row is live (Gameplay, Slow / Normal / Fast; `text_speed=slow|normal|fast`).** Found in one more box, from the
twentieth run's lead (the letters are pooled panes animated by the layout):
- A temporary wrapper on the layout's `AnimTransformBasic::Animate` (main+0xFCAD24: enabled byte +0x14, binds +0x1C /
  count +0x20, so the frame float is +0x10) logged every transform bound to a `T_TextType_00` pane: **one transform per
  letter** (0x64 apart, parent `birthCharPane_Parent`), all at frame 0 when the window loads, each going 0 -> 1 when its
  letter starts, one every 94-109 ms (3 game frames). (Local: `build/tmp/research/animtr_probe.c`, `letters.py`.)
- `KOPPILE_WATCH=80876c10,c8,198400,4` (two letters' transforms, armed between the layout's load at ~198 s and the
  first letter at ~199.2 s on the `ach_new` / `sub_input.txt` route): each letter's start is main+0xFCC178 writing its
  frame, called from **main+0x9AD434**, the message window's typewriter, then main+0xFCC380 (the layout's animate) steps it.
- main+0x9AD434 (`this` = the window part's +0x208): returns early while a pause counter (+0xF4) counts down; else a
  tick (+0xBC) steps once a call, letter i starts when the tick equals ceil(start[i]) (floats at +0xD0, +0xC8 letters;
  start = vtable +0x10 enable, +0x58 play at 1.0), and the run ends when the tick passes +0xC0 (a callback at +0xFC). It
  is reached only through one vtable slot, main+0x9AD42C (`ldr r0, [r0, #0x208]; b 0x9AD434`, in the vtable at
  main+0x16C1A78, no other vtable holds it), so `dispatch_override` there changes this window only.
- **gameopts.c `type_wrap`:** Fast runs the typewriter twice an update, Slow every other update. The tick compare is
  `==`, so letters can't be skipped by adding to the tick: running it is the safe way; pauses scale the same way, and
  each letter's pop-in animation plays as before. Installed from the options thread when the setting isn't Normal (a
  change in the F1 menu applies at once; back to Normal the wrapper just calls through).

**Proof** (new-game route, `build/tmp/tsrun.ps1`, the probe on; 48 letters started in each run, 0 errors, the game at
30): Normal a letter every 94 / 109 ms (median 94), **Fast median 47 ms** (31-79: two letters some frames), **Slow
median 203 ms** (187-219). Not checked: a screenshot of the box mid-typing at Fast (the timing is the proof), and
other message windows than the opening's (the same part class draws them).

### Aspect Ultrawide (twenty-fourth run, 2026-12-17)

**Done: the Ultrawide choice of Display > Aspect ratio is live (`aspect=ultrawide`).** From the twenty-third run's
patch point:
- gameopts.c `proj_wrap`: `dispatch_override` on sead `PerspectiveProjection`'s rebuild (vtable +0x30, main+0x10E6E3C;
  no `bl` reaches it, so the override sees every call). When the projection's aspect (+0xAC) is 16:9 and Ultrawide is
  on with a window wider than 16:9, the rebuild runs with the window's aspect there and the field is put back
  afterwards (other readers keep 16:9). On a change of setting or window shape, `uw_apply` sets the dirty byte +4 of
  each projection seen (getDeviceProjectionMatrix main+0x10E6770 checks it through vtable +0x3C, rebuilds into +8 and
  then sets +5 so the device matrix follows).
- vk.c `render_wide_aspect` (the window's width / height when Ultrawide is on and the window is wider than 16:9, else
  0) and the present stretching the game's image over the window then, as `stretch` does. The layouts (HUD, menus)
  use the same perspective cameras, so they narrow by the same amount and the stretch gives them back their shape:
  they stay in the middle 16:9.
- The classic build reads `aspect=ultrawide` as 16:9 (only `stretch` means anything there), so the shared ini is safe.

**Proof** (`build/tmp/tf/uw.ini`: a 1680x720 window, 21:9; `uw169.ini` the same window at 16:9; Mission route, shot at
present 4300; local `captures/screenshot_20261217_190536.png` / `_190821.png`): with Ultrawide the 3D picture fills the
window with more of the stage at each side (a Bulborb at the left edge that the 16:9 shot doesn't have), objects keep
their shape (the mushrooms, the captain), and the HUD (timer, sun meter, spray, squad / field, captain icon) sits at
the same pixels as in the 16:9 shot. The log: `[gameopts] aspect 2.33333: 1 perspective projections rebuilt`, then
~30 widened rebuilds a second (one camera is rebuilt every frame) of 4-6 projections. Title, Mission menu, stage list
and the stage's loading card shot too (`_191011` .. `_191112`): the title's 3D background fills the window with the
menu in the middle. Nothing at the screen edges popped out (the game culls with its camera's frustum, which is built
from the widened matrix).
**Known limits** (in ERRORS.md): the image keeps the game's 16:9 size and is stretched, so it is softer across by the
widening (1.31x at 21:9; non-uniform render scale would fix it: `TexBk.sc` / `pass.sc` as x / y); in the Mission menus
the planet's cloud layer ends in a grey square past the 16:9 edge, and the loading card's dimming covers only the middle
16:9. Not tried: a real 21:9 monitor in fullscreen (the window test is the same path), 32:9, smoothing with Ultrawide.

## M7 prep

### M7 prep: the engine built on the player's PC (2026-12-14)

- `python engine/build.py --gamecode --kit <dir>` writes the engine kit: the runtime's objects and archives
  (libkoppile_rt.a, SDL3), its headers and kit.json (compile flags and link line, read from CMake's build.ninja so the
  two builds can't drift). `engine/tools/gamebuild.py` generates the game's C from an exefs (gen.py), compiles it with
  clang and links it with the kit (as C++ through `--driver-mode=g++`, so no clang++.exe is needed). No CMake or Ninja.
- `tools/pipeline.py` Build has a last stage, "Building the new engine": koppile_engine.exe next to Koppile.exe,
  skipped when `engine.json` (engine/tools + kit hash, exe size) matches. A failure is a note, not an error: the
  classic exe stays the default. In a checkout it needs `build/engine_kit`; a package carries `engine_kit/`.
- Launcher: Settings > Engine (Classic / New (preview)), shown once koppile_engine.exe exists, kept in `engine.txt` in
  the work folder (not Koppile.ini: the classic exe rewrites it). `KOPPILE_ENGINE` still overrides for tests.
- `tools/make_package.py` ships the kit, `engine/tools/*.py`, `engine/runtime/game_addresses/*.h` (gen.py reads them),
  libc++ / libc++abi and the Windows import libraries kit.json links, and ImGui's license. It calls build.py with its
  default compiler: the pipeline's x86_64-w64-mingw32-clang.exe is another path to CMake, which reconfigures and
  rebuilds all 396 steps.
- Proven: gamebuild from `E:\pikmin3\exefs` built 344 files in about 5 minutes; the exe boots to the title (2,140
  draws a present at 30.0, the same as the CMake build). An unchanged gamebuild takes 111 s (gen.py); the pipeline
  skips it (Build in 1 s). Pipeline Build on `build/`: the engine stage made build\recomp\koppile_engine.exe in 257 s.
  The package's own Python, clang and kit (nothing from this PC's toolchain) built it in 246 s and it boots to the
  title the same. Launcher test mode: the row shows, New survives a restart, Play starts build\recomp\koppile_engine.exe.
- Not done: a KoppileSetup.exe install end to end (romfs extraction on a fresh folder), and a PC without
  llvm-mingw or Python installed.

### M7 prep: KoppileSetup.exe on a clean folder (fifteenth run, 2026-12-16)

- `python tools/make_package.py` (KOPPILE_NSTOOL set): KoppileSetup.exe 77 MB, 2,594 files, 285 MB installed.
- `KoppileSetup.exe --silent --dir build\clean_install --no-shortcuts`: exit 0 (no shortcuts, no Apps-list entry).
- Build as the launcher runs it: the package's own `toolchain\python\bin\python.exe -X utf8 tools\pipeline.py build
  --work <install>\build` with the base, update, prod.keys and the package's nstool, TMP in the work folder and PATH
  cut to `C:\Windows\system32;C:\Windows` (nothing from this PC's Python, llvm-mingw or nstool). **30 minutes, exit
  0** on this PC's hard drive: romfs extraction, recompile, classic Koppile.exe (9.8 MB), then the engine stage
  (koppile_engine.exe 116.5 MB, 4 minutes). The install with its built game is 9.8 GB.
- The installed engine, `koppile_engine.exe --game <install>\build\recomp` (Play's command line), day-35 sandbox copy,
  pikmin_limit=150: `Pikmin limit 150: 10 Onion menu constants` and the three caps written (so the player's gamebuild
  makes the fourteenth run's new sites from `patches/`), no pool error lines; the Story area at 30 (1,600 draws a
  present), F3 shot the same as the repo build's (local `build/tmp/uw/ci_*.png`).
- The installed classic Koppile.exe starts on its own fresh folder (window up and the game running after 60 s).
- Not done: the setup's windowed pages and the launcher's three file dialogs by hand (silent install only), and a PC
  that has never had Visual C++ runtimes (this one has them).

## M7: switch over

### The new engine is the launcher's default (fifteenth run, 2026-12-16)

- `engine_choice()` (launcher/src/files.cpp): New whenever koppile_engine.exe is built, unless `engine.txt` says
  `classic` (picked in Settings > Engine, now "New" / "Legacy (classic)"). No exe: the classic one plays, as before.
  Why now: every gate in the plan holds (all of the game played in the engine through M3-M6, the F1 menu's rows wired
  or Blocked with reasons, the player's PC builds it: the clean install above). The classic build stays buildable and
  selectable for one release (M7's own rule); SwitchRECOMP and snxvk are **not** deleted (tonight's rule: never break
  the classic build), so the plan's second M7 step waits for the owner.
- The launcher's "game already running" check (flow.cpp `game_running`) now sees koppile_engine.exe too (it only
  looked for Koppile.exe, so Build could start while an engine started another way was running).
- Proven in the launcher's test mode (`KOPPILE_LAUNCHER_TEST`, `--work build\clean_install\build`, no engine.txt):
  the Engine row reads `new`; choosing Legacy wrote `engine.txt: classic`, and after a restart the row reads
  `classic`. Not tested: Play from the launcher in this run (its command line is unchanged; the installed engine was
  started with that same command line above), and the running check with a real second process.

## Recomp Achievements

### Recomp Achievements: events for RecompLauncher (2026-12-14)

- The library (Recomp Achievements License 1.0, rcheevos and cJSON MIT) is in `engine/third_party/recomp_achievements/`
  at upstream commit 3b95f14, unmodified, built with the engine (`engine/build.py --tests` builds its tests). Credits:
  README ("Supports Recomp Achievements"), THIRD_PARTY.md, ENGINE_LICENSE.md; the package ships its licenses. Nothing
  in KoppileLauncher.
- `engine/runtime/achievements.c` (events mode): start, the 30 Hz frame loop, save loads, cheats (`put()` in the menu,
  a `[Cheats]` value off its default; no Cheats row is wired yet), presence, and 28 events from Story progress in memory
  (SingleGameParams), cutscene and course opens, and the play reports (`prepo:u`, new). Every hook and address, and
  what is verified, is in `docs/achievements/HOOKS.md`; the list is `docs/achievements/koppile.json`; what to send
  RecompLauncher is `docs/achievements/SUBMIT.md`.
- Started bare (RecompLauncher), the exe plays from its own folder when `Koppile_data\exefs` is next to it.
- Proven:
  - SDK tests on Windows: test_rules, test_ra, test_reconnect_win pass.
  - `engine/tests/fake_recomplauncher.py` (the SDK's fake launcher, for the named pipe) on the day-35 Story route:
    hello, frames (event frame numbers), 4 save_loaded (save select and load, debounced from 25 reads), the baseline
    day 35 / 30 fruit / Pikmin types 0xec / areas 0x1f, 14 events as earlier, presence "Story: the great oak, day 35".
  - The same route in the library's Test Mode with the list: every event maps to its title, 0 PROBLEM.
  - Mission stage 1: presence "Mission: treasure 1"; the game's play reports reach `prepo:u` (`event_common`).
  - Without a launcher: title pacing and draws as before (median 33.3 ms, p99 1.1x, 2,138 draws), no errors.
  - Started from another folder with no arguments: log, ini, RomFS and save from its game folder; title; connected.
- Not proven (needs play): a new Pikmin type or fruit earned live, bosses / crew / ending (cutscene names only),
  mission results and the medal numbers, 66 fruit kinds, "all missions cleared" (not done), casual from a cheat (no
  cheat exists yet in the engine).

### The title's idle movie, and a new game to the first area (2026-12-14)

- What looked like "a new game stops in its opening movie" was the title screen's idle movie (it plays after a couple
  of minutes on the title; my scripted A presses had never reached a new game). It needed `audout:u` (now
  `engine/runtime/audout.c`), and then crashed its audio thread: the SDK's `GetReleasedAudioOutBuffer` passes an
  8-byte array and returns entry 0 without reading the count, so with nothing released it took stack garbage as a
  buffer. audout now zeroes the array (0 = none). The whole movie plays with sound (3,480 frames) and the title comes
  back.
- A new game on an empty save (demo import: Don't Import, Save data created, title, Story, One, NEW, Normal, then A):
  the intro cutscenes, then the first area, `mapC_single.szs` (the frozen site: a new game starts in area C, not A).
  With the fake RecompLauncher: baseline day 1 / 0 fruit / no types / areas 0x04, `reach_area_3` live (not earlier),
  presence "Story: the tundra, day 1". The list's area titles no longer say "first site".
- The F7 overlay v2 also checked in Mission 1 in borderless (2560x1440) and exclusive (1280x720) fullscreen: drawn,
  0.06-0.08 ms.
