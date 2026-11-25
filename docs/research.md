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
- **There are 322 such `vmov.f32 #30.0` sites** in the code. The recompiler can now emit them as a variable, `swr_k30` (`a32.py`, exported by the code module), which a patch group sets (`k30 60` in `patches/fps60.txt`).
- **At 60 presents a second (fps60 group), measured in Mission stage 1:** leader movement is right (a 1.5 s walk moved the view ~470 px at 30 and ~430 px at 60), the mission timer is right with the step fixed (31 timer seconds in 31.2 real seconds; it ran 61 in 31 before). Pikmin ran about twice as fast: 0.8 s after a whistle they had reached the leader at 60, while at 30 they were just setting off. Integer frame counts (waits, cooldowns counted in frames) can't be found by value searches and can't be patched as data either.
- **The 27 `1/30` literal-pool words (2026-11-25, second pass):** 22 are per-frame timesteps (`t += 1/30` accumulators, `v * 1/30`, or a dt chosen between 1/30 and 1.0) and are patched to 1/60 in the fps60 group. With them, thrown Pikmin fly at the right speed at 60 (0.35 s after a throw the Pikmin is mid-flight, as at 30; it had already landed before). Not patched: `main`+`0xE9E734` and `+0xF96E48` (seconds divided by 1/30 into an integer keyframe index for data authored at 30), `+0xA6B2D4`, `+0xB65478`, `+0xE94448` (unclear use).
- **Still per-frame at 60 (measured):** the whistle (at 30, 0.4 s into a whistle the circle is still large on screen; at 60 it's already gone) and the Pikmin's reaction and running to the leader (they arrive in about half the time). These don't use any of the 1/30 constants, literals or 30.0 immediates; they're likely whole-frame counts or per-frame steps in their own update code.
- **Test protocol notes:** a sixth Pikmin sprout near the leader at the start of Mission stage 1 makes A pluck instead of throw now and then; hold the whistle at least 0.8 s before counting the squad. The heap layout differs between fps_mode 30 and 60, so addresses found in one mode don't carry over.
- **Frame counters:** about 25 integer counters advance once per presented frame and keep going while paused (since boot, since the area loaded); floats in heap arrays near `0x3556xxxx` hold frame timestamps (history buffers) that stop while paused.
- **Tools for this** (live-control file): `msnap`/`mfil`/`mlist` (changed-value search; `dinc`/`ddec`/`dsame` for doubles), `watch <addr>` (logs the game function that writes it and the guest registers as last stored), `scan`, `peek`, `poke`. The heap layout is the same each boot with the same save and route, so addresses can be reused between runs.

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
