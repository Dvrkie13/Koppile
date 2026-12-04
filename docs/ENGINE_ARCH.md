# How Koppile's own engine works

A one-page map of `engine/`, the recompiler and runtime that will replace SwitchRECOMP (plan:
`docs/settings/KOPPILE_OWN_ENGINE_PLAN.md`, progress: `docs/ENGINE_PROGRESS.md`). The layout follows LAS Recomp
(Peiikai, MIT); its `docs/architecture.md` is the model for this page. Until M7 the SwitchRECOMP build stays as it is,
buildable and playable, and is the reference the engine is compared with.

## From the game files to a running game

1. **Game files.** The player's own extracted 1.1.3 `exefs/` (`main`, `sdk`, `subsdk0`, `rtld`). Nothing from the
   game is in the repository; everything made from it goes into git-ignored `build/`.
2. **Reading the modules.** `engine/tools/nso.py` reads an NSO: LZ4 segments, the MOD0 header, the Elf32 dynamic
   section, symbols, REL relocations and `.ARM.exidx` (the game's list of function starts). Pikmin 3 Deluxe is a
   32-bit ARM (AArch32) program, A32 instructions only (no Thumb).
3. **Lifting.** `engine/tools/a32.py` turns one A32 instruction into C: integer, multiply, media/SIMD-within-a-word,
   load/store and exclusives, VFPv4 (with the ARMv8 additions: VSEL, VMAXNM, VRINT, VCVTx). `engine/tools/neon.py` does
   the NEON (Advanced SIMD) instructions. An instruction the lifter can't handle raises `Unsupported`, never silently
   guesses; UNPREDICTABLE forms (mostly ones using pc) are refused the same way.
4. **Generating** (M1, `engine/tools/gen.py`): finds every function (exidx, symbols, relocation targets, branch
   targets, PLT stubs, switch tables, a fixpoint over all of them), writes one C function per guest function into
   chunks of `build/engine/gen/`, and a per-module table from guest address to C function. Indirect branches and
   calls go through `rt_dispatch` as tail calls.
5. **Code patches** (M1, `engine/tools/patches.py`): every patch checks the original instruction word first, so a
   wrong address or version fails the generation. A hook site calls `rt_hook()`, so what a hook does can change
   without regenerating. Addresses come from per-build-ID tables (`GA(NAME)`), as in LAS Recomp.
6. **Building**: `python engine/build.py` (CMake + Ninja, llvm-mingw clang; `--gamecode` adds the generated code).

## The CPU in C

- **Guest memory** is one 4 GiB host reservation (`rt_mem`, `engine/runtime/memory.c`); a guest address `a` is
  `rt_mem + (uint32_t)a`, so a 32-bit guest address can never reach outside it. Every generated function starts with
  `FN_PROLOGUE`, which keeps the base in a local.
- **Registers** live in `Cpu` (`engine/runtime/cpu.h`): r0-r15, the flags as separate bytes (N, Z, C, V, Q, GE),
  FPSCR, the TLS registers and the exclusive monitor, and the 32 D registers overlaid with S and Q views.
- **Helpers**: `a32rt.h` (flags, shifts, saturation, parallel arithmetic), `a32fp.h` (VFP: every result made from
  the raw bits the way the Arm ARM pseudocode does it: NaN propagation, default NaN, flush-to-zero, rounding modes,
  fused multiply-add, reciprocal estimates), `a32neon.h` (NEON lanes, with the "standard FPSCR" NEON uses).
- **Calls**: direct calls are C calls; returns are C returns; indirect jumps go through `rt_dispatch` with
  `musttail`, so the host stack does not grow.

## Checking it

- **Differential test** (`engine/tests/difftest.py`, `difftest_host.c`): every distinct instruction word in the game's
  modules, plus random variants of them, is run one instruction at a time both in Unicorn (QEMU's ARM CPU) and as
  lifted C, from the same random registers and the same pseudo-random memory, and the two results are compared:
  registers, flags, FPSCR, all D registers and every changed memory byte. At least 10,000 samples per instruction
  class. `difftest_repro.py` re-runs one word's samples to debug a mismatch.
- **Whole functions** (M1): the hottest game functions, run with recorded inputs, against Unicorn.
- **Against the old build**: the SwitchRECOMP build's logs and live-control tools are the reference for the runtime
  (M2 on).

## The host: standing in for the Switch (M2 on)

- **Loader**: places main, sdk, subsdk0 and rtld at their bases, applies relocations and binds imports.
- **Kernel**: threads (guest threads are host threads), synchronisation, memory, TLS, the 32-bit SVC ABI.
- **Services**: 32-bit IPC, file system (the player's RomFS in place, saves in the sandbox while testing), time.
- **Graphics** (later milestones): NVN recorded and replayed on Vulkan, as in the Peiikai graphics plan.

## Licenses

`engine/` is meant to be MIT. Code copied into it comes only from MIT sources (LAS Recomp and ReTri by Peiikai, with
permission) and keeps their copyright lines; GPL projects are read for semantics only. Details:
`docs/ENGINE_LICENSE.md` and `THIRD_PARTY.md`.
