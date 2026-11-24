"""Milestone 4 helper: recompile, build, run the game headless and show where it stops. With --add-entries and
several rounds, an address it stops at on two runs in a row is appended to recompiler/entries_1.1.3.txt (one that
changes between runs is a computed jump the analysis must cover instead).

  python recompiler/tests/run_until_stuck.py [--rounds 1] [--seconds 90] [--add-entries] [--cc <clang>]

Everything it builds stays in the git-ignored build/recomp."""
import argparse, os, re, subprocess, sys, time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
SR = os.path.join(ROOT, 'recompiler', 'switchrecomp')
OUT = os.path.join(ROOT, 'build', 'recomp')
DATA = os.path.join(OUT, 'Koppile_data')
ENTRIES = os.path.join(ROOT, 'recompiler', 'entries_1.1.3.txt')
sys.path.insert(0, SR)


def sh(cmd, **kw):
    env = dict(os.environ, TMP=os.path.join(ROOT, 'build', 'tmp'), TEMP=os.path.join(ROOT, 'build', 'tmp'))
    return subprocess.run(cmd, capture_output=True, text=True, errors='replace', env=env, **kw)


def build(cc):
    r = sh([sys.executable, os.path.join(SR, 'switchrecomp.py'), DATA, '-o', 'Koppile', '--outdir', OUT, '--no-build'], cwd=OUT)
    for ln in r.stdout.splitlines():
        if ln.startswith(('Functions', 'C code')): print('   ' + ln, flush=True)
    if r.returncode: print(r.stdout[-2000:], r.stderr[-2000:]); sys.exit(1)
    import glob, switchrecomp as s
    bd = os.path.join(OUT, 'Koppile_build')
    files = [os.path.join(bd, 'module.c')] + sorted(glob.glob(os.path.join(bd, 'code_*.c')))
    os.environ['TMP'] = os.environ['TEMP'] = os.path.join(ROOT, 'build', 'tmp')
    objs = s.compile_all(files, cc, '2', bd, True, 8, lambda m: None, ['-ffp-contract=off'])
    s.link_module(objs, cc, os.path.join(OUT, 'Koppile_code.dll'), True, lambda m: None)


def run(seconds):
    log = os.path.join(OUT, 'Koppile.log')
    if os.path.exists(log): os.remove(log)
    p = subprocess.Popen([os.path.join(OUT, 'Koppile.exe')], cwd=OUT, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try: p.wait(seconds)
    except subprocess.TimeoutExpired: p.kill(); p.wait()
    return open(log, encoding='utf-8', errors='replace').read() if os.path.exists(log) else ''


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--rounds', type=int, default=1)
    ap.add_argument('--add-entries', action='store_true', help='append an address to entries_1.1.3.txt once two runs stop at it')
    ap.add_argument('--seconds', type=int, default=90)
    ap.add_argument('--cc', default=r'D:\Tools\llvm-mingw-20261020-ucrt-x86_64\bin\x86_64-w64-mingw32-clang.exe')
    a = ap.parse_args()
    for rnd in range(1, a.rounds + 1):
        t0 = time.time()
        print('== round %d: building' % rnd, flush=True)
        build(a.cc)
        print('   built in %.1f min, running %d s' % ((time.time() - t0) / 60, a.seconds), flush=True)
        log = run(a.seconds)
        m = re.search(r'Unsupported instruction ffffffff at ([0-9a-f]+)', log)
        if not m:
            print('== stopped for another reason (or still running). end of the log:')
            print('\n'.join(log.splitlines()[-60:]))
            return
        addr = int(m.group(1), 16)
        lr = re.search(r'lr=([0-9a-f]+)', log[m.end():])
        # an address that differs between runs is a computed jump into a routine (an analysis gap), not a function:
        # only --add-entries appends, and only after seeing the same address twice
        prev = getattr(main, 'last', None); main.last = addr
        if not a.add_entries or prev != addr:
            print('== stopped at %08X (called from %s), not an entry of the recompiled code. end of the log:' % (
                addr, lr.group(1) if lr else '?'))
            print('\n'.join(log.splitlines()[-40:]))
            if not a.add_entries: return
            continue
        with open(ENTRIES, 'a', encoding='utf-8') as f:
            f.write('%08X  found by a run (called from %s)\n' % (addr, lr.group(1) if lr else '?'))
        print('   missed entry %08X (same on two runs): added, next round' % addr, flush=True)
    print('== out of rounds')


if __name__ == '__main__':
    main()
