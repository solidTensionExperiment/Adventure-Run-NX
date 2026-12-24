// platform/platform.h - declarations shared by the Switch platform layer (port/switch/platform/).
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "language.h"
#include "ultramodern/renderer_context.hpp"

struct SDL_Window;

namespace bar::nx {

inline const char* const kPortVersion = "1.1.10";

// Everything the port reads or writes on the SD card lives here: the ROM the user supplies, the
// validated ROM copy librecomp keeps, Controller Pak files, logs, settings and the shader cache.
inline std::filesystem::path& data_dir_ref() {
    static std::filesystem::path dir = "sdmc:/switch/adventurerunnx";
    return dir;
}
inline const std::filesystem::path& data_dir() { return data_dir_ref(); }

// Options > Video > More Options: kept twice, for handheld mode and for the dock; the one that applies changes with the
// console (settings_switch.cpp).
enum VideoMode { kHandheldMode = 0, kDockedMode = 1, kVideoModes = 2 };
struct VideoSettings {
    // GLideN64 UseNativeResolutionFactor: N times the N64's 320x240 (3 = 960x720, the height of the
    // 720p screen), 0 = the screen's resolution.
    int resolution = 2;
    // The most frames a second of a race, a battle or a demo: 30, 45 or 60 (os_unimpl_stubs.cpp, bar_frame_length).
    int frame_rate = 60;
    // 1 = races in GLideN64's 16:9 mode (the menus stay as below); needs resolution 1 or more.
    // PORT-NOTES.md, "Widescreen races".
    int widescreen = 1;
    // Smooths the edges of the 3D scene: 0 = off, 1 = low, 2 = medium, 3 = high (anti_alias.cpp).
    int antialias = 2;
    // 1 = use <data dir>/hd_textures.bin when it is there (scripts/make-hd-textures.py).
    int hd_textures = 1;
    // A beta. The picture as on an old television, or clearer: 0 = off, 1 to 5 (screen_filter.cpp).
    int shader = 0;
    // Of the finished picture, not of the console's screen: 0 to 10, 5 = as the game draws it (screen_filter.cpp).
    int brightness = 5;
    int contrast = 5;
};

// sdmc:/switch/adventurerunnx/settings.ini, written with defaults on the first run.
struct Settings {
    VideoSettings video[kVideoModes] = {{.resolution = 2}, {.resolution = 4}};
    // 16:9 races: 1 = the HUD pinned to the screen's side edges, 0 = the HUD in the middle 4:3.
    int hud_edges = 1;
    // The menus (and races with widescreen=0): 0 = the original 4:3 picture, 1 = stretched to 16:9.
    int stretch = 0;
    // 1 = raise the CPU to 1785 MHz (the console's own boost-mode clock) while the game runs.
    int cpu_boost = 1;
    // Handheld mode: 1 = the CPU's and the GPU's clocks follow the load (clocks_switch.cpp).
    int auto_clock = 1;
    // 1 = look for a newer version of the port when the game starts (updater_switch.cpp).
    int update_check = 1;
    int portuguese = 0, spanish = 0;
    int game_language = 0;      // the last one chosen in the game, which forgets it: for the tips of the next start
    // GLideN64 bilinearMode: 1 = standard bilinear filtering, 0 = N64 3-point filtering.
    int bilinear = 1;
    // 1 = swap N64 A/B onto the Switch's B/A buttons (by position instead of by label).
    int swap_ab = 0;
    // Each player's vibration in percent (the N64's Rumble Pak), 0 = off.
    int rumble_1 = 100, rumble_2 = 100, rumble_3 = 100, rumble_4 = 100;
    // How far away things are still drawn, in percent of the N64's (src/main/bar_frustum.cpp).
    int draw_distance = 150;
    // "gliden64.<Option>=<integer>" lines: any GLideN64 option (Video-GLideN64 section) set over the
    // port's own values, for trying one on the console without a new build.
    std::vector<std::pair<std::string, int>> gliden64;
};
const Settings& settings();
void load_settings();
// What of it can change while the game runs, from the game's menus and the port's (any thread; settings() keeps what the
// game started with until the main thread saves the change). The picture's are those of the mode the console is in.
VideoMode video_mode();
// Main thread: whether the console has been put into the dock or taken out of it.
void video_mode_poll();
int resolution_now();
int frame_rate_now();
void set_frame_rate(int frames);
int rumble_now(int port);
void set_rumble(int port, int percent);
constexpr int kAntialiasLevels = 4;     // off, low, medium, high
int antialias_now();
void set_antialias(int level);
bool hd_textures_now();
bool widescreen_now();
void set_widescreen(bool on);
void set_hd_textures(bool on);
bool auto_clock_now();
void set_auto_clock(bool on);
// Goes up with every change of what the picture costs.
unsigned video_changes();
// The version the player does not want to be asked about again, "" for none; a newer one is asked about (any thread).
std::string update_refused();
void refuse_update(const std::string& version);
// A moment of vibration at the player's strength (input_switch.cpp, main thread).
void rumble_test(int port);
// Stops the vibration, and keeps it off until called with false (input_switch.cpp, main thread).
void rumble_silence(bool silent);
// Main thread, a few times a second: writes settings.ini after a change in the game's menu.
void settings_poll();

// The SDL window (created on the main thread in create_window, used by GLideN64 on the gfx thread).
extern SDL_Window* window;
// Main thread: SDL's video and the window, once (main_switch.cpp).
bool open_window();
// The OpenGL context, once; current on the calling thread when it is made (core_switch.cpp).
bool make_gl_context();
// How long the last display list took (render_gliden64.cpp, graphics thread).
double last_draw_ms();
bool driving_now();
bool race_now();        // the same, paused or not
int screen_width();
int screen_height();

// GLideN64 behind ultramodern's RendererContext (platform/render_gliden64.cpp).
std::unique_ptr<ultramodern::renderer::RendererContext> create_render_context(
    uint8_t* rdram, ultramodern::renderer::WindowHandle window_handle, bool developer_mode);
// Seeds GLideN64's in-memory configuration (platform/core_switch.cpp).
void seed_gliden64_config();
// Saves GLideN64's compiled-shader storage when it changed (platform/gliden64_glue.cpp).
void save_gliden64_shaders();
// Logs the OpenGL version and how GLideN64 started (platform/gliden64_glue.cpp).
void log_gliden64_info(double rom_open_ms);
// GLideN64's AspectRatio mode, changed between frames (platform/gliden64_glue.cpp).
void set_gliden64_aspect(int aspect);
// GLideN64's resolution, N times the N64's, changed between frames (platform/gliden64_glue.cpp).
void set_gliden64_resolution(int factor);
// Around a display list: whether its 3D scene gets the crack fill and the anti-aliasing once it is
// complete (gliden64_glue.cpp, crack_fill.cpp, anti_alias.cpp).
void begin_gliden64_scene(bool cracks, int antialias);
// gl_batch.cpp: sends the draws kept back; the gl: line of bar.log.
void gl_batch_flush();
void gl_batch_report(uint32_t frames);
double gl_batch_ms();
void end_gliden64_scene();
// log_switch.cpp: bar.log goes to the card from the main thread. open: the file. take_streams: stdout and stderr
// into the ring; false when they stay as they are. from_main_thread: from now on log_flush() is called regularly.
void log_open(int file);
bool log_take_streams();
void log_from_main_thread();
void log_flush();
long log_write(const char* data, size_t size);
// "Loading" in place of the frame about to be presented, until the game draws (loading_screen.cpp).
bool loading_frame();
// The start-up notice (disclaimer_switch.cpp). begin: opens the window and shows it, and from now on it waits for
// its button on a thread of its own while the game loads; false when the system asked the game to close
// (without a ROM there is nothing to load, and it waits itself). From GLideN64's start on loading_screen.cpp shows the
// same picture in the same window, for as long as notice_picture() gives it (1280x720 RGBA, top row first; null
// once the button was pressed).
bool notice_begin();
void draw_first_picture(const uint32_t* pixels);    // loading_screen.cpp
bool notice_pending();
const uint32_t* notice_picture();
// The picture and the tips behind "Loading" (loading_tips.cpp). picture: on the gfx thread, 1280x720 RGBA, top row first;
// `changed` when the rows from kPanelRow on are new since the last call; free, once the game draws. shown: the notice's button was
// pressed. step: -1 or 1, another tip. skip: A or +, when everything is loaded. wait: from now on everything is loaded;
// returns when the game may start.
constexpr int kPictureWidth = 1280, kPictureHeight = 720, kPanelRow = 490;
const uint32_t* loading_picture(bool* changed);
void loading_picture_free();
void loading_shown();
void loading_step(int direction);
void loading_skip();
void loading_wait();
bool loading_over();
// Pin the race HUD to the side edges (GLideN64 patch, GraphicsDrawer.cpp). gliden64_glue.cpp.
void set_gliden64_hud_anchor(bool on, bool battle, bool race43);
// Animated 4:3 <-> 16:9: the picture t of the way to 16:9 (gliden64_glue.cpp).
void set_gliden64_blend(float t);
// The same picture is presented again; the HD textures on or off (gliden64_glue.cpp).
void show_gliden64_again();
void use_hd_textures(bool on, const std::string& path);
// Share of the middle row of the next frame that is not black, read on the gfx thread before the
// present (gliden64_glue.cpp); -1 when it cannot be read.
int sample_picture_lit_percent();
// The aspect mode the screen should have now: 16:9 "adjust" while racing (settings widescreen=1 and
// a resolution of 1x or more), the menus' mode otherwise (platform/render_gliden64.cpp).
int wanted_gliden64_aspect();
// Where GLideN64's display-list interpreter is: fills `stack` (18 entries) with the return
// addresses of nested lists and the current read position, returns the nesting depth
// (platform/gliden64_glue.cpp).
uint32_t gliden64_dl_position(uint32_t* stack);

// Set once the VI thread has ticked and the renderer presented: the game may start.
bool vi_ticked();
void mark_vi_ticked();

// Input (platform/input_switch.cpp). poll() runs on the main thread; the getters are lock-free and
// may be called from any thread (the game thread reads them through the SI stub).
void input_init();
void input_poll();
bool input_port_connected(int port);
uint16_t input_buttons(int port);
void input_stick(int port, int8_t* x, int8_t* y);
// The port's menu asks for the end of the game; update_gfx does it.
void input_request_exit();
bool input_exit_requested();

// The end of the program by way of the loader, which starts it again (restart_switch.cpp). begin: main thread, tells the runtime to stop;
// recomp::start returns then. finish: closes what is still open and hands over; it only returns when that is not safe, and `leave` is
// also called when stopping takes too long.
void restart_begin(void (*leave)(const char* why));
bool restarting();
void restart_finish();
// The window and its OpenGL context, when no other thread uses them any more (core_switch.cpp).
void close_window();
void log_close();

// Audio (platform/audio_switch.cpp).
bool audio_init();
void audio_shutdown();
void audio_queue_samples(int16_t* samples, size_t sample_count);
size_t audio_frames_remaining();
void audio_set_frequency(uint32_t frequency);

// The CPU's and the GPU's clocks (platform/clocks_switch.cpp).
void clocks_start();
void clocks_restore();
// Called when the game loses (HOME menu, sleep) or regains focus.
void clocks_focus(bool in_focus);
// sys-clk sets them for this title, so the port leaves them alone.
bool clocks_taken();
// How many pictures of the game have been drawn since the start (render_gliden64.cpp, any thread).
uint32_t drawn_frames();

} // namespace bar::nx
