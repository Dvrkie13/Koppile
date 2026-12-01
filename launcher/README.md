# launcher/

The Koppile launcher: `launcher.html` (the design) shown by a small native Windows program through Microsoft's WebView2. It ships no game data and downloads nothing from Nintendo.

| File | What it does |
| --- | --- |
| `launcher.html` | The page. `docs/launcher/launcher.html` is the original mockup with its placeholder timers. |
| `fonts/` | Fredoka and Nunito (SIL OFL, licenses in `art/fonts/`), so nothing is fetched from the internet. Made by `tools/make_launcher_fonts.py`. |
| `src/main.cpp` | The window, WebView2, file pickers, messages to and from the page |
| `src/flow.cpp` | The main button: remembered paths, `tools/pipeline.py`, starting the game |
| `src/files.cpp` | Mods, Saves and Settings |

The page can only open its own files: every other address is refused.

## Build

```powershell
python tools\build_launcher.py
```

Needs the Visual Studio C++ tools and Microsoft's WebView2 SDK (the NuGet package `Microsoft.Web.WebView2`, unpacked into `build\deps\webview2`, or `--webview2 <folder>`). The result is `build\launcher\KoppileLauncher.exe`. Running it needs the WebView2 Runtime, which comes with Windows 11 and Edge.

The Build button also needs Python 3, llvm-mingw, nstool and the runtime's libraries (`tools/README.md`, `recompiler/README.md`). Python, llvm-mingw (`llvm-mingw*\`) and `nstool.exe` can sit in a `toolchain\` folder next to `launcher\`; otherwise they're looked for on PATH, and nstool is asked for.

## Where things go

`--work <folder>` (default `build\`, git-ignored):

| Path | What |
| --- | --- |
| `launcher.txt` | The paths you picked. Paths only; key values are never read, logged or copied. |
| `dump\` | The verified 1.1.3 code and the merged game data |
| `recomp\` | The game folder: `Koppile.exe`, `Koppile.ini`, `Koppile_data\save\user` (saves), `Koppile_data\save\backups`, `mods\` |
| `recomp\build.json` | What the build was made from. Play shows up when it matches; after a Koppile update the launcher offers Build again. |
| `verify.log`, `build.log` | The last logs ("Copy log" copies the last one) |
| `tmp\`, `webview2\` | Temporary files |

## Mods

A mod is a folder with `romfs\` inside, like an emulator mod. Adding one copies it into `recomp\mods\`; `mods.txt` there holds the order and what's on. The game reads the list when it starts (`runtime/mods_koppile.h`); its own files are never changed. Code mods (`exefs\`) can't work, because the game's code is compiled: the launcher says so.

## Saves

- **Back up** copies the save into `save\backups\<date time>`, the same place as the in-game menu's backups.
- **Restore** asks, then moves the current save whole into the backups and copies the chosen one in its place. Nothing is overwritten or deleted. Refused while the game runs.
- **Import** looks through a Yuzu or Ryujinx folder for the game's own save files and adds the newest as a backup. Your current save only changes when you restore it.
- **Delete** asks, and puts the backup in the Recycle Bin.

## Settings

The Settings tab (or F1 in the launcher) changes the same `Koppile.ini` as the in-game menu. Not while the game runs: use F1 there.

## Test mode

`KOPPILE_LAUNCHER_TEST=<folder>` keeps the window off screen and reads that folder: `pick.txt` (answers for the pickers, one per line), `ask.txt` (`yes` or `no` for questions), `cmd.txt` (`js <code>`, `shot <name>`, `quit`). It writes `out.txt`, `clipboard.txt` and screenshots of the page. `KOPPILE_GAME_ARGS` goes to the game in this mode. Messages are logged instead of shown.
