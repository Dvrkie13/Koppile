# Does Pikmin 3 Deluxe have a central frame step?

Step 0 of the 60/120 work: before choosing between a real-time step (the TotK PC recomp's way) and render interpolation, find out whether the game advances its world by one value that could be fed the real frame time. Everything here was measured on update 1.1.3 with the live-control tools (`trace`, `trace c`, `watch`, `watch r`; listed in `docs/research.md`). Addresses are `main`+offset unless they start with `0xa` (the `sdk` module, loaded at `0xa4ce000`; `main` at `0x8005000`).

**Answer: no.** The game measures each frame's real length and never uses it. Its world advances by a fixed amount per frame in hundreds of places. So Koppile keeps the game at 30 steps a second and interpolates the frames in between (`frame_mode=interp`, the default). The real-time-step approach has nothing to feed.

## How the game presents

The game gets every NVN function by name: it calls `nvnBootstrapLoader("nvnDeviceGetProcAddress")` once (from `+0x10BB81C`), then `nvnDeviceGetProcAddress` about 1,000 times (twice per name), into its own table.

| NVN call | `sdk` address | Who calls it | How often |
|---|---|---|---|
| `nvnWindowBuilderSetPresentInterval` | `0xa89cd78` | `+0x10C56B0` (window setup) | once, at boot |
| `nvnWindowSetPresentInterval` | `0xa89d350` | nobody | never |
| `nvnWindowGetPresentInterval` | `0xa89d408` | nobody | never |
| `nvnWindowAcquireTexture` | `0xa89d568` | `+0x9688` (frame loop); `+0x10C56E4` once at setup | once a frame |
| `nvnSyncWait` | `0xa89a2f0` | `+0x9690`, `+0x96D0` (frame loop); `+0x93A8` | once a frame each |
| `nvnQueuePresentTexture` | `0xa89d7e8` | `+0x956C` (frame loop) | once a frame |

- The present interval is set once, when the window is built, and nothing changes it or reads it back. Every `QueueBuffer` carries it as 2 (input offset `0x2C`, `docs/research.md`): 30 FPS on the console.
- The game never waits for vsync itself. It gets the display's vsync event once (`nn::vi::GetDisplayVsyncEvent`, from `+0x10BB7E0`, into the framework object at `+0x178`), but nothing in `main` waits on it. The only per-frame `nn::os::WaitSystemEvent` caller is inside the `sdk`'s own present path (`0xa5f193c`, once a frame). On the console the buffer queue is what holds the game to 30.

## The clock reads, and the one measured frame time

The framework's frame function (`+0x8CD8`, object in r4; in Mission stage 1 the object sat at `0x13431e14`) does this once a frame:

1. Reads the clock (`nn::os::GetSystemTick`, `+0x8DA0`) and calls the frame's work (vfunc `+0x90`, which presents through `+0x956C`).
2. Reads the clock again and stores **now minus the last frame's clock** at object+184 (a 64-bit tick count: the real frame length).
3. Reads it a third time and stores it at object+192 for the next frame.
4. Adds 1 to two 64-bit frame counters at object+448 and +456.

A read-and-write watch on object+184 over 150 frames in Mission stage 1 found 148 accesses, all from `+0x8CD8` itself (its own store). The 2 others came from the watch tool reading the field. **Nothing reads the measured frame time.** No other code path turns the clock into a step either:

- Other per-frame callers of `GetSystemTick`, by count over about 130 s: `+0xEB4380` (about 520 a second), `+0xEA76B8`/`+0xEA77A8` and `+0xF95xxx` (about 200 a second each). Those rates don't follow the frame rate, so they're worker and profiling timers, not a frame step.
- `nn::os::ConvertToTimeSpan` is called mostly from `+0x10E0DBC` (about 210 a second), the same kind.

## Where the per-frame step lives instead (from `docs/research.md`)

- **Two engine constants:** 30.0 (`+0x148BAF0`) and 1/30 (`+0x148BAF4`), in read-only data, read through GOT slots by about 170 code sites. They're constants, never written. Halving them (with presents every vsync) left the day clock running at the per-frame rate.
- **152 `vmov.f32 #30.0` immediates, and 1/30 built with `movw`/`movt` in 16 places** (movers, physics world). These are baked into the instructions, not data.
- **27 `1/30` literal-pool words and 42 `-1/30` countdowns.**
- **The day and mission clocks:** GameTimerMgr's step is computed as `1/(minutes*60*30)`, a per-frame step from a `#30.0` immediate.
- **Animations:** `frame += rate` once a frame (`+0xDE3CE0`, `+0xFCC380`), with no time step at all.
- **Particles:** a step of 1.0 a frame (`+0x8E3868`, `+0x8E3874`).
- **About 343 named integer values that count 30 FPS frames** (waits, cooldowns, rests), some overwritten by creature data files.
- **Per-frame blends** in the camera's smoothing (a fraction of the way to the target each frame).
- **Creatures' stuck check:** 1/900 = (1/30)^2, a literal at `+0x40B778`.

Measured: the game's speed follows the present rate (the HUD's sun moved 1.60 times as far at 1.57 times the presents).

## Where every constant in `frames_koppile.c` and `patches/fps60.txt` comes from

That is the `frame_mode=legacy60` path, kept behind the flag.

| Constant | Where it is | What it is |
|---|---|---|
| `+0x109A8` | the named values' constructor | `swr_khook` is called there (object in r0) to note every named value as it's built |
| `0x15863C8`, `0x1586400`, `0x1586470`, `0x15878AC` | class tables (vtables) of the integer named values | only these get multiplied |
| `+0x34`, `+0x3C`, `+0x48`, `+0x54` | named value layout: name, name again, pointer to itself, value | from `params` dumps (about 8,200 objects) |
| names with `Frm`, `Frame`, `frame`, `Time`, `WaitCount` | the game's own names | count 30 FPS frames; exceptions (movie lengths, animation frame numbers, `TimeLimit`, `Ratio`, debug) left alone |
| `0x15878E4`, `0x16C4D58`; `type`, `coefficient`, `coefficient2` | camera smoothing groups (float values and their `type`) | type 2: fraction per frame; type 3: acceleration per frame (`+0x9E68EC`, `+0x9E5F7C`) |
| `+0xFCC380`, `0xE92D4010` | animation controller (`frame += rate x step`) and its first instruction (`push {r4, lr}`) | its step scaled by 1/mul through the dispatch table |
| `+0x40B778`, `0x3A91A2AA` | creatures' stuck check constant, 1/900 | becomes 1/(900 x mul^2) |
| `patches/fps60.txt` | 80 `main` data words, 60 `imm` immediates, `swap`, `frames` | the 1/30 and 30.0 reads, countdowns, path steps, per-frame accelerations, `KSCALE` sites; each a factor of 2 or 1/2, applied twice for 120 |

Each of these was found one at a time, and `docs/research.md` lists what is known to be still wrong at 60 (enemies' own per-frame accelerations, unnamed counters, float frame counts). That is why the literal path doesn't scale to 120 or 144.

## Ghosting above 30 (2026-12-03)

**Culprit:** not a post-process pass by itself, but render targets that **carry over from one tick to the next**. The game's own frame samples targets it drew the tick before. With interpolation on, the in-between replays draw into those same targets, so the game's next frame read a replay's picture instead of its own last tick.

How it was found:

- Every render-target sample was logged with the tick and pass that last wrote the target (`hfr rtlog <ticks>`; `kip_wtag` on each surface, set in `vk_surf_wrote`).
- Turning replays off (`hfr norep 1`) at 60 gives the 30 picture back. So the replays, not the interpolation maths, were the cause.

The targets read across ticks (formats as the GPU sees them):

| Size | What it is (by its use) |
|---|---|
| 4x1 (three pairs) | light adaptation / exposure, read and written each tick |
| 256x256 ping-pong pair | a blur or bloom history |
| 48x48 and 16x8 | luminance reductions |

**Fix** (`runtime/snxvk/src/nx/gpu/vk/interp_koppile.c`, `hist_save`/`hist_restore`):

- The runtime learns which targets the game's own frame reads after a replay wrote them in an earlier tick (`kip_rt_sampled`).
- It copies them before the tick's replays and puts them back after. So the game always reads its own last tick, as at 30.
- After the fix, 0 of 3,656 own-frame samples read a replay's picture, against hundreds before.

What this does not settle:

- **The owner's crisp double image wasn't reproduced** in captures, before or after the fix. A screen recording at 60 from the owner's PC is the next thing to compare with.
- The title's warm vs green tint changes from boot to boot. It is the title's own lighting, not this bug.
- The game's own temporal blends weren't touched. Logic stays at 30, so they keep their 30 FPS weights, and `w = 1-(1-w30)^(30*dt)` isn't needed.
- `frame_mode=legacy60` (the literal patches) also looked ghosted once. It runs the game's temporal effects twice per 30 FPS of time. Not fixed: it's the old path, kept behind the flag.

Screenshots at 30/60/120/144 (title, after the fix, plus one before at 60) are in `docs/hfr_shots/`. That folder is git-ignored because they're game pictures.

## The frame loop (Step 2)

- The present interval is set once at boot (`+0x10C56B0`) and never changed or read (table above).
- The frame loop is `+0x8CD8`. It reads the clock, calls the frame's work (vfunc `+0x90`) and stores the measured frame length, which nothing reads.
- The frame's work both updates and draws. Its present is at `+0x956C` (`nvnQueuePresentTexture`).
- **The split between update and draw inside vfunc `+0x90` was not traced.** Route 3B doesn't need it: it replays the draw's GPU commands rather than calling the game's draw code again.

## Step 3 (one real dt) or 3B (interpolation)? 3B.

Step 3, one host-written `koppile_dt` that every literal reads, can't be made correct for this game:

- **Integer frame counts.** About 343 named values count 30 FPS frames (waits, cooldowns, rests), plus unnamed counters in creature behaviour trees. Some come from creature data files. At 144 (4.8 frames a tick), an integer count can't be scaled. A wait of 7 frames becomes 33.6, and rounding drifts timing per creature.
- **Thousands of sites.** Over 3,700 per-frame increments (`+= 1`, `frame += rate`, countdowns), 152 `#30.0` immediates, 16 built 1/30s, 69 literal-pool words. Each would need its own patch, checked one at a time. The 60 FPS literal path took weeks for 2x and still has known wrong spots (`docs/research.md`).
- **Per-frame blends and accelerations** (camera smoothing, enemies' own accelerations) need their own `1-(1-w)^k` per site.

So the `dtkeep` bisect, the variable-dt pacer and the physics stress at 1/240, 1/144 and 1/120 weren't built. They'd test a path that can't ship.

Route 3B is what Koppile does: logic at 30 ticks a second and in-betweens drawn by replaying each tick's GPU commands with constants interpolated. It's the LAS interp.c idea, done at the GPU-command level because the game's draw code can't be called twice.

- **The camera is never interpolated alone.** The objects' matrices and bones are interpolated with it, or the world would judder against the camera.
- **Draw matches:**

| Place | Matched |
|---|---|
| Title | 99.6% |
| Mission stage 1 | 97.1% |
| Story area | about 88.7% |

The Story area is below the 95% target. Its unmatched draws are mostly particles and sprites made anew each tick, which show at 30 (`docs/HFR_KNOWN_ISSUES.md`).

**Physics cap: not needed.** Physics and all game logic stay at 1/30 at every frame rate.

## Decision

- **Render interpolation, game logic at 30.** This is `frame_mode=interp` (the default since 2026-12-02): `runtime/interp_koppile.c` and `runtime/snxvk/src/nx/gpu/vk/interp_koppile.c`. Known leftovers are in `docs/HFR_KNOWN_ISSUES.md`.
- **Not done: the TotK PC recomp's real-time step** (a patched step page fed a 5-frame average of real display intervals, with the step literals rewritten to read it). It needs a game whose world advances by one step value it reads each frame. Pikmin 3 has no such value: the measured frame time at framework+184 is never read, and the step is spread over the constants above.
- `frame_mode=legacy60` (the literal patches) stays behind the flag.
