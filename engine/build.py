# Copyright (c) 2026 Koppile contributors (MIT).
"""Configure and build the engine into build/engine/ with llvm-mingw clang + Ninja.

    python engine/build.py [--gamecode] [--clean] [--cc <clang.exe>]

--gamecode links the generated game code in build/engine/gen/ (engine/tools/gen.py).
"""
import argparse
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
DEFAULT_CC = r'D:\Tools\llvm-mingw-20261020-ucrt-x86_64\bin\clang.exe'
NINJA_GUESS = os.path.expandvars(r'%LOCALAPPDATA%\Microsoft\WinGet\Packages\Ninja-build.Ninja_Microsoft.Winget.Source_8wekyb3d8bbwe\ninja.exe')


def find_ninja():
    n = shutil.which('ninja')
    if n:
        return n
    if os.path.exists(NINJA_GUESS):
        return NINJA_GUESS
    vs = r'C:\Program Files (x86)\Microsoft Visual Studio'
    for ver in ('18', '2022', '17'):
        for ed in ('BuildTools', 'Community', 'Professional', 'Enterprise'):
            p = os.path.join(vs, ver, ed, r'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe')
            if os.path.exists(p):
                return p
    sys.exit('ninja not found (install it, or put it on PATH)')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cc', default=os.environ.get('KOPPILE_CC', DEFAULT_CC))
    ap.add_argument('--out', default=os.path.join(REPO, 'build', 'engine'))
    ap.add_argument('--gamecode', action='store_true')
    ap.add_argument('--clean', action='store_true')
    ap.add_argument('--jobs', type=int, default=0)
    a = ap.parse_args()
    tmp = os.path.join(REPO, 'build', 'tmp')
    os.makedirs(tmp, exist_ok=True)
    env = dict(os.environ, TMP=tmp, TEMP=tmp)
    env['PATH'] = os.path.dirname(a.cc) + os.pathsep + env.get('PATH', '')
    if a.clean and os.path.isdir(a.out):
        shutil.rmtree(a.out)
    os.makedirs(a.out, exist_ok=True)
    cfg = ['cmake', '-S', HERE, '-B', a.out, '-G', 'Ninja', f'-DCMAKE_MAKE_PROGRAM={find_ninja()}',
           f'-DCMAKE_C_COMPILER={a.cc}', '-DCMAKE_BUILD_TYPE=Release',
           f'-DCMAKE_CXX_COMPILER={a.cc[:-len("clang.exe")]}clang++.exe' if a.cc.endswith('clang.exe') else '',
           f'-DKOPPILE_GAMECODE={"ON" if a.gamecode else "OFF"}']
    subprocess.check_call([c for c in cfg if c], env=env)
    build = ['cmake', '--build', a.out]
    if a.jobs:
        build += ['-j', str(a.jobs)]
    subprocess.check_call(build, env=env)
    print('built:', os.path.join(a.out, 'koppile_engine.exe'))


if __name__ == '__main__':
    main()
