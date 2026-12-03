# 60/120/144 FPS by interpolation: known issues

## Summary (2026-12-03 overnight)

- **Route:** interpolation (3B). The game logic stays at 30 ticks a second, so its speed is right at every rate. `docs/HFR_INVESTIGATION.md` explains why one real dt (route 3) can't work for this game.
- **Ghosting:** the replays drew into render targets the game reads again next tick (light adaptation, a bloom history, luminance reductions). They're now saved and put back around the replays. The owner's crisp double image wasn't reproduced here, so please check the title at 60 on your screen.
- **Speed:** game time matches real time within 0.5%, and the captain runs at the same speed, at 30/60/120/144/uncapped.
- **Not met on this PC:** even frame spacing at 144 and uncapped (p99 2.2x and 3.0x of the target). The GPU can't hold that many replays, so the renderer falls back to 120 and keeps retrying. 30, 60 and 120 pass.
- **Still at 30:** particles and other effects made anew each tick, the HUD's own animations. The Story area matches about 89% of draws (target 95%).
- **Smoke tests:** 10 minutes each at 60 and 144 in the Story area (Day 35), walking and turning the camera. No crash, and the game clock stayed at x1.000 and x0.999. 60 held 60. At 144 this PC showed 60-140 depending on the view.
- **Fixed (2026-12-03): the Plasm Wraith turned partly or fully black above 30.**
  - Cause: the game writes five different cameras into the camera buffer's address each tick (the main view plus four used by about 450 draws: shadows and the Wraith's reflection). Interpolation blended every one of them towards the previous tick's first camera, so those passes were drawn from a nonsense viewpoint in every in-between frame.
  - Fix: each different camera at that address is now paired with its own counterpart from the last tick. A camera with no counterpart is shown as its tick drew it.
  - Found by turning interpolation off for one group of constants at a time (`hfr lerpmask`): with only the camera interpolated, the Wraith went black; with everything but the camera, it never did.
  - Checked: three 4-minute walks at 144 with the Wraith on screen up to nine times, always gold. Mission stage 1 at 30/60/120: speed unchanged, and 120's frame spacing improved (p99 1.39x to 1.06x).
  - Also fixed on the way: integers in constant buffers (texture handles such as `09745ca0`) were blended as if they were floats. Words smaller than 2^-63 or larger than 2^64 as floats are no longer interpolated.

`frame_mode=interp` (the default, "Motion smoothing" On in F1 > Display) keeps the game at its own 30 ticks a second and draws the frames in between by replaying each tick's GPU commands with the constants (camera, object matrices, bones) interpolated between the last two ticks. How it works: `docs/research.md`, "Frame rate by interpolation". This file lists what still doesn't look right. Checked in Mission stage 1 and the Story area (Day 35), at 60 and 120, camera turning; Mission stage 1 also at 144 (2026-12-03).

## Looks right

- The camera, the captains, the Pikmin, creatures, the ship and the Onion: smooth at 60 and 120, measured frame by frame (`hfr shots`).
- The HUD, the minimap and the menus: shown as the game drew them each tick, no smearing. The mission timer reads right in every in-between frame as it changes (134 frames over 8 changes at 144); before 2026-12-03 the frame or two after a change could show it scrambled ("0::40"), because a replay read the HUD text the game was already writing for its next tick.
- The game's speed: 30.0 ticks a second at 30, 60, 120, 144 and uncapped, and the game's own mission clock runs at x1.000 of real time at 30/60/120/144 (`KOPPILE_TRACE=perf`), so the day, the juice, walking, throws and AI take the same real time (the day counts ticks: `docs/research.md`).
- Camera cuts (a new camera position more than 150 units away, or a turn of more than about 17 degrees in one tick) show the new frame at once, no smear.

## Still steps or isn't right

- **HUD elements and the minimap move at 30.** They're drawn into the shown frame, or don't use the camera, so they show each tick's own picture. Their animations (the minimap turning, the timer, counters) step at 30 while the world is at 60/120.
- **Effects made anew each tick step at 30.** Particles, sparkles, the whistle ring, light beams and other sprites whose vertices the game writes at a new place each tick can't be matched across ticks, so they show the tick's own position. Same for a draw with several look-alikes (a group of the same particle) whose closest match is far away (more than 40 in its own constants: `hfr snapd <n>` to try other values).
- **A sphere-grid effect** (seen near the Onion in Mission stage 1) shows only in the game's own frames, not the in-betweens, so it flickers at 60/120. Not yet looked into.
- **The heavier Story areas don't hold 120 on the test PC.** The game's own GPU work plus three replays don't fit in 33 ms there, so the in-betweens drop to 90 (or 60) shown a second to keep the game at 30; 120 comes back when there's room. Mission stage 1 holds 120.
- **Rates that aren't a multiple of 30** (144 is 4.8 frames a tick) are spaced evenly across ticks: 5, 5, 5, 5, 4 frames, each at its own point between the two ticks. When the PC can't keep up it drops to a whole number of frames a tick (4, then 3, ...) and tries the full rate again later; heavy disk writes (a screenshot on a spinning drive) can cause a short drop.
- **Display** uses the refresh rate of the monitor the window is on. **Uncapped and anything above 240 Hz show 240** (8 frames a tick at most).
- **The in-betweens are one tick behind.** Interpolating between the last two ticks means what's shown is up to 33 ms later than at 30 (as in other interpolating ports). Turn Motion smoothing off for the lowest delay.
- **Two-player split screen isn't checked.** Only the camera most draws use is interpolated, so the second player's half would likely move at 30 (its objects match, but its camera isn't found). Not tested yet.
- **Things that appear or vanish between ticks** (a Pikmin plucked, an enemy dying) show from the game's frame on, not before.

## Step 4 measurements (2026-12-03, Mission stage 1, captain running back and forth, `KOPPILE_TRACE=perf`)

| Setting | FPS shown | Game clock vs real time | Captain run speed (units/s) | Present p99 / target |
|---|---|---|---|---|
| 30 | 30.0 | x0.9996 | 151–154 | 1.08 |
| 60 | 60.0 | x1.0004 | 153–155 | 1.05 |
| 120 | 120.1 | x0.9995 | 157 | 1.39 |
| 144 | 126.6 | x0.9976 | 159–161 | **2.22** |
| Uncapped (240) | 116.6 | x0.9958 | 158–160 | **2.98** |

- Game time matches real time within 0.5% at every rate. The captain runs at the same speed at every rate. The differences come from the 2-second sampling windows: the record's speed is 160.
- **144 and uncapped fail the evenness check (p99 under 1.5x) on the test PC.** Its GPU can't fit the game's frame plus four or more replays in 33 ms in Mission stage 1. The renderer drops to 4 frames a tick (120) and tries the full rate again later. Each try and drop gives a few uneven frames. When it holds, 144 is even (1.06x). A faster GPU, or setting 120, avoids it.
- The F1 Display row "Frame rate" now offers 30/60/90/120/144/165/240/Uncapped/Match display. "Match display" uses the monitor's rate, halved until it's 240 or under. The values were checked in the settings parser. The row wasn't looked at on screen overnight.

## Test commands (the sandbox's control file, `SWR_CTRL`)

`hfr fps 30|60|120|144|display|uncapped` (or any rate 30-240), `hfr mode interp|off|legacy60`, `hfr shots <name>` (the next 3 ticks' images to `captures/`), `hfr nolerp 1` (replays with no interpolation, to tell a replay problem from an interpolation one), `hfr check 1` (counts replay reads whose memory changed since the tick), `hfr lerpmask <n>` (what is interpolated: bit 0 the camera buffer, bit 1+stage a draw's own buffers of that stage), `hfr camdump <n>` (logs the camera versions in a tick and the camera words that changed), `hfr qlog <n>` (logs odd interpolations: flipped unit 4-vectors, huge values, non-finite results), `hfr hist 0` and `hfr norep 1` (the ghosting fix off; replays off), `hfr snapd <n>`, `hfr dump <ticks>`, `hfr cap <ms> <file>`. Every 10 s the log has an `hfr:` line: frames shown and game ticks a second, draws matched, the GPU thread's time a tick and how many frames a tick it's showing, and how many replay vertex/index reads were served from the tick's own data. KOPPILE_TRACE=perf logs every 120 presents: FPS against the target, game ticks a second, the game clock against real time, the captain's ground speed and the present intervals (p50, p99 and p99 against the target).
