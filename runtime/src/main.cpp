// Koppile runtime entry point.
//
// Milestone 1: an empty program. It starts SDL3 with no subsystems, prints
// what it is and exits. No game code, no game files, no audio.

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstring>

#include "koppile_version.h"

int main(int argc, char** argv)
{
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0) {
            std::printf("Koppile %s\n", KOPPILE_VERSION);
            return 0;
        }
    }

    if (!SDL_Init(0)) {
        std::fprintf(stderr, "Koppile: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    const int sdl = SDL_GetVersion();
    std::printf("Koppile %s - unofficial Pikmin 3 Deluxe recomp (not affiliated with Nintendo)\n",
                KOPPILE_VERSION);
    std::printf("Target: title %s, update %s\n", KOPPILE_TITLE_ID, KOPPILE_GAME_VERSION);
    std::printf("SDL %d.%d.%d\n", SDL_VERSIONNUM_MAJOR(sdl), SDL_VERSIONNUM_MINOR(sdl),
                SDL_VERSIONNUM_MICRO(sdl));
    std::printf("Runtime is empty for now: no game code is loaded yet.\n");

    SDL_Quit();
    return 0;
}
