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
    }
    patches = {
        # the graphics lock (push {r4, lr}): our version re-checks the lock mode once it holds the lock (hooks.c)
        GA.GFX_LOCK: (0xE92D4010, 'game_gfx_lock(c); return;'),
    }
    return hooks, patches


def for_module(name, build_id, base):
    """(hooks, patches) keyed by guest address for one module. Only main is patched."""
    if name != 'main':
        return {}, {}
    game_addresses.select_build_id(build_id)
    hooks, patches = _define()
    return ({base + off: (w, [base + t for t in ts]) for off, (w, ts) in hooks.items()},
            {base + off: v for off, v in patches.items()})
