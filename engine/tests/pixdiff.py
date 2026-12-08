# Copyright (c) 2026 Koppile contributors (MIT).
"""Pixel diff of an engine frame against the old build's shot of the same spot (M3 close-out).

    python -I engine/tests/pixdiff.py OURS.png OLD.png [--out build/shots/diff/name.png] [--grid 8x4]

Both are scaled to 1280x720 (the old build's shots are 2560x1440 window captures). Prints whole-frame numbers (mean
absolute difference, share of pixels within 8 and 24 levels, mean brightness of each, mean colour shift ours - old)
and the same per grid tile, worst tiles first, so a difference can be pointed at a place. Writes ours | old | diff
(x2, grey = equal) side by side. The images are the player's game: keep the output out of git.
"""
import argparse
import os
import sys

if os.path.isdir(r'D:\pylib'):
    sys.path.insert(2, r'D:\pylib')
import numpy as np
from PIL import Image

W, H = 1280, 720


def load(path):
    im = Image.open(path).convert('RGB')
    if im.size != (W, H):
        im = im.resize((W, H), Image.LANCZOS)
    return np.asarray(im, dtype=np.float32)


def stats(a, b):
    d = np.abs(a - b).max(axis=2)
    return {'mad': float(np.abs(a - b).mean()), 'in8': float((d <= 8).mean() * 100), 'in24': float((d <= 24).mean() * 100),
            'ours': float(a.mean()), 'old': float(b.mean()), 'shift': (a - b).reshape(-1, 3).mean(axis=0)}


def fmt(s):
    r, g, b = s['shift']
    return (f"mad {s['mad']:5.1f}  within8 {s['in8']:5.1f}%  within24 {s['in24']:5.1f}%  "
            f"bright ours {s['ours']:5.1f} old {s['old']:5.1f}  shift rgb {r:+5.1f} {g:+5.1f} {b:+5.1f}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('ours')
    ap.add_argument('old')
    ap.add_argument('--out')
    ap.add_argument('--grid', default='8x4')
    a = ap.parse_args()
    ours, old = load(a.ours), load(a.old)
    print('frame  ', fmt(stats(ours, old)))
    gx, gy = (int(v) for v in a.grid.split('x'))
    tw, th = W // gx, H // gy
    tiles = []
    for y in range(gy):
        for x in range(gx):
            sl = (slice(y * th, (y + 1) * th), slice(x * tw, (x + 1) * tw))
            tiles.append(((x * tw, y * th), stats(ours[sl], old[sl])))
    for (x, y), s in sorted(tiles, key=lambda t: -t[1]['mad']):
        print(f'{x:4},{y:3}', fmt(s))
    if a.out:
        diff = np.clip(128 + (ours - old) * 2, 0, 255)
        side = np.concatenate([ours, old, diff], axis=1).astype(np.uint8)
        os.makedirs(os.path.dirname(a.out) or '.', exist_ok=True)
        Image.fromarray(side).save(a.out)
        print('wrote', a.out)


if __name__ == '__main__':
    assert stats(np.zeros((2, 2, 3)), np.zeros((2, 2, 3)))['in8'] == 100.0  # self-check: equal images
    main()
