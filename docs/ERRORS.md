# Errors log (own engine)

Every crash, hang, error or warning seen in the engine's logs, validation-layer messages, failed shaders, skipped
draws, wrong pictures, menu glitches and settings that don't do what they say. One line each: **what** - where - how
to reproduce - status. Newest at the bottom of each section. Logs and shots stay local (`build/tmp/tf/`, `captures/`).

## Open

- **Two IPC commands are stubbed**: `am ICommonStateGetter` command 66 and `prepo:u` command 10200 are answered with
  success (`[ipc] NOT IMPLEMENTED ... (answered with success)`, once each a boot) - every boot - open, no visible
  effect seen (66 is a performance-mode query, prepo is play reports).
- **On the 60 Hz second monitor, 1 in 6 smoothed images never reaches the screen** (windowed, smoothing on: 600
  presented, ~100 replaced before a refresh, ~50 distinct a second; the screen times sit on a ~5.5 ms grid, i.e. the
  compositor runs at the primary's 180 Hz) - title / Mission 1 on `monitor=1` - `build/tmp/tf` run `t_mon1` - open,
  see "True frames" in ENGINE_PROGRESS.md.

## Fixed

- **An empty save showed "Save data from the demo version detected. Would you like to transfer this save data?"**
  (fs.c `OpenSaveDataFileSystem` ignored the attribute's program id: the game's look for its demo's save
  (program 01001cb0106f8000) opened our own folder, so any save read as a demo save) - first boot with no save
  (`KOPPILE_SANDBOX` on an empty folder) - fixed in the commit after a86a995 ("fs: another title's save is not
  found"): now "Save data created.", the demo's open logged as not found.
- **The F7 counter counted images handed over, not images shown** (smoothing's in-betweens that blend nothing, e.g.
  the title on a fresh save, counted as new frames: 180 "FPS" for 30 different pictures) - fixed in a86a995 (true
  frames).

## Not a bug

- **The title on a fresh save shows 30 different pictures a second with smoothing on at 180 Hz**: nothing there
  blends (`buffers blended 0/f`; what moves is drawn as UI), so its in-betweens are copies of the frame. The F7 shows
  30 (red against 180), which is the truth.
