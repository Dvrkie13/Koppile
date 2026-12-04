# engine/

Koppile's own recompiler and runtime for Pikmin 3 Deluxe 1.1.3 (32-bit ARM), built the LAS Recomp way. It will replace
SwitchRECOMP; until then the old build stays the playable one. How it fits together: `docs/ENGINE_ARCH.md`.
Progress: `docs/ENGINE_PROGRESS.md`. License (MIT): `docs/ENGINE_LICENSE.md`.

- `tools/`: `nso.py` (reads the game's modules), `a32.py` and `neon.py` (the lifter), later `gen.py` and `patches.py`.
- `runtime/`: the C runtime: CPU state and instruction helpers (`cpu.h`, `a32rt.h`, `a32fp.h`, `a32neon.h`), guest
  memory, dispatch, logging.
- `tests/`: the differential test against Unicorn.

## Building

    python engine/build.py            # build/engine/koppile_engine.exe (llvm-mingw clang + Ninja)
    python engine/build.py --gamecode # also the generated game code in build/engine/gen/ (M1)

## Differential test

Needs `unicorn`, `numpy`, `lz4` and `capstone` in `D:\pylib`, and the player's exefs in `build/dump/exefs`.

    python -I engine/tests/difftest.py --per-class 10000 --words 2500 --out build/difftest_full
    python -I engine/tests/difftest_repro.py build/difftest_full <word hex>

The report is `report.txt` in the output folder. Nothing it writes contains game code: the generated C and binary
files stay in git-ignored `build/`.
