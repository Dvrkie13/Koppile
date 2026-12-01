"""Verify a Pikmin 3 Deluxe dump (base game + update 1.1.3) and extract its exefs.

Koppile targets exactly update 1.1.3. This script checks the user's own dump
and rejects anything else, including the Switch 2 update:

  1. Base NSP or XCI: its content metadata must be title 0100F4C009322000, an
     Application, version 0.
  2. Update NSP: its content metadata must be patch 0100F4C009322800 for that
     title, title version 262144; each content's SHA-256 must match the
     metadata; control.nacp must say display version 1.1.3.
  3. The update's exefs (main, rtld, sdk, subsdk0, main.npdm) must match the
     locked 1.1.3 SHA-256 hashes, and main's build ID must match.

  4. With --romfs: the merged base + 1.1.3 romfs is read through the update's
     hash tree (nstool checks every block), so the base game's data is proven
     by the verified update even if a dumper changed the base program NCA's
     header (which breaks its whole-file hash). It must have 3413 files.

Output goes to build/dump/ (git-ignored): exefs/ and verified.json. With
--romfs it also builds the merged 1.1.3 romfs (base + update) in build/dump/romfs/.

Decryption is done by nstool (jakcron/nstool, MIT), which the user supplies.
Keys stay on the user's PC: this script never prints, logs or copies them.

Usage:
  python tools/verify_dump.py --base <base.nsp|xci> --update <update.nsp>
      [--keys <prod.keys>] [--nstool <nstool.exe>] [--out build/dump] [--romfs]

Keys default to $KOPPILE_KEYS, then %USERPROFILE%\\.switch\\prod.keys.
nstool defaults to $KOPPILE_NSTOOL, then nstool on PATH.
Exit code: 0 verified, 1 rejected or failed, 2 bad arguments / missing tools.
"""

from __future__ import annotations

import argparse
import errno
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent

# --- The one version Koppile targets: update 1.1.3 ----------------------------
TITLE_ID = 0x0100F4C009322000
PATCH_ID = 0x0100F4C009322800
BASE_VERSION = 0
PATCH_VERSION = 262144          # title version of the 1.1.3 update (v4)
DISPLAY_VERSION = "1.1.3"
MAIN_BUILD_ID = "d467f5ad367bbee88c51f8c468143cf23486a44b"
EXEFS_SHA256 = {
    "main":      "4a64f1cad8ddfa8892f4e904041ccbdc48a163a9225eb8b22df7810b9ea208ea",
    "main.npdm": "d2f7d0a916562c21cc08aecfedcffea45bc9eae7d71f747b61cd65772b2c6445",
    "rtld":      "65d1b519008193abbdc8ce26c9196af647770c38aa23f7cebe76451cc1e942a2",
    "sdk":       "74795d743e18b0f4bff4fa1c4231e832d4e3662c9d030c5ef06383aeeb4dd437",
    "subsdk0":   "9905a0a3dd55d9b8a3943e89343cf32736ec49711b80b42daee9cb5603a9e422",
}

ROMFS_FILES = 3413              # files in the merged base + 1.1.3 romfs

META_TYPE_APPLICATION = 0x80
META_TYPE_PATCH = 0x81
CONTENT_PROGRAM = 1
CONTENT_CONTROL = 3

CHUNK = 8 * 1024 * 1024


class Rejected(Exception):
    """The dump is not the base game + update 1.1.3 (or is damaged)."""


def step(msg: str) -> None:
    print(f"- {msg}", flush=True)


# --- NSP (PFS0) and XCI (HFS0) reading: plain containers, nothing encrypted ----

def table(f, at: int, magic: bytes, entry: int, what: str) -> dict[str, tuple[int, int]]:
    """{name: (absolute offset, size)} of a PFS0 or HFS0 file table at `at`."""
    f.seek(at)
    head = f.read(16)
    if len(head) < 16 or head[:4] != magic:
        raise Rejected(f"{what} is damaged (its file table is missing).")
    count, strsize = struct.unpack_from("<II", head, 4)
    if count > 1000 or strsize > 1 << 20:
        raise Rejected(f"{what} has a damaged header.")
    raw = f.read(entry * count)
    names = f.read(strsize)
    if len(raw) < entry * count or len(names) < strsize:
        raise Rejected(f"{what} is cut short (truncated dump).")
    data = at + 16 + entry * count + strsize
    out = {}
    for i in range(count):
        off, size, name_off = struct.unpack_from("<QQI", raw, entry * i)
        end = names.find(b"\0", name_off)
        if end < 0:
            raise Rejected(f"{what} has a damaged header.")
        out[names[name_off:end].decode("utf-8", "replace")] = (data + off, size)
    return out


def container_entries(path: Path) -> dict[str, tuple[int, int]]:
    """{name: (absolute offset, size)} of the contents of an NSP, or of an XCI's secure partition."""
    size = path.stat().st_size
    with open(path, "rb") as f:
        if f.read(4) == b"PFS0":
            out = table(f, 0, b"PFS0", 24, path.name)
        else:
            for start in (0, 0x1000):           # some XCIs start with the 4 KB key area
                f.seek(start + 0x100)
                if f.read(4) == b"HEAD":
                    break
            else:
                raise Rejected(f"{path.name} is not an NSP or XCI file.")
            f.seek(start + 0x130)
            root = start + struct.unpack("<Q", f.read(8))[0]
            parts = table(f, root, b"HFS0", 0x40, path.name)
            if "secure" not in parts:
                raise Rejected(f"{path.name} has no secure partition, so the game itself isn't in it.")
            out = table(f, parts["secure"][0], b"HFS0", 0x40, path.name)
    for name, (off, n) in out.items():
        if off + n > size:
            raise Rejected(f"{path.name} is cut short (truncated dump).")
    return out


def pfs0_copy(nsp: Path, name: str, dest: Path, want_sha256: str | None = None,
              strict: bool = True) -> tuple[Path, bool]:
    """Copy one file out of an NSP or XCI. With want_sha256, returns whether it matched;
    a mismatch raises unless strict is False."""
    off, size = container_entries(nsp)[name]
    dest.parent.mkdir(parents=True, exist_ok=True)
    h = hashlib.sha256()
    with open(nsp, "rb") as src, open(dest, "wb") as dst:
        src.seek(off)
        left = size
        while left:
            buf = src.read(min(CHUNK, left))
            if not buf:
                raise Rejected(f"{nsp.name} is cut short (truncated dump).")
            h.update(buf)
            dst.write(buf)
            left -= len(buf)
    matched = not want_sha256 or h.hexdigest() == want_sha256.lower()
    if not matched and strict:
        raise Rejected(f"{name} in {nsp.name} is damaged (hash mismatch). Dump the game again.")
    return dest, matched


# --- nstool -------------------------------------------------------------------

class Nstool:
    def __init__(self, exe: Path, keys: Path):
        self.exe, self.keys = exe, keys

    def extract(self, nca: Path, part: str, out: Path, tik: Path | None = None,
                basenca: Path | None = None) -> None:
        if out.exists():
            shutil.rmtree(out)
        cmd = [str(self.exe), "-k", str(self.keys)]
        if tik:
            cmd += ["--tik", str(tik)]
        if basenca:
            cmd += ["--basenca", str(basenca)]
        cmd += ["-x", part, str(out), str(nca)]
        p = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
        if p.returncode != 0 or not out.exists():
            # nstool's own messages are about files, not keys; show only error lines.
            # Anything that looks like a key is blanked anyway.
            errs = [re.sub(r"[0-9A-Fa-f]{32,}", "...", l) for l in (p.stdout + p.stderr).splitlines() if "ERROR" in l]
            raise Rejected("Could not decrypt the game with your prod.keys. Check that it's from your own Switch "
                           f"and recent enough.\n  ({nca.name}: " + ("; ".join(errs[-3:]) or "nstool failed") + ")")


# --- Parsers --------------------------------------------------------------------

def parse_cnmt(path: Path) -> dict:
    d = path.read_bytes()
    title_id, version = struct.unpack_from("<QI", d, 0)
    meta_type = d[0x0C]
    ext_size, content_count = struct.unpack_from("<HH", d, 0x0E)
    contents = []
    pos = 0x20 + ext_size
    for _ in range(content_count):
        rec = d[pos:pos + 0x38]
        contents.append({
            "sha256": rec[0:32].hex(),
            "id": rec[32:48].hex(),
            "size": int.from_bytes(rec[48:54], "little"),
            "type": rec[0x36],
        })
        pos += 0x38
    return {"title_id": title_id, "version": version, "type": meta_type, "contents": contents}


def read_metas(tool: Nstool, nsp: Path, work: Path) -> list[dict]:
    """Every content metadata in a dump (a game card can hold its update too)."""
    entries = container_entries(nsp)
    names = [n for n in entries if n.endswith(".cnmt.nca")]
    if not names:
        raise Rejected(f"{nsp.name} holds no content metadata, so it isn't a game or an update.")
    metas = []
    for name in names:
        nca, _ = pfs0_copy(nsp, name, work / name)
        tool.extract(nca, "/0", work / "meta")
        cnmts = list((work / "meta").glob("*.cnmt"))
        if len(cnmts) != 1:
            raise Rejected(f"Could not read the content metadata of {nsp.name}.")
        metas.append(parse_cnmt(cnmts[0]))
    return metas


def read_meta(tool: Nstool, nsp: Path, work: Path, want: int) -> dict:
    """The content metadata of the wanted type, or the first one."""
    metas = read_metas(tool, nsp, work)
    for m in metas:
        if m["type"] == want:
            return m
    return metas[0]


def nacp_display_version(path: Path) -> str:
    d = path.read_bytes()
    return d[0x3060:0x3070].split(b"\0", 1)[0].decode("ascii", "replace")


def nso_build_id(path: Path) -> str:
    with open(path, "rb") as f:
        head = f.read(0x60)
    if head[:4] != b"NSO0":
        raise Rejected("exefs main is not an NSO.")
    return head[0x40:0x54].hex()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for buf in iter(lambda: f.read(CHUNK), b""):
            h.update(buf)
    return h.hexdigest()


# --- Checks ---------------------------------------------------------------------

def verify(tool: Nstool, base_nsp: Path, update_nsp: Path, out: Path, romfs: bool) -> dict:
    work = out / "work"

    step(f"Base game: {base_nsp.name}")
    base = read_meta(tool, base_nsp, work / "base", META_TYPE_APPLICATION)
    if base["title_id"] == PATCH_ID or base["type"] == META_TYPE_PATCH:
        raise Rejected("The base-game file is an update. Pick the base game (v0).")
    if base["title_id"] != TITLE_ID:
        raise Rejected(f"The base game is title {base['title_id']:016X}, not Pikmin 3 Deluxe ({TITLE_ID:016X}).")
    if base["type"] != META_TYPE_APPLICATION or base["version"] != BASE_VERSION:
        raise Rejected(f"The base game should be the Application at version 0, found type 0x{base['type']:02X} "
                       f"version {base['version']}.")
    step(f"  title {TITLE_ID:016X}, base version 0: OK")

    step(f"Update: {update_nsp.name}")
    upd = read_meta(tool, update_nsp, work / "update", META_TYPE_PATCH)
    if upd["type"] == META_TYPE_APPLICATION and upd["title_id"] == TITLE_ID:
        raise Rejected(f"The update is missing: {update_nsp.name} is the base game. Pick the {DISPLAY_VERSION} update.")
    if upd["type"] != META_TYPE_PATCH or upd["title_id"] != PATCH_ID:
        raise Rejected(f"The update file is not a Pikmin 3 Deluxe update (found title {upd['title_id']:016X}, "
                       f"type 0x{upd['type']:02X}). Pick the {DISPLAY_VERSION} update.")
    if upd["version"] != PATCH_VERSION:
        raise Rejected(f"The update is title version {upd['version']}, but Koppile needs update {DISPLAY_VERSION} "
                       f"(title version {PATCH_VERSION}). Other updates, including the Switch 2 update, "
                       f"are not supported.")
    step(f"  patch {PATCH_ID:016X}, title version {PATCH_VERSION}: OK")

    entries = container_entries(update_nsp)
    tiks = [n for n in entries if n.endswith(".tik")]
    tik = pfs0_copy(update_nsp, tiks[0], work / "update" / "ticket.tik")[0] if tiks else None

    by_type = {c["type"]: c for c in upd["contents"]}
    for kind in (CONTENT_PROGRAM, CONTENT_CONTROL):
        if kind not in by_type:
            raise Rejected("The update is missing its program or control content.")
    ncas = {}
    for kind, label in ((CONTENT_CONTROL, "control"), (CONTENT_PROGRAM, "program")):
        c = by_type[kind]
        name = c["id"] + ".nca"
        if name not in entries:
            raise Rejected(f"The update NSP is missing {name}.")
        ncas[label], _ = pfs0_copy(update_nsp, name, work / "update" / name, want_sha256=c["sha256"])
    step("  update contents match their hashes: OK")

    tool.extract(ncas["control"], "/0", work / "update" / "control", tik=tik)
    shown = nacp_display_version(work / "update" / "control" / "control.nacp")
    if shown != DISPLAY_VERSION:
        raise Rejected(f"The update says version {shown}; Koppile needs {DISPLAY_VERSION}.")
    step(f"  display version {DISPLAY_VERSION}: OK")

    exefs = out / "exefs"
    tool.extract(ncas["program"], "/0", exefs, tik=tik)
    for name, want in EXEFS_SHA256.items():
        f = exefs / name
        if not f.is_file():
            raise Rejected(f"The update's exefs has no {name}.")
        if sha256_file(f) != want:
            raise Rejected(f"exefs {name} does not match update {DISPLAY_VERSION}.")
    extra = sorted(p.name for p in exefs.iterdir() if p.name not in EXEFS_SHA256)
    if extra:
        raise Rejected(f"Unexpected exefs files: {', '.join(extra)}.")
    build_id = nso_build_id(exefs / "main")
    if build_id != MAIN_BUILD_ID:
        raise Rejected(f"main's build ID {build_id} is not the {DISPLAY_VERSION} one.")
    step(f"  exefs matches {DISPLAY_VERSION} (main build ID {MAIN_BUILD_ID[:16]}...): OK")

    result = {
        "title_id": f"{TITLE_ID:016X}",
        "update": DISPLAY_VERSION,
        "update_title_version": PATCH_VERSION,
        "main_build_id": MAIN_BUILD_ID,
        "exefs_sha256": EXEFS_SHA256,
        "romfs": False,
    }

    if romfs:
        progs = [c for c in base["contents"] if c["type"] == CONTENT_PROGRAM]
        if len(progs) != 1:
            raise Rejected("The base game should have exactly one program content.")
        name = progs[0]["id"] + ".nca"
        step(f"Merging romfs (base + {DISPLAY_VERSION}); copying the base program NCA first, this takes a while...")
        base_nca, matched = pfs0_copy(base_nsp, name, work / "base" / name,
                                      want_sha256=progs[0]["sha256"], strict=False)
        if matched:
            step("  base program content matches its hash: OK")
        else:
            # Some dumpers change the base program NCA's header, so the whole-file
            # hash no longer matches. That's fine: the merged romfs is read through
            # the update's hash tree (nstool checks every block and fails on any
            # mismatch), and the update itself was checked against its metadata.
            step("  base program content differs from its listed hash (your dumper likely changed its header);")
            step(f"  its game data is checked block by block against the {DISPLAY_VERSION} update instead")
        try:
            tool.extract(ncas["program"], "/1", out / "romfs", tik=tik, basenca=base_nca)
        except Rejected as e:
            raise Rejected(f"The merged romfs failed its hash check, so the base game's data is damaged. "
                           f"Dump the base game again.\n  ({e})") from None
        finally:
            try:
                base_nca.unlink(missing_ok=True)
            except OSError:
                pass            # someone is looking at it; the work folder goes at the end anyway
        files = sum(1 for p in (out / "romfs").rglob("*") if p.is_file())
        if files != ROMFS_FILES:
            raise Rejected(f"The merged romfs has {files} files; update {DISPLAY_VERSION} has {ROMFS_FILES}.")
        step(f"  romfs extracted and hash-checked: {files} files")
        result["romfs"] = True
        result["romfs_files"] = files
        result["base_program_hash_matched"] = matched

    shutil.rmtree(work, ignore_errors=True)
    (out / "verified.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return result


def find_tool(arg: str | None) -> Path | None:
    for c in (arg, os.environ.get("KOPPILE_NSTOOL"), shutil.which("nstool")):
        if c and Path(c).is_file():
            return Path(c)
    return None


def find_keys(arg: str | None) -> Path | None:
    for c in (arg, os.environ.get("KOPPILE_KEYS"),
              str(Path.home() / ".switch" / "prod.keys")):
        if c and Path(c).is_file():
            return Path(c)
    return None


def main() -> int:
    ap = argparse.ArgumentParser(description="Verify a Pikmin 3 Deluxe base + update 1.1.3 dump for Koppile.")
    ap.add_argument("--base", required=True, help="base game NSP or XCI (v0)")
    ap.add_argument("--update", required=True, help="update 1.1.3 NSP or XCI")
    ap.add_argument("--keys", help="your prod.keys")
    ap.add_argument("--nstool", help="nstool executable")
    ap.add_argument("--out", default=str(REPO / "build" / "dump"), help="output folder (default build/dump)")
    ap.add_argument("--romfs", action="store_true", help="also extract the merged 1.1.3 romfs")
    a = ap.parse_args()

    tool_exe, keys = find_tool(a.nstool), find_keys(a.keys)
    if not tool_exe:
        print("nstool not found. Pass --nstool or set KOPPILE_NSTOOL.", file=sys.stderr)
        return 2
    if not keys:
        print("prod.keys not found. Pass --keys or set KOPPILE_KEYS.", file=sys.stderr)
        return 2
    for p in (a.base, a.update):
        if not Path(p).is_file():
            print(f"Not found: {p}", file=sys.stderr)
            return 2

    out = Path(a.out)
    (out / "verified.json").unlink(missing_ok=True)
    try:
        verify(Nstool(tool_exe, keys), Path(a.base), Path(a.update), out, a.romfs)
    except Rejected as e:
        print(f"\nREJECTED: {e}", file=sys.stderr)
        return 1
    except OSError as e:
        why = "There isn't enough free disk space." if e.errno == errno.ENOSPC else str(e)
        print(f"\nREJECTED: {why}", file=sys.stderr)
        return 1
    finally:
        shutil.rmtree(out / "work", ignore_errors=True)
    print(f"\nVerified: Pikmin 3 Deluxe + update {DISPLAY_VERSION}. Output in {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
