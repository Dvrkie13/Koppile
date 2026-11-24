"""A32 translation test: every sampled instruction runs once in unicorn (ARMv8 aarch32 'max' cpu) and once as the C
that a32.py/a32neon.py emit, from the same random state; registers, flags, FPSCR flags, VFP/NEON registers and
memory must match.

The instruction encodings are sampled from the player's own exefs at run time (distinct encodings, spread over the
encoding classes); nothing from the game is written anywhere but the git-ignored build folder.

  python recompiler/tests/a32_unicorn.py <folder with exefs/> [--per-class 40] [--cc clang] [--out build/a32test]

Needs unicorn (pip install --target D:\\pylib unicorn) and a C compiler for x86-64 Windows (llvm-mingw clang)."""
import argparse, collections, os, random, struct, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
SR = os.path.join(HERE, '..', 'switchrecomp')
sys.path.insert(0, SR)
import nxloader, codegen_a32, a32          # noqa: E402

from unicorn import Uc, UcError, UC_ARCH_ARM, UC_MODE_ARM, UC_PROT_ALL   # noqa: E402
from unicorn import arm_const as A          # noqa: E402

MEM = 0x40000            # guest memory window: 0 .. 256 KB
CODE = 0x1000            # the instruction under test
NREG = 15
REGS = [getattr(A, 'UC_ARM_REG_R%d' % i) for i in range(13)] + [A.UC_ARM_REG_SP, A.UC_ARM_REG_LR]
DREGS = [getattr(A, 'UC_ARM_REG_D%d' % i) for i in range(32)]
STATE = struct.Struct('<15I I I I I I 32Q I I')     # r0-r14, pc, nzcv, q, ge, pad, d0-d31, fpscr, pad (= the C St)
SKIP_KINDS = ('svc', 'brk')


def klass(w):
    c = w >> 28
    if c == 15: return 'U%02X%X' % ((w >> 20) & 0xFF, (w >> 8) & 0xF)
    return '%02X%X%X' % ((w >> 20) & 0xFF, (w >> 4) & 0xF, (w >> 8) & 0xF if (w >> 25) & 7 >= 6 else 0)


def is_mem(w):
    op = (w >> 25) & 7
    if w >> 28 == 15: return (w >> 24) == 0xF4
    return op in (2, 4, 6) or (op == 3 and not (w >> 4) & 1) or (op == 0 and (w & 0x90) == 0x90)


def rand_word(rng, mem):
    if mem:      # base and index registers small enough that base + (index << 3) stays in the window
        return 0x4000 + rng.randrange(0x1000) * (4 if rng.random() < 0.7 else 1) if rng.random() < 0.7 else rng.randrange(0x400) * 4
    k = rng.random()
    if k < 0.15: return rng.choice([0, 1, 2, 0xFFFFFFFF, 0x7FFFFFFF, 0x80000000, 31, 32, 255])
    if k < 0.5: return rng.randrange(0, 256)
    return rng.getrandbits(32)


def rand_d(rng):
    k = rng.random()
    if k < 0.4:     # two floats
        f = [rng.choice([0.0, -0.0, 1.0, -1.5, 0.5, 3.25, 100.0, 1e-3, 1e10, float('inf')]) if rng.random() < 0.3
             else rng.uniform(-1000, 1000) for _ in range(2)]
        return struct.unpack('<Q', struct.pack('<ff', *f))[0]
    if k < 0.6:
        return struct.unpack('<Q', struct.pack('<d', rng.uniform(-1e6, 1e6)))[0]
    return rng.getrandbits(64)


def make_state(rng, mem):
    r = [rand_word(rng, mem) for _ in range(NREG)]
    r[13] = 0x20000 + rng.randrange(0x400) * 4         # sp: room both ways for push/pop
    return dict(r=r, nzcv=rng.randrange(16) << 28, q=0, ge=rng.randrange(16), d=[rand_d(rng) for _ in range(32)], fpscr=0)


def uc_new():
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    try: uc.ctl_set_cpu_model(A.UC_CPU_ARM_MAX)
    except Exception: pass
    # only the instruction's page is executable: whatever runs next (a branch target, the next instruction) faults on
    # fetch, and the registers at that point are the state after the one instruction
    from unicorn import UC_PROT_READ, UC_PROT_WRITE
    uc.mem_map(0, CODE, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_map(CODE, 0x1000, UC_PROT_ALL)
    uc.mem_map(CODE + 0x1000, MEM - CODE - 0x1000, UC_PROT_READ | UC_PROT_WRITE)
    uc.reg_write(A.UC_ARM_REG_C1_C0_2, uc.reg_read(A.UC_ARM_REG_C1_C0_2) | (0xF << 20))   # cpacr: cp10/11 on
    uc.reg_write(A.UC_ARM_REG_FPEXC, 0x40000000)
    return uc


def uc_run(uc, blob, w, st):
    uc.mem_write(0, blob)
    uc.mem_write(CODE, struct.pack('<I', w))
    uc.reg_write(A.UC_ARM_REG_CPSR, st['nzcv'] | (st['ge'] << 16) | 0x10)
    for i, rg in enumerate(REGS): uc.reg_write(rg, st['r'][i])
    for i, rg in enumerate(DREGS): uc.reg_write(rg, st['d'][i])
    uc.reg_write(A.UC_ARM_REG_FPSCR, st['fpscr'])
    from unicorn import UC_ERR_FETCH_PROT, UC_ERR_FETCH_UNMAPPED
    try:
        uc.emu_start(CODE, CODE + 4, count=1)
    except UcError as e:
        # a fetch fault outside the instruction means it finished and went somewhere: that's the result we want
        if e.errno not in (UC_ERR_FETCH_PROT, UC_ERR_FETCH_UNMAPPED) or uc.reg_read(A.UC_ARM_REG_PC) == CODE: raise
    cpsr = uc.reg_read(A.UC_ARM_REG_CPSR)
    out = dict(r=[uc.reg_read(rg) & 0xFFFFFFFF for rg in REGS], pc=uc.reg_read(A.UC_ARM_REG_PC) & 0xFFFFFFFF,
               nzcv=cpsr & 0xF0000000, q=(cpsr >> 27) & 1, ge=(cpsr >> 16) & 15, thumb=(cpsr >> 5) & 1,
               d=[uc.reg_read(rg) & 0xFFFFFFFFFFFFFFFF for rg in DREGS], fpscr=uc.reg_read(A.UC_ARM_REG_FPSCR))
    return out, bytes(uc.mem_read(0, MEM))


def body(w):
    """the C for one test: the translated instruction, then c->pc set to where execution continues"""
    r = a32.emit_static(w, CODE)
    nxt = CODE + 4
    if r is None: return None
    if isinstance(r, str): return '%s c->pc=%d;' % (r, nxt)
    k = r[0]
    if k in SKIP_KINDS: return None
    if k == 'b': return 'c->pc=%d;' % r[1]
    if k == 'bc': return 'c->pc=(%s)? %d : %d;' % (r[1], r[2], nxt)
    if k == 'bl':
        code = 'c->x[14]=%d; c->pc=%d;' % (nxt, r[1])
    elif k == 'blr':
        code = '{ u32 t_; %s c->x[14]=%d; c->pc=t_; }' % (r[1], nxt)
    else:
        code = '{ u32 t_; %s c->pc=t_; }' % r[1]
    cond = r[2]
    return ('if(%s){ %s } else c->pc=%d;' % (cond, code, nxt)) if cond else code


HARNESS = r'''
#include "cpu.h"
#include "a32.h"
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>
typedef struct { u32 r[15], pc, nzcv, q, ge, pad; u64 d[32]; u32 fpscr, pad2; } St;
static void rt_fpcr(CPU* c){ (void)c; } static void rt_sev(void){} static void rt_wfe(CPU* c){ (void)c; }
static u64 rt_ticks(void){ return 0; }
static void rt_undef(CPU* c, u64 pc, u32 w){ (void)c; (void)pc; (void)w; }
static const RtAPI RT={0,rt_undef,0,rt_ticks,0,rt_fpcr,rt_sev,rt_wfe};
static volatile int g_case=-1;
static LONG WINAPI veh(EXCEPTION_POINTERS* e){ fprintf(stderr,"CRASH %%d %%08lX\n",g_case,(unsigned long)e->ExceptionRecord->ExceptionCode); fflush(stderr); ExitProcess(3); return 0; }
GuestFn swr_interp_entry;
%(funcs)s
typedef void (*TF)(CPU* RESTRICT c);
static const TF T[%(n)d]={%(table)s};
int main(int argc, char** argv){
  AddVectoredExceptionHandler(1,veh);
  u8* M=(u8*)VirtualAlloc(0,0x100100000ull,MEM_RESERVE,PAGE_NOACCESS);
  VirtualAlloc(M,%(mem)d,MEM_COMMIT,PAGE_READWRITE);
  FILE* fb=fopen(argv[1],"rb"); static u8 blob[%(mem)d]; fread(blob,1,%(mem)d,fb); fclose(fb);
  FILE* fi=fopen(argv[2],"rb"); FILE* fo=fopen(argv[3],"wb");
  St s; static CPU cpu; static u8 ref[%(mem)d];
  for(int i=0;i<%(n)d;i++){
    if(fread(&s,sizeof s,1,fi)!=1) break;
    memset(&cpu,0,sizeof cpu); cpu.mem=M; cpu.rt=&RT;
    for(int k=0;k<15;k++) cpu.x[k]=s.r[k];
    set_nzcv(&cpu,s.nzcv>>28); cpu.a32_q=s.q; cpu.a32_ge=s.ge;
    for(int k=0;k<32;k++) cpu.v[k>>1].d[k&1]=s.d[k];
    cpu.fpsr=s.fpscr&0xF000009Fu; cpu.fpcr=s.fpscr&0x07FF9F00u;
    memcpy(ref,blob,%(mem)d); memcpy(ref+%(code)d,&s.pad,4); memcpy(M,ref,%(mem)d);   /* the instruction is in memory, like on the cpu */
    g_case=i; T[i](&cpu);
    for(int k=0;k<15;k++) s.r[k]=(u32)cpu.x[k];
    s.pc=(u32)cpu.pc; s.nzcv=get_nzcv(&cpu); s.q=cpu.a32_q; s.ge=cpu.a32_ge;
    for(int k=0;k<32;k++) s.d[k]=cpu.v[k>>1].d[k&1];
    s.fpscr=a32_fpscr(&cpu);
    fwrite(&s,sizeof s,1,fo);
    u32 nd=0; for(u32 a=0;a<%(mem)d;a++) if(M[a]!=ref[a]) nd++;
    fwrite(&nd,4,1,fo); for(u32 a=0;a<%(mem)d;a++) if(M[a]!=ref[a]){ fwrite(&a,4,1,fo); fwrite(&M[a],1,1,fo); }
  }
  fclose(fo); return 0;
}
'''


def is_nan_bits(v, size):
    if size == 4: return (v & 0x7F800000) == 0x7F800000 and v & 0x7FFFFF
    return (v & 0x7FF0000000000000) == 0x7FF0000000000000 and v & 0xFFFFFFFFFFFFF


def same_d(a, b):
    if a == b: return True
    for sh in (0, 32):           # nan payloads differ between x86 and arm: a nan against a nan is fine
        x, y = (a >> sh) & 0xFFFFFFFF, (b >> sh) & 0xFFFFFFFF
        if x != y and not (is_nan_bits(x, 4) and is_nan_bits(y, 4)): break
    else:
        return True
    return is_nan_bits(a, 8) and is_nan_bits(b, 8)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('game')
    ap.add_argument('--per-class', type=int, default=40)
    ap.add_argument('--cc', default=r'D:\Tools\llvm-mingw-20261020-ucrt-x86_64\bin\x86_64-w64-mingw32-clang.exe')
    ap.add_argument('--out', default=os.path.join(HERE, '..', '..', 'build', 'a32test'))
    ap.add_argument('--seed', type=int, default=1)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    rng = random.Random(a.seed)

    t0 = time.time()
    mods, _, _ = nxloader.load_program(a.game)
    prog = codegen_a32.Program32(mods)
    prog.analyze(lambda m: None)
    by = collections.defaultdict(set)
    for f in prog.funcs.values():
        for x in f.addrs:
            w = prog.word(x)
            if w is not None: by[klass(w)].add(w)
    words = []
    for k in sorted(by):
        ws = sorted(by[k]); rng.shuffle(ws); words += ws[:a.per_class]
    print('sampled %d encodings from %d classes (%.0fs)' % (len(words), len(by), time.time() - t0), flush=True)

    blob = bytes(rng.getrandbits(8) for _ in range(MEM))
    uc = uc_new()
    cases = []; skipped = collections.Counter()
    for w in words:
        b = body(w)
        if b is None: skipped['untranslated or svc/brk'] += 1; continue
        if (w >> 28) != 15 and ((w >> 24) & 0xF) == 0xE and ((w >> 8) & 0xF) == 15: skipped['cp15'] += 1; continue
        err = ''
        for attempt in range(4):
            st = make_state(rng, is_mem(w))
            try:
                out, mem = uc_run(uc, blob, w, st)
            except UcError as e:
                err = str(e); continue
            cases.append((w, b, st, out, mem)); break
        else:
            skipped['unicorn: %s (%s)' % (err, 'memory' if is_mem(w) else klass(w)[:2])] += 1
    print('cases: %d  skipped: %s' % (len(cases), dict(skipped)), flush=True)

    funcs = '\n'.join('static void T%d(CPU* RESTRICT c){ u8* const M=c->mem; %s }' % (i, c[1]) for i, c in enumerate(cases))
    src = HARNESS % dict(funcs=funcs, n=len(cases), table=','.join('T%d' % i for i in range(len(cases))), mem=MEM, code=CODE)
    cfile = os.path.join(a.out, 'a32test.c'); exe = os.path.join(a.out, 'a32test.exe')
    with open(cfile, 'w') as f: f.write(src)
    with open(os.path.join(a.out, 'blob.bin'), 'wb') as f: f.write(blob)
    with open(os.path.join(a.out, 'in.bin'), 'wb') as f:
        for w, b, st, out, mem in cases:
            f.write(STATE.pack(*st['r'], CODE, st['nzcv'], st['q'], st['ge'], w, *st['d'], st['fpscr'], 0))
    rt = os.path.join(SR, 'runtime')
    tmp = os.path.join(a.out, 'tmp'); os.makedirs(tmp, exist_ok=True)
    env = dict(os.environ, TMP=tmp, TEMP=tmp)     # the compiler's temp files stay on this drive, never on C:
    r = subprocess.run([a.cc, '-O1', '-w', '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off', '-I', rt, cfile, '-o', exe],
                       capture_output=True, text=True, env=env)
    if r.returncode:
        print(r.stderr[-4000:]); sys.exit(1)
    r = subprocess.run([exe, os.path.join(a.out, 'blob.bin'), os.path.join(a.out, 'in.bin'), os.path.join(a.out, 'out.bin')],
                       capture_output=True, text=True)
    if r.returncode:
        print('harness failed:', r.stderr.strip()[-2000:])
        try:
            i = int(r.stderr.split()[1]); print('  crashing case %d: %08X  %s' % (i, cases[i][0], cases[i][1][:300]))
        except Exception: pass
        sys.exit(1)

    data = open(os.path.join(a.out, 'out.bin'), 'rb').read(); p = 0
    fails = collections.defaultdict(list)
    for i, (w, b, st, uo, umem) in enumerate(cases):
        vals = STATE.unpack_from(data, p); p += STATE.size
        nd = struct.unpack_from('<I', data, p)[0]; p += 4
        ours_mem = {}
        for _ in range(nd):
            addr, v = struct.unpack_from('<IB', data, p); p += 5; ours_mem[addr] = v
        ref = blob[:CODE] + struct.pack('<I', w) + blob[CODE + 4:]       # both sides start with the instruction in memory
        uc_mem = {k: umem[k] for k in range(MEM) if umem[k] != ref[k]} if umem != ref else {}
        r, pc, nzcv, q, ge, d, fpscr = list(vals[0:15]), vals[15], vals[16], vals[17], vals[18], list(vals[20:52]), vals[52]
        why = []
        for k in range(15):
            if r[k] != uo['r'][k]: why.append('r%d %08X!=%08X' % (k, r[k], uo['r'][k]))
        upc = uo['pc'] | uo['thumb']
        if (pc & ~1) != (upc & ~1) and not uo['thumb']: why.append('pc %08X!=%08X' % (pc, upc))
        if nzcv != uo['nzcv']: why.append('nzcv %X!=%X' % (nzcv >> 28, uo['nzcv'] >> 28))
        if q != uo['q']: why.append('q')
        if ge != uo['ge']: why.append('ge %X!=%X' % (ge, uo['ge']))
        for k in range(32):
            if not same_d(d[k], uo['d'][k]): why.append('d%d %016X!=%016X' % (k, d[k], uo['d'][k]))
        if (fpscr ^ uo['fpscr']) & 0xF0000000: why.append('fpscr %08X!=%08X' % (fpscr, uo['fpscr']))
        if ours_mem != uc_mem: why.append('memory (%d vs %d bytes changed)' % (len(ours_mem), len(uc_mem)))
        if why: fails[klass(w)].append((w, why[:4]))
    nf = sum(len(v) for v in fails.values())
    print('PASS %d / %d   (%d classes with failures)' % (len(cases) - nf, len(cases), len(fails)))
    for k in sorted(fails, key=lambda k: -len(fails[k])):
        w, why = fails[k][0]
        print('  %-8s %3d fail   e.g. %08X: %s' % (k, len(fails[k]), w, '; '.join(why)))
    sys.exit(1 if nf else 0)


if __name__ == '__main__':
    main()
