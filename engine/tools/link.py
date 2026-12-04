# Copyright (c) 2026 Koppile contributors (MIT).
"""Place and link the game's modules the way rtld does at startup (for tests that need loaded memory).

The runtime doesn't need this (the game's own rtld relocates every module when it runs); the whole-function test
does, to start functions in the middle of a loaded program. Relocations: R_ARM_RELATIVE (base + word), R_ARM_ABS32
(symbol + word), R_ARM_GLOB_DAT and R_ARM_JUMP_SLOT (symbol). Symbols resolve in load order, like rtld: the first
module that defines a name wins.
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from layout import layout, module_size  # noqa: E402

R_ARM_ABS32, R_ARM_GLOB_DAT, R_ARM_JUMP_SLOT, R_ARM_RELATIVE = 2, 21, 22, 23


def link(exefs):
    """[(name, base, size, bytearray image)], plus a count of unresolved imports by name."""
    mods = layout(exefs)
    defs = {}
    for name, base, n in mods:
        for sname, info, shndx, value, size in n.syms:
            if sname and shndx and sname not in defs:
                defs[sname] = base + value
    out, missing = [], {}
    for name, base, n in mods:
        img = bytearray(n.image)
        img.extend(b'\0' * (module_size(n) - len(img)))
        for off, typ, sym, add in n.relocs:
            if typ == R_ARM_RELATIVE:
                v = base + add
            elif typ in (R_ARM_ABS32, R_ARM_GLOB_DAT, R_ARM_JUMP_SLOT):
                sname, info, shndx, value, size = n.syms[sym]
                if shndx:
                    s = base + value
                elif sname in defs:
                    s = defs[sname]
                else:
                    missing[sname] = missing.get(sname, 0) + 1
                    continue
                v = s + add if typ == R_ARM_ABS32 else s
            else:
                missing[f'<type {typ}>'] = missing.get(f'<type {typ}>', 0) + 1
                continue
            struct.pack_into('<I', img, off, v & 0xFFFFFFFF)
        out.append((name, base, len(img), img))
    return out, missing


if __name__ == '__main__':
    ex = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.dirname(HERE)), 'build', 'dump', 'exefs')
    mods, missing = link(ex)
    for name, base, size, img in mods:
        print(f'{name:8s} {base:#010x} {size:#x}')
    print(f'unresolved: {len(missing)} names, e.g. {sorted(missing)[:8]}')
