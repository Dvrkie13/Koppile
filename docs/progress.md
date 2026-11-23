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

**Game files seen (not touched, outside the repo)**
- `E:\pikmin3` holds an already-extracted `exefs/` (`main`, `main.npdm`, `rtld`, `sdk`, `subsdk0`) and `romfs/`. It's not yet known whether that `main` is the base or the 1.1.3 one.

**Next step: Milestone 2, Dump verified**
- `tools/` script that checks title ID 0100F4C009322000 and that `main` is the 1.1.3 one (NSO build ID + hash), rejecting any other version including the Switch 2 update; extraction script for base + update.
