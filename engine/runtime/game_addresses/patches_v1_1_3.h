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
// 60 FPS (patch.c / frames.c; docs/research.md "Frame rate"): the named tuning value constructor (object in r0), the
// animation frame controller (frame += rate x step, step in s0), the creatures' stuck-check constant 1/900, and the
// class tables of the integer named values, the float one and the "type" one
GA_ADDR(PARAM_CTOR, 0x109a8)
GA_ADDR(ANIM_CTRL, 0xfcc380)
GA_ADDR(STUCK_K, 0x40b778)
GA_ADDR(VT_INT_A, 0x15863c8)
GA_ADDR(VT_INT_B, 0x1586400)
GA_ADDR(VT_INT_C, 0x1586470)
GA_ADDR(VT_INT_D, 0x15878ac)
GA_ADDR(VT_FLOAT, 0x15878e4)
GA_ADDR(VT_TYPE, 0x16c4d58)
// GameTimerMgr (docs/research.md): the GOT slot of its instance pointer; +68 elapsed fraction, +228 length in minutes
GA_ADDR(GAMETIMER_GOT, 0x174682c)
// Recomp Achievements (achievements.c, docs/achievements/HOOKS.md): the game-data manager's pointer; its +0x2f0 is the
// mode (0 Story) and +0x2f8 the progress object SingleGameParams
GA_ADDR(GAMEDATA_MGR, 0x1ea24bc)
// Skip seen cutscenes (hooks.c, gameopts.c): in the demo player, `mov r5, r0` right after its skip button read
// (bl 0xda9968, mask 0x400); the demo's name is a string at *(r4 + 0xc0)
GA_ADDR(DEMO_SKIP_BTN, 0xa591c8)
// Pikmin limit (gameopts.c): a 105-item free-list pool (items 0x78 bytes) of a singleton (sb); `str r1, [sb, r0]` stores
// its capacity (r1 = 105, r0 = 0x1eec) right after linking the items; +0x1ee4 is the free list, +0x1ee8 the items
GA_ADDR(PIKI_POOL_CAP, 0xa40ba8)
