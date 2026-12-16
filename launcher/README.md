# launcher/

The Koppile launcher: `launcher.html` (the design) shown by a small native Windows program through Microsoft's WebView2. It ships no game data and downloads nothing from Nintendo.

| File | What it does |
| --- | --- |
| `launcher.html` | The page (design v2: wooden tiles, a sign that drops on ropes for Mods, Saves and Settings). `docs/launcher/launcher.html` is its mockup with placeholder timers, `launcher_v1.html` the first design. All art is SVG in the page; nothing from the game. |
| `fonts/` | Fredoka and Nunito (SIL OFL, licenses in `art/fonts/`), so nothing is fetched from the internet. Made by `tools/make_launcher_fonts.py`. |
| `src/main.cpp` | The window, WebView2, file pickers, messages to and from the page |
| `src/flow.cpp` | The main button: remembered paths, `tools/pipeline.py`, starting the game |
| `src/files.cpp` | Mods, Saves and Settings |
| `setup/setup.cpp` | `KoppileSetup.exe` and its uninstaller |
| `../art/icon.ico` | The icon of the launcher, the setup, the shortcuts, `Koppile.exe` and the engine's window: `art/icon-flat.svg` at 16 to 256 px, made by `tools/make_icon.py` (needs Edge) |

The page can only open its own files: every other address is refused.

**Controls:** mouse, keyboard (Tab or arrow keys, Enter, Escape closes the sign, F1 opens Settings) or a controller (d-pad or left stick moves, A selects, B closes the sign; left/right changes a setting). The status line under the title shows the game files, the build and the last save (slot and day, from the save folder). With reduced motion on in Windows, the sign doesn't fall and nothing sways.

## Build

```powershell
python tools\build_launcher.py
```

Needs the Visual Studio C++ tools and Microsoft's WebView2 SDK (the NuGet package `Microsoft.Web.WebView2`, unpacked into `build\deps\webview2`, or `--webview2 <folder>`). The result is `build\launcher\KoppileLauncher.exe`. Running it needs the WebView2 Runtime, which comes with Windows 11 and Edge.

Run from the repo like this, the Build button also needs Python 3, llvm-mingw, nstool and the runtime's libraries (`tools/README.md`, `recompiler/README.md`). Players get all of that in one file instead:

## The package (players)

```powershell
python tools\make_package.py --nstool <nstool.exe>
```

Makes `build\package\KoppileSetup.exe` (about 70 MB). It installs without admin rights, adds a Start menu and a desktop shortcut and an uninstaller, and starts the launcher. Inside: the launcher, the recompiler, the runtime already built, a trimmed llvm-mingw (only what compiling and linking the game needs), the small Python that llvm-mingw carries, nstool, all licenses, and Koppile's own source (`source\koppile-source.zip`, as the AGPL and GPL ask). Never game data, keys or OpenH264: the script stops if it finds any. A player brings the game, update 1.1.3 and `prod.keys`; the only download is Cisco's OpenH264 DLL, made by the Build step itself.

- **Picking files:** three dialogs, always in this order: base game, update file, `prod.keys`. The player gives all three; nothing is looked for on the PC.
- **Updating:** run the newer setup over the old one. `build\` (game, saves, mods, settings) is never touched by the setup.
- **Uninstalling** offers to keep or remove the built game. Saves, backups, mods and settings always stay.
- Needs about 22 GB free while building. The folder's name must be plain letters (the game's file functions don't take accents).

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

## Playing on the new engine

Build also makes `koppile_engine.exe` in the game folder (`tools/pipeline.py`'s last stage: `engine/tools/gamebuild.py` with the engine kit; in a checkout, make the kit once with `python engine/build.py --gamecode --kit build/engine_kit`). Settings > Engine (shown once it exists) picks New (the default once it is built) or Legacy (classic, the SwitchRECOMP build, kept one release); the choice is kept in `engine.txt` in the work folder, which only ever says `classic` when Legacy was picked. The engine starts with `--game <game folder>`, so it uses that folder's `Koppile.ini`, game files and save. `KOPPILE_ENGINE=<koppile_engine.exe>` overrides the choice for tests. If the game closes by itself, the message points to `koppile_engine.log`.
