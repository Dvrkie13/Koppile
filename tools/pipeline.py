"""Koppile's build pipeline: the launcher's "Verify" and "Build" buttons, also usable by hand.

  python tools/pipeline.py status [--work <folder>]
  python tools/pipeline.py verify --base <nsp|xci> --update <nsp|xci> --keys <prod.keys> [--nstool <exe>] [--work <folder>]
  python tools/pipeline.py build  (same arguments) [--work <folder>]

The work folder (default build/, git-ignored) gets dump/ (the verified game files), recomp/ (the game folder with
koppile_engine.exe) and tmp/. Nothing is written anywhere else.

It downloads nothing, and nothing comes from Nintendo. Keys are only passed to nstool as a file path: they're never
read here, printed, logged or copied.

Lines for the launcher start with '@':
  @state <none|dump|stale|ready>     @stage <text>     @progress <0-100>     @error <text>     @note <text>     @done
Everything else is the log. Exit code 0 = fine, 1 = failed (an @error line says why).
"""

import argparse, errno, glob, hashlib, json, os, re, shutil, subprocess, sys, threading, time, traceback

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import verify_dump

NAME = 'Koppile'
GiB = 1 << 30
# How the bar is shared out, from how long each stage takes on a hard drive.
STAGES = [('verify', 'Verifying the dump', 0, 2), ('romfs', 'Extracting the game data', 2, 55),
          ('exefs', 'Extracting main NSO', 55, 56), ('link', 'Packing assets', 56, 58),
          ('engine', 'Recompiling and compiling the game', 58, 100)]


class Fail(Exception):
    pass


def out(*a):
    print(*a, flush=True)


class Bar:
    def __init__(self): self.lo, self.hi, self.last = 0, 0, -1
    def stage(self, key):
        for k, text, lo, hi in STAGES:
            if k == key: self.lo, self.hi = lo, hi; out('@stage ' + text)
        self.part(0)
    def part(self, f):
        p = int(self.lo + (self.hi - self.lo) * max(0.0, min(1.0, f)))
        if p > self.last: self.last = p; out('@progress %d' % p)


# ---------------------------------------------------------------- what the build was made from

def digest(paths, extra=''):
    h = hashlib.sha256(extra.encode('utf-8'))
    for p in sorted(paths):
        h.update(os.path.relpath(p, ROOT).replace('\\', '/').encode('utf-8'))
        with open(p, 'rb') as f: h.update(f.read().replace(b'\r\n', b'\n'))
    return h.hexdigest()


def find(pattern):
    return glob.glob(os.path.join(ROOT, *pattern.split('/')))


# A packaged Koppile (tools/make_package.py) brings the engine's runtime already built (the kit), so only the game is compiled.
PACKAGE = os.path.join(ROOT, 'package.json')


def packaged(): return os.path.isfile(PACKAGE)


# The engine (engine/): its runtime comes as a kit, the game code is made here by engine/tools/gamebuild.py.
KIT = os.path.join(ROOT, 'engine_kit') if packaged() else os.path.join(ROOT, 'build', 'engine_kit')


def engine_id():
    kit = [os.path.join(KIT, 'kit.json')] + glob.glob(os.path.join(KIT, 'obj', '*'))
    return digest(find('engine/tools/*.py') + kit)


def read_json(p):
    try:
        with open(p, encoding='utf-8') as f: return json.load(f)
    except (OSError, ValueError):
        return {}


def write_json(p, d):
    with open(p + '.tmp', 'w', encoding='utf-8') as f: json.dump(d, f, indent=2)
    os.replace(p + '.tmp', p)


class Work:
    def __init__(self, a):
        self.dir = os.path.abspath(a.work or os.path.join(ROOT, 'build'))
        self.dump = os.path.join(self.dir, 'dump'); self.game = os.path.join(self.dir, 'recomp')
        self.tmp = os.path.join(self.dir, 'tmp'); self.stamp = os.path.join(self.game, 'build.json')
        self.romstamp = os.path.join(self.dump, 'romfs.json'); self.data = os.path.join(self.game, NAME + '_data')
        self.exe = os.path.join(self.game, 'koppile_engine.exe')


def tree_size(d):
    n = size = 0; stack = [d]
    while stack:
        try:
            with os.scandir(stack.pop()) as it:
                for e in it:
                    if e.is_dir(): stack.append(e.path)
                    else: n += 1; size += e.stat().st_size
        except OSError: pass
    return n, size


def exefs_ok(d):
    return all(os.path.isfile(os.path.join(d, n)) and verify_dump.sha256_file(os.path.join(d, n)) == h
               for n, h in verify_dump.EXEFS_SHA256.items())


def romfs_ok(w):
    """The merged game data is complete: the number of files 1.1.3 has, and the size it had when it was checked."""
    n, size = tree_size(os.path.join(w.dump, 'romfs'))
    if n != verify_dump.ROMFS_FILES: return False
    if not os.path.isfile(w.romstamp) and read_json(os.path.join(w.dump, 'verified.json')).get('romfs') is True:
        write_json(w.romstamp, {'files': n, 'bytes': size})         # verify_dump.py --romfs checked it, by hand
    return size == read_json(w.romstamp).get('bytes')


def state(w):
    """none: nothing yet; dump: verified, not built; stale: built by another version of Koppile; ready: up to date."""
    s = read_json(w.stamp)
    have = os.path.isfile(w.exe) and os.path.isfile(os.path.join(w.data, 'exefs', 'main'))
    if have and s.get('done') and s.get('exe_size') == os.path.getsize(w.exe) and os.path.isdir(os.path.join(w.data, 'romfs')) \
            and romfs_ok(w):
        return 'ready' if s.get('engine') == engine_id() else 'stale'
    if have and s.get('done') and 'engine' not in s: return 'stale'                        # built before 0.1.0 (the old engine)
    v = read_json(os.path.join(w.dump, 'verified.json'))
    if v.get('main_build_id') == verify_dump.MAIN_BUILD_ID and exefs_ok(os.path.join(w.dump, 'exefs')): return 'dump'
    return 'none'


# ---------------------------------------------------------------- tools

def find_cc():
    n = 'x86_64-w64-mingw32-clang.exe'
    c = [os.environ.get('KOPPILE_CC'), os.path.join(ROOT, 'toolchain', 'llvm-mingw', 'bin', n)]
    if not packaged(): c.append(shutil.which(n))
    if not packaged(): c += sorted(glob.glob(os.path.join(ROOT, 'toolchain', 'llvm-mingw*', 'bin', n)) + glob.glob(r'D:\Tools\llvm-mingw*\bin' + '\\' + n)
                + glob.glob(r'C:\llvm-mingw*\bin' + '\\' + n), reverse=True)
    for p in c:
        if p and os.path.isfile(p): return p
    raise Fail("Koppile's compiler is missing. " + ("Run KoppileSetup.exe again." if packaged() else "Put llvm-mingw in the toolchain folder, or set KOPPILE_CC."))


def find_nstool(arg):
    c = [arg, os.environ.get('KOPPILE_NSTOOL'), os.path.join(ROOT, 'toolchain', 'nstool.exe'), shutil.which('nstool')]
    for p in c:
        if p and os.path.isfile(p): return p
    return None


NOWIN = 0x08000000 if os.name == 'nt' else 0


def run(cmd, w, on_line=None, poll=None, cwd=None):
    """Run a step, log its output, return (exit code, lines)."""
    env = dict(os.environ, PYTHONIOENCODING='utf-8', PYTHONUNBUFFERED='1', TMP=w.tmp, TEMP=w.tmp, TMPDIR=w.tmp)
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, env=env, cwd=cwd or ROOT,
                         text=True, encoding='utf-8', errors='replace', creationflags=NOWIN)
    stop = threading.Event()
    if poll:
        def loop():
            while not stop.wait(1.0):
                try: poll()
                except OSError: pass
        threading.Thread(target=loop, daemon=True).start()
    lines = []
    for l in p.stdout:
        l = l.rstrip(); lines.append(l); out(l)
        if on_line: on_line(l)
    p.wait(); stop.set()
    return p.returncode, lines


def why(lines, fallback):
    for i, l in enumerate(lines):
        if l.startswith('REJECTED: '): return ' '.join([l[10:]] + [x.strip() for x in lines[i + 1:i + 2] if x.startswith('  ') and not x.strip().startswith('(')])
    for l in lines:
        if 'No space left' in l or 'not enough space' in l.lower(): return "There isn't enough free disk space."
    bad = [l for l in lines if re.search(r'error:|undefined symbol|Error: ', l)] or \
          [l for l in lines if re.search(r'\berror\b|Error|failed|Cannot ', l) and not l.rstrip().endswith(':')]
    return (bad[0] if bad else next((l for l in reversed(lines) if l.strip()), fallback))[:300]


# ---------------------------------------------------------------- verify

def verify_cmd(a, dest, romfs):
    for what, p in (('The base game', a.base), ('The update 1.1.3', a.update), ('prod.keys', a.keys)):
        if not p: raise Fail('%s is missing. Pick it with "Select game dump".' % what)
        if not os.path.isfile(p): raise Fail('%s was not found: %s. Pick it with "Select game dump".' % (what, p))
    tool = find_nstool(a.nstool)
    if not tool: raise Fail('nstool was not found. ' + ('Run KoppileSetup.exe again.' if packaged() else 'Put nstool.exe in the toolchain folder or set KOPPILE_NSTOOL.'))
    cmd = [sys.executable, os.path.join(ROOT, 'tools', 'verify_dump.py'), '--base', a.base, '--update', a.update,
           '--keys', a.keys, '--nstool', tool, '--out', dest]
    return cmd + (['--romfs'] if romfs else [])


def dump_id(a):
    r = []
    for p in (a.base, a.update):
        st = os.stat(p); r.append([os.path.basename(p), st.st_size, int(st.st_mtime)])
    return r


def do_verify(a, w):
    os.makedirs(w.tmp, exist_ok=True)
    # checked into its own folder, so a dump that's rejected never touches the one that's already there
    dest = os.path.join(w.tmp, 'verify'); shutil.rmtree(dest, ignore_errors=True)
    code, lines = run(verify_cmd(a, dest, False), w)
    if code:
        shutil.rmtree(dest, ignore_errors=True)
        raise Fail(why(lines, 'The dump could not be verified.'))
    os.makedirs(os.path.join(w.dump, 'exefs'), exist_ok=True)
    for n in verify_dump.EXEFS_SHA256: shutil.copyfile(os.path.join(dest, 'exefs', n), os.path.join(w.dump, 'exefs', n))
    v = read_json(os.path.join(dest, 'verified.json')); v['romfs'] = romfs_ok(w); v['dump'] = dump_id(a)
    write_json(os.path.join(w.dump, 'verified.json'), v)
    shutil.rmtree(dest, ignore_errors=True)


# ---------------------------------------------------------------- build

def need_space(path, gib, what):
    free = shutil.disk_usage(path).free
    if free < gib * GiB: raise Fail('%s needs about %d GB free on %s, and there are %.1f GB.' % (what, gib, os.path.splitdrive(path)[0] or path, free / GiB))


def locked(p):
    if not os.path.exists(p): return False
    try:
        with open(p, 'ab'): return False
    except OSError: return True


def do_romfs(a, w, bar):
    bar.stage('romfs')
    if romfs_ok(w): out('the game data is already extracted and complete'); return
    cmd = verify_cmd(a, w.dump, True)
    need_space(w.dir, 15, 'Extracting the game')
    rom = os.path.join(w.dump, 'romfs'); work = os.path.join(w.dump, 'work', 'base')
    full = os.path.getsize(a.base); goal = 6_950_000_000      # the copy of the base program, then the merged data
    def poll():
        # a folder listing keeps showing the old size of a file that's still being written: ask the file itself
        c = 0
        for q in glob.glob(os.path.join(work, '*.nca')):
            with open(q, 'rb') as f: c += f.seek(0, 2)
        _, n = tree_size(rom)
        bar.part(0.25 * min(1, c / max(1, full)) if n == 0 else 0.25 + 0.75 * min(0.999, n / goal))
    # a half-made romfs from an interrupted build: nstool starts over (verify_dump clears it)
    if os.path.exists(w.romstamp): os.remove(w.romstamp)
    code, lines = run(cmd, w, poll=poll)
    if code: raise Fail(why(lines, 'The game data could not be extracted.'))
    n, size = tree_size(rom)
    write_json(w.romstamp, {'files': n, 'bytes': size})
    v = read_json(os.path.join(w.dump, 'verified.json')); v['dump'] = dump_id(a); write_json(os.path.join(w.dump, 'verified.json'), v)


def link_romfs(w):
    dst = os.path.join(w.data, 'romfs'); src = os.path.join(w.dump, 'romfs')
    if os.path.isdir(dst):
        if os.path.samefile(dst, src): return
        if tree_size(dst)[0] == verify_dump.ROMFS_FILES: return          # a real copy from an older build: fine as it is
        if os.listdir(dst): raise Fail('%s holds something else. Move it away and build again.' % dst)
        os.rmdir(dst)
    elif os.path.lexists(dst): os.rmdir(dst)                               # a link whose target is gone
    try:
        import _winapi
        _winapi.CreateJunction(src, dst); out('romfs linked: %s -> %s' % (dst, src))
    except (ImportError, OSError, AttributeError) as e:                    # not NTFS: copy
        out('could not link the game data (%s), copying it' % e)
        need_space(w.dir, 8, 'Copying the game data'); shutil.copytree(src, dst)


INI = """; Koppile settings. F1 in the game changes them, and so does the launcher's Settings page.
[Display]
language=1
"""


def do_pack(a, w, bar):
    bar.stage('link')
    os.makedirs(os.path.join(w.game, 'patches'), exist_ok=True)
    for p in find('patches/*.txt'): shutil.copyfile(p, os.path.join(w.game, 'patches', os.path.basename(p)))
    for d in (os.path.join(w.data, 'save', 'user'), os.path.join(w.game, 'mods')): os.makedirs(d, exist_ok=True)
    # what the old engine (before 0.1.0) left in the game folder: its exe, game code and generated C (the largest)
    for n in (NAME + '.exe', NAME + '_code.dll', NAME + '.hints', 'openh264-2.4.1-win64.dll'):
        if os.path.isfile(os.path.join(w.game, n)): os.remove(os.path.join(w.game, n))
    shutil.rmtree(os.path.join(w.game, NAME + '_build'), ignore_errors=True)
    bar.part(1)


def do_engine(w, cc, bar):
    """koppile_engine.exe: the game recompiled and linked with the engine's kit."""
    bar.stage('engine')
    if not os.path.isfile(os.path.join(KIT, 'kit.json')):
        raise Fail("The engine's files are missing. " + ('Run KoppileSetup.exe again.' if packaged()
                   else 'Run python engine/build.py --gamecode --kit build/engine_kit once.'))
    exe, stamp, eid = w.exe, os.path.join(w.game, 'engine.json'), engine_id()
    if os.path.isfile(exe) and read_json(stamp) == {'engine': eid, 'size': os.path.getsize(exe)}:
        out('the game is up to date'); return eid
    need_space(w.dir, 2, 'Compiling the game')
    def line(l):
        m = re.search(r'compiled (\d+)/(\d+)', l)
        if m: bar.part(0.3 + 0.7 * int(m.group(1)) / max(1, int(m.group(2))))
    code, lines = run([sys.executable, os.path.join(ROOT, 'engine', 'tools', 'gamebuild.py'), '--kit', KIT, '--exefs', os.path.join(w.data, 'exefs'),
                       '--out', exe, '--work', os.path.join(w.game, 'engine_build'), '--cc', cc], w, on_line=line)
    if code: raise Fail('Compiling the game failed: ' + why(lines, 'see the log'))
    write_json(stamp, {'engine': eid, 'size': os.path.getsize(exe)})
    return eid


def do_build(a, w):
    bar = Bar()
    os.makedirs(w.tmp, exist_ok=True); os.makedirs(os.path.join(w.data, 'exefs'), exist_ok=True)
    if locked(w.exe): raise Fail('The game is running. Close it and build again.')
    cc = find_cc()
    old = read_json(w.stamp)
    bar.stage('verify')
    if not exefs_ok(os.path.join(w.dump, 'exefs')) or not read_json(os.path.join(w.dump, 'verified.json')): do_verify(a, w)
    if os.path.isfile(w.stamp): write_json(w.stamp, dict(old, done=False))
    do_romfs(a, w, bar) if not romfs_ok(w) else bar.stage('romfs')
    bar.part(1)
    bar.stage('exefs')
    for n in verify_dump.EXEFS_SHA256:
        s, d = os.path.join(w.dump, 'exefs', n), os.path.join(w.data, 'exefs', n)
        if not os.path.isfile(d) or verify_dump.sha256_file(d) != verify_dump.EXEFS_SHA256[n]: shutil.copyfile(s, d)
    if not exefs_ok(os.path.join(w.data, 'exefs')): raise Fail('The extracted game code does not match update 1.1.3.')
    link_romfs(w)
    ini = os.path.join(w.game, NAME + '.ini')
    if not os.path.isfile(ini):
        with open(ini, 'w', encoding='utf-8') as f: f.write(INI)
    do_pack(a, w, bar)
    eid = do_engine(w, cc, bar)
    write_json(w.stamp, {'done': True, 'engine': eid, 'exe_size': os.path.getsize(w.exe),
                         'update': verify_dump.DISPLAY_VERSION, 'main_build_id': verify_dump.MAIN_BUILD_ID,
                         'built': time.strftime('%Y-%m-%d %H:%M:%S')})
    bar.part(1); out('@progress 100'); out('@stage Build complete')


def main():
    try: sys.stdout.reconfigure(encoding='utf-8')
    except AttributeError: pass
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('what', choices=['status', 'verify', 'build'])
    for n in ('base', 'update', 'keys', 'nstool', 'work'): ap.add_argument('--' + n)
    a = ap.parse_args(); w = Work(a)
    try:
        if a.what == 'status': out('@state ' + state(w)); return 0
        if a.what == 'verify': do_verify(a, w)
        else: do_build(a, w)
        out('@state ' + state(w)); out('@done'); return 0
    except Fail as e:
        out('@error ' + ' '.join(str(e).split())); return 1
    except OSError as e:
        traceback.print_exc(file=sys.stdout)
        out('@error ' + ("There isn't enough free disk space." if e.errno == errno.ENOSPC else '%s%s' % (e.strerror or e, ': ' + str(e.filename) if e.filename else ''))); return 1
    except Exception as e:
        traceback.print_exc(file=sys.stdout)
        out('@error %s: %s' % (type(e).__name__, ' '.join(str(e).split()))); return 1


if __name__ == '__main__':
    sys.exit(main())
