# Copyright (c) 2026 Koppile contributors (MIT).
"""Names the samples of KOPPILE_SAMPLE=<file> (engine/runtime/kernel.c): where each guest thread's time goes.

    python engine/tools/samples.py <file> [--exe build/engine/koppile_engine.exe] [--top 25]

Per thread (busiest first): samples by module, then the busiest functions. Generated game functions are named
fn_<guest address>; everything in the exe has its symbol from llvm-nm.
"""
import argparse, bisect, collections, os, subprocess

NM = r'D:\Tools\llvm-mingw-20261020-ucrt-x86_64\bin\llvm-nm.exe'


def symbols(exe):
    out = subprocess.run([os.environ.get('KOPPILE_NM', NM), '--defined-only', '-n', exe], capture_output=True,
                         text=True, check=True).stdout
    addrs, names, base = [], [], None
    for line in out.splitlines():
        f = line.split()
        if len(f) != 3:
            continue
        if f[2] == '__ImageBase':
            base = int(f[0], 16)
        if f[1] in 'tT':
            addrs.append(int(f[0], 16))
            names.append(f[2])
    return addrs, names, base or 0x140000000


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('file')
    ap.add_argument('--exe', default=r'build\engine\koppile_engine.exe')
    ap.add_argument('--top', type=int, default=25)
    ap.add_argument('--threads', type=int, default=4)
    a = ap.parse_args()
    addrs, names, base = symbols(a.exe)
    exe = os.path.basename(a.exe).lower()
    by_thread = collections.defaultdict(collections.Counter)
    by_mod = collections.defaultdict(collections.Counter)
    entry = {}
    for line in open(a.file):
        t, e, mod, off, n = line.split()
        n = int(n)
        entry[t] = e
        by_mod[t][mod] += n
        if mod.lower() == exe:
            i = bisect.bisect_right(addrs, base + int(off, 16)) - 1
            fn = names[i] if i >= 0 else '?'
        else:
            fn = mod
        by_thread[t][fn] += n
    order = sorted(by_thread, key=lambda t: -sum(by_thread[t].values()))
    for t in order[:a.threads]:
        total = sum(by_thread[t].values())
        print(f'thread {t} (entry {entry[t]}): {total} samples')
        print('  modules: ' + ', '.join(f'{m} {100 * n / total:.1f}%' for m, n in by_mod[t].most_common(6)))
        for fn, n in by_thread[t].most_common(a.top):
            print(f'  {100 * n / total:5.1f}%  {fn}')
        print()


if __name__ == '__main__':
    main()
