# Texture packs (new engine)

Koppile ships no packs. A pack is a folder of PNG files that replace the game's textures while it is drawn; nothing in
the game's files changes.

## Turning it on

F1 menu > Graphics > Advanced > **Texture packs** (`[Graphics] texture_packs=1` in Koppile.ini). It is read when the
game starts, so changes apply the next time it starts. The log says how many textures were found
(`[texpack] texture packs on: N textures in ...`) and names each one as it is first drawn.

## Folder layout

Next to Koppile.ini (the game folder; with `KOPPILE_INI` set, that file's folder):

```
Koppile.ini
texture_packs\
    MyPack\
        595d1a17c1df31a8.png
        title\595d1a17c1df31a8_fern.png      (sub-folders and anything after the hash are fine)
    OtherPack\
        ...
```

- A file's name starts with the texture's hash: exactly 16 hex digits, then anything (or nothing), then `.png`.
- Every folder under `texture_packs` is read. When two files have the same hash, the first by full path wins
  (folder names sort the packs: `01_MyPack` before `02_Other`).
- Any PNG the loader reads (8-bit, with or without alpha) at any size: a 2x or 4x image is fine, the game samples
  it the same way. Mipmaps are made from it when the game's texture has them.
- The PNG's channels go to the texture's channels as they are (R G B A). Textures stored with fewer channels (BC4,
  BC5 normal maps, R8) are read by the game's shaders from R (and G); a replacement for one must keep that.
- sRGB textures stay sRGB: paint them as you see them in the dump.

## Finding a texture's hash: dumps

`[Graphics] texture_dump=1` in Koppile.ini (or `KOPPILE_TEX_DUMP=1`) writes every texture the game draws with, once,
to `texture_dump\<hash>_<width>x<height>_<format>.png` next to Koppile.ini, level 0 decoded. Copy the file into a pack
folder, edit it, keep the name (the hash at its start is what counts). Formats decoded: RGBA8, BGRA8, R8, RG8, BC1 to
BC5 (signed BC4 / BC5 are written + 128). Others (BC7, BC6H, ASTC, float) are only logged
(`[texpack] dump <hash> ... (no png: format not decoded)`): their hash still works for a replacement.

Dumps hold the game's art: never share or commit them. Turn dumping off again for play (it costs time on every new
texture).

## What can and can't be replaced

- Plain 2D textures the game loads (models, ground, the HUD and menus' images, the title). The hash covers the
  texture's bytes, size and format, so the same texture has the same hash everywhere and in every run.
- Not: images the game draws itself each frame (render targets, the radar's map, shadows, movies), cube maps, 3D
  textures and arrays of more than one layer (one-layer arrays, like font sheets, work).
- A texture the game writes again while running (rare) keeps the pack's image.
- With Button prompts set to anything but Nintendo, the two button-font sheets are Koppile's (ui/prompts.cpp) and
  a pack's images for them are not used.
- Each image loads when it is first drawn: a very large pack can stutter the first time an area is seen.

How it works: `engine/runtime/nvn/texpack.c` (hash, index, dumps) and `pack_bk` in `engine/runtime/nvn/vk.c`.
