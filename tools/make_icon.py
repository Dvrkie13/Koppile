"""Make art/icon.ico (16 to 256 px, transparent) from art/icon-flat.svg, drawn by Microsoft Edge in headless mode.

  python tools/make_icon.py [--edge <msedge.exe>]

Run it again only when the SVG changes; the .ico is committed, so builds need neither Edge nor this script.
"""
import argparse, base64, os, re, struct, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SIZES = (16, 24, 32, 48, 64, 128, 256)
EDGE = [os.path.join(os.environ.get(v, ''), 'Microsoft', 'Edge', 'Application', 'msedge.exe') for v in ('ProgramFiles(x86)', 'ProgramFiles')]


def render(edge, svg):
    # a data: image keeps the canvas readable; the page writes one PNG per size into the DOM that Edge prints
    url = 'data:image/svg+xml;base64,' + base64.b64encode(svg).decode()
    page = ('<!doctype html><body><script>const i=new Image();i.onload=()=>{document.body.textContent=%s.map(s=>{'
            'const c=document.createElement("canvas");c.width=c.height=s;c.getContext("2d").drawImage(i,0,0,s,s);'
            'return s+"="+c.toDataURL("image/png")}).join(" ")};i.src="%s"</script>' % (list(SIZES), url))
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, 'icon.html')
        with open(p, 'w') as f: f.write(page)
        dom = subprocess.run([edge, '--headless', '--disable-gpu', '--virtual-time-budget=5000', '--user-data-dir=' + os.path.join(d, 'u'),
                              '--dump-dom', 'file:///' + p.replace('\\', '/')], capture_output=True, text=True, timeout=120).stdout
    pngs = {int(s): base64.b64decode(b) for s, b in re.findall(r'(\d+)=data:image/png;base64,([A-Za-z0-9+/=]+)', dom)}
    if sorted(pngs) != sorted(SIZES): sys.exit('Edge did not draw the icon:\n' + dom[-2000:])
    return pngs


def ico(pngs):
    """An .ico holding PNG images (Windows Vista and later read them at every size)."""
    head = struct.pack('<HHH', 0, 1, len(pngs)); off = 6 + 16 * len(pngs); body = b''
    for s in sorted(pngs):
        b = pngs[s]; head += struct.pack('<BBBBHHII', s % 256, s % 256, 0, 0, 1, 32, len(b), off + len(body)); body += b
    return head + body


def check(data):
    n = struct.unpack_from('<H', data, 4)[0]; got = []
    for i in range(n):
        w, h, _, _, _, bpp, size, off = struct.unpack_from('<BBBBHHII', data, 6 + 16 * i)
        assert data[off:off + 8] == b'\x89PNG\r\n\x1a\n' and off + size <= len(data) and bpp == 32
        assert data[off + 25] == 6, 'not RGBA'                    # colour type 6: the background stays transparent
        got.append(w or 256)
    assert sorted(got) == sorted(SIZES), got


if __name__ == '__main__':
    ap = argparse.ArgumentParser(); ap.add_argument('--edge', default=next((e for e in EDGE if os.path.isfile(e)), None)); a = ap.parse_args()
    if not a.edge: sys.exit('Microsoft Edge was not found: pass --edge <msedge.exe>.')
    pngs = render(a.edge, open(os.path.join(ROOT, 'art', 'icon-flat.svg'), 'rb').read())
    data = ico(pngs); check(data)
    with open(os.path.join(ROOT, 'art', 'icon.ico'), 'wb') as f: f.write(data)
    for s, b in pngs.items():                                   # to look at; git-ignored
        os.makedirs(os.path.join(ROOT, 'build', 'icon'), exist_ok=True)
        with open(os.path.join(ROOT, 'build', 'icon', '%d.png' % s), 'wb') as f: f.write(b)
    print('art/icon.ico: %d sizes, %d bytes' % (len(pngs), len(data)))
