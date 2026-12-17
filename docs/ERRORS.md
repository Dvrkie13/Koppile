# Errors log (own engine)

Every crash, hang, error or warning seen in the engine's logs, validation-layer messages, failed shaders, skipped
draws, wrong pictures, menu glitches and settings that don't do what they say. One line each: **what** - where - how
to reproduce - status. Newest at the bottom of each section. Logs and shots stay local (`build/tmp/tf/`, `captures/`).

## Open

- **Validation: a cube (or 3D) lookup gets a 2D view** (`VUID-vkCmdDrawIndexed-viewType-07752`, Set 1 Binding 32 "t0": the
  shader's sampler is a cube, the bound texture isn't cube-compatible, so vk.c `view_type` falls back to a 2D view) -
  title, Mission 1 and Story, every run - `VK_ADD_LAYER_PATH=D:\VulkanSDK\1.4.363.1\Bin` +
  `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` (`build/tmp/tf/val.txt` with `matrix.ps1`) - open: binding the
  matching dummy instead (vk.c, where `!view` picks `g_dummycube`) would change what those draws show; find the draw
  first (`KOPPILE_VK_TRACE`, the tex line's type 3 / view type) and compare shots before and after.
- **Validation warning: a fragment shader writes colour 0 with no colour attachment**
  (`Undefined-Value-ShaderOutputNotConsumed-DynamicRendering`, Story only: depth-only passes) - open, harmless (the write is
  dropped).
- **Smoothing at 180 Hz doesn't hold 180** (Mission 1 60-90 a second, p99 1.56-1.70x; title 61; Story 52) - see
  "True frames" in ENGINE_PROGRESS.md for the causes and next steps - open.
- **Story area at 30 (smoothing off): p99 1.85x** (the game's own frames hitch: max 67 ms) - s_off - open, not the
  pacing.
- **Two IPC commands are stubbed**: `am ICommonStateGetter` command 66 and `prepo:u` command 10200 are answered with
  success (`[ipc] NOT IMPLEMENTED ... (answered with success)`, once each a boot) - every boot - open, no visible
  effect seen (66 is a performance-mode query, prepo is play reports).
- **On the 60 Hz second monitor, 1 in 6 smoothed images never reaches the screen** (windowed, smoothing on: 600
  presented, ~100 replaced before a refresh, ~50 distinct a second; the screen times sit on a ~5.5 ms grid, i.e. the
  compositor runs at the primary's 180 Hz) - title / Mission 1 on `monitor=1` - `build/tmp/tf` run `t_mon1` - open,
  see "True frames" in ENGINE_PROGRESS.md.

## Fixed

- **Validation: image layout changes inside a render pass** (`VUID-vkCmdPipelineBarrier-None-09553`, `-09554`,
  `oldLayout-01181`, `srcStageMask-09556`: a texture first made mid-draw got its UNDEFINED -> GENERAL barrier in the
  open pass) - every run with the validation layer - fixed in the commit after 3d3d7ed: vk.c records new images'
  first barrier in a per-frame init command buffer submitted just before the frame's (re-run: 0 of these).
- **Validation: point draws whose vertex shader doesn't write PointSize** (`VUID-vkCmdDrawIndexed-primitiveTopology-10748`,
  `VkGraphicsPipelineCreateInfo-topology-08773`: the size was undefined) - fixed in the same commit: the translator
  writes NVN's default 1.0 when the shader doesn't (re-run: 0).
- **An empty save showed "Save data from the demo version detected. Would you like to transfer this save data?"**
  (fs.c `OpenSaveDataFileSystem` ignored the attribute's program id: the game's look for its demo's save
  (program 01001cb0106f8000) opened our own folder, so any save read as a demo save) - first boot with no save
  (`KOPPILE_SANDBOX` on an empty folder) - fixed in f6f60a9: now "Save data created.", the demo's open logged as not found.
- **The F7 counter counted images handed over, not images shown** (smoothing's in-betweens that blend nothing, e.g.
  the title on a fresh save, counted as new frames: 180 "FPS" for 30 different pictures) - fixed in a86a995 (true
  frames).

## Not a bug

- **The title on a fresh save shows 30 different pictures a second with smoothing on at 180 Hz**: nothing there
  blends (`buffers blended 0/f`; what moves is drawn as UI), so its in-betweens are copies of the frame. The F7 shows
  30 (red against 180), which is the truth.
