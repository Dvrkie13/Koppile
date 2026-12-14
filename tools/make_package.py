"""Make the packaged Koppile: everything a player needs except their own dump and prod.keys.

  python tools/make_package.py [--llvm <llvm-mingw folder>] [--nstool <nstool.exe>] [--out <folder>] [--no-setup]

Makes build/package/Koppile/ (the folder) and build/package/KoppileSetup.exe (one file that installs it). It holds the
launcher, the recompiler, the runtime already built, a trimmed llvm-mingw, the small Python that comes with it, nstool,
all licenses and Koppile's own source. Never game data, keys or OpenH264 (Cisco's DLL is fetched on the player's PC).

Needs the same things as building the launcher and the runtime, plus a committed work tree (the source in the package is
the commit's).
"""
import argparse, ctypes, glob, hashlib, json, os, re, shutil, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import build_launcher, pipeline

REC = 'recompiler/switchrecomp'
OUR = ['launcher/launcher.html', 'tools/pipeline.py', 'tools/verify_dump.py', 'tools/fetch_openh264.py', 'tools/bunzip2.py', 'README.md', 'LICENSE',
       REC + '/LICENSE.txt', REC + '/NOTICE.txt', REC + '/README.txt', REC + '/runtime/cpu.h', REC + '/runtime/cpu_helpers.c', REC + '/runtime/a32.h']
OUR_GLOBS = ['launcher/fonts/*.woff2', 'patches/*.txt', 'recompiler/entries_*.txt', REC + '/*.py', 'art/fonts/*.txt', 'engine/tools/*.py', 'engine/runtime/game_addresses/*.h']
BIN = ['x86_64-w64-mingw32-clang.exe', 'clang.exe', 'clang-[0-9]*.exe', 'libLLVM-*.dll', 'libclang-cpp.dll', 'libc++.dll', 'libunwind.dll',
       'libwinpthread-1.dll', 'ld.lld.exe', 'mingw32-common.cfg', 'x86_64-*.cfg']
# what linking the game's DLL can ask for
LIBS = ['crt*.o', 'dllcrt*.o', 'libmingw32.a', 'libmingwex.a', 'libmsvcrt.a', 'libmsvcrt-os.a', 'libucrt*.a', 'libmoldname.a', 'libkernel32.a',
        'libuser32.a', 'libadvapi32.a', 'libshell32.a', 'libunwind*.a', 'libwinpthread*.a', 'libpthread*.a', 'libm.a', 'libgcc*.a', 'libapi-ms-win-crt-*.a']
PYSKIP = re.compile(r'(^|/)(test|tests|idlelib|tkinter|turtledemo|ensurepip|lib2to3|pydoc_data|__pycache__|site-packages|config-[^/]*|unittest|sqlite3|curses|dbm|venv)(/|$)')
# nothing from a game, no keys, no OpenH264
BANNED = re.compile(r'\.(nsp|nsz|xci|xcz|nca|nso|nro|npdm|tik|cnmt|nacp|keys|sav|szs|bfres|bntx|sarc|bfstm|bars|msbt|ppm)$|(^|/)(main|rtld|sdk|subsdk\d)$|(^|/)(romfs|exefs|save)(/|$)|openh264', re.I)


class Pack:
    def __init__(self, out): self.out, self.n = out, 0
    def add(self, src, dst):
        d = os.path.join(self.out, *dst.split('/')); os.makedirs(os.path.dirname(d), exist_ok=True); shutil.copyfile(src, d); self.n += 1
    def text(self, dst, s):
        d = os.path.join(self.out, *dst.split('/')); os.makedirs(os.path.dirname(d), exist_ok=True)
        with open(d, 'w', encoding='utf-8', newline='\n') as f: f.write(s)
    def tree(self, src, dst, keep=lambda r: True):
        for a, dirs, names in os.walk(src):
            for n in names:
                p = os.path.join(a, n); r = os.path.relpath(p, src).replace('\\', '/')
                if keep(r): self.add(p, dst + '/' + r)


def compress(blocks):
    """LZMS (built into Windows 8 and later), the same the setup unpacks with."""
    cab = ctypes.WinDLL('cabinet', use_last_error=True); cab.CreateCompressor.argtypes = [ctypes.c_uint32, ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
    cab.Compress.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
    cab.CloseCompressor.argtypes = [ctypes.c_void_p]
    def one(b):
        h = ctypes.c_void_p()
        if not cab.CreateCompressor(5, None, ctypes.byref(h)): raise OSError('CreateCompressor %d' % ctypes.get_last_error())
        buf = ctypes.create_string_buffer(len(b) + (1 << 20)); n = ctypes.c_size_t()
        ok = cab.Compress(h, b, len(b), buf, len(buf), ctypes.byref(n)); err = ctypes.get_last_error(); cab.CloseCompressor(h)
        if not ok: raise OSError('Compress %d' % err)
        return buf.raw[:n.value] if n.value < len(b) else b
    with ThreadPoolExecutor(4) as ex: return list(ex.map(one, blocks))


def make_setup(folder, setup):
    files = []
    for a, _, names in os.walk(folder):
        for n in names: p = os.path.join(a, n); files.append((os.path.relpath(p, folder).replace('\\', '/'), p))
    files.sort(key=lambda t: (os.path.splitext(t[0])[1], t[0]))          # like with like compresses better
    head = struct.pack('<I', len(files)); data = bytearray()
    for r, p in files:
        b = open(p, 'rb').read(); e = r.encode('utf-8'); head += struct.pack('<I', len(e)) + e + struct.pack('<Q', len(b)); data += b
    SZ = 48 << 20; blocks = [bytes(data[i:i + SZ]) for i in range(0, len(data), SZ)]
    pkg = bytearray(head) + struct.pack('<I', len(blocks))
    for raw, c in zip(blocks, compress(blocks)): pkg += struct.pack('<II', len(raw), len(c)) + c
    env = build_launcher.vs_env(); out = os.path.join(ROOT, 'build', 'package', 'obj'); os.makedirs(out, exist_ok=True); env['TMP'] = env['TEMP'] = out
    build_launcher.icon(out)
    for cmd in ('rc /nologo launcher.rc', 'cl /nologo /std:c++20 /O2 /MT /EHsc /W3 /utf-8 /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 "%s" launcher.res /Fe:stub.exe /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED '
                'user32.lib ole32.lib shell32.lib advapi32.lib comctl32.lib cabinet.lib bcrypt.lib uuid.lib' % os.path.join(ROOT, 'launcher', 'setup', 'setup.cpp')):
        r = subprocess.run(cmd, cwd=out, env=env, capture_output=True, text=True, errors='replace', shell=True)
        if r.returncode: sys.exit((r.stdout + r.stderr)[-3000:])
    stub = open(os.path.join(out, 'stub.exe'), 'rb').read()
    with open(setup, 'wb') as f: f.write(stub + pkg + b'KOPPKG01' + struct.pack('<QQ', len(stub), len(pkg)) + hashlib.sha256(pkg).digest())
    print('%s: %.0f MB (%d files, %.0f MB installed)' % (setup, os.path.getsize(setup) / 1e6, len(files), len(data) / 1e6))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--llvm'); ap.add_argument('--nstool', default=os.environ.get('KOPPILE_NSTOOL'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'build', 'package')); ap.add_argument('--no-setup', action='store_true')
    a = ap.parse_args()
    git = lambda *x: subprocess.run(['git', '-C', ROOT, *x], capture_output=True, text=True, check=True).stdout.strip()
    if git('status', '--porcelain', '-uno'): sys.exit('Commit first: the package carries the source of the commit it is made from.')
    if not a.nstool or not os.path.isfile(a.nstool): sys.exit('Pass --nstool <nstool.exe>.')
    cc = pipeline.find_cc(); llvm = a.llvm or os.path.dirname(os.path.dirname(cc))
    out = os.path.join(os.path.abspath(a.out), 'Koppile')
    if os.path.isdir(out): shutil.rmtree(out)
    p = Pack(out)
    # ours, only files git knows
    tracked = set(git('ls-files').splitlines())
    for r in OUR + [os.path.relpath(x, ROOT).replace('\\', '/') for g in OUR_GLOBS for x in glob.glob(os.path.join(ROOT, *g.split('/')))]:
        if r not in tracked: sys.exit('not in git: ' + r)
        p.add(os.path.join(ROOT, r), r)
    # the runtime, built by the pipeline (it only builds what changed)
    class Wk: tmp = os.path.join(ROOT, 'build', 'tmp')
    os.makedirs(Wk.tmp, exist_ok=True)
    rt = pipeline.do_runtime(Wk, cc, pipeline.Bar(), pipeline.runtime_id())
    p.add(rt, REC + '/bin/runtime_win64_win32.exe')
    lo = os.path.join(ROOT, 'build', 'package', 'launcher'); build_launcher.build(lo, None)
    p.add(os.path.join(lo, 'KoppileLauncher.exe'), 'KoppileLauncher.exe')
    # the new engine's kit (engine/build.py only builds what changed); the game code is made on the player's PC
    kit = os.path.join(ROOT, 'build', 'engine_kit')
    subprocess.run([sys.executable, os.path.join(ROOT, 'engine', 'build.py'), '--gamecode', '--kit', kit], check=True)   # (its own default compiler: another one reconfigures and rebuilds it all)
    p.tree(kit, 'engine_kit')
    kitlibs = ['libc++.a', 'libc++abi.a'] + ['lib%s.a' % l[2:] for l in json.load(open(os.path.join(kit, 'kit.json')))['libs'] if l.startswith('-l')]
    # the compiler, only what compiling and linking the game needs
    t = 'toolchain/llvm-mingw'
    for g in BIN:
        m = glob.glob(os.path.join(llvm, 'bin', g))
        if not m: sys.exit('llvm-mingw has no bin/' + g)
        for x in m:
            if 'mingw32uwp' not in x: p.add(x, t + '/bin/' + os.path.basename(x))
    p.tree(os.path.join(llvm, 'include'), t + '/include', lambda r: r.endswith('.h') and '/' not in r or r.startswith(('sys/', 'sec_api/', 'psdk_inc/', 'sdks/')))
    cl = glob.glob(os.path.join(llvm, 'lib', 'clang', '*'))[0]; ver = os.path.basename(cl)
    p.tree(os.path.join(cl, 'include'), '%s/lib/clang/%s/include' % (t, ver), lambda r: r.endswith('.h') and not r.startswith(('cuda', 'openmp', 'ppc', 'llvm_offload', 'hlsl', 'riscv', 'arm_', 'altivec', 'opencl')))
    p.add(os.path.join(cl, 'lib', 'windows', 'libclang_rt.builtins-x86_64.a'), '%s/lib/clang/%s/lib/windows/libclang_rt.builtins-x86_64.a' % (t, ver))
    for g in LIBS + kitlibs:
        for x in glob.glob(os.path.join(llvm, 'x86_64-w64-mingw32', 'lib', g)): p.add(x, t + '/x86_64-w64-mingw32/lib/' + os.path.basename(x))
    # the small Python that llvm-mingw carries
    py = os.path.join(llvm, 'python'); pl = os.path.basename(glob.glob(os.path.join(py, 'lib', 'python3.*'))[0])
    for x in ('python.exe', 'libpython%s.dll' % pl[6:], 'libpython3.dll', 'libffi-8.dll'): p.add(os.path.join(py, 'bin', x), 'toolchain/python/bin/' + x)
    p.tree(os.path.join(py, 'lib', pl), 'toolchain/python/lib/' + pl, lambda r: not PYSKIP.search(r) and not r.endswith(('.a', '.pyc')))
    p.add(a.nstool, 'toolchain/nstool.exe')
    # licenses and the source (AGPL-3.0 and GPL-3.0 ask for it)
    p.add(os.path.join(llvm, 'LICENSE.TXT'), 'licenses/llvm-mingw.txt'); p.add(os.path.join(py, 'LICENSE.txt'), 'licenses/python.txt')
    for n in ('LICENSE', 'LICENSE.apache', 'NOTICE'): p.add(os.path.join(ROOT, REC, 'runtime', 'snxvk', n), 'licenses/scarletnx-vulkan-' + n + '.txt')
    for d, n in (('opus', 'LICENSE'), ('oh264', 'LICENSE'), ('vp9', 'LICENSE-libvpx.txt'), ('spvc', 'LICENSE-SPIRV-Cross.txt'), ('bcn', 'LICENSE_texture2ddecoder.txt')):
        p.add(os.path.join(ROOT, REC, 'runtime', d, n), 'licenses/%s-%s.txt' % (d, os.path.splitext(n)[0]))
    for n in ('Fredoka-OFL.txt', 'Nunito-OFL.txt'): p.add(os.path.join(ROOT, 'art', 'fonts', n), 'licenses/' + n)
    for n in ('LICENSE.txt', 'NOTICE.txt'): p.add(os.path.join(ROOT, REC, n), 'licenses/switchrecomp-' + n)
    p.add(os.path.join(ROOT, 'engine', 'third_party', 'imgui', 'LICENSE.txt'), 'licenses/imgui-LICENSE.txt')
    for n in ('OFL-DotGothic16.txt', 'OFL-Silkscreen.txt'): p.add(os.path.join(ROOT, 'engine', 'runtime', 'ui', 'fonts', n), 'licenses/' + n)
    ra = os.path.join(ROOT, 'engine', 'third_party', 'recomp_achievements')     # in the engine kit (librl_achievements.a)
    for src, dst in (('LICENSE', 'recomp-achievements-LICENSE.txt'), ('sdk/third_party/rcheevos/LICENSE', 'rcheevos-LICENSE.txt'),
                     ('sdk/third_party/cjson/LICENSE', 'cjson-LICENSE.txt')):
        p.add(os.path.join(ra, *src.split('/')), 'licenses/' + dst)
    p.add(os.path.join(ROOT, 'LICENSE'), 'licenses/koppile-LICENSE.txt')
    deps = os.path.join(ROOT, REC, 'runtime', 'snxvk', 'deps')
    for d in sorted(os.listdir(deps)):
        for x in glob.glob(os.path.join(deps, d, 'LICENSE*')):
            if os.path.isfile(x): p.add(x, 'licenses/%s-%s.txt' % (d, os.path.splitext(os.path.basename(x))[0]))
    sdl = os.path.join(ROOT, 'build', 'deps', 'SDL', 'LICENSE.txt')
    if os.path.isfile(sdl): p.add(sdl, 'licenses/SDL3.txt')
    p.text('licenses/nstool.txt', NSTOOL)
    os.makedirs(os.path.join(out, 'source'), exist_ok=True)
    subprocess.run(['git', '-C', ROOT, 'archive', '--format=zip', '-o', os.path.join(out, 'source', 'koppile-source.zip'), 'HEAD'], check=True)
    p.text('package.json', json.dumps({'commit': git('rev-parse', 'HEAD'), 'runtime': pipeline.verify_dump.sha256_file(rt)}, indent=2) + '\n')
    # last look: nothing that doesn't belong
    import zipfile
    names = [os.path.relpath(os.path.join(d, n), out).replace('\\', '/') for d, _, f in os.walk(out) for n in f]
    with zipfile.ZipFile(os.path.join(out, 'source', 'koppile-source.zip')) as z: names += ['source.zip/' + n for n in z.namelist()]
    # our own oh264 loader and headers are source code, not Cisco's decoder
    wrong = [n for n in names if BANNED.search(n) and not re.search(r'fetch_openh264\.py$|oh264_koppile\.c$', n) and not n.startswith('toolchain/llvm-mingw/include/')]
    if wrong: sys.exit('These must not be in the package: ' + ', '.join(wrong[:10]))
    print('%s: %d files, %.0f MB' % (out, len(names), sum(os.path.getsize(os.path.join(d, n)) for d, _, f in os.walk(out) for n in f) / 1e6))
    if not a.no_setup: make_setup(out, os.path.join(os.path.abspath(a.out), 'KoppileSetup.exe'))


NSTOOL = '''nstool (https://github.com/jakcron/nstool)

MIT License

Copyright (c) 2019 Jack

Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
'''

if __name__ == '__main__': main()
