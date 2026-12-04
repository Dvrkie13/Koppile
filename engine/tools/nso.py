# Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the NSO segment loader this file started from (tools/nso.py).
# Copyright (c) 2026 Koppile contributors (MIT): the 32-bit (Elf32 / REL / .ARM.exidx) parts.
"""NSO loader for 32-bit (AArch32) modules: segments, MOD0, the Elf32 dynamic section, symbols, REL relocations and
the .ARM.exidx function list (32-bit MOD0 points its "eh_frame_hdr" offsets at .ARM.exidx, docs/research.md).

    python engine/tools/nso.py <exefs>/main <exefs>/sdk ...     (a summary of each)
"""
import hashlib
import os
import struct
import sys

sys.path.insert(0, r'D:\pylib') if os.path.isdir(r'D:\pylib') and r'D:\pylib' not in sys.path else None

DT_NULL, DT_NEEDED, DT_PLTRELSZ, DT_HASH, DT_STRTAB, DT_SYMTAB = 0, 1, 2, 4, 5, 6
DT_STRSZ, DT_SYMENT, DT_REL, DT_RELSZ, DT_RELENT, DT_PLTREL, DT_JMPREL = 10, 11, 17, 18, 19, 20, 23
DT_GNU_HASH = 0x6FFFFEF5
R_ARM_ABS32, R_ARM_GLOB_DAT, R_ARM_JUMP_SLOT, R_ARM_RELATIVE = 2, 21, 22, 23
STT_FUNC = 2


def lz4_block_decompress(src, size):
    """Plain LZ4 block decoder (used when the lz4 package isn't installed)."""
    out = bytearray()
    i, n = 0, len(src)
    while i < n:
        tok = src[i]
        i += 1
        lit = tok >> 4
        if lit == 15:
            while True:
                b = src[i]
                i += 1
                lit += b
                if b != 255:
                    break
        out += src[i:i + lit]
        i += lit
        if i >= n:
            break
        off = src[i] | src[i + 1] << 8
        i += 2
        ml = tok & 15
        if ml == 15:
            while True:
                b = src[i]
                i += 1
                ml += b
                if b != 255:
                    break
        ml += 4
        start = len(out) - off
        if off >= ml:
            out += out[start:start + ml]
        else:
            for k in range(ml):
                out.append(out[start + k])
    if len(out) != size:
        raise ValueError(f'lz4: got {len(out)} bytes, expected {size}')
    return bytes(out)


def decompress(data, size):
    try:
        import lz4.block
        return lz4.block.decompress(data, uncompressed_size=size)
    except ImportError:
        return lz4_block_decompress(data, size)


class Nso:
    def __init__(self, path):
        raw = open(path, 'rb').read()
        if raw[:4] != b'NSO0':
            raise ValueError(f'{path}: not an NSO')
        self.path = path
        self.name = os.path.basename(path)
        self.file_sha256 = hashlib.sha256(raw).hexdigest()
        flags = struct.unpack_from('<I', raw, 0xC)[0]
        self.build_id = raw[0x40:0x60].hex()
        segs = []
        for i in range(3):
            file_off, mem_off, dec_size = struct.unpack_from('<III', raw, 0x10 + i * 0x10)
            comp_size = struct.unpack_from('<I', raw, 0x60 + i * 4)[0]
            data = raw[file_off:file_off + comp_size]
            if flags & (1 << i):
                data = decompress(data, dec_size)
            segs.append((mem_off, bytes(data[:dec_size])))
        self.bss_size = struct.unpack_from('<I', raw, 0x3C)[0]
        self.text = (segs[0][0], len(segs[0][1]))
        self.rodata = (segs[1][0], len(segs[1][1]))
        self.data = (segs[2][0], len(segs[2][1]))
        end = segs[2][0] + len(segs[2][1]) + self.bss_size
        self.size = (end + 0xFFF) & ~0xFFF
        img = bytearray(self.size)
        for off, d in segs:
            img[off:off + len(d)] = d
        self.image = img
        self._parse_mod0()

    # ------------------------------------------------------------------ helpers
    def u32(self, off):
        return struct.unpack_from('<I', self.image, off)[0]

    def i32(self, off):
        return struct.unpack_from('<i', self.image, off)[0]

    def cstr(self, off):
        end = self.image.index(b'\0', off)
        return self.image[off:end].decode('utf-8', 'replace')

    def in_text(self, off):
        return self.text[0] <= off < self.text[0] + self.text[1]

    # ------------------------------------------------------------------ MOD0 and the dynamic section
    def _parse_mod0(self):
        mod0 = self.u32(4)
        if self.image[mod0:mod0 + 4] != b'MOD0':
            raise ValueError(f'{self.name}: no MOD0')
        rel = lambda i: mod0 + self.i32(mod0 + 4 + i * 4)
        self.mod0 = mod0
        self.dynamic, self.bss_start, self.bss_end = rel(0), rel(1), rel(2)
        self.exidx_start, self.exidx_end, self.module_obj = rel(3), rel(4), rel(5)
        dyn, needed = {}, []
        off = self.dynamic
        while True:
            tag, val = self.u32(off), self.u32(off + 4)
            off += 8
            if tag == DT_NULL:
                break
            if tag == DT_NEEDED:
                needed.append(val)
            dyn.setdefault(tag, val)
        self.dyn = dyn
        strtab = dyn.get(DT_STRTAB, 0)
        self.needed = [self.cstr(strtab + n) for n in needed]
        self.syms = []      # (name, info, shndx, value, size)
        if DT_SYMTAB in dyn:
            st = dyn[DT_SYMTAB]
            if DT_HASH in dyn:
                count = self.u32(dyn[DT_HASH] + 4)
            else:           # symtab normally sits right before strtab
                count = (strtab - st) // 16
            for i in range(count):
                o = st + i * 16
                name, value, size, info, other, shndx = struct.unpack_from('<IIIBBH', self.image, o)
                self.syms.append((self.cstr(strtab + name), info, shndx, value, size))
        self.relocs = []    # (offset, type, symbol index, addend read from the patched word)
        for base_tag, size_tag in ((DT_REL, DT_RELSZ), (DT_JMPREL, DT_PLTRELSZ)):
            if base_tag in dyn and size_tag in dyn:
                b, n = dyn[base_tag], dyn[size_tag] // 8
                for i in range(n):
                    r_off, r_info = struct.unpack_from('<II', self.image, b + i * 8)
                    self.relocs.append((r_off, r_info & 0xFF, r_info >> 8, self.u32(r_off)))

    # ------------------------------------------------------------------ code facts
    def exidx_functions(self):
        """Function starts (module offsets) from .ARM.exidx: word 0 of each entry is a prel31 offset."""
        out = []
        for o in range(self.exidx_start, self.exidx_end, 8):
            w = self.u32(o)
            off = w & 0x7FFFFFFF
            if off & 0x40000000:
                off -= 0x80000000
            out.append((o + off) & 0xFFFFFFFF)
        return out

    def func_symbols(self):
        return [(n, v) for n, info, shndx, v, sz in self.syms if shndx and (info & 0xF) == STT_FUNC and n]

    def imports(self):
        return [s for s in self.syms if s[0] and s[2] == 0]

    def exports(self):
        return [s for s in self.syms if s[0] and s[2] != 0]

    def apply_relative(self, base):
        """A copy of the image with R_ARM_RELATIVE applied for a module loaded at `base` (what rtld would do)."""
        img = bytearray(self.image)
        for off, typ, sym, add in self.relocs:
            if typ == R_ARM_RELATIVE:
                struct.pack_into('<I', img, off, (add + base) & 0xFFFFFFFF)
        return img


if __name__ == '__main__':
    from collections import Counter
    for p in sys.argv[1:]:
        n = Nso(p)
        print(f'== {p}  build {n.build_id}  image 0x{n.size:x}')
        print(f'  text 0x{n.text[0]:x}+0x{n.text[1]:x}  ro 0x{n.rodata[0]:x}+0x{n.rodata[1]:x}  '
              f'data 0x{n.data[0]:x}+0x{n.data[1]:x}  bss 0x{n.bss_size:x}  MOD0 0x{n.mod0:x}')
        print(f'  needed {n.needed}  syms {len(n.syms)}  imports {len(n.imports())}  exports {len(n.exports())}  '
              f'exidx {len(n.exidx_functions())}')
        print(f'  relocs {dict(Counter(r[1] for r in n.relocs))}')
