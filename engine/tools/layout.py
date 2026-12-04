# Copyright (c) 2026 Koppile contributors (MIT).
"""Where the game's modules sit in guest memory.

The modules are placed one after another from LOAD_BASE in the order the Switch loads them (rtld, main, subsdk0, sdk),
each after the previous one's image (which reaches the end of its .bss) and one guard page. This gives the same
addresses as the SwitchRECOMP build (main 0x8005000, sdk 0xa4ce000), so addresses in docs/research.md, docs/HFR_*.md
and the old build's logs and profiles carry over unchanged.

    python -I engine/tools/layout.py [exefs]
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from nso import Nso  # noqa: E402

LOAD_BASE = 0x8000000
ORDER = ('rtld', 'main', 'subsdk0', 'sdk')


GUARD = 0x1000          # an unmapped page between modules


def module_size(n):
    """The module's memory: its image (which already reaches the end of .bss) page aligned."""
    end = max(len(n.image), n.data[0] + n.data[1] + n.bss_size)
    return (end + 0xFFF) & ~0xFFF


def layout(exefs):
    """[(name, base, Nso)] for the modules present in exefs."""
    out = []
    a = LOAD_BASE
    for name in ORDER:
        p = os.path.join(exefs, name)
        if not os.path.exists(p):
            continue
        n = Nso(p)
        out.append((name, a, n))
        a += module_size(n) + GUARD
    return out


if __name__ == '__main__':
    ex = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.dirname(HERE)), 'build', 'dump', 'exefs')
    for name, base, n in layout(ex):
        print(f'{name:8s} {base:#010x} size {module_size(n):#x} text {base + n.text[0]:#x}-{base + n.text[0] + n.text[1]:#x}')
