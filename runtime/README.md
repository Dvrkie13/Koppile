# runtime/

Our own reimplementation of the Switch system services the game calls (memory, threads, sync, time, filesystem, settings, `hid` and audio through SDL3, saves). Implemented in the order the game asks for them: stub first, log every unimplemented call, then implement for real.

Right now it is an empty program (`src/main.cpp`) that starts SDL3 and exits.
