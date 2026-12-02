"""Koppile: build libsnxvk.a on Windows with llvm-mingw (clang) instead of a Linux mingw-w64 cross gcc.

Same steps as build_lib.py (shader decoder and settings generators, glslang for the compute shaders, every global
renamed snxv_<name>), with three differences:
  - the host tools are built with the same clang (they're Windows .exe here)
  - llvm-mingw's linker can't do `ld -r` on COFF objects, so instead of merging first, every object gets the same
    rename list (all globals any of them defines) and they all go into the archive
  - DLSS is left out (SWR_NO_DLSS): it needs NVIDIA's SDK

  python build_lib_win.py [--cc <x86_64-w64-mingw32-clang>] [--glslang <glslang.exe>]
Dependencies in deps/ as build_lib.py names them (volk 1.4.363.0, VulkanMemoryAllocator 3.4.0, Vulkan-Headers 1.4.365).
"""
import argparse, os, shutil, subprocess, sys, concurrent.futures as cf

V = os.path.dirname(os.path.abspath(__file__)); S = os.path.join(V, 'src'); NX = os.path.join(S, 'nx')
OUT = os.path.join(V, 'obj_win'); os.makedirs(OUT, exist_ok=True)
LIB = os.path.join(V, 'libsnxvk.a')
TOOLS = os.path.join(S, 'tools')
GEN = os.path.join(OUT, 'shaderdec')
DEPS = {k: os.path.join(V, 'deps', d) for k, d in (('volk', 'volk-vulkan-sdk-1.4.363.0'), ('vma', 'VulkanMemoryAllocator-3.4.0'),
                                                   ('vkh', 'Vulkan-Headers-1.4.365'))}
SRC = ('gpu/gpu.c gpu/maxwell/engines.c gpu/maxwell/mme.c gpu/maxwell/mme_hle.c gpu/maxwell/mme_jit_stub.c '
       'gpu/maxwell/compute.c gpu/maxwell/fermi2d.c gpu/maxwell/dma.c gpu/maxwell/write_pages.c gpu/maxwell/maxwell3d.c '
       'gpu/renderer.c gpu/nvn_trace.c gpu/shipped_pass.c '
       'gpu/shader/shader.c gpu/shader/decode.c gpu/shader/corpus.c gpu/shader/shipped.c gpu/shader/spirv_translate.c '
       'gpu/shader/spirv_compute.c gpu/shader/spirv_emit.c '
       'gpu/vk/renderer.c gpu/vk/device.c gpu/vk/cmd.c gpu/vk/record.c gpu/vk/format.c gpu/vk/surface.c gpu/vk/texture.c '
       'gpu/vk/buffer.c gpu/vk/writeback.c gpu/vk/pipeline.c gpu/vk/pipeline_file.c gpu/vk/render.c gpu/vk/release.c '
       'gpu/vk/query.c gpu/vk/compute.c gpu/vk/pending_pages.c gpu/vk/memory.c gpu/vk/renderdoc.c gpu/vk/astc.c '
       'gpu/vk/blocklinear.c gpu/vk/texconv.c gpu/vk/owned.c gpu/vk/dma.c gpu/vk/blit.c gpu/vk/ui.c '
       'gpu/texture/blocklinear.c gpu/texture/depth.c gpu/texture/etc2.c gpu/vk/vic.c gpu/vk/gpuprof.c '
       'gpu/vk/hdr.c gpu/vk/swr_settings.c gpu/vk/dlss_stub.c gpu/vk/interp_koppile.c').split()
REDIRECT = {'g_opt_vsync': 'snxvk_opt_vsync'}
SPV = [('gpu/texture/astc.comp', 'astc_spv', 'nx/gpu/texture/astc_spv.h', []),
       ('gpu/texture/blocklinear.comp', 'blocklinear_spv', 'nx/gpu/texture/blocklinear_spv.h', []),
       ('gpu/texture/texconv.comp', 'texconv_spv', 'nx/gpu/texture/texconv_spv.h', []),
       ('gpu/video/vic.comp', 'vic_spv', 'nx/gpu/video/vic_spv.h', []),
       ('gpu/video/vic.comp', 'vic_unaligned_spv', 'nx/gpu/video/vic_spv.h', ['VIC_UNALIGNED']),
       ('gpu/vk/query_predicate.comp', 'query_predicate_spv', 'nx/gpu/vk/query_predicate_spv.h', [])]

ap = argparse.ArgumentParser()
ap.add_argument('--cc', default=r'D:\Tools\llvm-mingw-20261020-ucrt-x86_64\bin\x86_64-w64-mingw32-clang.exe')
ap.add_argument('--glslang', default=os.environ.get('GLSLANG') or shutil.which('glslang') or r'D:\VulkanSDK\1.4.363.1\Bin\glslang.exe')
a = ap.parse_args()
BIN = os.path.dirname(a.cc)
CC = a.cc; CXX = os.path.join(BIN, 'x86_64-w64-mingw32-clang++.exe')
NM = os.path.join(BIN, 'x86_64-w64-mingw32-nm.exe'); OBJCOPY = os.path.join(BIN, 'x86_64-w64-mingw32-objcopy.exe')
AR = os.path.join(BIN, 'x86_64-w64-mingw32-ar.exe')
INC = ['-I' + S, '-I' + NX, '-I' + GEN, '-I' + DEPS['volk'], '-I' + os.path.join(DEPS['vma'], 'include'),
       '-I' + os.path.join(DEPS['vkh'], 'include'), '-I' + os.path.dirname(V)]
CF = ['-std=gnu2x', '-O2', '-fno-strict-aliasing', '-DVK_NO_PROTOTYPES', '-DVK_USE_PLATFORM_WIN32_KHR', '-w',
      '-Wno-error=implicit-function-declaration', '-Wno-error=int-conversion', '-Wno-error=incompatible-function-pointer-types'] + INC
XF = os.environ.get('KOPPILE_PGO_FLAGS', '').split()      # tools/pgo.py: profile-guided optimisation
CF += XF
ENV = dict(os.environ)
tmp = os.path.join(OUT, 'tmp'); os.makedirs(tmp, exist_ok=True); ENV['TMP'] = ENV['TEMP'] = tmp   # never on C:


def run(args):
    r = subprocess.run(args, capture_output=True, text=True, env=ENV)
    if r.returncode:
        sys.exit('build failed: ' + ' '.join(str(x) for x in args[-3:]) + '\n' + (r.stderr or r.stdout)[-4000:])
    return r.stdout


def main():
    os.makedirs(GEN, exist_ok=True)
    sdec = os.path.join(OUT, 'sdec_tool.exe')
    run([CC, '-std=c99', '-O2', os.path.join(TOOLS, 'shaderdec', 'shaderdec.c'), '-o', sdec])
    run([sdec, '--enum', os.path.join(GEN, 'maxwell_opcodes.h'), '--decoder', os.path.join(GEN, 'maxwell_decode.inc'),
         os.path.join(NX, 'gpu', 'shader', 'maxwell_opcodes.def')])
    sgen = os.path.join(OUT, 'sgen_tool.exe')
    run([CC, '-std=c99', '-O2', os.path.join(TOOLS, 'settingsgen', 'settingsgen.c'), '-o', sgen])
    run([sgen, '--out', GEN, os.path.join(NX, 'runtime', 'settings.txt')])
    spv_c = []
    for src, name, header, defs in SPV:
        words = os.path.join(GEN, name + '.inc')
        run([a.glslang, '-V', '--target-env', 'vulkan1.1', '-g0', '-x'] + ['-D' + d for d in defs] + ['-o', words, os.path.join(NX, src)])
        c = os.path.join(GEN, name + '.c')
        with open(c, 'w') as f:
            f.write('/* generated from %s by glslang (build_lib_win.py) */\n#include "%s"\n' % (src, header))
            f.write('const u32 %s[] = {\n#include "%s.inc"\n};\nconst u64 %s_size = sizeof %s;\n' % (name, name, name, name))
        spv_c.append(c)
    jobs = [(os.path.join(OUT, f.replace('/', '_') + '.o'), os.path.join(NX, f)) for f in SRC]
    jobs += [(c[:-2] + '.o', c) for c in spv_c]
    jobs += [(os.path.join(OUT, 'settings.o'), os.path.join(GEN, 'settings.c')), (os.path.join(OUT, 'volk.o'), os.path.join(DEPS['volk'], 'volk.c'))]
    with cf.ThreadPoolExecutor(os.cpu_count()) as ex:
        list(ex.map(lambda j: run([CC] + CF + ['-c', j[1], '-o', j[0]]), jobs))
    vma = os.path.join(OUT, 'vma.o')
    run([CXX, '-std=c++17', '-O2', '-w', '-DVK_NO_PROTOTYPES'] + XF + INC + ['-c', os.path.join(NX, 'gpu/vk/vma.cpp'), '-o', vma])
    objs = [o for o, _ in jobs] + [vma]
    defs = set()
    for o in objs:
        for l in run([NM, '--defined-only', '-g', o]).split('\n'):
            p = l.split()
            if len(p) == 3 and not p[2].startswith(('__llvm_', '__prof')): defs.add(p[2])     # the profile counters' own names stay
    defs = sorted(defs)
    ren = os.path.join(OUT, 'rename.txt')
    with open(ren, 'w') as f:
        for n in defs: f.write('%s snxv_%s\n' % (n, n))
        for k, v in REDIRECT.items(): f.write('%s %s\n' % (k, v))
    renamed = []
    for o in objs:
        r = o[:-2] + '.ren.o'
        run([OBJCOPY, '--redefine-syms=' + ren, o, r]); renamed.append(r)
    if os.path.exists(LIB): os.remove(LIB)
    run([AR, 'rcs', LIB] + renamed)
    und = set()
    for r in renamed:
        for l in run([NM, '-u', r]).split():
            if l != 'U': und.add(l)
    ext = sorted(x for x in und if not x.startswith(('__imp_', '___', 'snxv_')))
    open(os.path.join(OUT, 'externals.txt'), 'w').write('\n'.join(ext) + '\n')
    print('%s: %d symbols renamed; %d external references (externals.txt)' % (LIB, len(defs), len(ext)))


main()
