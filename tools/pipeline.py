"""Koppile's build pipeline: the launcher's "Verify" and "Build" buttons, also usable by hand.

  python tools/pipeline.py status [--work <folder>]
  python tools/pipeline.py verify --base <nsp|xci> --update <nsp|xci> --keys <prod.keys> [--nstool <exe>] [--work <folder>]
  python tools/pipeline.py identify --pick <file> [--pick <file> ...] [--keys <prod.keys>]
  python tools/pipeline.py build  (same arguments) [--work <folder>]

The work folder (default build/, git-ignored) gets dump/ (the verified game files), recomp/ (the game folder with
Koppile.exe) and tmp/. Nothing is written anywhere else, except the runtime's own libraries (git-ignored, no game data).

It downloads one thing, Cisco's OpenH264 DLL, through tools/fetch_openh264.py. Nothing comes from Nintendo. Keys are
only passed to nstool as a file path: they're never read here, printed, logged or copied.

Lines for the launcher start with '@':
  @state <none|dump|stale|ready>     @stage <text>     @progress <0-100>     @error <text>     @note <text>     @done
  @found <base|update|keys> <path>
Everything else is the log. Exit code 0 = fine, 1 = failed (an @error line says why).
"""

import argparse, errno, glob, hashlib, json, os, re, shutil, struct, subprocess, sys, threading, time, traceback

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RECOMP = os.path.join(ROOT, 'recompiler', 'switchrecomp')
RT = os.path.join(RECOMP, 'runtime')
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import verify_dump

NAME = 'Koppile'
GiB = 1 << 30
# How the bar is shared out, from how long each stage takes on a hard drive.
STAGES = [('verify', 'Verifying the dump', 0, 2), ('exefs', 'Extracting main NSO', 2, 4),
          ('romfs', 'Extracting the game data', 4, 45), ('recomp', 'Recompiling ARM32 → C', 45, 58),
          ('code', 'Compiling the game code', 58, 88), ('runtime', 'Compiling C++ runtime', 88, 96),
          ('link', 'Linking & packing assets', 96, 100)]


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


def code_sources():          # what decides the recompiled game code
    return ([p for p in find('recompiler/switchrecomp/*.py') if os.path.basename(p) not in ('tools_sym.py', 'brt.py')]
            + find('recompiler/entries_*.txt') + [os.path.join(RT, n) for n in ('cpu.h', 'cpu_helpers.c', 'a32.h', 'recomp.h')
                                                  if os.path.isfile(os.path.join(RT, n))])


def vulkan_sources():
    r = [os.path.join(RT, 'snxvk', 'build_lib_win.py')]
    for d, _, names in os.walk(os.path.join(RT, 'snxvk', 'src')): r += [os.path.join(d, n) for n in names]
    return r


def runtime_sources():
    r = [p for e in ('c', 'h', 'cpp', 'inc') for p in glob.glob(os.path.join(RT, '*.' + e))]
    for d in ('bcn', 'spvc'):
        for a, _, names in os.walk(os.path.join(RT, d)): r += [os.path.join(a, n) for n in names if n.endswith(('.c', '.h', '.cpp'))]
    return r + vulkan_sources() + [os.path.join(RECOMP, 'switchrecomp.py')]


# A packaged Koppile (tools/make_package.py) brings the runtime already built, so nothing but the game is compiled.
PACKAGE = os.path.join(ROOT, 'package.json')
PREBUILT = os.path.join(RECOMP, 'bin', 'runtime_win64_win32.exe')


def packaged(): return os.path.isfile(PACKAGE)


def runtime_id():
    if packaged(): return 'package ' + verify_dump.sha256_file(PREBUILT)
    return digest(runtime_sources())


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
        self.exe = os.path.join(self.game, NAME + '.exe'); self.dll = os.path.join(self.game, NAME + '_code.dll')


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
    have = os.path.isfile(w.exe) and os.path.isfile(w.dll) and os.path.isfile(os.path.join(w.data, 'exefs', 'main'))
    if have and s.get('done') and s.get('dll_size') == os.path.getsize(w.dll) and os.path.isdir(os.path.join(w.data, 'romfs')) \
            and romfs_ok(w):
        fresh = s.get('code') == digest(code_sources()) and s.get('runtime') == runtime_id()
        return 'ready' if fresh else 'stale'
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


# ---------------------------------------------------------------- which file is which

DUMPS = ('.nsp', '.xci')
TITLE, PATCH = '%016x' % verify_dump.TITLE_ID, '%016x' % verify_dump.PATCH_ID


def is_keys(p):
    """prod.keys by its name. The file is never opened here."""
    n = os.path.basename(p).lower()
    return n == 'prod.keys' or (n.endswith('.keys') and 'title' not in n and 'dev' not in n)


def siblings(files):
    """Dumps and keys lying next to what was picked (or in a folder there), so picking one file is usually enough."""
    r, seen = [], set()
    for d in dict.fromkeys(os.path.dirname(f) for f in files):
        try:
            with os.scandir(d) as it: items = list(it)
            for e in [e for e in items if e.is_dir()][:40]:
                try:
                    with os.scandir(e.path) as sub: items += list(sub)
                except OSError: pass
        except OSError: continue
        for e in items:
            n = e.name.lower()
            if (n.endswith(DUMPS) or n == 'prod.keys') and e.path not in seen and len(r) < 60 and e.is_file(): seen.add(e.path); r.append(e.path)
    return r


def do_identify(a, w):
    """@found lines for the base game, the update and prod.keys. Picked files win over ones found next to them."""
    os.makedirs(w.tmp, exist_ok=True)
    picked = [os.path.abspath(p) for p in a.pick or [] if os.path.isfile(p)]
    near = [p for p in siblings(picked) if os.path.normcase(p) not in {os.path.normcase(x) for x in picked}]
    keys = next((p for p in picked + [a.keys or ''] + near + [os.path.join(os.path.expanduser('~'), '.switch', 'prod.keys')]
                 if p and is_keys(p) and os.path.isfile(p)), None)
    if keys: out('@found keys ' + keys)
    nst = find_nstool(a.nstool)
    if not nst: raise Fail('nstool was not found. ' + ('Run KoppileSetup.exe again.' if packaged() else 'Put nstool.exe in the toolchain folder or set KOPPILE_NSTOOL.'))
    if not keys: return                                  # without keys nothing can be told apart
    tool = verify_dump.Nstool(verify_dump.Path(nst), verify_dump.Path(keys))
    work = verify_dump.Path(w.tmp) / 'identify'
    base = update = None; other = None; first_error = None
    for p in picked + near:
        if not p.lower().endswith(DUMPS): continue
        low = os.path.basename(p).lower()
        # another game lying around: skip it when its name says so
        if p not in picked and re.search(r'\b01[0-9a-f]{14}\b', low) and TITLE not in low and PATCH not in low: continue
        try:
            metas = verify_dump.read_metas(tool, verify_dump.Path(p), work)
        except (verify_dump.Rejected, OSError, ValueError, struct.error) as e:
            if p in picked: first_error = first_error or str(e)
            continue
        finally:
            shutil.rmtree(work, ignore_errors=True)
        for m in metas:
            if m['title_id'] == verify_dump.TITLE_ID and m['type'] == verify_dump.META_TYPE_APPLICATION: base = base or p
            elif m['title_id'] == verify_dump.PATCH_ID and m['version'] == verify_dump.PATCH_VERSION: update = update or p
            elif m['title_id'] == verify_dump.PATCH_ID or p in picked: other = other or (p, m)
        if base and update: break
    if base: out('@found base ' + base)
    if update: out('@found update ' + update); return
    if other and other[1]['title_id'] == verify_dump.PATCH_ID:
        raise Fail('That update is not 1.1.3 (its version number is %d, 1.1.3 is %d). Koppile needs exactly update 1.1.3; the Switch 2 '
                   'update does not work.' % (other[1]['version'], verify_dump.PATCH_VERSION))
    if not base:
        if first_error: raise Fail(first_error.split('\n')[0])
        if other: raise Fail('%s is not Pikmin 3 Deluxe (title %016X).' % (os.path.basename(other[0]), other[1]['title_id']))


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


def do_code(w, cc, bar, code_id):
    sys.path.insert(0, RECOMP)
    build = os.path.join(w.game, NAME + '_build')
    bar.stage('recomp')
    need_space(w.dir, 4, 'Compiling the game')
    marks = [('Analyzing', 0.05), ('functions', 0.3), ('Translating', 0.4), ('C code:', 1.0)]
    files0 = time.time() - 2
    def line(l):
        for k, f in marks:
            if k in l: bar.part(f)
    def poll():
        n = sum(1 for p in glob.glob(os.path.join(build, 'code_*.c')) if os.path.getmtime(p) >= files0)
        if n: bar.part(0.4 + 0.6 * min(1, n / 210))
    code, lines = run([sys.executable, os.path.join(RECOMP, 'switchrecomp.py'), w.data, '-o', NAME, '--outdir', w.game, '--no-build'],
                      w, on_line=line, poll=poll)
    if code: raise Fail('Recompiling failed: ' + why(lines, 'see the log'))
    bar.stage('code')
    def cline(l):
        m = re.search(r'compiled (\d+)/(\d+)', l)
        if m: bar.part(int(m.group(1)) / max(1, int(m.group(2))) * 0.97)
    code, lines = run([sys.executable, os.path.abspath(__file__), '_cc', build, cc, w.dll], w, on_line=cline)
    if code: raise Fail('Compiling the game code failed: ' + why(lines, 'see the log'))


def cc_step(build, cc, dll):
    """(internal) compile the generated C and link the game module."""
    sys.path.insert(0, RECOMP)
    import switchrecomp as sr
    files = [os.path.join(build, 'module.c')] + sorted(glob.glob(os.path.join(build, 'code_*.c')))
    # leave a little of the PC free; big files need about 1 GB each while they compile
    jobs = max(1, min(8, (os.cpu_count() or 4) - 1))
    out('compiling %d files with %s, %d at a time' % (len(files), os.path.basename(cc), jobs))
    objs = sr.compile_all(files, cc, '2', build, True, jobs, out, ['-ffp-contract=off'])
    sr.link_module(objs, cc, dll + '.new', True, out)
    os.replace(dll + '.new', dll)
    out('linked %s (%.1f MB)' % (os.path.basename(dll), os.path.getsize(dll) / 1e6))


def do_runtime(w, cc, bar, rid):
    if packaged():
        if not os.path.isfile(PREBUILT) or verify_dump.sha256_file(PREBUILT) != read_json(PACKAGE).get('runtime'):
            raise Fail("Koppile's own files are damaged. Run KoppileSetup.exe again.")
        out("the runtime came with Koppile"); return PREBUILT
    bar.stage('runtime')
    made = os.path.join(RECOMP, 'bin', 'runtime_win64_win32.exe'); stamp = made + '.json'
    cid = digest([], os.path.basename(os.path.dirname(os.path.dirname(cc))))
    if os.path.isfile(made) and read_json(stamp) == {'runtime': rid, 'cc': cid, 'size': os.path.getsize(made)}:
        out('the runtime is up to date'); return made
    sdl = os.path.join(ROOT, 'build', 'deps', 'sdl3-mingw', 'libSDL3.a')
    if not os.path.isfile(sdl) and not os.environ.get('SWR_SDL3_LIB'):
        raise Fail('SDL3 is not built yet, so controllers would not work. Run tools/build_sdl3.py once (it is in tools/README.md).')
    lib = os.path.join(RT, 'snxvk', 'libsnxvk.a'); libstamp = os.path.join(RT, 'snxvk', 'obj_win', 'lib.json'); vid = digest(vulkan_sources())
    if not os.path.isfile(lib) or read_json(libstamp).get('src') != vid:
        if not os.path.isdir(os.path.join(RT, 'snxvk', 'deps')):
            raise Fail("The Vulkan renderer's libraries are missing. Follow the Vulkan part of recompiler/README.md once.")
        out('building the Vulkan renderer')
        code, lines = run([sys.executable, os.path.join(RT, 'snxvk', 'build_lib_win.py'), '--cc', cc], w)
        if code: raise Fail('Building the Vulkan renderer failed: ' + why(lines, 'see the log'))
        write_json(libstamp, {'src': vid})
    bar.part(0.5)
    code, lines = run([sys.executable, os.path.join(RECOMP, 'switchrecomp.py'), '--build-runtime', '--target', 'win64',
                       '--backend', 'win32', '--cc', cc], w)
    if code: raise Fail('Compiling the runtime failed: ' + why(lines, 'see the log'))
    write_json(stamp, {'runtime': rid, 'cc': cid, 'size': os.path.getsize(made)})
    return made


# Vulkan from the start: the OpenGL renderer crashes in AMD's driver with this game (recompiler/README.md)
INI = """; Koppile settings. The game rewrites this file with every option explained the first time it starts.
[Display]
language=1
[Graphics]
renderer=vulkan_native
"""


def do_pack(a, w, runtime, bar):
    bar.stage('link')
    shutil.copyfile(runtime, w.exe + '.new'); os.replace(w.exe + '.new', w.exe); bar.part(0.3)
    os.makedirs(os.path.join(w.game, 'patches'), exist_ok=True)
    for p in find('patches/*.txt'): shutil.copyfile(p, os.path.join(w.game, 'patches', os.path.basename(p)))
    for d in (os.path.join(w.data, 'save', 'user'), os.path.join(w.game, 'mods')): os.makedirs(d, exist_ok=True)
    bar.part(0.5)
    # Cisco's own OpenH264 DLL: optional, so no internet connection only means no movies
    code, lines = run([sys.executable, os.path.join(ROOT, 'tools', 'fetch_openh264.py'), '--dest', w.game], w)
    if code: out('@note The movie decoder (Cisco OpenH264) could not be downloaded. Movies stay black until the next build.')
    bar.part(0.95)


def do_build(a, w):
    bar = Bar()
    os.makedirs(w.tmp, exist_ok=True); os.makedirs(os.path.join(w.data, 'exefs'), exist_ok=True)
    for p in (w.exe, w.dll):
        if locked(p): raise Fail('The game is running. Close it and build again.')
    cc = find_cc()
    code_id, rid = digest(code_sources()), runtime_id()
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
    ccid = os.path.basename(os.path.dirname(os.path.dirname(cc)))
    if old.get('code') == code_id and old.get('cc') == ccid and os.path.isfile(w.dll) and old.get('dll_size') == os.path.getsize(w.dll):
        out('the game code is up to date')
    else:
        do_code(w, cc, bar, code_id)
    runtime = do_runtime(w, cc, bar, rid)
    do_pack(a, w, runtime, bar)
    write_json(w.stamp, {'done': True, 'code': code_id, 'runtime': rid, 'cc': ccid, 'dll_size': os.path.getsize(w.dll),
                         'update': verify_dump.DISPLAY_VERSION, 'main_build_id': verify_dump.MAIN_BUILD_ID,
                         'built': time.strftime('%Y-%m-%d %H:%M:%S')})
    bar.part(1); out('@progress 100'); out('@stage Build complete')


def main():
    if len(sys.argv) == 5 and sys.argv[1] == '_cc': cc_step(*sys.argv[2:]); return 0
    try: sys.stdout.reconfigure(encoding='utf-8')
    except AttributeError: pass
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('what', choices=['status', 'identify', 'verify', 'build'])
    for n in ('base', 'update', 'keys', 'nstool', 'work'): ap.add_argument('--' + n)
    ap.add_argument('--pick', action='append')
    a = ap.parse_args(); w = Work(a)
    try:
        if a.what == 'status': out('@state ' + state(w)); return 0
        if a.what == 'identify': do_identify(a, w); out('@done'); return 0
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
