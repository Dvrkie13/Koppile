# 60/120 FPS by interpolation: known issues

`frame_mode=interp` (the default, "Motion smoothing" On in F1 > Display) keeps the game at its own 30 ticks a second and draws the frames in between by replaying each tick's GPU commands with the constants (camera, object matrices, bones) interpolated between the last two ticks. How it works: `docs/research.md`, "Frame rate by interpolation". This file lists what still doesn't look right. Checked in Mission stage 1 and the Story area (Day 35), at 60 and 120, camera turning.

## Looks right

- The camera, the captains, the Pikmin, creatures, the ship and the Onion: smooth at 60 and 120, measured frame by frame (`hfr shots`).
- The HUD, the minimap and the menus: shown as the game drew them each tick, no smearing.
- The game's speed: 30.0 ticks a second at 30, 60, 120 and uncapped, so the day, the juice, walking, throws and AI take the same real time (the day counts ticks: `docs/research.md`).
- Camera cuts (a new camera position more than 150 units away, or a turn of more than about 17 degrees in one tick) show the new frame at once, no smear.

## Still steps or isn't right

- **HUD elements and the minimap move at 30.** They're drawn into the shown frame, or don't use the camera, so they show each tick's own picture. Their animations (the minimap turning, the timer, counters) step at 30 while the world is at 60/120.
- **Effects made anew each tick step at 30.** Particles, sparkles, the whistle ring, light beams and other sprites whose vertices the game writes at a new place each tick can't be matched across ticks, so they show the tick's own position. Same for a draw with several look-alikes (a group of the same particle) whose closest match is far away (more than 40 in its own constants: `hfr snapd <n>` to try other values).
- **A sphere-grid effect** (seen near the Onion in Mission stage 1) shows only in the game's own frames, not the in-betweens, so it flickers at 60/120. Not yet looked into.
- **The heavier Story areas don't hold 120 on the test PC.** The game's own GPU work plus three replays don't fit in 33 ms there, so the in-betweens drop to 90 (or 60) shown a second to keep the game at 30; 120 comes back when there's room. Mission stage 1 holds 120.
- **Uncapped shows 120.** It interpolates 4 frames a tick like 120; it doesn't follow a higher refresh rate yet.
- **The in-betweens are one tick behind.** Interpolating between the last two ticks means what's shown is up to 33 ms later than at 30 (as in other interpolating ports). Turn Motion smoothing off for the lowest delay.
- **Two-player split screen isn't checked.** Only the camera most draws use is interpolated, so the second player's half would likely move at 30 (its objects match, but its camera isn't found). Not tested yet.
- **Things that appear or vanish between ticks** (a Pikmin plucked, an enemy dying) show from the game's frame on, not before.

## Test commands (the sandbox's control file, `SWR_CTRL`)

`hfr fps 30|60|120|uncapped`, `hfr mode interp|off|legacy60`, `hfr shots <name>` (the next 3 ticks' images to `captures/`), `hfr nolerp 1` (replays with no interpolation, to tell a replay problem from an interpolation one), `hfr check 1` (counts replay reads whose memory changed since the tick), `hfr snapd <n>`, `hfr dump <ticks>`, `hfr cap <ms> <file>`. Every 10 s the log has an `hfr:` line: frames shown and game ticks a second, draws matched, the GPU thread's time a tick and how many frames a tick it's showing.
