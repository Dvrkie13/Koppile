"""Build SDL3 (zlib license) as a static library for the Koppile runtime.

Clones libsdl-org/SDL at a pinned release into the git-ignored build/deps/SDL and builds libSDL3.a with the
same llvm-mingw clang as the runtime, into build/deps/sdl3-mingw. The runtime build (switchrecomp.py
--build-runtime) picks it up from there, or from SWR_SDL3_DIR / SWR_SDL3_LIB.

Usage: python tools/build_sdl3.py --cc <path to x86_64-w64-mingw32-clang.exe> [--tag release-3.4.20]
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
DEPS = os.path.join(REPO, 'build', 'deps')


def run(cmd, **kw):
    print('>', ' '.join(cmd), flush=True)
    subprocess.check_call(cmd, **kw)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--cc', required=True, help='llvm-mingw x86_64-w64-mingw32-clang.exe')
    ap.add_argument('--tag', default='release-3.4.20', help='SDL git tag (default: %(default)s)')
    ap.add_argument('--jobs', type=int, default=8)
    a = ap.parse_args()

    cc = os.path.abspath(a.cc)
    bindir = os.path.dirname(cc)
    cxx = os.path.join(bindir, os.path.basename(cc).replace('clang', 'clang++'))
    make = os.path.join(bindir, 'mingw32-make.exe')
    for p in (cc, cxx, make):
        if not os.path.isfile(p):
            sys.exit('not found: ' + p)
    src = os.path.join(DEPS, 'SDL')
    # the build folder name must not start with the source folder's name: SDL's source_group() check
    # takes "SDL" as a prefix of "SDL-build" and fails
    out = os.path.join(DEPS, 'sdl3-mingw')
    os.makedirs(DEPS, exist_ok=True)
    tmp = os.path.join(REPO, 'build', 'tmp')
    os.makedirs(tmp, exist_ok=True)
    env = dict(os.environ, TMP=tmp, TEMP=tmp, PATH=bindir + os.pathsep + os.environ.get('PATH', ''))
    if not os.path.isdir(os.path.join(src, '.git')):
        run(['git', 'clone', '--depth', '1', '--branch', a.tag, 'https://github.com/libsdl-org/SDL.git', src], env=env)
    run(['cmake', '-S', src, '-B', out, '-G', 'MinGW Makefiles', '-DCMAKE_MAKE_PROGRAM=' + make,
         '-DCMAKE_C_COMPILER=' + cc, '-DCMAKE_CXX_COMPILER=' + cxx, '-DCMAKE_BUILD_TYPE=Release',
         '-DSDL_STATIC=ON', '-DSDL_SHARED=OFF', '-DSDL_TESTS=OFF', '-DSDL_TEST_LIBRARY=OFF', '-DSDL_EXAMPLES=OFF'], env=env)
    run(['cmake', '--build', out, '-j', str(a.jobs)], env=env)
    lib = os.path.join(out, 'libSDL3.a')
    if not os.path.isfile(lib):
        sys.exit('build finished but %s is missing' % lib)
    print('SDL3 ready:', lib)


if __name__ == '__main__':
    main()
