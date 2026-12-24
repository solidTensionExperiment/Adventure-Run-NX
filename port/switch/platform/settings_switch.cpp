// platform/settings_switch.cpp - sdmc:/switch/BeetleAdventureRacing/settings.ini.
//
// A plain key=value file. Missing keys keep their defaults (platform.h), unknown keys are ignored,
// and the file is rewritten with every key on each start, so new options show up in it - and when the
// game's own menus change one (src/main/bar_menus.cpp).
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>

#include "platform.h"
#include "platform_filters.h"

extern "C" void bar_set_draw_distance(float scale);     // src/main/bar_frustum.cpp

namespace {
    bar::nx::Settings g_settings;
    // What can change while the game runs, as it is now, and whether the file still has the value before (the game's
    // thread or the port's menu sets them, the main thread saves).
    std::atomic<int> g_resolution{3};
    std::atomic<int> g_rumble[4]{{100}, {100}, {100}, {100}};
    std::atomic<int> g_rumble_on[4]{{100}, {100}, {100}, {100}};     // the last one above 0, for X in the game
    std::atomic<bool> g_antialias{true}, g_hd_textures{true}, g_widescreen{true}, g_auto_clock{true}, g_portuguese{false};
    std::atomic<int> g_shader{0};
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
        {"resolution", &bar::nx::Settings::resolution, 0, 4,
         "Rendering resolution, also Options > Resolution in the game: 1 = Low, N64 320x240 (fastest), 2 = Medium, 640x480,"
         " 3 = High, 960x720, 4 = Very High, 1280x960; only here: 0 = the screen's"},
        {"widescreen", &bar::nx::Settings::widescreen, 0, 1,
         "1 = races, battles, intro and demo in 16:9 (the menus stay as below), 0 = everything in the original 4:3; also in the port's menu"},
        {"hud_edges", &bar::nx::Settings::hud_edges, 0, 1,
         "16:9 races: 1 = the HUD at the screen edges, 0 = the HUD in the middle 4:3"},
        {"stretch", &bar::nx::Settings::stretch, 0, 1, "Menus: 0 = original 4:3 picture, 1 = stretched to fill the screen"},
        {"cpu_boost", &bar::nx::Settings::cpu_boost, 0, 1, "1 = run the CPU at 1785 MHz while playing; in handheld mode only with auto_clock=0"},
        {"auto_clock", &bar::nx::Settings::auto_clock, 0, 1,
         "Handheld mode only: 1 = the CPU's and the GPU's clocks follow what the game needs, 0 = they do not; sys-clk goes"
         " first when it sets them for this title. Also in Options, More Options"},
        {"bilinear", &bar::nx::Settings::bilinear, 0, 1, "1 = standard bilinear filtering, 0 = N64 3-point"},
        {"swap_ab", &bar::nx::Settings::swap_ab, 0, 1, "1 = swap the A and B buttons"},
        {"wheel_angle", &bar::nx::Settings::wheel_angle, 10, 80,
         "Wheel controller pattern: tilt in degrees for full steering lock (smaller = more sensitive)"},
        {"wheel_invert", &bar::nx::Settings::wheel_invert, 0, 1, "Wheel controller pattern: 1 = tilt steers the other way"},
        {"rumble_1", &bar::nx::Settings::rumble_1, 0, 100,
         "Vibration, as with a Rumble Pak, of player 1: strength in percent, 0 = off. Also in the port's menu (- and + for a second)"},
        {"rumble_2", &bar::nx::Settings::rumble_2, 0, 100, "The same for player 2"},
        {"rumble_3", &bar::nx::Settings::rumble_3, 0, 100, "The same for player 3"},
        {"rumble_4", &bar::nx::Settings::rumble_4, 0, 100, "The same for player 4"},
        {"antialias", &bar::nx::Settings::antialias, 0, 1,
         "1 = smooth the edges of the 3D picture, 0 = leave them as drawn; also in Options, More Options"},
        {"hd_textures", &bar::nx::Settings::hd_textures, 0, 1,
         "1 = use the HD textures in hd_textures.bin when it is there; also in Options, More Options"},
        {"shader", &bar::nx::Settings::shader, 0, bar::nx::kScreenFilters - 1,
         "Beta, it can cause glitches and slowdowns: 0 = off, 1 = PVM Monitor, 2 = CRT TV, 3 = Curved CRT, 4 = Composite Video,"
         " 5 = HD Vivid; also in Options, More Options, and in the port's menu"},
        {"portuguese", &bar::nx::Settings::portuguese, 0, 1,
         "1 = Portuguese (Brazil) instead of English; also in Options, Language"},
        {"draw_distance", &bar::nx::Settings::draw_distance, 100, 200,
         "How far away trees, fences and hills appear, in percent: 100 = as on the N64; more costs speed"},
    };

    int bar::nx::Settings::* const kRumble[4] = {&bar::nx::Settings::rumble_1, &bar::nx::Settings::rumble_2,
                                                 &bar::nx::Settings::rumble_3, &bar::nx::Settings::rumble_4};

    // "controls.<switch|n64>.<player>=<pattern> <nine masks in hex>" (src/main/bar_controller.cpp); only for a player
    // who has used the N64 controller.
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
    constexpr int kSettingsVersion = 5;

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
        out << "\n# Any GLideN64 option over the port's value, one per line: gliden64.<Option>=<integer>\n";
        for (const auto& [name, value] : g_settings.gliden64) {
            out << "gliden64." << name << "=" << value << "\n";
        }
        std::lock_guard lock{g_controls_mutex};
        if (!g_controls.empty()) {
            out << "\n# Options > Controller for each kind of controller: the pattern and the Custom buttons\n";
        }
        for (const auto& [name, value] : g_controls) {
            out << name << "=" << value << "\n";
        }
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
        if (eq != std::string::npos && trim(line.substr(0, eq)) == "portuguese") g_portuguese.store(std::atoi(line.c_str() + eq + 1) != 0);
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
            if (name == "widescreen" && fileVersion < 2) {
                continue;
            }
            if (name == "wheel_angle" && fileVersion < 3 && std::atoi(value.c_str()) == 40) {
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
            if (name == "shader" && fileVersion < 5) {
                continue;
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
    g_resolution.store(g_settings.resolution, std::memory_order_relaxed);
    for (int port = 0; port < 4; port++) {
        int& strength = g_settings.*kRumble[port];
        if (strength > 0) g_rumble_on[port].store(strength, std::memory_order_relaxed);
        if (!vibration) strength = 0;
        g_rumble[port].store(strength, std::memory_order_relaxed);
    }
    g_antialias.store(g_settings.antialias != 0, std::memory_order_relaxed);
    g_hd_textures.store(g_settings.hd_textures != 0, std::memory_order_relaxed);
    g_widescreen.store(g_settings.widescreen != 0, std::memory_order_relaxed);
    g_shader.store(g_settings.shader, std::memory_order_relaxed);
    g_auto_clock.store(g_settings.auto_clock != 0, std::memory_order_relaxed);
    g_portuguese.store(g_settings.portuguese != 0, std::memory_order_relaxed);
    write_file();
    std::printf("[bar-nx] settings: resolution=%d widescreen=%d hud_edges=%d stretch=%d cpu_boost=%d auto_clock=%d shader=%d bilinear=%d"
                " swap_ab=%d wheel_angle=%d wheel_invert=%d rumble=%d/%d/%d/%d antialias=%d hd_textures=%d draw_distance=%d (file version %d)\n",
                g_settings.resolution, g_settings.widescreen, g_settings.hud_edges, g_settings.stretch,
                g_settings.cpu_boost, g_settings.auto_clock, g_settings.shader, g_settings.bilinear, g_settings.swap_ab, g_settings.wheel_angle, g_settings.wheel_invert,
                g_settings.rumble_1, g_settings.rumble_2, g_settings.rumble_3, g_settings.rumble_4, g_settings.antialias, g_settings.hd_textures, g_settings.draw_distance, fileVersion);
    bar_set_draw_distance(g_settings.draw_distance / 100.0f);
    for (const auto& [name, value] : g_settings.gliden64) {
        std::printf("[bar-nx] settings: gliden64.%s=%d\n", name.c_str(), value);
    }
}

int bar::nx::rumble_now(int port) {
    return g_rumble[port].load(std::memory_order_relaxed);
}

void bar::nx::set_rumble(int port, int percent) {
    if (percent > 0) g_rumble_on[port].store(percent, std::memory_order_relaxed);
    g_rumble[port].store(percent, std::memory_order_relaxed);
    g_unsaved.store(true);
}

bool bar::nx::antialias_now() {
    return g_antialias.load(std::memory_order_relaxed);
}

void bar::nx::set_antialias(bool on) {
    g_antialias.store(on, std::memory_order_relaxed);
    video_changed();
}

bool bar::nx::hd_textures_now() {
    return g_hd_textures.load(std::memory_order_relaxed);
}

void bar::nx::set_hd_textures(bool on) {
    g_hd_textures.store(on, std::memory_order_relaxed);
    video_changed();
}

bool bar::nx::widescreen_now() {
    return g_widescreen.load(std::memory_order_relaxed);
}

void bar::nx::set_widescreen(bool on) {
    g_widescreen.store(on, std::memory_order_relaxed);
    video_changed();
}

int bar::nx::screen_filter_now() {
    return g_shader.load(std::memory_order_relaxed);
}

void bar::nx::set_screen_filter(int filter) {
    g_shader.store(filter, std::memory_order_relaxed);
    video_changed();
}

bool bar::nx::portuguese_now() {
    return g_portuguese.load(std::memory_order_relaxed);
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
    return g_resolution.load(std::memory_order_relaxed);
}

void bar::nx::settings_poll() {
    if (g_unsaved.exchange(false)) {
        g_settings.resolution = resolution_now();
        for (int port = 0; port < 4; port++) g_settings.*kRumble[port] = rumble_now(port);
        g_settings.antialias = antialias_now() ? 1 : 0;
        g_settings.hd_textures = hd_textures_now() ? 1 : 0;
        g_settings.shader = g_shader.load(std::memory_order_relaxed);
        g_settings.widescreen = widescreen_now() ? 1 : 0;
        g_settings.auto_clock = auto_clock_now() ? 1 : 0;
        g_settings.portuguese = portuguese_now() ? 1 : 0;
        write_file();
        std::printf("[bar-nx] settings: resolution=%d rumble=%d/%d/%d/%d antialias=%d hd_textures=%d shader=%d widescreen=%d auto_clock=%d saved\n", g_settings.resolution,
                    g_settings.rumble_1, g_settings.rumble_2, g_settings.rumble_3, g_settings.rumble_4, g_settings.antialias,
                    g_settings.hd_textures, g_settings.shader, g_settings.widescreen, g_settings.auto_clock);
    }
}

// The pages in the game's menus (src/main/bar_menus.cpp), on the game's thread; the resolution also from the port's menu.
extern "C" int bar_nx_resolution() {
    return bar::nx::resolution_now();
}

extern "C" void bar_nx_set_resolution(int factor) {
    g_resolution.store(factor, std::memory_order_relaxed);
    video_changed();
}

extern "C" int bar_nx_option(int option) {
    switch (option) {
        case 0: return bar::nx::widescreen_now() ? 1 : 0;
        case 1: return bar::nx::antialias_now() ? 1 : 0;
        case 2: return bar::nx::hd_textures_now() ? 1 : 0;
        case 4: return bar::nx::screen_filter_now();
        case 5: return bar::nx::auto_clock_now() ? 1 : 0;
        case 6: return bar::nx::clocks_taken() ? 1 : 0;
        case 7: return bar::nx::portuguese_now() ? 1 : 0;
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
    if (option == 1) bar::nx::set_antialias(value != 0);
    if (option == 2) bar::nx::set_hd_textures(value != 0);
    if (option == 4) bar::nx::set_screen_filter(value);
    if (option == 5) bar::nx::set_auto_clock(value != 0);
    if (option == 7) {
        g_portuguese.store(value != 0, std::memory_order_relaxed);
        g_unsaved.store(true);
    }
}

// X on the game's controller screen (src/main/bar_controller.cpp), on the game's thread.
extern "C" int bar_nx_vibration(int port) {
    return bar::nx::rumble_now(port & 3) != 0 ? 1 : 0;
}

extern "C" void bar_nx_set_vibration(int port, int on) {
    port &= 3;
    bar::nx::set_rumble(port, on != 0 ? g_rumble_on[port].load(std::memory_order_relaxed) : 0);
}

extern "C" int bar_nx_controls_get(int kind, int port, uint32_t values[10]) {
    std::lock_guard lock{g_controls_mutex};
    const auto found = g_controls.find(controls_name(kind, port));
    if (found == g_controls.end()) {
        return 0;
    }
    std::istringstream in(found->second);
    for (int i = 0; i < 10; i++) {
        if (!(in >> std::hex >> values[i]) || (i == 0 && values[0] > 3)) {
            return 0;
        }
    }
    return 1;
}

extern "C" void bar_nx_controls_set(int kind, int port, const uint32_t values[10]) {
    std::ostringstream out;
    for (int i = 0; i < 10; i++) out << (i != 0 ? " " : "") << std::hex << values[i];
    {
        std::lock_guard lock{g_controls_mutex};
        g_controls[controls_name(kind, port)] = out.str();
    }
    g_unsaved.store(true);
}
