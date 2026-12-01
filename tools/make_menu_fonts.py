"""Koppile: makes runtime/menu_fonts_koppile.h (the settings menu's two fonts as C arrays) from the open-licensed
(SIL OFL 1.1) Fredoka and Nunito variable fonts. Needs fontTools.

  python tools/make_menu_fonts.py <folder with Fredoka.ttf and Nunito.ttf>

Each is cut to the one weight the menu uses and to Latin letters, and renamed (Koppile Head, Koppile Body) so it never
mixes with a font installed on the PC. Their licenses are in art/fonts/.
"""
import io, os, sys
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer
from fontTools import subset

src = sys.argv[1]
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'recompiler', 'switchrecomp', 'runtime', 'menu_fonts_koppile.h')
TEXT = set(range(0x20, 0x7F)) | set(range(0xA0, 0x180)) | {0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026, 0x2022, 0xD7}
parts = ['/* Made by tools/make_menu_fonts.py: Fredoka (c) The Fredoka Project Authors and Nunito (c) The Nunito Project Authors,\n'
         '   SIL Open Font License 1.1 (art/fonts/). One weight each, Latin only, renamed. Do not edit. */\n']
for name, axes, family, var in (('Fredoka', {'wght': 600, 'wdth': 100}, 'Koppile Head', 'menu_font_head'),
                                ('Nunito', {'wght': 800}, 'Koppile Body', 'menu_font_body')):
    f = TTFont(os.path.join(src, name + '.ttf'))
    have = {a.axisTag for a in f['fvar'].axes}
    f = instancer.instantiateVariableFont(f, {k: v for k, v in axes.items() if k in have})
    o = subset.Options(); o.name_IDs = ['*']; o.layout_features = ['kern']; o.hinting = False; o.notdef_outline = True
    s = subset.Subsetter(o); s.populate(unicodes=sorted(TEXT)); s.subset(f)
    for r in list(f['name'].names):
        if r.nameID in (1, 16): r.string = family
        elif r.nameID in (2, 17): r.string = 'Regular'
        elif r.nameID == 4: r.string = family
        elif r.nameID == 6: r.string = family.replace(' ', '')
        elif r.nameID == 3: r.string = family + ' 1'
        elif r.nameID == 25: f['name'].names.remove(r)
    f['OS/2'].usWeightClass = 400; f['OS/2'].fsSelection = (f['OS/2'].fsSelection & ~0x21) | 0x40; f['head'].macStyle = 0
    b = io.BytesIO(); f.save(b); d = b.getvalue()
    parts.append('static const unsigned char %s[%d]={\n' % (var, len(d)))
    for i in range(0, len(d), 32): parts.append(','.join(str(x) for x in d[i:i + 32]) + ',\n')
    parts.append('};\n'); print(name, len(d), 'bytes')
open(out, 'w', newline='\n').write(''.join(parts))
