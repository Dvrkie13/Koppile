# Koppile progress log

Read this at the start of every session; update it at the end (what changed, what's broken, next step). `docs/HANDOFF.md` is the source of truth.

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

**Current stop:** the game aborts (`svcBreak` via `nn::diag::detail::Abort`) inside `nn::audio::InitializeAudioRendererConfig`, right after opening the audio renderer (`audren:u` 0, `IAudioRenderer` 7). That function carves its structures out of a work buffer and aborts when an allocation from it returns NULL (about 17 such checks). Either the buffer was sized from a value our `audren` returned (`GetWorkBufferSize` was called 3 times) or a translation bug breaks the allocator's arithmetic.

**Next step:** log which allocation fails and the sizes involved (the game's request vs what `audren:u` GetWorkBufferSize returns for a 32-bit SDK), then fix the service answer or the translation.

**Not verified / open**
- The 94,020-case test pass hasn't been re-run since the last NEON fix (compare with zero).
- The windowed (win32) runtime hasn't been tried yet, only headless.
- Nothing from Milestone 4 is committed yet.

**Careful:** `build/recomp/Koppile_data/romfs` is a junction. Remove it with `cmd /c rmdir` before deleting `build/recomp`, or PowerShell 5.1 may delete the real romfs through it.
