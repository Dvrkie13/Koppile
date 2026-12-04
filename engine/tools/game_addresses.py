# Copyright (c) 2026 Peiikai (LAS Recomp, MIT): tools/game_addresses.py, copied.
# Copyright (c) 2026 Koppile contributors (MIT): paths for engine/, offsets relative to main.
"""Read the game-address tables also included by the C runtime.

engine/runtime/game_addresses/versions.h lists the supported game versions by the main program's build ID; each has
its own patches_<key>.h (used by the patch generator). Values are offsets from main's base (engine/tools/layout.py
decides the base), so a table never depends on where the modules are placed. The headers are the authoritative data.

ADDRESS is empty until a version is selected (select_version / select_build_id). An unknown build ID is an error:
there is no fallback table.
"""
from pathlib import Path
import re
from types import SimpleNamespace


class UnknownGameVersion(Exception):
    pass


def load_table(path):
    values = {}
    for line in Path(path).read_text(encoding='utf-8').splitlines():
        if not line.startswith('GA_ADDR'):
            continue
        match = re.fullmatch(r'GA_ADDR\(([A-Z][A-Z0-9_]*),\s+(0x[0-9a-f]+)\)', line)
        if not match or match[1] in values:
            raise ValueError(f'Invalid or duplicate game-address definition: {line}')
        values[match[1]] = int(match[2], 16)
    if not values:
        raise ValueError('Empty game-address table')
    return values


def load_versions(path):
    """{key: (label, build ID as 40 upper-case hex digits)} from versions.h, in file order."""
    versions = {}
    for line in Path(path).read_text(encoding='utf-8').splitlines():
        if not line.startswith('GA_VERSION'):
            continue
        match = re.fullmatch(r'GA_VERSION\((v\d+_\d+_\d+),\s+"([^"]+)",\s+"([0-9A-F]{40})"\)', line)
        if not match or match[1] in versions:
            raise ValueError(f'Invalid or duplicate game version: {line}')
        versions[match[1]] = (match[2], match[3])
    if not versions:
        raise ValueError('No game versions')
    return versions


TABLE_DIR = Path(__file__).resolve().parent.parent / 'runtime' / 'game_addresses'
VERSIONS = load_versions(TABLE_DIR / 'versions.h')


def table_path(key, kind='patches'):
    return TABLE_DIR / f'{kind}_{key}.h'


def version_for_build_id(build_id):
    """The version key for a main build ID (hex, any case; zero padding after the 20 bytes is ignored)."""
    want = build_id.upper()
    padded = want.ljust(64, '0')
    for key, (label, bid) in VERSIONS.items():
        if padded[:40] == bid and not padded[40:].strip('0'):
            return key
    supported = ', '.join(f'{label} ({bid[:16]})' for label, bid in VERSIONS.values())
    raise UnknownGameVersion(f'These game files are an unsupported version of the game (main build ID '
                             f'{want[:16] or "missing"}). Supported: {supported}.')


ADDRESS = SimpleNamespace()
SELECTED = None


def select_version(key):
    """Fill ADDRESS from patches_<key>.h (in place: modules that imported it see the new values)."""
    global SELECTED
    if key not in VERSIONS:
        raise UnknownGameVersion(f'Unknown game version {key}')
    ADDRESS.__dict__.clear()
    ADDRESS.__dict__.update(load_table(table_path(key)))
    SELECTED = key
    return key


def select_build_id(build_id):
    return select_version(version_for_build_id(build_id))
