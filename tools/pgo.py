"""Koppile: profile-guided optimisation of the runtime and the Vulkan renderer (our code only, never the game's).

  python tools/pgo.py train       a runtime that counts what it runs -> build/pgo/Koppile_train.exe; play with it, the
                                  counts are written every 15 s (with SWR_CTRL set): build/pgo/*.profraw
  python tools/pgo.py merge       build/pgo/koppile.profdata from them
  python tools/pgo.py build       the runtime and the renderer built with it

build/pgo/ is git-ignored. With koppile.profdata there, tools/pipeline.py and make_package.py build with it too.
"""
import glob, os, shutil, subprocess, sys
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); PGO = os.path.join(ROOT, 'build', 'pgo'); DATA = os.path.join(PGO, 'koppile.profdata')
sys.path.insert(0, os.path.join(ROOT, 'tools'))
import pipeline


def flags():
    return '-fprofile-use=%s -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-backend-plugin' % DATA.replace('\\', '/') if os.path.isfile(DATA) else ''


def build(f):
    cc = pipeline.find_cc(); env = dict(os.environ, KOPPILE_PGO_FLAGS=f, TMP=os.path.join(ROOT, 'build', 'tmp'), TEMP=os.path.join(ROOT, 'build', 'tmp'))
    for c in ([os.path.join(pipeline.RT, 'snxvk', 'build_lib_win.py'), '--cc', cc],
              [os.path.join(pipeline.RECOMP, 'switchrecomp.py'), '--build-runtime', '--target', 'win64', '--backend', 'win32', '--cc', cc]):
        r = subprocess.run([sys.executable] + c, env=env, cwd=ROOT, capture_output=True, text=True, errors='replace')
        if r.returncode: sys.exit((r.stdout + r.stderr)[-3000:])


if __name__ == '__main__':
    what = sys.argv[1]; os.makedirs(PGO, exist_ok=True)
    exe = os.path.join(pipeline.RECOMP, 'bin', 'runtime_win64_win32.exe')
    if what == 'train': build('-DKOPPILE_PGO_TRAIN -fprofile-update=atomic -fprofile-generate=' + PGO.replace('\\', '/')); shutil.copyfile(exe, os.path.join(PGO, 'Koppile_train.exe')); print('built', os.path.join(PGO, 'Koppile_train.exe'))
    elif what == 'merge':
        raw = glob.glob(os.path.join(PGO, '*.profraw')); subprocess.run([os.path.join(os.path.dirname(pipeline.find_cc()), 'llvm-profdata.exe'), 'merge', '-o', DATA] + raw, check=True); print(DATA, os.path.getsize(DATA))
    elif what == 'build': build(flags()); print('built', exe, 'with', flags() or 'no profile')
