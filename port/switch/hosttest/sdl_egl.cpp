// hosttest/sdl_egl.cpp - the SDL2 subset of port/switch/platform/, on an offscreen EGL context.
//
// Video: one pbuffer surface (the "window") on Mesa's surfaceless EGL platform; the context is
// desktop OpenGL with the version and profile requested through SDL_GL_SetAttribute, as SDL's own
// EGL code creates it on the Switch. Every swap is counted, and a frame is written as a PPM into
// BAR_HOSTTEST_FRAMES (a directory) every BAR_HOSTTEST_FRAME_INTERVAL seconds (default 2).
// Audio: a device that consumes the queue in real time and keeps statistics; BAR_HOSTTEST_AUDIO_OUT
// receives the raw stream (stereo s16 at the game's rate).
// Events: an SDL_QUIT after BAR_HOSTTEST_SECONDS, which exercises the port's exit path.
// Console timing: BAR_HOSTTEST_VSYNC_HZ makes swaps block like vsync, BAR_HOSTTEST_GFX_DELAY_MS adds
// time to every graphics task.
#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <SDL.h>

struct SDL_Window {
    int width;
    int height;
};

namespace {
    const auto g_start = std::chrono::steady_clock::now();

    // The pictures BAR_HOSTTEST_KEYS asks for (libnx_host.cpp): asked on the main thread, taken at the next swaps.
    std::atomic<int> g_picture{-1};
    std::atomic<bool> g_last_picture{false}, g_done{false};
    double seconds_since_start() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
    }

    double env_double(const char* name, double fallback) {
        const char* value = std::getenv(name);
        return (value != nullptr && *value != '\0') ? std::atof(value) : fallback;
    }

    std::string g_error;
    Uint32 g_initialized = 0;
    int g_attributes[SDL_GL_ATTRIBUTE_COUNT] = {
        8, 8, 8, 8, 32, 1, 24, 8, 0, 0, 3, 3, SDL_GL_CONTEXT_PROFILE_CORE,
    };
    int g_swap_interval = 0;

    SDL_Window g_window{0, 0};
    EGLDisplay g_display = EGL_NO_DISPLAY;
    EGLConfig g_config = nullptr;
    EGLSurface g_surface = EGL_NO_SURFACE;

    void set_error(const char* what) {
        char text[160];
        std::snprintf(text, sizeof(text), "%s (EGL error 0x%x)", what, eglGetError());
        g_error = text;
        std::fprintf(stderr, "[hosttest] %s\n", g_error.c_str());
    }

    // ---- frame readback ----------------------------------------------------------------------
    using GetIntegerv = void (*)(unsigned int, int*);
    using BindFramebuffer = void (*)(unsigned int, unsigned int);
    using BindBuffer = void (*)(unsigned int, unsigned int);
    using PixelStorei = void (*)(unsigned int, int);
    using ReadPixels = void (*)(int, int, int, int, unsigned int, unsigned int, void*);
    constexpr unsigned int GL_READ_FRAMEBUFFER = 0x8CA8;
    constexpr unsigned int GL_READ_FRAMEBUFFER_BINDING = 0x8CAA;
    constexpr unsigned int GL_PIXEL_PACK_BUFFER = 0x88EB;
    constexpr unsigned int GL_PIXEL_PACK_BUFFER_BINDING = 0x88ED;
    constexpr unsigned int GL_PACK_ROW_LENGTH = 0x0D02;
    constexpr unsigned int GL_PACK_SKIP_ROWS = 0x0D03;
    constexpr unsigned int GL_PACK_SKIP_PIXELS = 0x0D04;
    constexpr unsigned int GL_PACK_ALIGNMENT = 0x0D05;
    constexpr unsigned int GL_RGBA = 0x1908;
    constexpr unsigned int GL_UNSIGNED_BYTE = 0x1401;

    void dump_frame(const std::string& path) {
        static auto get_integerv = reinterpret_cast<GetIntegerv>(eglGetProcAddress("glGetIntegerv"));
        static auto bind_framebuffer = reinterpret_cast<BindFramebuffer>(eglGetProcAddress("glBindFramebuffer"));
        static auto bind_buffer = reinterpret_cast<BindBuffer>(eglGetProcAddress("glBindBuffer"));
        static auto pixel_storei = reinterpret_cast<PixelStorei>(eglGetProcAddress("glPixelStorei"));
        static auto read_pixels = reinterpret_cast<ReadPixels>(eglGetProcAddress("glReadPixels"));
        const int w = g_window.width;
        const int h = g_window.height;
        int read_fbo = 0, pack_buffer = 0, row_length = 0, skip_rows = 0, skip_pixels = 0, alignment = 4;
        get_integerv(GL_READ_FRAMEBUFFER_BINDING, &read_fbo);
        get_integerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack_buffer);
        get_integerv(GL_PACK_ROW_LENGTH, &row_length);
        get_integerv(GL_PACK_SKIP_ROWS, &skip_rows);
        get_integerv(GL_PACK_SKIP_PIXELS, &skip_pixels);
        get_integerv(GL_PACK_ALIGNMENT, &alignment);
        bind_framebuffer(GL_READ_FRAMEBUFFER, 0);
        bind_buffer(GL_PIXEL_PACK_BUFFER, 0);
        pixel_storei(GL_PACK_ROW_LENGTH, 0);
        pixel_storei(GL_PACK_SKIP_ROWS, 0);
        pixel_storei(GL_PACK_SKIP_PIXELS, 0);
        pixel_storei(GL_PACK_ALIGNMENT, 1);
        std::vector<unsigned char> rgba(static_cast<size_t>(w) * h * 4);
        read_pixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        bind_framebuffer(GL_READ_FRAMEBUFFER, static_cast<unsigned int>(read_fbo));
        bind_buffer(GL_PIXEL_PACK_BUFFER, static_cast<unsigned int>(pack_buffer));
        pixel_storei(GL_PACK_ROW_LENGTH, row_length);
        pixel_storei(GL_PACK_SKIP_ROWS, skip_rows);
        pixel_storei(GL_PACK_SKIP_PIXELS, skip_pixels);
        pixel_storei(GL_PACK_ALIGNMENT, alignment);

        std::FILE* file = std::fopen(path.c_str(), "wb");
        if (file == nullptr) {
            return;
        }
        std::fprintf(file, "P6\n%d %d\n255\n", w, h);
        std::vector<unsigned char> row(static_cast<size_t>(w) * 3);
        for (int y = h - 1; y >= 0; y--) {
            const unsigned char* src = &rgba[static_cast<size_t>(y) * w * 4];
            for (int x = 0; x < w; x++) {
                row[x * 3 + 0] = src[x * 4 + 0];
                row[x * 3 + 1] = src[x * 4 + 1];
                row[x * 3 + 2] = src[x * 4 + 2];
            }
            std::fwrite(row.data(), 1, row.size(), file);
        }
        std::fclose(file);
    }

    // ---- audio sink ------------------------------------------------------------------------------
    std::mutex g_audio_mutex;
    bool g_audio_open = false;
    bool g_audio_paused = true;
    int g_audio_freq = 0;
    double g_audio_queued = 0.0;   // bytes
    double g_audio_last_drain = 0.0;
    uint64_t g_audio_samples = 0;
    uint64_t g_audio_nonzero = 0;
    int g_audio_peak = 0;
    double g_audio_last_report = 0.0;
    std::FILE* g_audio_out = nullptr;

    void drain_locked() {
        const double now = seconds_since_start();
        // As SDL does on the console: want.samples frames of the game's own rate at a time (its Switch driver opens the
        // device at the rate asked for, read from libSDL2.a), and silence for what the queue does not have.
        const double kPull = 1024.0 / (g_audio_freq > 0 ? g_audio_freq : 48000);
        static const bool say = std::getenv("BAR_DBG_AUDIO") != nullptr;
        if (g_audio_paused || !g_audio_open) {
            g_audio_last_drain = now;
            return;
        }
        while (now - g_audio_last_drain >= kPull) {
            g_audio_last_drain += kPull;
            g_audio_queued -= kPull * g_audio_freq * 4.0;
            if (g_audio_queued < 0.0) {
                if (say) std::fprintf(stderr, "[gap] %.3f s, %.1f ms of silence\n", g_audio_last_drain, -g_audio_queued / (g_audio_freq * 4.0) * 1000.0);
                g_audio_queued = 0.0;
            }
        }
    }
}

extern "C" {

int SDL_Init(Uint32 flags) { g_initialized |= flags; return 0; }
int SDL_InitSubSystem(Uint32 flags) { g_initialized |= flags; return 0; }
Uint32 SDL_WasInit(Uint32 flags) { return g_initialized & flags; }
void SDL_Quit(void) {
    g_initialized = 0;
    if (g_display != EGL_NO_DISPLAY) eglTerminate(g_display);
    g_display = EGL_NO_DISPLAY;
}
void SDL_DestroyWindow(SDL_Window*) {}
const char* SDL_GetError(void) { return g_error.c_str(); }

Uint64 SDL_GetTicks64(void) {
    return static_cast<Uint64>(seconds_since_start() * 1000.0);
}

SDL_Window* SDL_CreateWindow(const char*, int, int, int w, int h, Uint32) {
    auto get_platform_display = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
        eglGetProcAddress("eglGetPlatformDisplayEXT"));
    if (get_platform_display != nullptr) {
        g_display = get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    }
    if (g_display == EGL_NO_DISPLAY) {
        g_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    }
    EGLint major = 0, minor = 0;
    if (g_display == EGL_NO_DISPLAY || !eglInitialize(g_display, &major, &minor)) {
        set_error("eglInitialize failed");
        return nullptr;
    }
    eglBindAPI(EGL_OPENGL_API);
    const EGLint config_attributes[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
        EGL_RED_SIZE, g_attributes[SDL_GL_RED_SIZE],
        EGL_GREEN_SIZE, g_attributes[SDL_GL_GREEN_SIZE],
        EGL_BLUE_SIZE, g_attributes[SDL_GL_BLUE_SIZE],
        EGL_ALPHA_SIZE, g_attributes[SDL_GL_ALPHA_SIZE],
        EGL_DEPTH_SIZE, g_attributes[SDL_GL_DEPTH_SIZE],
        EGL_STENCIL_SIZE, g_attributes[SDL_GL_STENCIL_SIZE],
        EGL_NONE,
    };
    EGLint count = 0;
    if (!eglChooseConfig(g_display, config_attributes, &g_config, 1, &count) || count == 0) {
        set_error("no EGL config for a desktop-GL pbuffer");
        return nullptr;
    }
    const EGLint surface_attributes[] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE};
    g_surface = eglCreatePbufferSurface(g_display, g_config, surface_attributes);
    if (g_surface == EGL_NO_SURFACE) {
        set_error("eglCreatePbufferSurface failed");
        return nullptr;
    }
    g_window = SDL_Window{w, h};
    std::fprintf(stderr, "[hosttest] EGL %d.%d, %s; %dx%d pbuffer\n", major, minor,
                 eglQueryString(g_display, EGL_VENDOR), w, h);
    return &g_window;
}

int SDL_GL_SetAttribute(SDL_GLattr attr, int value) {
    if (attr < 0 || attr >= SDL_GL_ATTRIBUTE_COUNT) {
        return -1;
    }
    g_attributes[attr] = value;
    return 0;
}

int SDL_GL_GetAttribute(SDL_GLattr attr, int* value) {
    if (attr < 0 || attr >= SDL_GL_ATTRIBUTE_COUNT) {
        return -1;
    }
    *value = g_attributes[attr];
    return 0;
}

SDL_GLContext SDL_GL_CreateContext(SDL_Window*) {
    // BAR_HOSTTEST_START_DELAY_MS: a slow GLideN64 start (this runs inside RomOpen, on the graphics
    // thread), as on the console, where compiling the stored shaders takes about 14 s.
    const double start_delay_ms = env_double("BAR_HOSTTEST_START_DELAY_MS", 0.0);
    if (start_delay_ms > 0.0) {
        std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(start_delay_ms));
    }
    // The API binding is per thread: GLideN64 creates its context on the gfx thread.
    eglBindAPI(EGL_OPENGL_API);
    const int profile = g_attributes[SDL_GL_CONTEXT_PROFILE_MASK];
    const EGLint context_attributes[] = {
        EGL_CONTEXT_MAJOR_VERSION, g_attributes[SDL_GL_CONTEXT_MAJOR_VERSION],
        EGL_CONTEXT_MINOR_VERSION, g_attributes[SDL_GL_CONTEXT_MINOR_VERSION],
        EGL_CONTEXT_OPENGL_PROFILE_MASK,
        profile == SDL_GL_CONTEXT_PROFILE_COMPATIBILITY ? EGL_CONTEXT_OPENGL_COMPATIBILITY_PROFILE_BIT
                                                        : EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
        EGL_NONE,
    };
    EGLContext context = eglCreateContext(g_display, g_config, EGL_NO_CONTEXT, context_attributes);
    if (context == EGL_NO_CONTEXT) {
        set_error("eglCreateContext failed");
        return nullptr;
    }
    if (!eglMakeCurrent(g_display, g_surface, g_surface, context)) {
        set_error("eglMakeCurrent failed");
        return nullptr;
    }
    using GetString = const unsigned char* (*)(unsigned int);
    auto get_string = reinterpret_cast<GetString>(eglGetProcAddress("glGetString"));
    std::fprintf(stderr, "[hosttest] OpenGL %s (%s)\n", get_string(0x1F02), get_string(0x1F01));
    return context;
}

int SDL_GL_MakeCurrent(SDL_Window*, SDL_GLContext context) {
    if (context == nullptr) {
        return eglMakeCurrent(g_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT) ? 0 : -1;
    }
    return eglMakeCurrent(g_display, g_surface, g_surface, static_cast<EGLContext>(context)) ? 0 : -1;
}

void SDL_GL_DeleteContext(SDL_GLContext context) {
    eglDestroyContext(g_display, static_cast<EGLContext>(context));
}

int SDL_GL_SetSwapInterval(int interval) { g_swap_interval = interval; return 0; }
int SDL_GL_GetSwapInterval(void) { return g_swap_interval; }

void* SDL_GL_GetProcAddress(const char* proc) {
    return reinterpret_cast<void*>(eglGetProcAddress(proc));
}

void SDL_GL_SwapWindow(SDL_Window*) {
    static uint64_t swaps = 0;
    static uint64_t swaps_at_report = 0;
    static double last_report = 0.0;
    static double next_frame_dump = 0.0;
    static const char* frames_dir = std::getenv("BAR_HOSTTEST_FRAMES");
    static const double dump_interval = env_double("BAR_HOSTTEST_FRAME_INTERVAL", 2.0);
    const double now = seconds_since_start();
    swaps++;
    // BAR_HOSTTEST_BURST="from:to": every picture between the two seconds, also when nothing new was drawn.
    static double burst_from = 0.0, burst_to = 0.0;
    static const bool burst = [] {
        const char* const text = std::getenv("BAR_HOSTTEST_BURST");
        return text != nullptr && std::sscanf(text, "%lf:%lf", &burst_from, &burst_to) == 2;
    }();
    if (burst && frames_dir != nullptr && now >= burst_from && now < burst_to) {
        char path[512];
        std::snprintf(path, sizeof(path), "%s/burst_%08.3f.ppm", frames_dir, now);
        dump_frame(path);
    }
    static int waited = 0;
    if (const int number = g_picture.load(); number >= 0 && ++waited > 1) {      // a whole one after the request
        if (frames_dir != nullptr) {
            char path[512];
            std::snprintf(path, sizeof(path), "%s/key_%02d.ppm", frames_dir, number);
            dump_frame(path);
        }
        waited = 0;
        g_picture = -1;
        if (g_last_picture) g_done = true;
    }
    if (frames_dir != nullptr && *frames_dir != '\0' && now >= next_frame_dump) {
        next_frame_dump = now + dump_interval;
        char path[512];
        std::snprintf(path, sizeof(path), "%s/frame_%06.1f.ppm", frames_dir, now);
        dump_frame(path);
    }
    if (now - last_report >= 5.0) {
        std::fprintf(stderr, "[hosttest] t=%.0f s: %.1f presents/s\n", now,
                     (swaps - swaps_at_report) / (now - last_report));
        last_report = now;
        swaps_at_report = swaps;
    }
    eglSwapBuffers(g_display, g_surface);
    // BAR_HOSTTEST_VSYNC_HZ: block like a vsynced swap on a display refreshing at that rate (the
    // console presents with swap interval 1; this pbuffer never blocks on its own).
    static const double vsync_hz = env_double("BAR_HOSTTEST_VSYNC_HZ", 0.0);
    if (vsync_hz > 0.0 && g_swap_interval != 0) {
        const double period = 1.0 / vsync_hz;
        const double t = seconds_since_start();
        const double next_refresh = (std::floor(t / period) + 1.0) * period;
        std::this_thread::sleep_for(std::chrono::duration<double>(next_refresh - t));
    }
}

extern "C" void bar_hosttest_picture(int number, bool last) {
    g_last_picture = last;
    g_picture = number;
}

// BAR_HOSTTEST_GFX_DELAY_MS: extra time per graphics task, standing in for a slower GPU.
extern "C" void bar_hosttest_after_dl() {
    static const double delay_ms = env_double("BAR_HOSTTEST_GFX_DELAY_MS", 0.0);
    if (delay_ms > 0.0) {
        std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(delay_ms));
    }
    // One long stall of the graphics thread, as the console's HOME menu or a slow shader save
    // gives: BAR_HOSTTEST_STALL_AT seconds into the run, for BAR_HOSTTEST_STALL_MS.
    static const double stall_at = env_double("BAR_HOSTTEST_STALL_AT", 0.0);
    static const double stall_ms = env_double("BAR_HOSTTEST_STALL_MS", 0.0);
    static bool stalled = false;
    if (!stalled && stall_ms > 0.0 && seconds_since_start() >= stall_at) {
        stalled = true;
        std::fprintf(stderr, "[hosttest] stalling the graphics thread for %.0f ms\n", stall_ms);
        std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(stall_ms));
    }
}

int SDL_PollEvent(SDL_Event* event) {
    static const double run_seconds = env_double("BAR_HOSTTEST_SECONDS", 0.0);
    static bool sent_quit = false;
    if (!sent_quit && (g_done || (run_seconds > 0.0 && seconds_since_start() >= run_seconds))) {
        sent_quit = true;
        event->type = SDL_QUIT;
        return 1;
    }
    return 0;
}

SDL_AudioDeviceID SDL_OpenAudioDevice(const char*, int, const SDL_AudioSpec* desired, SDL_AudioSpec* obtained, int) {
    std::lock_guard<std::mutex> lock(g_audio_mutex);
    g_audio_open = true;
    g_audio_paused = true;
    g_audio_freq = desired->freq;
    g_audio_queued = 0.0;
    g_audio_last_drain = seconds_since_start();
    if (obtained != nullptr) {
        *obtained = *desired;
    }
    const char* out = std::getenv("BAR_HOSTTEST_AUDIO_OUT");
    if (out != nullptr && *out != '\0' && g_audio_out == nullptr) {
        g_audio_out = std::fopen(out, "wb");
    }
    std::fprintf(stderr, "[hosttest] audio device opened at %d Hz\n", desired->freq);
    return 1;
}

void SDL_CloseAudioDevice(SDL_AudioDeviceID) {
    std::lock_guard<std::mutex> lock(g_audio_mutex);
    g_audio_open = false;
    if (g_audio_out != nullptr) {
        std::fflush(g_audio_out);
    }
}

void SDL_PauseAudioDevice(SDL_AudioDeviceID, int pause_on) {
    std::lock_guard<std::mutex> lock(g_audio_mutex);
    drain_locked();
    g_audio_paused = pause_on != 0;
}

int SDL_QueueAudio(SDL_AudioDeviceID, const void* data, Uint32 len) {
    std::lock_guard<std::mutex> lock(g_audio_mutex);
    drain_locked();
    // BAR_DBG_AUDIO=<ms>: every chunk that came when less than this was left; 0 left is a gap in the sound.
    static const double low = std::getenv("BAR_DBG_AUDIO") != nullptr ? std::atof(std::getenv("BAR_DBG_AUDIO")) : 0.0;
    static double last_chunk = 0.0;
    const double left_ms = g_audio_queued / (g_audio_freq * 4.0) * 1000.0, at = seconds_since_start();
    if (low > 0.0 && left_ms < low) {
        timespec real{};
        clock_gettime(CLOCK_MONOTONIC, &real);
        std::fprintf(stderr, "[queue] %ld.%03ld %.1f ms left, %.1f ms after the last chunk, %u frames\n", (long)real.tv_sec, real.tv_nsec / 1000000,
                     left_ms, (at - last_chunk) * 1000.0, len / 4);
    }
    last_chunk = at;
    g_audio_queued += len;
    const int16_t* samples = static_cast<const int16_t*>(data);
    for (Uint32 i = 0; i < len / 2; i++) {
        const int magnitude = samples[i] < 0 ? -samples[i] : samples[i];
        if (magnitude > g_audio_peak) g_audio_peak = magnitude;
        if (samples[i] != 0) g_audio_nonzero++;
    }
    g_audio_samples += len / 2;
    if (g_audio_out != nullptr) {
        std::fwrite(data, 1, len, g_audio_out);
    }
    const double now = seconds_since_start();
    if (now - g_audio_last_report >= 5.0) {
        std::fprintf(stderr, "[hosttest] audio: %llu samples so far, %llu non-zero, peak %d, queued %.0f ms\n",
                     static_cast<unsigned long long>(g_audio_samples),
                     static_cast<unsigned long long>(g_audio_nonzero), g_audio_peak,
                     g_audio_queued / (g_audio_freq * 4.0) * 1000.0);
        g_audio_last_report = now;
        g_audio_peak = 0;
    }
    return 0;
}

Uint32 SDL_GetQueuedAudioSize(SDL_AudioDeviceID) {
    std::lock_guard<std::mutex> lock(g_audio_mutex);
    drain_locked();
    return static_cast<Uint32>(g_audio_queued);
}

} // extern "C"
