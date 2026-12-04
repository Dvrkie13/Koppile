# Copyright (c) 2026 Koppile contributors (MIT).
"""Re-run difftest samples of one instruction word in Unicorn and print both sides (debugging aid).

    python -I engine/tests/difftest_repro.py <difftest out dir> <word hex> [max samples]
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(1, os.path.join(os.path.dirname(HERE), 'tools'))
import difftest as dt  # noqa: E402


def records(out):
    """(sample number, C host input record, C host output record) over all chunks (in_<k>.bin, c_<k>.bin)."""
    k = 0
    sid = 0
    while os.path.exists(os.path.join(out, f'in_{k}.bin')):
        ins = open(os.path.join(out, f'in_{k}.bin'), 'rb').read()
        outb = open(os.path.join(out, f'c_{k}.bin'), 'rb').read()
        pos = 0
        for j in range(len(ins) // dt.IN_FMT.size):
            v = dt.IN_FMT.unpack_from(ins, j * dt.IN_FMT.size)
            o = dt.OUT_FMT.unpack_from(outb, pos)
            pos += dt.OUT_FMT.size + 5 * o[-1]
            yield sid, v, o
            sid += 1
        k += 1


def main():
    out, word = sys.argv[1], int(sys.argv[2], 16)
    limit = int(sys.argv[3]) if len(sys.argv) > 3 else 3
    words = []
    src = open(os.path.join(out, 'gen', 'dt_index.c')).read()
    body = src.split('dt_words[] = {')[1].split('}')[0]
    words = [int(x.rstrip('u'), 16) for x in body.split(',')]
    ti = words.index(word)
    n = 0
    for k, v, o in records(out):
        if v[0] != ti:
            continue
        regs, flags, fpscr, d = list(v[2:17]), v[17], v[18], list(v[19:51])
        r = dt.uc_run([(k, word, (regs, flags, fpscr, d), v[1])])[0][1]
        print(f'sample {k}: in r={[hex(x) for x in regs]} flags={flags:08x} fpscr={fpscr:08x} seed={v[1]:08x}')
        if isinstance(r, str):
            print('  unicorn:', r)
        else:
            print('  uc r=', [hex(x) for x in r[0]], 'pc', hex(r[1]), 'cpsr', hex(r[2]), 'mem', r[5][:8])
        print('  c  r=', [hex(x) for x in o[0:15]], 'pc', hex(o[15]), 'flags', hex(o[16]))
        n += 1
        if n >= limit:
            break


if __name__ == '__main__':
    main()
