# Third-party code in Koppile

Code copied into this repository from other projects, with its license. Libraries the old SwitchRECOMP build uses
are listed in the README's Credits.

## Koppile's own engine (`engine/`)

### LAS Recomp

- Source: LAS Recomp by Peiikai (MIT).
- Copyright (c) 2026 Peiikai.
- Copied: `engine/tools/nso.py` (the NSO segment loader, `tools/nso.py` upstream, extended with Elf32, REL and
  `.ARM.exidx` support) and `engine/tools/game_addresses.py` (`tools/game_addresses.py` upstream, paths changed), and `engine/runtime/romfs_build.c` / `.h` (the RomFS image layout from `runtime/romfs_build.c`
  upstream; its folder-copy and game-finding parts left out), and `engine/runtime/nvn/formats.c`, `tegra.c`,
  `tegra.h` (the NVN format table and the Tegra block-linear layout, from `runtime/nvn/`, unchanged), and
  `engine/runtime/nvn/maxwell/translate.c`, `shader.h` (the Maxwell shader translator, from `runtime/nvn/maxwell/`;
  the fixes for LAS's own game removed), and `engine/runtime/nvn/interp.c`, `interp.h` (frame interpolation, from
  `runtime/nvn/interp.c`, the same file in ReTri; env names, locks and the in-between count adapted).
- Following its design, with its copyright line in the file: `engine/runtime/nvn/vk.c` (the format, vertex format,
  blend, compare and stencil tables, from `runtime/nvn/vulkan`).
- Copied and adapted, with its copyright line in the file: `engine/runtime/audio.c` (the audio renderer's mixer:
  ADPCM / PCM decoding, the wave buffer walk, resampling, biquads, mix routing and the RequestUpdate parsing and reply,
  from `runtime/services/audio.c`, which is modelled on Ryujinx's AudioRenderer: see the Ryujinx entry below; changed
  for 32-bit guest addresses and Windows timing; the Aux effect is Koppile's own).
- Following its design, with its copyright line in the file: `engine/runtime/movie.c` (`movie::` decoder objects answered
  by the host: input / output slots, a pending queue, backpressure, events cleared on Stop; from `runtime/hle/movie.c`;
  the 32-bit layouts and the Media Foundation decode are Koppile's own).
- Following its design, with its copyright line in the file: `engine/runtime/input.c` (replacing the SDK's `GetNpadState` functions, from
  `runtime/hle/input.c`).
- Following its design, with its copyright line in each file: `engine/tools/gen.py` (the generator's shape),
  `engine/tools/patches.py` (checked HOOKS / PATCHES), `engine/tools/a32.py` (the `Insn` / `Lifter` shape),
  `engine/runtime/cpu.h` (layout and helper style) and `engine/runtime/dispatch.c` (address -> function dispatch).

```
MIT License

Copyright (c) 2026 Peiikai

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### Ryujinx

- Source: Ryujinx (MIT), through LAS Recomp: LAS Recomp's audio renderer is modelled on Ryujinx's AudioRenderer, and
  `engine/runtime/audio.c` is LAS Recomp's version of its mixer. Nothing is copied from Ryujinx directly.
- Copyright (c) Ryujinx Team and Contributors.

```
MIT License

Copyright (c) Ryujinx Team and Contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### ReTri

- Source: ReTri by Peiikai (MIT), used with Peiikai's permission.
- Nothing copied yet. This entry is here so later copies are added under it.

### AMD FidelityFX Super Resolution 1 (FSR 1)

- Source: AMD FidelityFX FSR 1 (`ffx_fsr1.h`), MIT.
- Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
- Following its algorithm, written here in GLSL: `engine/runtime/nvn/vk.c` `k_easu_fs` (EASU: the 12-texel edge
  direction and length analysis, the stretched Lanczos-2 approximation and the 4-texel deringing clamp) and the
  `rcas()` function of `k_post_fs` (RCAS with its default 0.2-stop sharpness; the noise removal is left out). The
  Upscaling setting's FSR 1 option uses them.
- License (MIT): Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
  associated documentation files (the "Software"), to deal in the Software without restriction, including without
  limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the
  Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions:
  The above copyright notice and this permission notice shall be included in all copies or substantial portions of
  the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT
  LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
  THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
  CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
  THE SOFTWARE.

### Dear ImGui

- Source: Dear ImGui 1.91.9 by Omar Cornut (MIT), copied from LAS Recomp's `third_party/imgui` (which carries LAS's
  own small patches to `backends/imgui_impl_vulkan.cpp`, all off by default; Koppile added one declaration there so it
  builds against the engine's loaded Vulkan pointers).
- Copied: `engine/third_party/imgui/` (the core, `imgui_impl_sdl3` and `imgui_impl_vulkan`), with its `LICENSE.txt`.
  Used by the F1 menu (`engine/runtime/ui/menu.cpp`).
- Copyright (c) 2014-2025 Omar Cornut. License text: `engine/third_party/imgui/LICENSE.txt`.

### Overlay fonts: DotGothic16 and Silkscreen

- Source: [DotGothic16](https://github.com/fontworks-fonts/DotGothic16) (Fontworks) and
  [Silkscreen](https://github.com/googlefonts/silkscreen) (Jason Kottke), the files from Google Fonts' `ofl/` folder,
  unmodified. SIL Open Font License 1.1.
- Copied: `engine/runtime/ui/fonts/DotGothic16-Regular.ttf`, `Silkscreen-Regular.ttf`, `Silkscreen-Bold.ttf`, built
  into the engine (`#embed` in `engine/runtime/ui/overlay.cpp`) for the F7 overlay's numbers and labels.
- Copyright 2020 The DotGothic16 Project Authors; Copyright 2001 The Silkscreen Project Authors. License texts:
  `engine/runtime/ui/fonts/OFL-DotGothic16.txt`, `engine/runtime/ui/fonts/OFL-Silkscreen.txt`.

### Recomp Achievements

- Source: [Recomp Achievements](https://github.com/elripalda/RecompAchievements) by Ripalda, commit `3b95f14`
  (2026-12-11), used as a library under the Recomp Achievements License 1.0, which allows it in any game when its
  license and notices stay with it. It is not used in, or for, KoppileLauncher (the license needs permission for
  launchers). Its third-party parts keep their own MIT licenses: rcheevos (RetroAchievements) and cJSON (Dave Gamble).
- Copied unmodified: `engine/third_party/recomp_achievements/` (`LICENSE`, `README.md`, two docs and `sdk/`);
  `CHANGES.md` there says what was left out. Used by `engine/runtime/achievements.c`.
- Copyright (c) 2026 Ripalda. License texts: `engine/third_party/recomp_achievements/LICENSE`,
  `sdk/third_party/rcheevos/LICENSE`, `sdk/third_party/cjson/LICENSE`.
