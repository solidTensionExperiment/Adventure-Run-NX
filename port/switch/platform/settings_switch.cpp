// platform/settings_switch.cpp - sdmc:/switch/BeetleAdventureRacing/settings.ini.
//
// A plain key=value file. Missing keys keep their defaults (platform.h), unknown keys are ignored,
// and the file is rewritten with every key on each start, so new options show up in it - and when the
// game's own menus change one (src/main/bar_menus.cpp).
//
// What the picture looks like is there twice, "handheld.<key>" and "docked.<key>": the console's mode says which one
// applies and which one the menus show and change.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>

#include <switch.h>

#include "platform.h"
#include "platform_filters.h"

extern "C" void bar_set_draw_distance(float scale);     // src/main/bar_frustum.cpp

namespace {
    bar::nx::Settings g_settings;
    // What can change while the game runs, as it is now, and whether the file still has the value before (the game's
    // thread or the port's menu sets them, the main thread saves).
    std::atomic<int> g_video[bar::nx::kVideoModes][8];      // in the order of kVideoKeys
    std::atomic<int> g_mode{bar::nx::kHandheldMode};
    std::atomic<int> g_rumble[4]{{100}, {100}, {100}, {100}};
    std::atomic<int> g_rumble_on[4]{{100}, {100}, {100}, {100}};     // the last one above 0, for X in the game
    std::atomic<bool> g_auto_clock{true};
    std::atomic<int> g_translation{0};      // 1 Portuguese, 2 Spanish
    std::atomic<int> g_game_language{0};
    std::atomic<unsigned> g_video_changes{0};
    std::atomic<bool> g_unsaved{false};

    // A setting that costs or saves time: the clocks look closer for a while (clocks_switch.cpp).
    void video_changed() {
        g_video_changes.fetch_add(1, std::memory_order_relaxed);
        g_unsaved.store(true);
    }

    struct Key {
        const char* name;
        int bar::nx::Settings::* field;
        int min;
        int max;
        const char* help;
    };

    const Key kKeys[] = {
        {"hud_edges", &bar::nx::Settings::hud_edges, 0, 1,
         "16:9 races: 1 = the HUD at the screen edges, 0 = the HUD in the middle 4:3"},
        {"stretch", &bar::nx::Settings::stretch, 0, 1, "Menus: 0 = original 4:3 picture, 1 = stretched to fill the screen"},
        {"cpu_boost", &bar::nx::Settings::cpu_boost, 0, 1, "1 = run the CPU at 1785 MHz while playing; in handheld mode only with auto_clock=0"},
        {"auto_clock", &bar::nx::Settings::auto_clock, 0, 1,
         "Handheld mode only: 1 = the CPU's and the GPU's clocks follow what the game needs, 0 = they do not; sys-clk goes"
         " first when it sets them for this title. Also in Options, More Options"},
        {"bilinear", &bar::nx::Settings::bilinear, 0, 1, "1 = standard bilinear filtering, 0 = N64 3-point"},
        {"swap_ab", &bar::nx::Settings::swap_ab, 0, 1, "1 = swap the A and B buttons"},
        {"rumble_1", &bar::nx::Settings::rumble_1, 0, 100,
         "Vibration, as with a Rumble Pak, of player 1: strength in percent, 0 = off. Also in the port's menu (- and + for a second)"},
        {"rumble_2", &bar::nx::Settings::rumble_2, 0, 100, "The same for player 2"},
        {"rumble_3", &bar::nx::Settings::rumble_3, 0, 100, "The same for player 3"},
        {"rumble_4", &bar::nx::Settings::rumble_4, 0, 100, "The same for player 4"},
        {"update_check", &bar::nx::Settings::update_check, 0, 1,
         "1 = look for a newer version on GitHub when the game starts, if the console is online; nothing is downloaded without asking"},
        {"portuguese", &bar::nx::Settings::portuguese, 0, 1,
         "1 = Portuguese (Brazil) instead of English; also in Options, Language"},
        {"spanish", &bar::nx::Settings::spanish, 0, 1, "1 = Spanish instead of English; also in Options, Language"},
        {"game_language", &bar::nx::Settings::game_language, 0, 2,
         "Written by the game, for the tips at the start: its own language, 0 = English, 1 = German, 2 = French"},
        {"draw_distance", &bar::nx::Settings::draw_distance, 100, 200,
         "How far away trees, fences and hills appear, in percent: 100 = as on the N64; more costs speed"},
    };

    enum { kResolution, kFrameRate, kWidescreen, kAntialias, kHdTextures, kShader, kBrightness, kContrast, kVideoKeyCount };
    struct VideoKey {
        const char* name;
        int bar::nx::VideoSettings::* field;
        int min, max;
        const char* help;
    };
    const VideoKey kVideoKeys[kVideoKeyCount] = {
        {"resolution", &bar::nx::VideoSettings::resolution, 0, 4,
         "Rendering resolution: 1 = Low, N64 320x240 (fastest), 2 = Medium, 640x480, 3 = High, 960x720, 4 = Very High, 1280x960;"
         " only here: 0 = the screen's"},
        {"frame_rate", &bar::nx::VideoSettings::frame_rate, 30, 60, "The most frames a second in races and battles: 30, 45 or 60"},
        {"widescreen", &bar::nx::VideoSettings::widescreen, 0, 1,
         "1 = races, battles, intro and demo in 16:9 (the menus stay as above), 0 = everything in the original 4:3"},
        {"antialias", &bar::nx::VideoSettings::antialias, 0, bar::nx::kAntialiasLevels - 1,
         "Smooth edges of the 3D picture: 0 = off, 1 = Low, 2 = Medium, 3 = High"},
        {"hd_textures", &bar::nx::VideoSettings::hd_textures, 0, 1, "1 = use the HD textures in hd_textures.bin when it is there"},
        {"shader", &bar::nx::VideoSettings::shader, 0, bar::nx::kScreenFilters - 1,
         "Beta, it can cause glitches and slowdowns: 0 = off, 1 = PVM Monitor, 2 = CRT TV, 3 = Curved CRT, 4 = Composite Video,"
         " 5 = HD Vivid"},
        {"brightness", &bar::nx::VideoSettings::brightness, 0, bar::nx::kPictureMost,
         "Of the game's picture alone, whatever the console's own screen brightness is: 0 to 10, 5 = as the game draws it"},
        {"contrast", &bar::nx::VideoSettings::contrast, 0, bar::nx::kPictureMost, "The same for the contrast"},
    };
    static_assert(std::size(g_video[0]) == kVideoKeyCount);
    const char* const kModeNames[bar::nx::kVideoModes] = {"handheld", "docked"};

    std::atomic<int>& video(int key) { return g_video[g_mode.load(std::memory_order_relaxed)][key]; }
    int video_now(int key) { return video(key).load(std::memory_order_relaxed); }
    void set_video(int key, int value) {
        video(key).store(value, std::memory_order_relaxed);
        video_changed();
    }
    int near_rate(int frames) { return frames < 38 ? 30 : frames < 53 ? 45 : 60; }
    int console_mode() {
        return appletGetOperationMode() == AppletOperationMode_Handheld ? bar::nx::kHandheldMode : bar::nx::kDockedMode;
    }

    // The old Wheel pattern's two keys, until 1.1.3: the profile that comes from it gets them (src/main/bar_controller.cpp).
    int g_wheel_angle = 25, g_wheel_invert = 0;

    int bar::nx::Settings::* const kRumble[4] = {&bar::nx::Settings::rumble_1, &bar::nx::Settings::rumble_2,
                                                 &bar::nx::Settings::rumble_3, &bar::nx::Settings::rumble_4};

    // "controls.<switch|n64>.<player>=<numbers in hex>": the profile, the three Custom maps and the gyro of each profile
    // (src/main/bar_controller.cpp). Until 1.1.3 there were ten numbers, with one map.
    std::mutex g_refused_mutex;
    std::string g_refused;      // "update_refused"
    std::mutex g_controls_mutex;
    std::map<std::string, std::string> g_controls;
    const std::string kControlsPrefix = "controls.";
    std::string controls_name(int kind, int port) {
        return kControlsPrefix + (kind != 0 ? "n64." : "switch.") + std::to_string(port + 1);
    }

    std::string trim(const std::string& s) {
        const size_t begin = s.find_first_not_of(" \t\r\n");
        if (begin == std::string::npos) {
            return {};
        }
        const size_t end = s.find_last_not_of(" \t\r\n");
        return s.substr(begin, end - begin + 1);
    }

    // The file is rewritten with every key on each start, so a changed default never reached an
    // existing file. settings_version says which defaults the file was written with; keys whose
    // default changed after that version are not read from it (once: the rewrite stamps the current
    // version). Version 2 (0.5.0): widescreen 0 -> 1. Version 3 (0.5.4): wheel_angle 40 -> 25, for
    // files that still have the 40. Version 4 (0.5.9): rumble and vibration became one strength a player.
    // Version 5 (1.1.1): the shaders are back; a choice from before 1.0, not seen since, is not brought back.
    // Version 6 (1.1.4): the picture's keys are there twice, with defaults of their own; the single ones of before are not read.
    // Version 7 (1.1.5): handheld.resolution 3 -> 2; antialias has levels, and the 1 of before is Medium, 2.
    constexpr int kSettingsVersion = 7;

    void write_file() {
        std::ofstream out(bar::nx::data_dir() / "settings.ini", std::ios::trunc);
        if (!out) {
            return;
        }
        out << "# Adventure Run NX. Changes apply on the next start.\n";
        out << "settings_version=" << kSettingsVersion << "\n";
        for (const Key& key : kKeys) {
            out << "\n# " << key.help << "\n" << key.name << "=" << g_settings.*key.field << "\n";
        }
        out << "\n# The picture, for handheld mode and for the dock; also in Options > Video > More Options and in the port's menu,\n"
               "# where the ones of the mode the console is in are shown.\n";
        for (const VideoKey& key : kVideoKeys) {
            out << "\n# " << key.help << "\n";
            for (int mode = 0; mode < bar::nx::kVideoModes; mode++) {
                out << kModeNames[mode] << "." << key.name << "=" << g_settings.video[mode].*key.field << "\n";
            }
        }
        out << "\n# The version that is not to be offered again\nupdate_refused=" << bar::nx::update_refused() << "\n";
        out << "\n# Any GLideN64 option over the port's value, one per line: gliden64.<Option>=<integer>\n";
        for (const auto& [name, value] : g_settings.gliden64) {
            out << "gliden64." << name << "=" << value << "\n";
        }
        std::lock_guard lock{g_controls_mutex};
        if (!g_controls.empty()) {
            out << "\n# Options > Controller for each kind of controller: the profile, the Custom buttons and the gyro\n";
        }
        for (const auto& [name, value] : g_controls) {
            out << name << "=" << value << "\n";
        }
    }
}

namespace {
    void log_video(int mode, const char* what) {
        std::string line;
        for (int key = 0; key < kVideoKeyCount; key++) {
            line += std::string(" ") + kVideoKeys[key].name + "=" + std::to_string(g_video[mode][key].load(std::memory_order_relaxed));
        }
        std::printf("[bar-nx] settings: %s:%s%s\n", kModeNames[mode], line.c_str(), what);
    }
}

const bar::nx::Settings& bar::nx::settings() {
    return g_settings;
}

// The notice is drawn before anything else, the log included.
void bar::nx::load_language() {
    std::ifstream in(data_dir() / "settings.ini");
    for (std::string line; std::getline(in, line);) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string name = trim(line.substr(0, eq));
        const int value = std::atoi(line.c_str() + eq + 1);
        if (name == "portuguese" && value != 0) g_translation.store(1);
        if (name == "spanish" && value != 0 && g_translation.load() == 0) g_translation.store(2);
        if (name == "game_language") g_game_language.store(std::clamp(value, 0, 2));
    }
}

void bar::nx::load_settings() {
    const std::filesystem::path path = data_dir() / "settings.ini";
    int fileVersion = 1;
    bool vibration = true;      // until version 3
    {
        std::ifstream in(path);
        std::string line;
        while (std::getline(in, line)) {
            line = trim(line);
            if (line.empty() || line[0] == '#' || line[0] == ';') {
                continue;
            }
            const size_t eq = line.find('=');
            if (eq == std::string::npos) {
                continue;
            }
            const std::string name = trim(line.substr(0, eq));
            const std::string value = trim(line.substr(eq + 1));
            if (name == "settings_version") {
                fileVersion = std::atoi(value.c_str());
                continue;
            }
            if (name == "wheel_angle" && !value.empty()) {      // 40 was the default before version 3
                const int angle = std::atoi(value.c_str());
                if (fileVersion >= 3 || angle != 40) g_wheel_angle = angle;
                continue;
            }
            if (name == "update_refused") {
                std::lock_guard lock{g_refused_mutex};
                g_refused = value;
                continue;
            }
            if (name == "wheel_invert") {
                g_wheel_invert = std::atoi(value.c_str());
                continue;
            }
            if (fileVersion < 4 && !value.empty() && name == "rumble") {
                for (const auto field : kRumble) g_settings.*field = std::clamp(std::atoi(value.c_str()), 0, 100);
                continue;
            }
            if (fileVersion < 4 && name == "vibration") {
                vibration = std::atoi(value.c_str()) != 0;
                continue;
            }
            const size_t dot = name.find('.');
            for (int mode = 0; mode < kVideoModes && dot != std::string::npos && !value.empty(); mode++) {
                if (name.compare(0, dot, kModeNames[mode]) != 0) continue;
                for (const VideoKey& key : kVideoKeys) {
                    if (name.compare(dot + 1, std::string::npos, key.name) == 0) {
                        int v = std::atoi(value.c_str());
                        if (fileVersion < 7) {
                            if (mode == kHandheldMode && key.field == &VideoSettings::resolution) continue;
                            if (key.field == &VideoSettings::antialias) v = v != 0 ? 2 : 0;
                        }
                        g_settings.video[mode].*key.field = std::clamp(v, key.min, key.max);
                    }
                }
            }
            if (name.compare(0, kControlsPrefix.size(), kControlsPrefix) == 0) {
                std::lock_guard lock{g_controls_mutex};
                g_controls[name] = value;
                continue;
            }
            static const std::string kGliden64Prefix = "gliden64.";
            if (name.compare(0, kGliden64Prefix.size(), kGliden64Prefix) == 0 && name.size() > kGliden64Prefix.size() &&
                !value.empty()) {
                g_settings.gliden64.emplace_back(name.substr(kGliden64Prefix.size()), std::atoi(value.c_str()));
                continue;
            }
            for (const Key& key : kKeys) {
                if (name == key.name && !value.empty()) {
                    int v = std::atoi(value.c_str());
                    if (v < key.min) v = key.min;
                    if (v > key.max) v = key.max;
                    g_settings.*key.field = v;
                }
            }
        }
    }
    g_mode.store(console_mode(), std::memory_order_relaxed);
    for (int mode = 0; mode < kVideoModes; mode++) {
        VideoSettings& v = g_settings.video[mode];
        v.frame_rate = near_rate(v.frame_rate);
        for (int key = 0; key < kVideoKeyCount; key++) g_video[mode][key].store(v.*kVideoKeys[key].field, std::memory_order_relaxed);
    }
    for (int port = 0; port < 4; port++) {
        int& strength = g_settings.*kRumble[port];
        if (strength > 0) g_rumble_on[port].store(strength, std::memory_order_relaxed);
        if (!vibration) strength = 0;
        g_rumble[port].store(strength, std::memory_order_relaxed);
    }
    g_auto_clock.store(g_settings.auto_clock != 0, std::memory_order_relaxed);
    g_translation.store(g_settings.portuguese != 0 ? 1 : g_settings.spanish != 0 ? 2 : 0, std::memory_order_relaxed);
    g_game_language.store(g_settings.game_language, std::memory_order_relaxed);
    write_file();
    std::printf("[bar-nx] settings: hud_edges=%d stretch=%d cpu_boost=%d auto_clock=%d bilinear=%d swap_ab=%d rumble=%d/%d/%d/%d"
                " draw_distance=%d (file version %d)\n",
                g_settings.hud_edges, g_settings.stretch, g_settings.cpu_boost, g_settings.auto_clock, g_settings.bilinear, g_settings.swap_ab,
                g_settings.rumble_1, g_settings.rumble_2, g_settings.rumble_3, g_settings.rumble_4, g_settings.draw_distance, fileVersion);
    for (int mode = 0; mode < kVideoModes; mode++) log_video(mode, mode == video_mode() ? " (now)" : "");
    bar_set_draw_distance(g_settings.draw_distance / 100.0f);
    for (const auto& [name, value] : g_settings.gliden64) {
        std::printf("[bar-nx] settings: gliden64.%s=%d\n", name.c_str(), value);
    }
}

std::string bar::nx::update_refused() {
    std::lock_guard lock{g_refused_mutex};
    return g_refused;
}

void bar::nx::refuse_update(const std::string& version) {
    {
        std::lock_guard lock{g_refused_mutex};
        g_refused = version;
    }
    g_unsaved.store(true);
}

int bar::nx::rumble_now(int port) {
    return g_rumble[port].load(std::memory_order_relaxed);
}

void bar::nx::set_rumble(int port, int percent) {
    if (percent > 0) g_rumble_on[port].store(percent, std::memory_order_relaxed);
    g_rumble[port].store(percent, std::memory_order_relaxed);
    g_unsaved.store(true);
}

bar::nx::VideoMode bar::nx::video_mode() {
    return (VideoMode)g_mode.load(std::memory_order_relaxed);
}

void bar::nx::video_mode_poll() {
    const int mode = console_mode();
    if (g_mode.exchange(mode, std::memory_order_relaxed) == mode) return;
    log_video(mode, " (the console's mode has changed)");
    g_video_changes.fetch_add(1, std::memory_order_relaxed);
}

int bar::nx::antialias_now() { return video_now(kAntialias); }
void bar::nx::set_antialias(int level) { set_video(kAntialias, std::clamp(level, 0, kAntialiasLevels - 1)); }

int bar::nx::brightness_now() { return video_now(kBrightness); }
int bar::nx::contrast_now() { return video_now(kContrast); }

bool bar::nx::hd_textures_now() { return video_now(kHdTextures) != 0; }
void bar::nx::set_hd_textures(bool on) { set_video(kHdTextures, on ? 1 : 0); }

bool bar::nx::widescreen_now() { return video_now(kWidescreen) != 0; }
void bar::nx::set_widescreen(bool on) { set_video(kWidescreen, on ? 1 : 0); }

int bar::nx::screen_filter_now() { return video_now(kShader); }
void bar::nx::set_screen_filter(int filter) { set_video(kShader, filter); }

int bar::nx::frame_rate_now() { return video_now(kFrameRate); }
void bar::nx::set_frame_rate(int frames) { set_video(kFrameRate, near_rate(frames)); }

int bar::nx::translation_now() {
    return g_translation.load(std::memory_order_relaxed);
}

int bar::nx::language_now() {       // the translations stand on the game's English
    const int game = g_game_language.load(std::memory_order_relaxed);
    return game != 0 ? game : translation_now() != 0 ? translation_now() + 2 : 0;
}

bool bar::nx::auto_clock_now() {
    return g_auto_clock.load(std::memory_order_relaxed);
}

void bar::nx::set_auto_clock(bool on) {
    g_auto_clock.store(on, std::memory_order_relaxed);
    video_changed();
}

unsigned bar::nx::video_changes() {
    return g_video_changes.load(std::memory_order_relaxed);
}

int bar::nx::resolution_now() {
    return video_now(kResolution);
}

void bar::nx::settings_poll() {
    video_mode_poll();
    if (g_unsaved.exchange(false)) {
        for (int port = 0; port < 4; port++) g_settings.*kRumble[port] = rumble_now(port);
        for (int mode = 0; mode < kVideoModes; mode++) {
            for (int key = 0; key < kVideoKeyCount; key++) {
                g_settings.video[mode].*kVideoKeys[key].field = g_video[mode][key].load(std::memory_order_relaxed);
            }
        }
        g_settings.auto_clock = auto_clock_now() ? 1 : 0;
        g_settings.portuguese = translation_now() == 1 ? 1 : 0;
        g_settings.spanish = translation_now() == 2 ? 1 : 0;
        g_settings.game_language = g_game_language.load(std::memory_order_relaxed);
        write_file();
        std::printf("[bar-nx] settings: rumble=%d/%d/%d/%d auto_clock=%d saved\n", g_settings.rumble_1, g_settings.rumble_2, g_settings.rumble_3,
                    g_settings.rumble_4, g_settings.auto_clock);
        log_video(video_mode(), " saved");
    }
}

// The pages in the game's menus (src/main/bar_menus.cpp), on the game's thread; the resolution also from the port's menu.
extern "C" int bar_nx_resolution() {
    return bar::nx::resolution_now();
}

extern "C" void bar_nx_set_resolution(int factor) {
    set_video(kResolution, factor);
}

// src/main/os_unimpl_stubs.cpp, before every controller read of the game.
extern "C" int bar_nx_frame_rate() {
    return bar::nx::frame_rate_now();
}

extern "C" int bar_nx_old_wheel(int inverted) {
    return inverted != 0 ? g_wheel_invert : g_wheel_angle;
}

extern "C" int bar_nx_option(int option) {
    switch (option) {
        case 0: return bar::nx::widescreen_now() ? 1 : 0;
        case 1: return bar::nx::antialias_now();
        case 2: return bar::nx::hd_textures_now() ? 1 : 0;
        case 4: return bar::nx::screen_filter_now();
        case 5: return bar::nx::auto_clock_now() ? 1 : 0;
        case 6: return bar::nx::clocks_taken() ? 1 : 0;
        case 7: return bar::nx::translation_now();
        case 12: return g_game_language.load(std::memory_order_relaxed);
        case 8: return bar::nx::frame_rate_now();
        case 9: return bar::nx::video_mode() == bar::nx::kDockedMode ? 1 : 0;
        case 10: return bar::nx::brightness_now();
        case 11: return bar::nx::contrast_now();
        default: {
            static const bool there = [] {
                std::error_code error;
                return std::filesystem::exists(bar::nx::data_dir() / "hd_textures.bin", error);
            }();
            return there ? 1 : 0;
        }
    }
}

extern "C" void bar_nx_set_option(int option, int value) {
    if (option == 0) bar::nx::set_widescreen(value != 0);
    if (option == 1) bar::nx::set_antialias(value);
    if (option == 2) bar::nx::set_hd_textures(value != 0);
    if (option == 4) bar::nx::set_screen_filter(value);
    if (option == 5) bar::nx::set_auto_clock(value != 0);
    if (option == 8) bar::nx::set_frame_rate(value);
    if (option == 10 || option == 11) {     // costs the same at every value, so not video_changed()
        video(option == 10 ? kBrightness : kContrast).store(std::clamp(value, 0, bar::nx::kPictureMost), std::memory_order_relaxed);
        g_unsaved.store(true);
    }
    if (option == 7) {
        g_translation.store(std::clamp(value, 0, 2), std::memory_order_relaxed);
        g_unsaved.store(true);
    }
    if (option == 12 && g_game_language.exchange(std::clamp(value, 0, 2), std::memory_order_relaxed) != value) g_unsaved.store(true);
}

// X on the game's controller screen (src/main/bar_controller.cpp), on the game's thread.
extern "C" int bar_nx_vibration(int port) {
    return bar::nx::rumble_now(port & 3) != 0 ? 1 : 0;
}

extern "C" void bar_nx_set_vibration(int port, int on) {
    port &= 3;
    bar::nx::set_rumble(port, on != 0 ? g_rumble_on[port].load(std::memory_order_relaxed) : 0);
}

// Returns how many of the numbers there are, 0 for none.
extern "C" int bar_nx_controls_get(int kind, int port, uint32_t* values, int most) {
    std::lock_guard lock{g_controls_mutex};
    const auto found = g_controls.find(controls_name(kind, port));
    if (found == g_controls.end()) {
        return 0;
    }
    std::istringstream in(found->second);
    int count = 0;
    while (count < most && (in >> std::hex >> values[count])) count++;
    return count;
}

extern "C" void bar_nx_controls_set(int kind, int port, const uint32_t* values, int count) {
    std::ostringstream out;
    for (int i = 0; i < count; i++) out << (i != 0 ? " " : "") << std::hex << values[i];
    {
        std::lock_guard lock{g_controls_mutex};
        g_controls[controls_name(kind, port)] = out.str();
    }
    g_unsaved.store(true);
}
