// Game addresses for 1.1.3, as offsets from main's base (docs/research.md has what each one is).
// GA_ADDR(NAME, 0x offset): lower-case hex. Read by engine/tools/game_addresses.py and included by the runtime.
GA_ADDR(FRAME_LOOP, 0x8cd8)
// sdk offsets (the sdk module of the 1.1.3 update)
GA_ADDR(SDK_NVN_BOOTSTRAP_LOADER, 0x400f08)
// the graphics lock (docs/ENGINE_PROGRESS.md, "Boot hang fixed"): lock function, its literal and pc base, and the
// lock helpers it calls (spinlock lock/unlock, mutex lock/unlock)
GA_ADDR(GFX_LOCK, 0xa2d108)
GA_ADDR(GFX_LOCK_LIT, 0xa2d154)
GA_ADDR(GFX_LOCK_PC, 0xa2d11c)
GA_ADDR(SPIN_LOCK, 0x10e12b8)
GA_ADDR(SPIN_UNLOCK, 0x10e138c)
GA_ADDR(MUTEX_LOCK, 0x10e0738)
GA_ADDR(MUTEX_UNLOCK, 0x10e0748)
