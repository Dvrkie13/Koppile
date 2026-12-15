# Koppile — Handoff

As of 2026-11-23 · Dvrkie13

This folder is everything a new session needs to start Koppile:

| File | What it is |
| --- | --- |
| `HANDOFF.md` | This file: plan, rules, milestones, launcher spec, and the master prompt at the end |
| `launcher/launcher.html` | The approved launcher as one working HTML file. Open it in a browser: button flow, Menu with the mod and save managers, animations, mouse parallax and the sloshing juice jar all work. The build steps are placeholder timers; swap them for the real pipeline. |
| `art/icon-flat.svg`, `art/icon.ico` | The icon everywhere (launcher, setup, shortcuts, game and engine windows): flat strawberry, transparent. `tools/make_icon.py` makes the .ico |
| `art/icon-transparent.svg`, `art/icon-256.png` | The old enamel strawberry icon (kept, not used) |
| `art/medal.svg` | The gold-rimmed medal of launcher v1 (kept, not used) |

All art is original. No game assets are included.

## Project summary

Koppile is an unofficial static recompilation of Pikmin 3 Deluxe (Nintendo Switch) into a native PC program, built by Dvrkie13. The name is Koppai (the home planet in Pikmin 3) + compile.

| Item | Decision |
| --- | --- |
| Game | Pikmin 3 Deluxe, Nintendo Switch |
| Title ID | 0100F4C009322000 |
| Version | Update 1.1.3 (base game + the 1.1.3 update), not the Switch 2 update. Everything is locked to 1.1.3; any other version is rejected. (Decided by Dvrkie13, 2026-11-23.) |
| Recompiler | SwitchRECOMP (SwitchRECOMP-Dev/SwitchRECOMP) |
| First platform | Windows, then Linux |
| Headline features | 60 FPS, higher resolutions, mouse aim instead of motion controls, two-player co-op on one PC |
| Closest reference | The Metroid Prime 4: Beyond recompilation (SwitchRecomp runtime, OpenGL output) |

## Ground rules

- **No game data in the repo, ever.** No code, assets, keys, music, sound, textures or decompiled source from the game. Users supply their own dump; Koppile builds from it on their PC.
- **No game audio before the game is recompiled.** Nothing from the game plays anywhere, launcher included, until the game itself runs.
- **Repo starts private.** It goes public only after the legal side is covered: README disclaimer, license on our own code only, no Nintendo trademarks in the logo or icon.
- **Original art only.** No Pikmin characters, game logos or ripped assets.
- **One game version.** Every address, hash and patch targets update 1.1.3.
- **Keys never ship.** Console keys stay on the user's machine; the build never uploads or logs them.

## Technical plan

The game's ARM64 code is translated to C once, compiled for PC, and run against our own reimplementation of the Switch system services. The runtime is most of the work.

### 1. Dump and extract
- Dump the base game (NSP or XCI) and your console's keys from your own Switch.
- Extract with hactool or nstool: `exefs` (`main`, `rtld`, `sdk`, `subsdk*`) and `romfs` (assets).
- Decompress the `main` NSO to an ELF and load it in Ghidra with a Switch loader. Expect no symbols: this is Nintendo's own engine, carried over from the Wii U game, not Unreal.

### 2. Recompile
- Run SwitchRECOMP on `main` and the `subsdk` modules.
- Keep a config of function boundaries, jump tables and indirect-call targets; grow it until the C output compiles cleanly.
- Compare against the Metroid Prime 4 recomp when stuck.

### 3. Runtime (Switch services on PC), in the order the game asks for them
1. Memory, threads, sync, time
2. Filesystem: read `romfs` straight from the user's dump
3. Settings and account stubs
4. Input (`hid`) through SDL3
5. Audio (`audren`) through SDL3
6. Graphics: NVN translated to Vulkan (or OpenGL first). The largest single piece.
7. Saves to a user folder, with import from emulator saves later

### 4. 60 FPS
The game runs at 30 FPS on Switch. An emulator FPS mod for Pikmin 3 Deluxe exists (Fl4sh9174/Switch-Emulator-Ultrawide-FPS-Mods); use it to find where frame pacing is set, likely a swap interval of 2. Set it to 1, then test game speed, cutscenes, the day timer and the first Pikmin sprouting. Anything that runs double speed gets its own timestep fix. Fallback: keep logic at 30 and interpolate frames.

### 5. Controls and co-op
- Replace Joy-Con motion aiming with mouse aim, plus a standard controller layout.
- Map two SDL controllers to the game's two story-mode players.
- No motion controls in the first release.

## Milestones

Each milestone is done only when it is reproducible from a clean clone plus your own dump.

1. **Repo up (private):** layout, README disclaimer, license, `.gitignore` that blocks dumps, keys and extracted files.
2. **Dump verified:** tool checks title ID 0100F4C009322000 and the hash of `main`; extraction script works.
3. **Recompiles:** SwitchRECOMP output for `main` compiles and links with stub services.
4. **Reaches `main`:** runs game code until the first missing service.
5. **First file read:** filesystem service loads from `romfs`.
6. **First frame:** NVN translation draws anything on screen.
7. **Title screen:** renders and responds to input.
8. **In game:** first area loads and is playable with controller and mouse.
9. **60 FPS:** unlocked, with speed bugs fixed.
10. **Full playthrough:** story mode beatable; saves work.
11. **Launcher:** `launcher/launcher.html` design builds the game from a dump, then plays it; mod and save managers work on real files.
12. **Co-op + polish:** two-player story, settings, then public release once legal is covered.

## Repo layout

```
Koppile/
  recompiler/   SwitchRECOMP config, function lists, jump tables
  runtime/      Switch services: memory, fs, hid, audio, time
  gfx/          NVN -> Vulkan/OpenGL translation
  patches/      60 FPS, mouse aim, co-op, QoL
  launcher/     launcher UI + build pipeline (dump -> verify -> build -> play)
  tools/        extraction and verification scripts
  art/          icon and medal (original art)
  docs/         notes, progress log, this handoff
```

Generated recomp output and anything from the dump live outside the repo, in a build folder that `.gitignore` blocks.

## Launcher spec

`launcher/launcher.html` is the approved design at 1280×720 (it scales to the window). Match it.

- **Flow:** one wooden-plank button steps through Select game dump → Verifying (title ID check) → Build → Building with a progress bar (Extracting main NSO, Recompiling ARM64 → C, Compiling C++ runtime, Linking & packing assets) → Play → Launching.
- **Header:** strawberry medal on the left; "Koppile" tilted slightly, centered over the "Pikmin 3 Deluxe · Native PC Recomp" bar.
- **Scene:** hand-painted leaves in depth layers, a low sun behind the leaves with faint forward rays, a mossy log holding the Pikmin 3 fruits (drawn as real fruit), hanging grapes, blurred flowers, mushrooms, and a jar of purple juice.
- **Motion:** leaves sway, grapes swing, light pulses, pollen drifts; layers shift 4–24 px with the mouse; the juice sloshes against mouse movement. Everything stops under the system's reduce-motion setting.
- **Menu:** a wooden "Menu" tag hanging from a vine at the top left (sways gently) opens a wooden board with two tabs:
  - **Mods:** add a mod folder (romfs/exefs layout, like emulator mods), turn each on or off, reorder (higher in the list loads last and wins conflicts), remove from the list (files are not deleted), open the mods folder.
  - **Saves:** back up now, import a Yuzu or Ryujinx save folder, restore a backup (always backs up the current save first), delete a backup (asks first), open the saves folder.
  - Closes with the X, Escape, or a click outside. In the mockup these keep state in the browser; the real launcher wires them to the file system and the game's save folder.
- **Footer:** "Unofficial recomp — not affiliated with Nintendo. You need your own copy of the game." · "v0.1.0-dev · by Dvrkie13".

## Latest engine work: settings v2 (2026-12-09)

The F1 settings menu was redrawn to `docs/settings/settings.html`, with seven tabs. Rows that work: Window mode (now
with exclusive Fullscreen), Window size, Monitor, Aspect 16:9/Stretch, Brightness, VSync, Pause when the window loses
focus, plus every row the menu had before. Everything else is greyed "Coming soon". The full wired / Coming soon table
is in `docs/ENGINE_PROGRESS.md` under "M5: settings v2".

To test: open with F1 (or Start+Back) on the title, in a Mission and in Story; try every accent; change tabs with Q/E
and LB/RB; use the mouse, keyboard and a real controller; try 720p, 1080p, 1440p and exclusive Fullscreen; change
Brightness, Stretch and VSync and look at the game after closing; switch to another window and check the game waits.

## Latest engine work: F7 overlay v2 (2026-12-14)

The F7 overlay has the new look from `docs/settings/fps-overlay.html`: the accent frame round a navy screen,
DotGothic16 numbers and Silkscreen labels, frame-time bars, LCD meters. Nothing it measures or saves changed.

To test: F7 through Off / Compact / Detailed on the title, in Story and in a Mission; in F1 change the accent, corner,
size and opacity and check the overlay follows; try 1080p, 1440p, 4K and Fullscreen and look at the text up close
(it should be sharp, not blurry); with Motion smoothing on at your display's rate, check the target and colours
(green near it, yellow below 95%, red below 75%); hold it open over a busy scene and see that the frame times don't
move (the log line says what the overlay costs).

## Latest engine work: Recomp Achievements (2026-12-14)

The engine reports achievements to RecompLauncher (https://recomplauncher.com) when RecompLauncher starts it; started
by KoppileLauncher or by hand, nothing changes. 28 events (our own titles, 560 points): each of the five landing sites,
each guardian beaten, finding the two lost crew members, the ending (and by day 30), each Pikmin type and all five,
fruit 1 / 10 / 25 / 50 / all 66 kinds, a mission cleared, a gold and a platinum medal. Presence: "Story: the river, day
12", "Mission: treasure 3". Details: `docs/achievements/HOOKS.md`; the list: `docs/achievements/koppile.json`; what to
send RecompLauncher (not sent): `docs/achievements/SUBMIT.md`.

To test with RecompLauncher: add `<game folder>\koppile_engine.exe` (no arguments), turn on its dev tools (the live
message log), then: load a save (one save_loaded, then what the save has as earlier unlocks, Casual), play a day and
pick up a fruit or a new Pikmin type (a live unlock), beat a boss (the unlock must come when it falls, not when its
arena loads), finish a mission and read `[ach] report ...` in koppile_engine.log for `m_Clear` / `m_GetMedal` (are
gold and platinum 3 and 4?). Check the presence line on your profile. Start a new game too: landing at the frozen
site should unlock "Touchdown" at once (not as an earlier one).

## Open decisions

- [x] Exact version to lock to: update 1.1.3 (decided 2026-11-23; the build ID of the 1.1.3 `main` gets recorded in Milestone 2)
- [x] Launcher tech: embedded web view that runs `launcher.html` as-is, or native (SDL3 + ImGui, art redrawn). Decided 2026-12-01: a native Windows app hosting `launcher.html` with WebView2
- [ ] Graphics backend first: OpenGL (faster start) or Vulkan (long-term target)
- [ ] Linux in the first release, or Windows only
- [ ] English/Japanese voice option later

## Master prompt

Paste this at the start of each new coding session, with this folder in the repo's `docs/`.

```
You are working on Koppile, an unofficial static recompilation of Pikmin 3 Deluxe
(Nintendo Switch, title ID 0100F4C009322000, update 1.1.3, not the Switch 2 update)
into a native PC program. Owner: Dvrkie13. Read docs/HANDOFF.md first; it is the source of truth.
The approved launcher is docs/launcher/launcher.html and the icon art is in docs/art/.

Goal: translate the game's ARM64 code to C with SwitchRECOMP (SwitchRECOMP-Dev/SwitchRECOMP),
compile it for Windows, and run it against our own reimplementation of the Switch
system services (memory, threads, filesystem, hid via SDL3, audio via SDL3, NVN graphics
translated to OpenGL/Vulkan). Reference: the Metroid Prime 4: Beyond recompilation.

Hard rules - never break these:
1. No game data in the repo: no game code, decompiled source, assets, audio, keys or dumps.
   Users supply their own dump; everything game-derived is generated locally into a
   git-ignored build folder.
2. No game audio plays anywhere, launcher included, before the game itself runs.
3. The repo stays private until the legal side (disclaimer, license, no Nintendo marks) is done.
4. All art is original. Never use Pikmin characters, logos or ripped assets.
5. Lock every address, hash and patch to update 1.1.3. The recompiled main is the 1.1.3 main;
   reject any other version, including the Switch 2 update.

How to work:
- Follow the milestone order in the handoff. Finish one before starting the next.
- Start each session by reading docs/progress.md; end it by updating that file with
  what changed, what's broken, and the next step.
- Implement Switch services in the order the game requests them. Stub first, log every
  unimplemented call, then implement for real.
- Keep changes small and buildable. After each change, build and run to the furthest
  milestone reached and report the result honestly, including failures.
- When a choice is listed under Open decisions, ask me before deciding.

Feature targets: 60 FPS (find the frame-pacing setting, fix anything that runs double
speed, interpolate as a fallback), mouse aim replacing motion controls, controller support,
local two-player co-op, higher resolutions.

Launcher: keep the look and behavior of docs/launcher/launcher.html exactly; replace its
placeholder timers with the real pipeline (pick dump -> verify title ID + hash -> extract ->
recompile -> compile -> link -> play). The Menu's mod manager and save manager keep their
look and behavior; wire them to the real mods folder and the game's save folder.

Current milestone: 1 - Repo up (private).
```
