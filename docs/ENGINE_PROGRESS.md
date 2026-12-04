# Own engine: progress log

The plan is `docs/settings/KOPPILE_OWN_ENGINE_PLAN.md`; how the engine is built is `docs/ENGINE_ARCH.md`. Newest
entries at the bottom of each milestone. Numbers are from the player's 1.1.3 exefs (main build ID d467f5ad…).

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
  The start states are made up (pointers into pseudo-random memory); recorded inputs from real play wait until the
  engine runs the game far enough to record them (M2).
