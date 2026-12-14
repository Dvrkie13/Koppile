# Copyright (c) 2026 Koppile contributors (MIT).
"""Build koppile_engine.exe on the player's PC, as LAS Recomp's gamebuild does: generate the game's C from the
player's own exefs (gen.py), compile it, and link it with the engine kit (the runtime built ahead of time by
`engine/build.py --gamecode --kit <dir>`). Only clang and Python: no CMake or Ninja.

    python engine/tools/gamebuild.py --kit <kit> --exefs <exefs> --out <koppile_engine.exe> [--work <dir>] [--cc <clang.exe>] [--jobs N]

Lines `compiled i/n` report progress. Objects newer than their source are kept (gen.py only rewrites changed files),
so a second build only compiles what changed.
"""
import argparse, glob, json, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))


def run(cmd):
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
    return p.returncode, p.stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--kit', required=True)
    ap.add_argument('--exefs', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--work', help='generated C and objects (default: <out folder>/engine_build)')
    ap.add_argument('--cc', default=os.environ.get('KOPPILE_CC', 'clang'))
    # big files need about 1 GB each while they compile; leave a little of the PC free
    ap.add_argument('--jobs', type=int, default=max(1, min(8, (os.cpu_count() or 4) - 1)))
    a = ap.parse_args()
    kit = json.load(open(os.path.join(a.kit, 'kit.json')))
    work = a.work or os.path.join(os.path.dirname(os.path.abspath(a.out)), 'engine_build')
    gen, objd = os.path.join(work, 'gen'), os.path.join(work, 'obj')
    os.makedirs(objd, exist_ok=True)

    print('generating the game code from', a.exefs, flush=True)
    code, log = run([sys.executable, os.path.join(HERE, 'gen.py'), '--exefs', a.exefs, '--out', gen])
    print(log, end='', flush=True)
    if code:
        sys.exit('gen.py failed (exit %d)' % code)

    srcs = sorted(glob.glob(os.path.join(gen, '*.c')))
    want = {os.path.splitext(os.path.basename(s))[0] + '.o' for s in srcs}
    for o in os.listdir(objd):                                  # (a file gen.py dropped: its object goes too)
        if o.endswith('.o') and o not in want:
            os.remove(os.path.join(objd, o))
    inc = os.path.join(a.kit, 'include')
    done = [0]

    def one(src):
        obj = os.path.join(objd, os.path.splitext(os.path.basename(src))[0] + '.o')
        if not (os.path.isfile(obj) and os.path.getmtime(obj) >= os.path.getmtime(src)):
            code, log = run([a.cc, *kit['cflags'], '-I', inc, '-c', src, '-o', obj + '.tmp'])
            if code:
                return src, log
            os.replace(obj + '.tmp', obj)
        done[0] += 1
        print('compiled %d/%d' % (done[0], len(srcs)), flush=True)
        return None

    print('compiling %d files with %s, %d at a time' % (len(srcs), os.path.basename(a.cc), a.jobs), flush=True)
    with ThreadPoolExecutor(a.jobs) as ex:
        bad = [r for r in ex.map(one, srcs) if r]
    if bad:
        print(bad[0][1])
        sys.exit('compiling %s failed (%d files failed)' % (os.path.basename(bad[0][0]), len(bad)))

    # linked as C++ (the menu, ImGui) with libc++ statically; the driver flag, so the package needs no clang++.exe
    objs = [os.path.join(a.kit, o) for o in kit['objs']] + [os.path.join(objd, n) for n in sorted(want)]
    rsp = os.path.join(work, 'link.rsp')                        # (over Windows' command-line length)
    with open(rsp, 'w') as f:
        for x in objs + [os.path.join(a.kit, l) for l in kit['archives']] + kit['ldflags'] + kit['libs'] + ['-o', a.out + '.new']:
            f.write('"%s"\n' % x.replace('\\', '/'))
    code, log = run([a.cc, '--driver-mode=g++', '@' + rsp])
    if code:
        print(log)
        sys.exit('linking failed')
    os.replace(a.out + '.new', a.out)
    print('linked %s (%.1f MB)' % (a.out, os.path.getsize(a.out) / 1e6), flush=True)


if __name__ == '__main__':
    main()
