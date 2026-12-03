# Confirmed findings

Facts checked against a real dump, so later sessions don't re-investigate. Only facts here: no game code or data.

## Target version: update 1.1.3

| Item | Value |
| --- | --- |
| Title ID (base) | `0100F4C009322000`, Application, version 0 |
| Update title ID | `0100F4C009322800` (patch) |
| Update title version | 262144 (`0x40000`, "v4") |
| Display version (control.nacp) | `1.1.3` |
| Update key generation | 11 |
| Update ticket | yes (titlekey crypto); the base NSP has no ticket |

The update's program NCA holds a complete exefs (not a delta), so the 1.1.3 `main` comes from the update alone. The romfs in the update is a patch over the base game's romfs and needs the base program NCA to merge (`nstool --basenca`).

## Merged romfs (base + 1.1.3)

- 3413 files, 6.47 GB. Top-level folders are per region/language (`USEng`, `EUEng`, `JPJpn`, ...) plus the shared `CMCmn`.
- Partition `/1` of the update's program NCA, merged with `--basenca` (the base program NCA's romfs is its section 1).
- nstool 1.9.2 checks every block of the merged romfs against the update's hash tree while extracting (`HierarchicalIntegrityStream`). Tested: 3 flipped bytes in the base NCA's romfs made it fail with "Data layer block(s) failed hash validation". So a merge that succeeds proves the base data, because the update itself is checked against its metadata hashes.

## Dump quirks

- A base NSP may have no ticket while its program NCA still uses titlekey crypto (rights ID `0100F4C009322000000000000000000B`). nstool then takes the title key from `title.keys` next to `prod.keys`.
- A base program NCA can differ from the SHA-256 in the base metadata (seen with a real dump) while its romfs still passes the update's hash tree. The difference is presumably in the header, made by the dumper; it doesn't matter, because Koppile takes exefs from the update and romfs through the update's hash tree.
- nstool 1.9.2 prints `NCA Header Main Signature: FAIL` and `ACID Signature: FAIL` even for a pristine update NCA whose SHA-256 matches its metadata, so those warnings say nothing about a dump's integrity.

## The game is 32-bit ARM, not ARM64

- `main.npdm` flags byte (offset 0x0C) is `0x04`: the 64-bit-instruction bit is off, address space type 2 (32-bit).
- Instruction statistics over `.text` (1.1.3): `main` 4,455,752 words, 84.9% with the A32 "always" condition, 16,743 `bx lr`, 49,783 `push {...}`, 0 AArch64 `ret`, 0 AArch64 `stp x29, x30`. `sdk`, `subsdk0` and `rtld` look the same (81-87% A32 AL).
- So the code is AArch32, mostly A32 (whether there is any Thumb code hasn't been checked). The 64-bit flag is consistent with a Wii U port.
- SwitchRECOMP v190 (commit `713c861`) translates AArch64 only. Its `nxloader.parse_npdm` reads `is64` but nothing uses it. Run on this exefs, its analysis finds 4 functions / 5 instructions, and its MOD0/dynamic parsing finds no symbols, relocations or imports (it expects 64-bit ELF structures).

## 32-bit module layout (for the recompiler)

- MOD0 sits at offset 8 in `main`, `sdk` and `subsdk0`, and at 0x2018 in `rtld`. Its dynamic section is Elf32 (8-byte entries), symbols are 16 bytes, relocations are REL (`DT_REL`=17, `DT_PLTREL`=17), with `R_ARM_RELATIVE` = 23 keeping its addend in the patched word.
- MOD0's two "eh_frame_hdr" offsets point at `.ARM.exidx` instead: 8-byte entries, the first word a prel31 offset to a function start. Entry counts: `main` 55,158, `sdk` 17,159, `subsdk0` 7,584, `rtld` 22. No entry is odd, so there is **no Thumb code**.
- Relocation targets inside `.text`: `main` 55,929 (vtables and callbacks). Symbols: `sdk` 24,407, `subsdk0` 10,362, `main` 26.
- `switch` statements compile to `cmp rC,#N / bhi / adr rA,T / ldr rB,[rA,rC,lsl #2] / add pc,rA,rB`, with T (N+1 offsets relative to T) right after the `add`: 1,175 of them across the four modules. Calls into other modules go through classic ARM PLT stubs (`add ip,pc,#0,12 / add ip,ip,#n,20 / ldr pc,[ip,#m]!`, padded with `D4D4D4D4`).
- Reached code: 120,814 functions, 6,338,594 instructions, 345,485 literal-pool and table words. With the current translator 321 instructions are unsupported (0.005%), almost all uncommon NEON in `sdk`.

## 32-bit SVC register layout (from the game's own SDK stubs)

The SDK's 32-bit SVC stubs sit in one table in `sdk`. Each stub takes its C prototype under the ARM procedure call standard (r0-r3, then the stack; 64-bit values in an even register pair or 8-byte aligned on the stack), moves stack arguments into r0/r4-r7, and stores outputs from r1 upward. Compared with the 64-bit layout (x0-x7) only these differ:

| SVC | Inputs (32-bit) | Outputs (32-bit) |
| --- | --- | --- |
| 0x08 CreateThread | r1 entry, r2 arg, r3 stack top, **r0 priority, r4 core** | r1 handle |
| 0x0B SleepThread | ns in **r0:r1** | |
| 0x0E GetThreadCoreMask | r2 handle | r1 core, mask in **r2:r3** |
| 0x0F SetThreadCoreMask | r0 handle, r1 core, mask in **r2:r3** | |
| 0x18 WaitSynchronization | r1 handles, r2 count, timeout in **r0 (low) / r3 (high)** | r1 index |
| 0x1C WaitProcessWideKeyAtomic | r0, r1, r2, timeout in **r3:r4** | |
| 0x25 GetThreadId | r1 handle | id in **r1:r2** |
| 0x29 GetInfo | r1 id0, r2 handle, id1 in **r0 (low) / r3 (high)** | info in **r1:r2** |
| 0x34 WaitForAddress | r0, r1, r2, timeout in **r3:r4** | |
| 0x43 ReplyAndReceive | r1 handles, r2 count, r3 reply target, timeout in **r0 (low) / r4 (high)** | r1 index |
| 0x44 ReplyAndReceiveWithUserBuffer | r1 buffer, r2 size, r3 handles, **r0 count, r4 reply target, r5:r6 timeout** | r1 index |
| 0x5F FlushProcessDataCache | r0 handle, address in **r2:r3**, size in **r1 (low) / r4 (high)** | |
| 0x70 CreatePort | r2 max sessions, r3 is_light, **r0 name** | r1 server, r2 client |

Every other SVC the game uses has the 64-bit layout, just in 32-bit registers. The game uses 58 SVCs: 0x01-0x1D, 0x1F, 0x21-0x23, 0x25-0x29, 0x2A, 0x2F, 0x32-0x36, 0x40, 0x41, 0x43-0x45, 0x48, 0x49, 0x50-0x53, 0x5F, 0x70, 0x72.

## Audio renderer buffers

The game allocates one block and puts the `nn::audio::AudioRendererConfig` work buffer directly after the renderer work buffer, whose size comes from `audren:u` GetWorkBufferSize (command 1). `InitializeAudioRendererConfig` makes an allocation aligned to 0x1000 inside the config buffer, so the service's size must be a multiple of 0x1000 (as on the console), or the config buffer is misaligned and the last allocation doesn't fit. Its parameters: 48000 Hz, 240 samples per frame (`0xBB80`, `0xF0`), revision `REV7`.

## Aiming: how the game reads it (for mouse aim)

- **Default (Gyro Function Off):** the cursor sits ahead of the leader in the direction they face; the left stick moves and turns the leader, the right stick looks around (camera), ZR locks on. Nothing reads the gyro in this mode.
- **Motion aim is a game option:** pause menu > Other Settings > Gyro: *Gyro Function* Off/On, *Cursor Control* Stick/Pointer, *Gyro Control (U/D)* and *(L/R)* Normal/Reverse. The choice is kept in the user save's `setting.sav` (6 bytes) and survives a restart. (Other Settings only opens from the in-game pause menu; on the title screen's Options it does nothing.)
- **Pointer mode reads the six-axis sensor of the Pro Controller (npad No1, full key).** `main` imports `nn::hid::GetSixAxisSensorHandles`, `StartSixAxisSensor`, `GetSixAxisSensorStates` (all called from one engine controller-update function at `main`+`0x10AD598`) and `GetSixAxisSensorState` (`main`+`0xCAAEDC`). It also imports `InitializeMouse`/`GetMouseStates` and `InitializeKeyboard`/`GetKeyboardState`, called from one function at `main`+`0x10AAF58`; nothing seen so far uses them in play.
- **Measured axes, pointer mode, 1280x720:** a positive rotation rate around the sensor's **z** axis moves the cursor **right**, around **x** moves it **down**, around **y** (roll) does nothing. Near the middle one degree is about 59 pixels; the cursor stops at the screen edge, about 11 degrees across and 6 up/down from the centre. Recentring the sensor's direction to identity puts the cursor back in the middle of the screen.
- **So mouse aim = pointer mode fed by a virtual gyro.** Koppile turns mouse movement into the z and x rates (about one pixel per count at sensitivity 1.0), integrates them into the angle and direction fields, with no limit of its own: the game picks its pointer centre itself (it changes after scenes), so a limit counted from Koppile's centre blocked one side of the screen. Moving the mouse far past an edge means moving back that far before the cursor leaves the edge. The stick-aim alternative (the right stick) is only the camera in this game.

## Frame rate

- **The game asks for present interval 2** (30 FPS) in every `QueueBuffer` (input offset `0x2C`). It does not wait for vsync itself: on the console the buffer queue holds it to 2 vsyncs.
- **Its logic advances a fixed step per frame.** Measured with the sun clock on the HUD over the same real time: 73 px in 90 s at 30 presents a second, 117 px at about 47 a second (ratio 1.60 against 1.57). Before Koppile honoured the interval, the game ran up to twice as fast; the runtime now holds each frame for its interval (`SWR_SWAP_INTERVAL=0` turns that off).
- **Engine frame constants:** `main`+`0x148BAF0` = 30.0 (`kFrameRate`) and `main`+`0x148BAF4` = 1/30 (`kFrameTime`), in .rodata, reached through the GOT slots `main`+`0x1747008` (~110 code sites) and `main`+`0x1747004` (~60 sites). No other global holds 1/30 at run time (scanned all writable memory in play: only particle-like arrays in the heap).
- **Halving those constants and presenting every vsync is not enough:** applied before the game starts (`patches/fps60.txt`), the sun clock still moved at the per-frame rate (75 px a minute at ~45 FPS against 49 at 30). The day clock, and probably more systems, count frames. A real 60 FPS needs each per-frame system found and fixed. No public 60 FPS patch exists for this game (the Fl4sh9174 mod pack only has ultrawide and resolution patches, for 1.1.1).
- 27 other code sites load 1/30 as a local literal (list from the scan, e.g. `main`+`0xD1C954` passes it to one update call), and 3 load 1/60. Patching all 27 as well (plus the two globals) still left the day clock at the per-frame rate (63 px a minute at 38 FPS).
- **The day clock is still unfound.** A value that rises ~0.13-0.23 a second and stops while paused (`0x21010490`, copied each frame to `0x1D3DD840`) turned out to sit in a material/shader parameter block (neighbours 0.003, 0.01, 3.16, -50; `sdk` memset + the strided copy at `main`+`0x1027C44`..`0x1027CD0` move it into a constant buffer), so it's an effect's animation time, not the clock. Searches that came up empty while playing vs paused: u32 counters that move by exactly the frame count, rising/falling 32-bit values, rising/falling doubles, floats changing at a steady rate per frame. Pausing does stop the day clock (the sun moved ~3 px over 33 s with 1.5 s unpaused). The chime sounds (`GameTimer/SysNameCall/Chime*`) are referenced by ID through a sound-name table (`main`+`0x16ACB00`, indexed from `main`+`0x13459D8`), not by name.
- **The mission timer and the day clock (found 2026-11-25):** both live in the GameTimerMgr singleton (252 bytes; created by `main`+`0xE0BFE0`, instance pointer through the GOT slot read at `main`+`0xE0C058`). Fields: +228 the length in minutes (7.0 for a 7:00 mission), +232 the per-frame step `1/(minutes*60*30)`, +244/+248 a second length and step (100.65 minutes in a mission; the day clock in Story), +68 the elapsed fraction. The steps are computed in `main`+`0xE0C5C8` and again on reset in `main`+`0xE0C2D0`; the 60.0 comes from a literal (`main`+`0xE0C600`, `+0xE0C4CC`), **the 30.0 is a `vmov.f32 #30.0` immediate**. That's why the earlier searches for 1/30 and 30.0 words missed it: immediates are encoded in the instruction, not stored as data, and the recompiled code has them baked in as C literals, so a data patch can't reach them.
- **The 30.0 and 1/30 immediates (2026-11-30):** 152 plain `vmov.f32 #30.0` sites in `main`. Most are distances and heights (`y + 30`, `distance < 30`), some turn a per-frame tuning value into units per second (`main`+`0xC005DC`, `+0xBF7E20`: the Pikmin's speed, `param/3.75*2*30`) and must stay 30; about 26 are time. So doubling all of them (the old `k30 60`) was wrong: it doubled distances and the Pikmin's speed. 1/30 is also built with `movw`/`movt` in 16 places, which no literal search finds: the mover constructors (`main`+`0xB1B354`, `+0xB1B444`, `+0xB1B624`, `+0xB1BC54`) and the physics world (`+0xE93448`, step at `[world+0x230]`). The recompiler emits each such immediate as `old ^ swr_kimm[site]` (zero = the game's own value) and `patches/fps60.txt` names the sites (`imm` lines, checked against the instruction).
- **Movers:** position +0x40/+0x50/+0x60, speed +0x70 (leaders' squads 170, others 120), dt +0x80, body +0x98 (velocity at body+0x11C, set through `main`+`0xE8F164`).
- **The global frame rate (30.0, 93 reads)** nearly always multiplies a per-frame tuning value, so it stays 30; nine reads multiply a position delta and are doubled. **The global frame time (1/30, 71 reads)** becomes 1/60, except 13 reads that go to per-frame units and back (`v*dt`, blend toward a per-frame value, `*30`).
- **Countdowns:** 42 literals of -1/30 (`t += -1/30`), all patched. Six 1/15 steps, two sway angles (12 and 48 degrees a frame), and the thrown Pikmin's path step (`main`+`0xC61EF4`: 0.075, 0.1 or 0.03 of half the distance a frame) as well.
- **Animations** advance `frame += rate` once a frame in one place, `main`+`0xDE3CE0` (called only from `+0xDE4500`); UI layouts in `+0xE2DE5C`. No time step exists there, so the recompiler emits a factor (1.0 by default, `KSCALE` in `a32.py`) and fps60 sets 0.5. The Pikmin's delay before answering the whistle is an animation.
- **Measured with the position recorder (2026-11-30, Mission stage 1, one run each, so expect some noise; the script clock jitters by up to 0.1 s):** Pikmin answering the whistle run 140-142 units/s at 60 and 119-159 (average about 138) at 30 (537 at 60 before); they start 0.5-0.6 s after the press at 60 and 0.6-0.7 s at 30 (0.28 before); a throw flies about 300 units/s (short throws 243) for the same time at both; the leader walks about 150 at both; the mission timer runs 21 s in 20.97 s; two wandering creatures 48-52 at both (98 before). Story area: the walking creature 85 units/s at 47.8 FPS (106 at full speed) against 116 at 30.
- **The game's clock is its frame count, so 60 needs a steady 60.** In the Day 34 Story area at 2560x1440 this PC presents 47-48 FPS, and the game runs at 0.8 speed there. Mission stage 1 averaged 55.6 in one run.
- **Frame counts (2026-11-30):** the named integer values called ...Frm..., ...Frame..., ...Time... or ...WaitCount count 30 FPS frames (343 of them have a default in the code). Creature data files overwrite some (11 of 58 checked), so `runtime/frames_koppile.c` multiplies them while the game runs: the recompiler calls `swr_khook` in the named values' constructor (`main`+`0x109A8`, object in r0), and a background thread doubles each matching integer once, a second after it's built, and again if a file writes a new value ("frames 2" in `patches/fps60.txt`). Not doubled: movie lengths, frame numbers inside an animation, and values a file sets later than that to exactly twice the old one. In Mission stage 1 all 48 non-zero ones doubled, minimum and maximum together. The effect of each wait wasn't timed.
- **The hopping creature of Mission stage 1** (acceleration per frame, `main`+`0x367B88`) is patched: peak 97 units/s at 60 against 104 at 30 (296 before).
- **Story at 60 (2026-11-30, fixed):** the Day 34 area ran at 46-48 FPS with no thread full because QueueBuffer waited for the frame's GPU fence on the game's own thread: 6.2 ms of game, then 15.4 ms of GPU work, 21.6 ms one after the other. On the console the call returns at once. `runtime/present_koppile.c` now waits for the fence and shows the frame on its own thread, and DequeueBuffer waits for a free buffer (the game has two). Same spot, idle: 59.4-60.0 FPS; 8 minutes of walking and whistling: 59.3 average, 58.1 lowest 10 s. The leader walks 140 units/s there. `SWR_SYNC_PRESENT=1` is the old way (recordings use it too); `SWR_FRAMETIME=1` logs where each frame's time goes every 10 s. The GPU thread is now about 93% of a core there at 60, so heavier scenes can still dip. Single frames of about 100 ms, seen before the change too, weren't looked into.
- **Still wrong at 60 (known):** other enemies may have their own per-frame accelerations. Counters with no name (Pikmin +0x7A4, +0xE28, `main`+`0x50F514` and 10 more sites) are untouched, as are float frame counts (`mFrameThrow`, `mBoundTime`, `mFrmRandTurn`). Blend factors per frame settle twice as fast. `mWhistleCount` and `mFrameThrow` doubled made no difference to the whistle delay or the throw. The whistle circle's own timing wasn't measured again.
- **The 27 `1/30` literal-pool words (2026-11-25, second pass):** 22 are per-frame timesteps (`t += 1/30` accumulators, `v * 1/30`, or a dt chosen between 1/30 and 1.0) and are patched to 1/60 in the fps60 group. The claim here that this made throws right was wrong (it rested on single screenshots): recorded, throws still flew about 1.75 times too fast until the path step was patched (above). Not patched: `main`+`0xE9E734` and `+0xF96E48` (seconds divided by 1/30 into an integer keyframe index for data authored at 30), `+0xB65478` (unclear use); `+0xA6B2D4` and `+0xE94448` (body sleep timer) were understood later and are patched.
- **Named tuning values:** about 8200 objects with their name at +0x34 and +0x3C, a pointer to themselves at +0x48, value/min/max at +0x54/+0x58/+0x5C (`params` dumps them, `pset` sets one).
- **GPU thread (2026-12-01):** `gmmu_aliases` (nvdrv.c) was 46% of it in two-player Story; `gmmu_koppile.h` indexes the mapped runs (about 2300 in Story). What is left is spread over many functions, with 12% in thread wake-ups and 8% in memory copies.
- **120 (2026-12-01):** every line of `patches/fps60.txt` is a factor of exactly 2 or 1/2, so `patch_koppile.c` applies it twice; named frame counts are multiplied by 4; `svc_vi.c` paces by 1/120 s. Compare recordings on one 1/30 s grid (`cmpan`-style): paths summed per frame exaggerate jitter at high rates.
- **Fourth integer class** of named values: vtable `main`+`0x15878AC` (value at +0x54 like the others). In Mission stage 1 it holds `mWaitFrmMin`/`mWaitFrmMax`(`Full`), `mFrmLive`, `mPortalSpeed`, `mRouteAnimSpeed`, `mShakeHitNum`, `stable_count_threshold`. The rest node `main`+`0x355698` picks its limit (+0xB4 of the node, which sits at creature +0x540) as min + random x (max - min) of `mWaitFrmMinFull`/`mWaitFrmMaxFull` from a global parameter object (+0x1458 / +0x14B8); `mCapacity` (+0x1518) decides between those and the non-Full pair.
- **Creatures' stuck check** (class table `main`+`0x1608C80`; object at creature +0x654, vtable +0x68 = `main`+`0x40B680`): moved distance squared since the last frame < 0.75 x |velocity|^2 x 1/900 (the 1/900 is a literal at `main`+`0x40B778`, read from memory, used nowhere else) counts a counter down (+0xB0); below 2 the walk is ended as stuck. The counter is reset to `mFrmRecognizeStuck` (params +0x19C4) when the creature moves enough. The parameters come from [creature +0x370] vfunc +0xFC (`main`+`0x52AD8`: [+0x44]). Same parameter block: `mSqXZDistWanderReach` 200, `mPropabilityEndWait` 25 (the wait node rolls it each time the idle animation reaches its last frame, `main`+`0x411BF8`), `mLeastWaitCount` 0, `mHomeRadius` 50, `mTerritoryRadius` 200.
- **Creatures' rests** shorten with the frame rate (Mission stage 1, 90 s each): 5.9 / 3.4 / 2.0 s for the creature of class table `main`+`0x15EF88C`, 8-10 / 3-4 / 4 s for `main`+`0x1608C80`. Behaviour-tree node of the first: update around `main`+`0x355CC0`, counter +0xB0, limit +0xB4 (a random whole number between two named values).
- **The camera's smoothing (2026-12-02):** the camera settings object (pointer at `main`+`0x1898B60`) holds 16 camera modes of 0x548 bytes from +0x80 (named values `distance`, `angle`, `fov`, `offset`, then an `rstick_interpolation` group) and 26 more interpolation groups of 0x230 bytes from +0x5534. Each group is the named values `type` (class table `main`+`0x16C4D58`), `coefficient`, `coefficient2`, `coefficient3` (floats, class table `main`+`0x15878E4`), 0x58 then 0x60 apart. The names are plain words without the `m` prefix. `main`+`0x9E6D50` copies a group into an interpolator (type +0x34, coefficients +0x38/+0x3C/+0x40) and the update steps it once a frame: type 2 (`main`+`0x9E68EC`) moves a fraction of the way to the target each frame (`coefficient`, mostly 0.1-0.2; `coefficient2` a first blend, mostly 1); type 3 (`main`+`0x9E5F7C`) turns with a speed that grows by an acceleration each frame (from `coefficient`, 0.0005-0.1) and is capped at `coefficient2` of the angle left. Types 0 and 1 not read. The right stick (`main`+`0xAD6354`: input +0x40, x; its sign from the invert option) sets the target 0.5 x stick radians ahead of the current direction every frame (`main`+`0xAD6608`), so the turn speed is coefficient x 0.5 radians a frame (about 130 degrees a second at 30). Fixed at 60/120 in `frames_koppile.c` (type 2 `coefficient` / mul, other fractions per 1/30 s, type 3 acceleration / mul^2). In Mission stage 1 62 values convert at the start and 124 by the time play starts. Camera code is around `main`+`0xAC8000`-`0xAE8000`; its globals at `main`+`0x16D6884`-`0x16D68D0` (0.1, 0.375, 0.7, 0.975, 6, 75, ...) and `main`+`0x16F42D8` (480, 160, 1.5, 10, ...) didn't change the right stick's turn when poked.
- **Animation controller with a step (2026-12-02):** `main`+`0xFCC380` does frame (+0x10) += rate (+0x24) x step (s0), looping by mode +0x28. The UI layouts call it directly from `main`+`0xE2DEB8` with 1.0 (a `KSCALE` site); eight class tables (e.g. `main`+`0x1706770`) reach it through the dispatch table with a step their owners pass down, 1.0 a frame so far. `frames_koppile.c` scales that step by 1/mul.
- **Particle step (2026-12-02):** `main`+`0x8D6610` (ParticleMgr's calc of one emitter set, nn::vfx style) gets its frame step from `main`+`0x100AE14`, called from `main`+`0x100B044`; the callers at `main`+`0x8E3868` and `+0x8E3874` pass 1.0 (`main`+`0x8E3854` passes 0.0 while paused). Both are `KSCALE` sites; fps60 sets 0.5.
- **Test protocol notes:** a sixth Pikmin sprout near the leader at the start of Mission stage 1 makes A pluck instead of throw now and then; hold the whistle at least 0.8 s before counting the squad. The heap layout differs between fps_mode 30 and 60, so addresses found in one mode don't carry over.
- **Frame counters:** about 25 integer counters advance once per presented frame and keep going while paused (since boot, since the area loaded); floats in heap arrays near `0x3556xxxx` hold frame timestamps (history buffers) that stop while paused.
- **Frame rate by interpolation (2026-12-02, `frame_mode=interp`, the default):** the game stays at 30 ticks a second untouched; the frames in between are the tick's GPU commands replayed with constant buffers interpolated (`runtime/interp_koppile.c`, `runtime/snxvk/src/nx/gpu/vk/interp_koppile.c`). What the game's GPU stream looks like, as measured: one GPU channel (20) for everything; about 145,000 methods and 1,100-1,600 draws a tick; all matrices are in constant buffers the CPU writes into GPU memory (none inline). The camera is the constant buffer the most draws share: 176 bytes, alternating each tick between two addresses (`0x5206d0000` / `0x5206d0200` in Mission stage 1), a 3x4 view matrix in its first 12 words. Its translation column is -R·eye, so it swings with the camera's turn when the camera is far from the world's origin (Story area: 500-1000 units a tick while turning); the camera's position (-Rᵀt) is the measure for a cut. Draws are matched across ticks by shaders, index buffer, first/count, base vertex/instances and vertex stream 0's address: models keep their vertex buffers from tick to tick, effects and the HUD write theirs at a new place each tick. The game reuses a tick's constant memory as soon as that tick's syncpoint increments land, so a replay must run before them (holding them took the replays' reads that had changed from 46% to about 1%). The HUD and final passes draw into the buffer the game presents. Cost on the GPU thread, measured: a replay is about 4-6 ms; Mission stage 1 holds 3 replays a tick (120 shown), the Story area 2 (90). A log flush on the spinning drive could take 100-250 ms on whichever thread logged; that is why the log now goes through `runtime/log_koppile.c`.
- **No central frame step (2026-12-03, `docs/HFR_INVESTIGATION.md`):** the present interval is set once when the window is built (`nvnWindowBuilderSetPresentInterval` from `main`+`0x10C56B0`) and never changed or read back; the game never waits on the vsync event it fetches. The framework's frame function (`main`+`0x8CD8`) stores the real frame length in ticks at object+184 every frame, but nothing reads it (watched for 150 frames). So a real-time step (the TotK PC recomp's way) has nothing to feed; interpolation it is.
- **Tools for this** (live-control file): `msnap`/`mfil`/`mlist` (changed-value search; `dinc`/`ddec`/`dsame` for doubles), `watch <addr>` (logs the game function that writes it and the guest registers as last stored; `watch r <addr>` reads too), `trace <addr> [max]` (calls through the dispatch table: arguments, caller, a string argument), `trace c <addr>` / `trace dump` (calls counted per caller), `scan`, `peek`, `poke`. The heap layout is the same each boot with the same save and route, so addresses can be reused between runs. New: `agents [n]` / `agrec <ms> <file>` (record every mover's position each frame, and the frame rate), `anih` (animation positions per frame), `dts` (stored time steps), `params`, `pset`, `tracevt <object> <first> <last>` (virtual calls on one object, by caller). Compare 30 and 60 with the recorder, never with single screenshots.

## Controllers: active controller and the Controller Support applet

- The game keeps one "active controller" (controller manager +632). Each frame `main`+`0xDA7670` checks No1, No2 and Handheld: a button press on one that isn't the active controller switches to it (`main`+`0xDA77F4`), which sets the Joy-Con hold type (`hid` 120) and raises a "controller changed" flag (+681). Menus react by resetting the cursor, so the press that caused the switch is dropped.
- So **the input must come from one npad only**, like on the console. When No1 and Handheld both reported every press, each A on the Mission and Side Story screens swapped the active controller back and forth: the button went 3→2→0→1→3 (reset) instead of 3→4→5 (decided), and the menu never moved on. (Main menu buttons don't care, which is why only those two screens showed it.)
- A per-frame controller monitor (`main`+`0xDA94A8`, manager +680 on) watches the style-set update events of No1, No2 and Handheld. When one fires (or the controllers no longer match the types it stored at +660/+664), it calls `main`+`0xDA8C1C`, which opens the Controller Support applet (`0x0C`; in-data: common args 0x20, private arg 0x14 with style set 7 = FullKey|Handheld|JoyDual and hold type 1, arg 0x430 with players 0 to 4). Success there (`ShowControllerSupport` returns 0) sets a 10-frame quiet period (+668). The output is `ControllerSupportResultInfo`, exactly 0xC bytes.
- So the style-set update events must only fire on a real change. Setting the same hold type again must not signal them, or the monitor opens the applet on every controller switch.
- Story mode doesn't use the applet. Bingo Battle asks for two controllers and shows "You need two controllers and two players" with one.

## Save files (user save, `fsp-srv` user save data)

- Flat files, no folders: `config.sav` (1281 B), `setting.sav` (6 B, Other Settings), `dummy.sav`, `mission.sav`, `password.sav`, `photo.sav`, `playreport.sav`, `srank.sav`, `vs.sav`, and per story slot N (0-2): `Nsingle<day>.sav` (5015 B, one per day), `Ngen<day>.sav` (131080 B) and `Nradar0-4.sav` (590344 B).
- Ending a day saves `Nsingle<next day>.sav`, `Ngen<day>.sav`, one `Nradar*.sav`, plus `config.sav`, `photo.sav`, `password.sav` and `playreport.sav`.
- A save copied from a console's save folder loads unchanged.

## Process start

- `rtld` (the game's own dynamic linker) runs first and relocates every module itself. Its first calls are `QueryMemory` over the whole address space and `GetInfo` 11 (random entropy).
- `PLT[0]` (lazy binding) and the PLT stubs have no `.ARM.exidx` entry: they're found through the GOT's initial values (`R_ARM_JUMP_SLOT`) and the stubs' fixed shape.

## 1.1.3 exefs

| File | SHA-256 |
| --- | --- |
| `main` | `4a64f1cad8ddfa8892f4e904041ccbdc48a163a9225eb8b22df7810b9ea208ea` |
| `main.npdm` | `d2f7d0a916562c21cc08aecfedcffea45bc9eae7d71f747b61cd65772b2c6445` |
| `rtld` | `65d1b519008193abbdc8ce26c9196af647770c38aa23f7cebe76451cc1e942a2` |
| `sdk` | `74795d743e18b0f4bff4fa1c4231e832d4e3662c9d030c5ef06383aeeb4dd437` |
| `subsdk0` | `9905a0a3dd55d9b8a3943e89343cf32736ec49711b80b42daee9cb5603a9e422` |

There is only one `subsdk` (`subsdk0`).

### `main` (NSO)

- Build ID (ModuleId): `d467f5ad367bbee88c51f8c468143cf23486a44b`
- `.text`: offset `0x0`, size `0x10ff520`
- `.rodata`: offset `0x1100000`, size `0x484070`
- `.data`: offset `0x1585000`, size `0x1d8aec`
- `.bss`: size `0x75a514`

## What the settings menu changes (2026-11-30)

- **Named values** (constructor `main`+`0x109A8`): `testPlayerSpeed` (160) is the captains' walk speed; `mCarryMin` / `mCarryMax` per item set the carriers and the speed; `dof_start_far` and friends are the camera's blur; `mMinutesPerDayEasy/Normal/Hard` 18/13/13; `mMaxPikminNum*` 100/100/60 (raising it doesn't add slots). No effect: `mThrowGravity` on throws, `mPlayerDamage` on burning.
- **Day clock:** GameTimerMgr +228 / +232 (the same pair as a mission's timer), not +244 / +248. Instance: GOT slot at `main`+`0xE0BFF0` + word at `main`+`0xE0C058`.
- **Movers** (class table `main`+`0x16D7C44`): scale at +0x64/+0x68/+0x6C, read every frame. Owner: body+0x160. Pikmin and captains share the class `main`+`0x16E3160` (105 of them, mover at owner+0x5B8); captains have speed 160 and scales 1.25, 1.45, 1.5. A captain's health is at owner+0x3A8 (150). Enemy classes' first virtual function refers to `main`+`0x17473B4`.
- **Thrown Pikmin:** halving the four path constants (see Frame rate) doubles the flight on the same arc.
- **Model matrix:** every creature's goes through `main`+`0x89FC90` (model + 0x6C), 31 callers. Not used.
- **Game-data manager:** pointer at `main`+`0x1EA24BC`; +0x2F0 mode (0 Story, 1 and 2 missions and the like, 3 Bingo). Sprays: +0x880 Story, +0x32A8 modes 1 and 2, +0x7BC0/+0x7BC4 Bingo (add / set / get at `main`+`0xDFF938` / `0xDFFA98` / `0xDFFBE0`). The progress object SingleGameParams is at +0x2F8 (saved by `main`+`0xDEF344`, which names its fields): OpenAreaFlag +0x8F9, juice fridge +0x15E8 (count, room, list of pointers, free list; a bottle is four floats).
- **Pikmin states:** PikminFSM at Pikmin+0x6C0, current state at its +0x40, Pikmin at state+0x5C; class tables `main`+`0x16EC500`..`0x16F3600`, each with a name getter at +0x1C (Dead, PikminDrown, PikminSwallowed, Nuku, DopingPlayer...). `main`+`0xC4E158`(state) goes back to the everyday state. A creature is removed by `main`+`0x9652B0`(actor, why), which jumps to its manager's (+0x370) function +0x34.
