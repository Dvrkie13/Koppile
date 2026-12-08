// Copyright (c) 2026 Koppile contributors (MIT).
// The audio renderer's PC output (runtime/audio.c mixes; this plays): an SDL3 stream on the default device, float
// samples. Linked into the engine only; test hosts get audio.c's weak silent stand-ins.
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "rt.h"

void *audio_out_open(uint32_t rate, int channels) {
    const char *off = getenv("KOPPILE_NO_AUDIO");
    if (off && strcmp(off, "0")) return NULL;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) { LOG("[audio] SDL audio init failed: %s\n", SDL_GetError()); return NULL; }
    SDL_AudioSpec spec = {SDL_AUDIO_F32, channels, (int)rate};
    SDL_AudioStream *st = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!st) { LOG("[audio] SDL audio open failed: %s\n", SDL_GetError()); return NULL; }
    if (getenv("KOPPILE_AUDIO_GAIN")) SDL_SetAudioStreamGain(st, (float)atof(getenv("KOPPILE_AUDIO_GAIN")));
    SDL_AudioSpec dev;
    int frames = 0;
    if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(st), &dev, &frames))
        LOG("[audio] device %d Hz, %d channels, %d frames a period (%s)\n", dev.freq, dev.channels, frames,
            SDL_GetCurrentAudioDriver());
    SDL_ResumeAudioStreamDevice(st);
    return st;
}

// bytes still queued (not yet taken by the device)
int audio_out_queued(void *st) { return SDL_GetAudioStreamQueued(st); }

void audio_out_put(void *st, const float *samples, int bytes) { SDL_PutAudioStreamData(st, samples, bytes); }

// the device's period in frames at `rate` (0 if unknown)
int audio_out_period(void *st, uint32_t rate) {
    SDL_AudioSpec dev;
    int frames = 0;
    if (!SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(st), &dev, &frames) || frames <= 0) return 0;
    return (int)((int64_t)frames * rate / (dev.freq ? dev.freq : 48000));
}
