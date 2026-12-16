# Copyright (c) 2026 Peiikai (LAS Recomp, MIT): the checked HOOKS / PATCHES scheme (tools/patches.py).
# Copyright (c) 2026 Koppile contributors (MIT).
"""Changes to the game's code, applied while generating (engine/tools/gen.py).

HOOKS:   {main offset: (original word, [jump targets as main offsets])}. The site calls rt_hook(c, address) first:
         0 runs the instruction, 1 skips it, k >= 2 jumps to target k - 2. What a hook does lives in the runtime, so it
         can change without regenerating the game code.
PATCHES: {main offset: (original word, C code)} replaces one instruction.

Every entry names the instruction word it expects; a different word (another game version, a wrong address) stops the
generator instead of patching the wrong thing. Offsets come from engine/runtime/game_addresses/ through GA(NAME).
"""
import game_addresses
from game_addresses import ADDRESS as GA

HOOKS = {}
PATCHES = {}


def _define():
    """The tables for the selected version."""
    hooks = {
        # the game's frame loop: the runtime notes when the game gets there (M2's goal) and counts frames
        GA.FRAME_LOOP: (0xE59F015C, []),
        # the named tuning value constructor (push {r4-r8, lr}): frames.c notes each object (60 FPS)
        GA.PARAM_CTOR: (0xE92D41F0, []),
        # the demo player's skip button read (mov r5, r0): Skip seen cutscenes reports it pressed (hooks.c)
        GA.DEMO_SKIP_BTN: (0xE1A05000, []),
        # a 105-item pool's capacity store (str r1, [sb, r0]): the Pikmin limit adds items to it (gameopts.c)
        GA.PIKI_POOL_CAP: (0xE7891000, []),
    }
    patches = {
        # the graphics lock (push {r4, lr}): our version re-checks the lock mode once it holds the lock (hooks.c)
        GA.GFX_LOCK: (0xE92D4010, 'game_gfx_lock(c); return;'),
    }
    return hooks, patches


def imm_sites():
    """main offsets of the 'imm' lines in the repo's patches/*.txt (Koppile's game patch groups, 1.1.3): constants
    built into the code. Each site's instruction gets a run-time value next to it, rt_imm[k] (0 = as the game has it),
    that the runtime sets from those lines (engine/runtime/patch.c). k = the position in this sorted list."""
    import glob, os
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'patches')
    s = set()
    for p in glob.glob(os.path.join(root, '*.txt')):
        for line in open(p, encoding='utf-8'):
            f = line.split(';')[0].split()
            if len(f) == 4 and f[0] == 'imm':
                s.add(int(f[1], 16))
    return sorted(s)


def for_module(name, build_id, base):
    """(hooks, patches) keyed by guest address for one module. Only main is patched. An imm site is a patch
    ('imm', k): the instruction stays, followed by rt_imm[k]'s change (gen.py)."""
    if name != 'main':
        return {}, {}
    game_addresses.select_build_id(build_id)
    hooks, patches = _define()
    patches = {base + off: v for off, v in patches.items()}
    for k, off in enumerate(imm_sites()):
        assert base + off not in patches, f'imm site {off:#x} is also a patch'
        patches[base + off] = ('imm', k)
    return ({base + off: (w, [base + t for t in ts]) for off, (w, ts) in hooks.items()}, patches)
