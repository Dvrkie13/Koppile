![Koppile: Pikmin 3 Deluxe, running natively on PC. Unofficial fan port, built from your own copy of the game](docs/banner/banner.png)

# Koppile

**Koppile is an unofficial static PC recompilation of Pikmin 3 Deluxe (Nintendo Switch).** The game's 32-bit ARM code is translated to C once, compiled for Windows, and run against our own reimplementation of the Switch system services. The name is Koppai (the home planet in Pikmin 3) + compile.

> **Unofficial project.** Koppile is not affiliated with, endorsed by or sponsored by Nintendo. Pikmin is a trademark of Nintendo. This repository contains **no game data**: no game code, decompiled source, assets, audio, keys or dumps. **You must bring your own legally dumped copy** of the game from a Switch you own. Do not ask for, or share, game files or keys.

## What you need

- **Pikmin 3 Deluxe** for Nintendo Switch (title ID `0100F4C009322000`), dumped from your own console.
- **Update 1.1.3** for it, also from your own console. Koppile targets exactly 1.1.3: every address, hash and patch is locked to it, and any other version is rejected, including the Switch 2 update.
- Your console's own keys, which stay on your PC. Koppile never uploads, logs or ships them.

Everything built from your dump goes into a local, git-ignored `build/` folder on your PC. Don't share that folder: it contains game code.

## Status

**Milestone 12 of 12 (co-op and polish).** The recompiled game runs natively on Windows and is playable: walking, whistling, throwing, plucking, lock-on and building, with any SDL3 gamepad or keyboard and mouse. Story, Mission and Bingo Battle play with two players in split screen (two gamepads, or keyboard and mouse plus one gamepad), at 30 FPS; Side Stories start too. Mouse aim works through the game's own pointer mode: in the pause menu, Other Settings > Gyro, set Gyro Function to On and Cursor Control to Pointer. The launcher plays it on Koppile's own engine with its own Vulkan renderer (the older SwitchRecomp build is still under the launcher's Settings > Engine), at your screen's own resolution by default, with optional FXAA, anisotropic texture filtering (up to 16x) and bicubic or AMD FSR 1 upscaling when the game is drawn below the window's size. Everything is set in one commented file, `Koppile.ini`, next to the exe: display, graphics, frame rate and the controls. Saves work both ways: a save from a real console loads, and a day ended in Koppile saves and loads again after a restart. Movies play once you've fetched Cisco's OpenH264 decoder (`python tools\fetch_openh264.py`). Higher frame rates come from motion smoothing (off by default; turn it on in F1 > Display or the launcher's Settings, and it runs at your display's refresh rate): the game keeps its own 30 steps a second, so its speed and timers are exactly as on the console, and the frames in between are interpolated on the GPU. If the PC can't fit them all, fewer are shown; the game never slows down. Effects and the HUD still move at 30 (`docs/HFR_KNOWN_ISSUES.md`). The older way, real 60/120 game steps, is still there as `frame_mode=legacy60`. F1 opens the settings menu in the game. F7 shows a performance overlay (compact: the frame rate; detailed: lows, frame times, the game's own timings and this PC's CPU, GPU and memory); its corner, size and opacity are in F1 > Display. F9 records video. The launcher (Milestone 11) goes from your dump to Play in one window, with mods, saves and settings. The setup brings every tool it needs.

## Checking your dump

```powershell
python tools\verify_dump.py --base "<base game>.nsp" --update "<update 1.1.3>.nsp" --keys "<your prod.keys>" --nstool "<nstool.exe>"
```

It needs [nstool](https://github.com/jakcron/nstool) and your own `prod.keys`, and rejects any version other than 1.1.3. Details in [tools/README.md](tools/README.md).

The launcher does this for you, with XCI dumps too.

## Installing

`KoppileSetup.exe` is one file with everything in it: run it, select your base game, the update file (1.1.3) and `prod.keys`, in that order, press Build once, then Play. Nothing else to install. It ships no game data and downloads nothing from Nintendo; the only download is Cisco's OpenH264 decoder, made for you while building.

Download `KoppileSetup.exe` from [Releases](https://github.com/Dvrkie13/Koppile/releases). To make the setup yourself instead: `python tools\make_package.py`, see [launcher/README.md](launcher/README.md).

Features:

- 30 FPS as on the console, or 60, 120, 144 FPS or your display's own rate by motion smoothing
- Windowed, borderless or fullscreen (F11 switches), on any monitor, at your screen's own resolution
- Render scale, FXAA anti-aliasing, anisotropic texture filtering up to 16x
- Upscaling: bilinear, bicubic or AMD FSR 1
- Mouse aim instead of motion controls, any SDL3 controller, and two-player co-op on one PC
- Settings in the launcher and in the game (F1), a performance overlay (F7) and video recording (F9)
- Texture packs and mods

Windows only for now.

## Building (developers)

Requirements: Windows 10/11 x64, Visual Studio 2022 or later (or its Build Tools) with the C++ workload, CMake 3.24+, Ninja, Git.

```powershell
.\tools\build.ps1
```

SDL3 is fetched from libsdl-org at a pinned release on the first configure. To build offline from an SDL3 checkout you already have, pass `-Sdl3Source <path>`. The program lands in `build\bin\Koppile.exe`.

## Layout

| Folder | What goes there |
| --- | --- |
| `engine/` | Koppile's own engine: runtime, Vulkan renderer, F1 menu, build script |
| `recompiler/` | SwitchRECOMP config: function lists, jump tables |
| `runtime/` | Switch services: memory, threads, filesystem, input, audio, time |
| `gfx/` | NVN to OpenGL/Vulkan translation |
| `patches/` | 60 FPS, mouse aim, co-op, quality of life |
| `launcher/` | Launcher UI and build pipeline (`launcher.html` is the design reference) |
| `tools/` | Build, extraction and verification scripts |
| `art/` | The icon (`icon-flat.svg`, `icon.ico`) and older art (original) |
| `docs/` | Handoff, progress log, notes |

## Art

All art in this repository is original. No Pikmin characters, game logos or ripped assets are used.

## Credits

- **SwitchRecomp by MZ Labs** ([SwitchRECOMP-Dev/SwitchRECOMP](https://github.com/SwitchRECOMP-Dev/SwitchRECOMP), AGPL-3.0 with the additional terms in `recompiler/switchrecomp/NOTICE.txt`): the static recompiler and runtime Koppile builds on, vendored in `recompiler/switchrecomp/`. Koppile adds 32-bit ARM support to it. As its license requires, the game shows the SwitchRECOMP startup screen.
- **ScarletNX's Vulkan renderer**, as vendored by SwitchRecomp in `recompiler/switchrecomp/runtime/snxvk` (GPL-3.0-or-later; parts ported from Eden and yuzu keep those projects' copyright lines). Koppile uses it because SwitchRecomp's OpenGL renderer crashes in AMD's OpenGL driver with this game. **A runtime built with it is a GPL-3.0 work:** whoever receives that runtime must also be offered its source. Its build dependencies (volk, VulkanMemoryAllocator, Vulkan-Headers, under MIT/Apache-2.0) are downloaded into a git-ignored folder, and are not in this repository.
- **[LAS Recomp](https://github.com/peiikai/LASRecomp) and [ReTri](https://github.com/peiikai/ReTri) by Peiikai** (MIT): the model for Koppile's own engine in `engine/`, which the launcher plays on by default. `engine/tools/nso.py` started from LAS Recomp's NSO loader, and the RomFS layout and the NVN format / Tegra texture layout code are copied from it, all keeping its copyright line; the engine's audio renderer and controller input follow its design. ReTri is used with Peiikai's permission. Details in [THIRD_PARTY.md](THIRD_PARTY.md).
- **AMD FidelityFX Super Resolution 1** (MIT, Copyright (c) 2021 Advanced Micro Devices, Inc.): the FSR 1 upscaling option is written from AMD's published EASU and RCAS method. License text in [THIRD_PARTY.md](THIRD_PARTY.md).
- **[Dear ImGui](https://github.com/ocornut/imgui)** by Omar Cornut (MIT): the in-game F1 menu, in `engine/third_party/imgui/`.
- **DotGothic16** (Fontworks) and **Silkscreen** (Jason Kottke) (SIL Open Font License 1.1, licenses in `engine/runtime/ui/fonts/`): the F7 overlay's lettering.
- **[Ryujinx](https://github.com/Ryujinx/Ryujinx)** (MIT, Ryujinx Team and Contributors): LAS Recomp's audio renderer, which the engine's follows, is modelled on Ryujinx's.
- **Fredoka** and **Nunito** (SIL Open Font License 1.1, licenses in `art/fonts/`): the settings menu's and the launcher's lettering.
- **Microsoft WebView2** shows the launcher's page. Its SDK is needed to build the launcher and is not in this repository.
- **[SDL3](https://github.com/libsdl-org/SDL)** (zlib): windowing, input and audio.
- **Supports Recomp Achievements.** The engine includes the [Recomp Achievements](https://github.com/elripalda/RecompAchievements) library by Ripalda (Recomp Achievements License 1.0, with rcheevos and cJSON under MIT), in `engine/third_party/recomp_achievements/` with its licenses. It only does something when RecompLauncher starts the game.
- **[nstool](https://github.com/jakcron/nstool)** by jakcron (MIT): decrypts your dump during verification. The setup includes it; building from source, you supply it.
- **[llvm-mingw](https://github.com/mstorsjo/llvm-mingw)** (Apache-2.0 with LLVM exceptions, plus the mingw-w64 licenses) and the small **Python** it carries (PSF license): the setup includes a trimmed copy, which compiles the game on your PC.
- Libraries SwitchRecomp vendors in `recompiler/switchrecomp/runtime/`, each with its license file there: **libopus** (BSD), **libvpx** (BSD), **SPIRV-Cross** (Apache-2.0), **texture2ddecoder** by K0lb3 (MIT), and Cisco's **OpenH264** headers (BSD).
- **OpenH264 Video Codec provided by Cisco Systems, Inc.** Movies are decoded with Cisco's prebuilt OpenH264 DLL, which `python tools\fetch_openh264.py` downloads from Cisco's own server (`ciscobinary.openh264.org`) and checks against Cisco's published checksum. It's never built from source, shipped or committed; without it the game runs and skips its movies.

## License

Koppile's own code is licensed under the **GNU Affero General Public License v3.0** (see [LICENSE](LICENSE)), because it builds on SwitchRECOMP, which is AGPL-3.0. The license covers only our own code; it does not cover, and this repository does not contain, any of Nintendo's game data. Third-party code keeps its own license; see [THIRD_PARTY.md](THIRD_PARTY.md) for each one's source, copyright and license text.

## Legal

- **Not affiliated with Nintendo.** Koppile is an unofficial fan project. It is not affiliated with, endorsed, sponsored or approved by Nintendo Co., Ltd. or any of its subsidiaries. Pikmin, Nintendo Switch and related names and marks are trademarks of Nintendo. They are used here only to say which game Koppile works with.
- **No game data.** This repository and the releases contain no game code, assets, audio, keys, firmware or dumps from Nintendo. Koppile only works with a copy of the game you dumped yourself from a console you own, together with your console's own keys. Your keys stay on your PC, and Koppile never downloads anything from Nintendo.
- **No piracy.** Don't use Koppile with games you don't own, and don't ask for or share game files, keys or the `build/` folder Koppile makes from your dump (it contains game code). Issues or pull requests that link to or contain them will be closed and removed.
- **No warranty.** Koppile is provided "as is", without any warranty, as the GNU AGPL v3.0 sections 15 and 16 say. Back up your saves before using it with them.
- **Rights holders.** If you believe something in this repository infringes your rights, open an issue on GitHub and it will be looked at and removed if needed.
