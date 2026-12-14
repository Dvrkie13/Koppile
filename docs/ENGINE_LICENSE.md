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
| `engine/tools/gen.py`, `engine/tools/patches.py` | MIT. Their shape follows LAS Recomp `tools/gen.py` / `tools/patches.py` (Peiikai's copyright line kept); the AArch32 analysis (exidx, literal pools, A32 switch tables) is ours. |
| `engine/tools/game_addresses.py` | MIT. Copied from LAS Recomp `tools/game_addresses.py` (Peiikai's copyright line kept), paths changed. |
| `engine/tools/layout.py`, `link.py`, `disasm.py` | MIT, ours. |
| `engine/runtime/game_addresses/*.h` | MIT, ours (addresses are facts about the game, not game code). |
| `engine/runtime/cpu.h`, `dispatch.c` | MIT. Layout and dispatch idea from LAS Recomp (Peiikai's copyright line kept); the code is ours. |
| `engine/runtime/romfs_build.c`, `romfs_build.h` | MIT. Copied from LAS Recomp `runtime/romfs_build.c` / `.h` (the layout part; Peiikai's copyright line kept). |
| `engine/runtime/nvn/formats.c`, `tegra.c`, `tegra.h` | MIT. Copied unchanged from LAS Recomp `runtime/nvn/` (the NVN format table and the Tegra block-linear layout; Peiikai's copyright line added). |
| `engine/runtime/audio.c` | MIT. The RequestUpdate reply layout and the voices' walk through their wave buffers (`voice_frame`, `voice_update`, without the decoding) follow LAS Recomp `runtime/services/audio.c` (Peiikai), itself modelled on Ryujinx's AudioRenderer (Ryujinx Team and Contributors, MIT); both copyright lines kept. The rest is ours. |
| `engine/runtime/input.c` | MIT. The approach (replacing the SDK's `GetNpadState` functions) follows LAS Recomp `runtime/hle/input.c` (Peiikai's copyright line kept); the code is ours. |
| `engine/runtime/*` (the rest: memory, log, kmem, loader, kernel, ipc, services, hooks, fs, am, misc, vi, hid, acc, time, nvn_stub) | MIT, ours. Horizon facts (SVC numbers, memory states, the CMIF message format) are public interface facts, written from our own docs (`docs/research.md`) and switchbrew-level knowledge; no code copied. |
| `engine/runtime/nvn/nvn.h`, `objects.c`, `cmdbuf.c` | MIT. Adapted from LAS Recomp `runtime/nvn/nvn.h`, `objects.c`, `cmdbuf.c` (Peiikai's copyright line kept): host object types, builder field layouts, device values, record shapes. The 32-bit side (argument signatures, guest addresses, 4-byte pointer arrays, command tokens) is ours. |
| `engine/runtime/nvn/abi.c`, `exec.c`, `engine/runtime/nvn_stub.c` | MIT, ours. |
| `engine/runtime/nvn/maxwell/translate.c`, `shader.h` | MIT. Copied from LAS Recomp `runtime/nvn/maxwell/` (Peiikai's copyright line kept); LAS's fixes for its own game (light tiles, AO grid, shadow taps, per-draw tint) removed. |
| `engine/runtime/nvn/vk.c` | MIT, ours. The format, vertex format, blend, compare and stencil tables follow LAS Recomp `runtime/nvn/vulkan` (Peiikai's copyright line kept). |
| `engine/runtime/nvn/vkshader.c`, `vkshader.h`, `engine/runtime/gfx/vkapi.h`, `vkfn.h` | MIT, ours. shaderc (Apache-2.0, Vulkan SDK) is loaded at run time, not linked or shipped. |
| `engine/runtime/fnrec.c`, `engine/runtime/gfx/*` | MIT, ours. The window uses SDL3 (zlib) and loads Vulkan at run time; the Vulkan headers come from SDL's source (Apache-2.0 / MIT, Khronos). |
| `engine/third_party/recomp_achievements/` | Not ours: the Recomp Achievements License 1.0 (Ripalda), unmodified, with rcheevos and cJSON under MIT. Its section 2 lets an open-source game use it under the game's own OSI license, so it does not stop the engine from being MIT. Not used in KoppileLauncher. |
| `engine/runtime/ui/fonts/` | Not ours: DotGothic16 and Silkscreen, SIL Open Font License 1.1, unmodified, with their OFL texts. Fonts embedded in a program may be shipped with it under any license (OFL section 2); the engine stays MIT. |
| `engine/tests/*` | MIT, ours. Uses Unicorn (GPL-2.0) as a separate Python package at test time only; not linked into anything shipped. |
| `engine/CMakeLists.txt`, `engine/build.py` | MIT, ours. |

## References looked at

| Reference | License | Use |
|---|---|---|
| LAS Recomp (Peiikai), `D:\refs\koppile-engine\LASRecomp` @ 68fae10 | MIT | Structure; `nso.py`, `game_addresses.py`, the RomFS layout, the NVN format / Tegra layout code and the Maxwell shader translator copied; `gen.py`, `patches.py`, the audio renderer's reply layout and the input approach follow its design. |
| Ryujinx (via LAS Recomp's audio renderer) | MIT | The audio renderer's update layout, through LAS Recomp; nothing copied from Ryujinx directly. |
| ReTri (Peiikai), `D:\refs\koppile-engine\ReTri` @ b6f2e62 | MIT | Structure (nothing copied yet). |
| TMSRecomp, `D:\refs\koppile-engine\TMSRecomp` @ d82de8c | GPL-2.0 | Read only. |
| nx32recomp | GPL | Not found online; not used. |
| TotK PC recomp | MIT (per plan) | No public repository found; not used. |
| SMO PC recomp | Appears to use a custom license, not plain MIT | Not used until that is confirmed. |
| Unicorn 2.1.4 (pip, `D:\pylib`) | GPL-2.0 | Test oracle only, never shipped or linked. |
