// platform/audio_switch.cpp - the game's audio output through SDL2's queued audio.
//
// Same chain as the PC port (src/main/main.cpp): ultramodern hands over interleaved stereo int16 at
// the rate the game chose, straight out of RDRAM. The samples are already in host order, but RDRAM's
// word swizzle delivers each pair as [R, L], so the channels are swapped (BAR_AUDIO_XFORM 2, the PC
// default). SDL converts from the game's rate to the console's 48 kHz itself.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

#include <SDL.h>

#include "platform.h"

namespace {
    SDL_AudioDeviceID g_device = 0;
    uint32_t g_device_freq = 0;
    constexpr uint32_t kBytesPerFrame = 2 * sizeof(int16_t);
    // While the console's audio is suspended (HOME menu, sleep) the game keeps producing; past this
    // much queued audio new chunks are dropped instead of building up latency.
    constexpr uint32_t kMaxQueuedMs = 250;

    // A chunk that finds the queue empty came too late: the sound had a gap. bar.log says so, at most every five seconds.
    void watch(uint32_t queued_bytes) {
        using Clock = std::chrono::steady_clock;
        static Clock::time_point last{}, said{};
        static int late = 0;
        static double longest = 0.0;
        const Clock::time_point now = Clock::now();
        if (queued_bytes == 0 && last != Clock::time_point{}) {
            late++;
            longest = std::max(longest, std::chrono::duration<double, std::milli>(now - last).count());
        }
        last = now;
        if (late > 0 && now - said >= std::chrono::seconds(5)) {
            std::printf("[bar-nx] audio: the queue ran empty %d times, longest wait for a chunk %.0f ms\n", late, longest);
            said = now;
            late = 0;
            longest = 0.0;
        }
    }
}

bool bar::nx::audio_init() {
    if (SDL_WasInit(SDL_INIT_AUDIO) == 0 && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        std::fprintf(stderr, "[bar-nx] SDL audio init failed: %s\n", SDL_GetError());
        return false;
    }
    return true;
}

void bar::nx::audio_set_frequency(uint32_t frequency) {
    if (frequency == 0 || (g_device != 0 && frequency == g_device_freq)) {
        return;
    }
    if (g_device != 0) {
        SDL_CloseAudioDevice(g_device);
        g_device = 0;
    }
    SDL_AudioSpec want{};
    SDL_AudioSpec have{};
    want.freq = static_cast<int>(frequency);
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    // allowed_changes = 0: SDL resamples to whatever the console's output runs at.
    g_device = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_device == 0) {
        std::fprintf(stderr, "[bar-nx] SDL_OpenAudioDevice(%u Hz) failed: %s\n", frequency, SDL_GetError());
        return;
    }
    g_device_freq = frequency;
    std::printf("[bar-nx] audio: %u Hz stereo\n", frequency);
    SDL_PauseAudioDevice(g_device, 0);
}

void bar::nx::audio_queue_samples(int16_t* samples, size_t sample_count) {
    if (g_device == 0 || samples == nullptr || sample_count < 2) {
        return;
    }
    const uint32_t max_queued_bytes = g_device_freq * kBytesPerFrame * kMaxQueuedMs / 1000;
    const uint32_t queued_bytes = SDL_GetQueuedAudioSize(g_device);
    watch(queued_bytes);
    if (queued_bytes > max_queued_bytes) {
        return;
    }
    static std::vector<int16_t> out;
    out.resize(sample_count & ~static_cast<size_t>(1));
    for (size_t i = 0; i + 1 < sample_count; i += 2) {
        out[i] = samples[i + 1];
        out[i + 1] = samples[i];
    }
    SDL_QueueAudio(g_device, out.data(), static_cast<Uint32>(out.size() * sizeof(int16_t)));
}

size_t bar::nx::audio_frames_remaining() {
    if (g_device == 0) {
        return 0;
    }
    return SDL_GetQueuedAudioSize(g_device) / kBytesPerFrame;
}

void bar::nx::audio_shutdown() {
    if (g_device != 0) {
        SDL_CloseAudioDevice(g_device);
        g_device = 0;
    }
}
