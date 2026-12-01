"""A small bzip2 decompressor in plain Python, for fetch_openh264.py where the bz2 module is missing. The result is checked
against Cisco's published checksum there. Part of Koppile (AGPL-3.0)."""


def bunzip2(data):
    val, nbits, pos = 0, 0, 0

    def bits(n):
        nonlocal val, nbits, pos
        while nbits < n:
            chunk = data[pos:pos + 64]
            if not chunk: raise ValueError('bzip2 data is cut short')
            pos += len(chunk); val = ((val & ((1 << nbits) - 1)) << (8 * len(chunk))) | int.from_bytes(chunk, 'big'); nbits += 8 * len(chunk)
        nbits -= n
        return (val >> nbits) & ((1 << n) - 1)

    if bits(24) != 0x425A68: raise ValueError('not bzip2 data')
    level = bits(8) - 48
    if not 1 <= level <= 9: raise ValueError('not bzip2 data')
    out = bytearray()
    while True:
        magic = bits(48); bits(32)                      # the block's CRC: the whole file is checked by its SHA-256
        if magic == 0x177245385090: return bytes(out)
        if magic != 0x314159265359: raise ValueError('damaged bzip2 data')
        if bits(1): raise ValueError('old bzip2 data')
        orig = bits(24); used = bits(16); symbols = []
        for i in range(16):
            if used >> (15 - i) & 1:
                m = bits(16); symbols += [16 * i + j for j in range(16) if m >> (15 - j) & 1]
        ngroups, nsel = bits(3), bits(15)
        mtf = list(range(ngroups)); sel = []
        for _ in range(nsel):
            j = 0
            while bits(1): j += 1
            mtf.insert(0, mtf.pop(j)); sel.append(mtf[0])
        tables = []; nsym = len(symbols) + 2
        for _ in range(ngroups):
            ln = bits(5); lens = []
            for _ in range(nsym):
                while bits(1): ln += -1 if bits(1) else 1
                lens.append(ln)
            code, t = 0, {}
            for l in range(1, 21):
                for s in range(nsym):
                    if lens[s] == l: t[l, code] = s; code += 1
                code <<= 1
            tables.append((min(lens), t))
        eob = nsym - 1; front = symbols[:]; block = bytearray(); run = 0; power = 1; g = 0; left = 0
        while True:
            if not left: lo, t = tables[sel[g]]; g += 1; left = 50
            left -= 1; l = lo; code = bits(l)
            while (l, code) not in t:
                l += 1; code = code << 1 | bits(1)
                if l > 20: raise ValueError('damaged bzip2 data')
            s = t[l, code]
            if s < 2: run += power << s; power <<= 1; continue
            if run: block += bytes([front[0]]) * run; run = 0; power = 1
            if s == eob: break
            b = front.pop(s - 1); front.insert(0, b); block.append(b)
        count = [0] * 256
        for b in block: count[b] += 1
        total = 0
        for i in range(256): total, count[i] = total + count[i], total
        nxt = [0] * len(block)
        for i, b in enumerate(block): nxt[count[b]] = i; count[b] += 1
        p = nxt[orig]; same = 0; last = -1
        for _ in range(len(block)):
            b = block[p]; p = nxt[p]
            if same == 4: out += bytes([last]) * b; same = 0; last = -1; continue
            same = same + 1 if b == last else 1; last = b; out.append(b)
