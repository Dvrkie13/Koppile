# tools/

| Script | What it does |
| --- | --- |
| `build.ps1` | Builds the runtime into `build\` (MSVC + Ninja). `-Config Debug`, `-Sdl3Source <path>` to build without downloading SDL3. |
| `pipeline.py` | Verify, extract, recompile, compile, link: what the launcher's buttons run. `status`, `verify`, `build`; `--work <folder>` (default `build\`). |
| `build_launcher.py` | Builds the launcher into `build\launcher\` ([launcher/README.md](../launcher/README.md)). |
| `make_package.py` | Makes `KoppileSetup.exe`: everything a player needs except their dump and keys. |
| `bunzip2.py` | Small bzip2 decompressor for `fetch_openh264.py` in the packaged Python. |
| `make_launcher_fonts.py` | Makes `launcher/fonts/` from the open Fredoka and Nunito fonts (needs fontTools, brotli). |
| `verify_dump.py` | Checks your dump is Pikmin 3 Deluxe + update **1.1.3** and extracts the 1.1.3 exefs into `build\dump\`. `--romfs` also extracts the merged base + 1.1.3 romfs. |

## verify_dump.py

```powershell
python tools\verify_dump.py --base "<base game v0>.nsp" --update "<update 1.1.3>.nsp" --keys "<your prod.keys>" --nstool "<nstool.exe>"
```

You need:
- the base game and the 1.1.3 update as NSP or XCI, dumped from your own Switch (one XCI holding both works for both)
- your own `prod.keys`
- [nstool](https://github.com/jakcron/nstool) (MIT), tested with v1.9.2

`--keys` and `--nstool` can instead come from the `KOPPILE_KEYS` and `KOPPILE_NSTOOL` environment variables. Keys stay on your PC: the script never prints, logs or copies them.

What it checks, and rejects otherwise:
1. Base: title `0100F4C009322000`, Application, version 0.
2. Update: patch `0100F4C009322800`, title version 262144, every content's SHA-256 matches its metadata, display version `1.1.3`. Any other update, including the Switch 2 update, is rejected.
3. Exefs: `main`, `main.npdm`, `rtld`, `sdk`, `subsdk0` match the locked 1.1.3 SHA-256 hashes, and `main`'s build ID is `d467f5ad367bbee88c51f8c468143cf23486a44b`.

4. With `--romfs`: the merged base + 1.1.3 romfs passes the update's hash tree (nstool checks every block) and has 3413 files. Some dumpers change the base game's program file so its whole-file hash no longer matches; the script says so and relies on this check instead. It takes 10-30 minutes on a hard drive and needs about 7 GB free for the romfs, plus 7 GB more while it works.

Output, all git-ignored: `build\dump\exefs\`, `build\dump\romfs\` (with `--romfs`), and `build\dump\verified.json`, which is written only when every check passes.

Exit codes: 0 verified, 1 rejected, 2 bad arguments or missing nstool/keys. A base game that still uses a ticket (an eShop NSP with a `.tik`) hasn't been tested with `--romfs`.

## fetch_openh264.py

Gets the movie decoder: Cisco's prebuilt OpenH264 DLL (`openh264-2.4.1-win64.dll`, the version the runtime's headers are for).

```powershell
python tools\fetch_openh264.py
```

It downloads the DLL from Cisco's own server (`ciscobinary.openh264.org`), checks it against the MD5 Cisco publishes and a pinned SHA-256, and puts it next to the game exe (`build\recomp\`, or `--dest <folder>`). It's never built from source and never committed (`openh264*.dll` is git-ignored). Without it the game runs and skips its movies.

OpenH264 Video Codec provided by Cisco Systems, Inc.
