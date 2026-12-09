# Koppile launcher v2: port the new design into the real launcher

The owner approved a new launcher design.
- **Design:** `docs/launcher/launcher.html`. It's a standalone mockup: open it in a browser and click around. It uses placeholder timers for the Play flow.
- **Old design:** kept as `docs/launcher/launcher_v1.html`.
- **New app icon:** `art/icon-flat.svg` (flat strawberry, transparent background).

## What to do
1. **Port the design into `launcher/launcher.html`** (the page WebView2 shows). Copy the new markup, styles and scripts exactly, then reconnect everything the current page does with the native side (`launcher/src/main.cpp`, `flow.cpp`, `files.cpp`): the messages it sends and receives, file pickers, the Play/Build flow states and progress, the Mods / Saves / Settings data, and launching the game. Keep every existing feature. Only the look changes.
   - **Play tile:** shows the real flow states ("Add game", then the three file pickers, building with real progress %, "Play", "Starting"). Disabled and grey while busy.
   - **Status pills** under the title: real game-files state, build state, and the last save (slot + day) from the save folder. Remove "Last save" if no save exists.
   - **Mods, Saves, Settings tiles:** open the hanging wooden sign with the same physics (drop on ropes, bounce, swing, pulled back up on Back or Escape). Fill it with the real Mods list, save slots (back up / restore) and settings from the current page. If a list is longer than the sign, scroll inside the parchment; don't grow the sign.
   - **Controller:** keep the current gamepad support and add focus styling to the wooden tiles (the `.kp-plank:focus-visible` outline). A = select, B = Back/close sign, matching the footer hints.
   - Keep `prefers-reduced-motion` (no fall animation, no parallax, no sway).
2. **Fonts:** the mockup loads Fredoka and Nunito from Google Fonts. The real launcher must use the local files in `launcher/fonts/` as it already does. No internet requests.
3. **Footer:** the disclaimer, A/B hints and version. Read the version from the build like now; don't hard-code it.
4. **App icon:** make `art/icon-flat.svg` the new icon everywhere the old medal/strawberry icon is used: the launcher window and exe icon, KoppileSetup, the Start menu/desktop shortcuts and the engine's window. Generate the `.ico` with 16, 24, 32, 48, 64, 128 and 256 px sizes and a transparent background, and check that 16 px still reads as a strawberry. Keep the old files in `art/` but stop using them.
5. **Copyright check:** everything in the design is original. The fruit, jar, log, leaves and icon are all drawn as SVG in the file, with no images from the game. Don't add any game art. If the design ever shows real game fruit, extract it at run time from the player's own romfs, never ship it.
6. **Size and speed:** the page is about 540 KB of inline SVG. Make sure it opens in under a second in WebView2. Precomputing nothing is fine, but don't add per-frame work beyond what the mockup does: the jar slosh, the sign physics and the CSS sways. Pause the jar animation when the window is minimized or hidden (`document.hidden`).

## Done when
- [ ] `KoppileLauncher.exe` shows the new design at 1280x720 and scales cleanly when the window is resized, as the current one does.
- [ ] A full flow works: pick the three files, build, play. Mods, Saves and Settings all work through the sign. Controller and keyboard navigation work.
- [ ] The new icon shows on the exe, the taskbar, the shortcuts and the setup.
- [ ] Before/after screenshots go in `build/shots/launcher_v2/` (local only).
- [ ] Commit on the engine branch (it already has the launcher change that starts the engine), with `launcher/README.md` updated.
