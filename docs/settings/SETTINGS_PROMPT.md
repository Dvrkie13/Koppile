# Settings menu prompt

Paste everything below the line into Claude Code (in D:\Koppile).

---

Read docs/progress.md first.

Build Koppile's in-game settings menu. The approved design is docs/settings/settings.html:
open it in a browser (press F1) and match it exactly for the look, layout, colors, tab icons,
controls and the CRT boot/close animation. Treat it as the visual spec; the real menu is drawn
by the game's renderer (or an overlay on top of it), not a browser. If anything can't be done,
leave it out and explain why in docs/progress.md instead of faking it.

OPENING
- F1 opens and closes the menu at any time (also a controller combo, e.g. hold Minus + Plus).
  The game pauses while it's open. Esc closes it; Q/E (or LB/RB on a controller) switch tabs.
- Boot animation as in settings.html: a thin bright horizontal line with a glowing center
  appears across the middle, then the screen opens vertically to full size (~0.5 s). Reverse it
  on close.

LOOK (all from settings.html)
- Original handheld-device frame: rounded cream two-tone body, colored trim, dark bezel, small
  LED, speaker grille and bottom notch. Not a copy of Nintendo's KopPad; no Nintendo/Pikmin
  logos, art or icons.
- Screen theme: dark navy with a faint grid and scanlines, glowing outlines in the accent color,
  "Settings" banner with angled bracket ends, rounded outlined controls with white text.
- Accent color: six presets plus a picker for any color. It recolors the trim, glow, outlines,
  tabs, toggles and highlights everywhere. Saved in the config.
- Layout: a row of tabs with icons across the top, a large rounded panel below, accent picker
  and key hints along the bottom.
- Fully usable with mouse, keyboard and controller. Settings apply live where possible;
  anything that needs a restart says so.
- All settings save to the config file (koppile.ini) with comments.
- No motion controls anywhere: no gyro, motion-aim, pointer or calibration options in any tab.
  Aiming is only mouse or stick.

TABS (in this order; settings.html lists the exact options and defaults)
1. Display: window mode (Windowed/Borderless/Fullscreen), resolution (native + common sizes up
   to 3840x2160), monitor, frame rate (30/60/Uncapped), VSync, aspect ratio (16:9/Stretch/
   Ultrawide only if the UI holds up), brightness, show FPS counter.
2. Graphics: render scale (1x/1.5x/2x/3x/4x/match window), anti-aliasing (whatever the Vulkan
   renderer supports), texture filtering (default, anisotropic 2x-16x), shadow quality, draw
   distance, depth of field, bloom, graphics backend, texture packs on/off. Shadows, draw
   distance, DoF and bloom only if the game has real switches for them.
3. Gameplay (basic, nothing that gives an advantage): text speed, subtitles, language, skip seen
   cutscenes, show/hide timer, radar and squad count, pause when window loses focus, Pikmin limit
   (100 default up to a higher cap; test how high it can go before the game slows down or breaks
   and cap the slider there).
4. Controls: control scheme (controller / keyboard + mouse), remap every action separately for
   controller and keyboard with reset to defaults, mouse aim sensitivity, camera sensitivity X/Y,
   invert camera X/Y, stick dead zones, vibration on/off + strength, button prompt style
   (Xbox/PlayStation/Nintendo/Keyboard), player 1 device.
5. Cheats: warning at the top ("Cheats can affect your save. Back up first.") with a button that
   opens the save manager; day length (Normal/1.5x/2x/3x/Endless), immortal Pikmin, walk speed
   (1x/1.25x/1.5x/2x), faster plucking, faster carrying, infinite juice, infinite sprays, captains
   can't be knocked out, unlock all areas/missions for the current file (asks to confirm).
6. Silly: Pikmin size (Tiny/Small/Normal/Big/Huge), captain size (Tiny/Small/Normal/Big), enemy
   size (Normal/Big/HUGE), captain suit colors (color picker each for Alph, Brittany, Charlie,
   Olimar, Louie), Pikmin color shuffle (looks only, abilities unchanged), giant fruit, big head
   mode, squeaky voices, low gravity throws, rainbow leaves. If a size change breaks collision or
   carrying, limit that option instead of shipping it broken.
7. Extras: three large cards, all greyed out with "Coming soon": Multiplayer, 3D Gallery, VR Mode.

BUILD ORDER
1. Menu shell: F1, boot animation, frame, theme, accent color, tabs, config file. Screenshot it
   next to settings.html and fix differences before moving on.
2. Display + Graphics + Controls (wire to what already exists from the 60 FPS / resolution work).
3. Gameplay.
4. Cheats.
5. Silly.
Test each tab in the game (Mission stage 1 and a Story area); screenshots go into a git-ignored
folder.

RULES
- Nothing from the game in the repo; menu art is ours.
- Commit locally after each step; check nothing from build/, deps/, screenshots or the game is
  staged; never push.
- Leave a note before changing the SwitchRECOMP submodule or the Vulkan renderer's upstream code.
- Update docs/progress.md: what each tab does, what was dropped and why, what I should test.
