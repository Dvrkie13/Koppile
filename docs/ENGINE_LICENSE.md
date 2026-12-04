# License status of `engine/`

Goal: everything in `engine/` is MIT, so the engine does not depend on SwitchRECOMP's AGPL or the snxvk renderer's
GPL. The rest of the repository keeps its current license until the old build is retired (M7).

## Rules

- Code may be **copied** only from MIT sources: LAS Recomp and ReTri (Peiikai; ReTri with Peiikai's permission), and
  the TotK and SMO PC recomps if their MIT sources become available. Copied code keeps its copyright line and is
  listed in `THIRD_PARTY.md` and the README credits.
- **GPL sources are read, never copied**: TMSRecomp (GPL-2.0) and nx32recomp, only for instruction semantics, the
  32-bit SVC/IPC ABI and 32-bit NVN struct layouts. Facts learned there are re-expressed in our own code and docs.
- Nothing is copied from SwitchRECOMP or snxvk. Our own `*_koppile.c` logic in the old tree is rewritten from our
  docs, not moved.
- No game code, data, keys or dumps, ever.

## File by file

| File | Status |
|---|---|
| `engine/tools/nso.py` | MIT. Started from LAS Recomp `tools/nso.py` (Copyright (c) 2026 Peiikai, MIT); the Elf32, REL and exidx parts are ours. Both copyright lines kept. |
| `engine/tools/a32.py` | MIT. The `Insn` / `Lifter` shape follows LAS Recomp `tools/lifter.py` (Peiikai's copyright line kept); the A32 and VFP decoder is ours, written from the Arm Architecture Reference Manual (ARMv7-A/R and ARMv8 AArch32). |
| `engine/tools/neon.py` | MIT, ours. Written from the Arm Architecture Reference Manual. |
| `engine/runtime/*.h`, `*.c` | MIT, ours. The layout (`rt_dispatch`, `rt_hook`, module tables) follows LAS Recomp's design; no code copied. |
| `engine/tests/*` | MIT, ours. Uses Unicorn (GPL-2.0) as a separate Python package at test time only; not linked into anything shipped. |
| `engine/CMakeLists.txt`, `engine/build.py` | MIT, ours. |

## References looked at

| Reference | License | Use |
|---|---|---|
| LAS Recomp (Peiikai), `D:\refs\koppile-engine\LASRecomp` @ 68fae10 | MIT | Structure; `nso.py` copied and extended. `game_addresses` and `patches` will be copied in M1. |
| ReTri (Peiikai), `D:\refs\koppile-engine\ReTri` @ b6f2e62 | MIT | Structure (nothing copied yet). |
| TMSRecomp, `D:\refs\koppile-engine\TMSRecomp` @ d82de8c | GPL-2.0 | Read only. |
| nx32recomp | GPL | Not found online; not used. |
| TotK PC recomp | MIT (per plan) | No public repository found; not used. |
| SMO PC recomp | Appears to use a custom license, not plain MIT | Not used until that is confirmed. |
| Unicorn 2.1.4 (pip, `D:\pylib`) | GPL-2.0 | Test oracle only, never shipped or linked. |
