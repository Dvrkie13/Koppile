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
    ap.add_argument('--tests', action='store_true', help="also build Recomp Achievements' own tests")
    ap.add_argument('--kit', help='also write the engine kit for engine/tools/gamebuild.py here (needs --gamecode)')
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
           f'-DKOPPILE_GAMECODE={"ON" if a.gamecode else "OFF"}', f'-DRL_ACH_TESTS={"ON" if a.tests else "OFF"}']
    subprocess.check_call([c for c in cfg if c], env=env)
    build = ['cmake', '--build', a.out]
    if a.jobs:
        build += ['-j', str(a.jobs)]
    subprocess.check_call(build, env=env)
    print('built:', os.path.join(a.out, 'koppile_engine.exe'))
    if a.kit:
        make_kit(a.out, a.kit)


def make_kit(out, kit):
    """The engine without game code, for engine/tools/gamebuild.py on the player's PC: the runtime's objects and
    archives, its headers (the generated C includes them) and kit.json (compile flags, link line), all taken from
    CMake's own build.ninja so the two builds can't drift apart."""
    import json, re
    with open(os.path.join(out, 'build.ninja'), encoding='utf-8') as f:
        nin = f.read()
    m = re.search(r'^build koppile_engine\.exe: \S+ (.*?) \|.*?\n((?:  .*\n)+)', nin, re.M)
    if not m:
        sys.exit('kit: no koppile_engine.exe link step in build.ninja (build without --gamecode first?)')
    var = dict(re.findall(r'^  (\w+) = (.*)$', m.group(2), re.M))
    g = re.search(r'^build CMakeFiles/koppile_game\.dir/\S+: \S+ .*\n((?:  .*\n)+)', nin, re.M)
    if not g:
        sys.exit('kit: no game code compile step in build.ninja: run it with --gamecode')
    flags = dict(re.findall(r'^  (\w+) = (.*)$', g.group(1), re.M))['FLAGS'].split()
    if os.path.isdir(kit):
        shutil.rmtree(kit)
    os.makedirs(os.path.join(kit, 'obj'))
    objs, archives = [], []
    for o in m.group(1).split():
        if '/koppile_game.dir/' in o:
            continue                                            # (the game's code: made on the player's PC)
        name = o.replace('CMakeFiles/', '').replace('/', '_')
        shutil.copyfile(os.path.join(out, o), os.path.join(kit, 'obj', name))
        objs.append('obj/' + name)
    libs = []
    for l in var['LINK_LIBRARIES'].split():
        if l.endswith('.a'):                                    # libkoppile_rt.a, SDL3
            shutil.copyfile(l if os.path.isabs(l) else os.path.join(out, l), os.path.join(kit, 'obj', os.path.basename(l)))
            archives.append('obj/' + os.path.basename(l))
        elif l not in libs:
            libs.append(l)
    for d, _, names in os.walk(os.path.join(HERE, 'runtime')):
        for n in names:
            if n.endswith('.h'):
                r = os.path.relpath(os.path.join(d, n), os.path.join(HERE, 'runtime'))
                os.makedirs(os.path.join(kit, 'include', os.path.dirname(r)), exist_ok=True)
                shutil.copyfile(os.path.join(d, n), os.path.join(kit, 'include', r))
    with open(os.path.join(kit, 'kit.json'), 'w') as f:
        json.dump({'cflags': flags, 'objs': objs, 'archives': archives, 'ldflags': var['LINK_FLAGS'].split(), 'libs': libs}, f, indent=1)
    print('kit:', kit, '(%d objects, %d archives)' % (len(objs), len(archives)))


if __name__ == '__main__':
    main()
