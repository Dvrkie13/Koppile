"""Koppile: makes launcher/fonts/*.woff2 from the open-licensed (SIL OFL 1.1) Fredoka and Nunito variable fonts, so the
launcher never fetches a font from the internet. Latin letters only, the weights the page uses. Needs fontTools, brotli.

  python tools/make_launcher_fonts.py <folder with Fredoka.ttf and Nunito.ttf>

Their licenses are in art/fonts/.
"""
import io, os, sys
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer
from fontTools import subset

src = sys.argv[1]
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'launcher', 'fonts')
os.makedirs(out, exist_ok=True)
TEXT = set(range(0x20, 0x7F)) | set(range(0xA0, 0x180)) | {0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026, 0x2022, 0x2192}
for name, axes in (('Fredoka', {'wght': (500, 700), 'wdth': 100}), ('Nunito', {'wght': (500, 800)})):
    f = TTFont(os.path.join(src, name + '.ttf'))
    have = {a.axisTag for a in f['fvar'].axes}
    f = instancer.instantiateVariableFont(f, {k: v for k, v in axes.items() if k in have})
    b = io.BytesIO(); f.save(b); b.seek(0); f = TTFont(b)
    o = subset.Options(); o.layout_features = ['kern', 'liga', 'mark', 'ccmp']; o.hinting = False; o.notdef_outline = True
    s = subset.Subsetter(o); s.populate(unicodes=sorted(TEXT)); s.subset(f)
    f.flavor = 'woff2'; p = os.path.join(out, name + '.woff2'); f.save(p); print(p, os.path.getsize(p), 'bytes')
