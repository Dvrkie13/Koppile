# Copyright (c) 2026 Koppile contributors (MIT).
"""Disassemble a few instructions of a module (debugging aid; prints to the console only, never into the repo).

    python -I engine/tools/dis.py <module> <offset hex> [count] [--exefs DIR]
"""
import argparse
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from layout import layout  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('module')
    ap.add_argument('offset', type=lambda s: int(s, 16))
    ap.add_argument('count', type=int, nargs='?', default=16)
    ap.add_argument('--exefs', default=os.path.join(os.path.dirname(os.path.dirname(HERE)), 'build', 'dump', 'exefs'))
    a = ap.parse_args()
    import capstone
    cs = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_ARM)
    for name, base, n in layout(a.exefs):
        if name != a.module:
            continue
        for k in range(a.count):
            off = a.offset + 4 * k
            w = struct.unpack_from('<I', n.image, off)[0]
            d = next(cs.disasm_lite(struct.pack('<I', w), base + off), None)
            print(f'{name}+{off:#08x} {base + off:08x}: {w:08x}  {" ".join(d[2:]) if d else "?"}')


if __name__ == '__main__':
    main()
