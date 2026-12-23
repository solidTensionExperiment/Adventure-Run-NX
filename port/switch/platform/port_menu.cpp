// platform/port_menu.cpp - the port's own menu: - and + held for a second (Z or ZR and Start on the N64 controller).
//
// It pauses the game whatever it is doing: ultramodern stops sending it the console's picture interrupts, so
// it waits where it waits for every frame. The last picture stays on the screen, presented again with the menu on it
// (render_gliden64.cpp, menu_overlay.cpp). What is changed here is used at once and kept in settings.ini.
//
// The main thread runs it (input_switch.cpp) and draws its picture with the CPU, in the game's font; the graphics
// thread only copies it to the window.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "ultramodern/ultramodern.hpp"

#include "game_font.h"
#include "platform.h"
#include "port_menu.h"

namespace {
    using namespace bar::nx;

    enum Kind { kRumble, kAntialias, kHdTextures, kClose };
    struct Row { Kind kind; int port; };

    std::atomic<bool> g_open{false};
    std::vector<Row> g_rows;
    int g_selected = 0;
    bool g_asked_to_close = false;      // the first of the two presses
    bool g_have_hd = false;
    unsigned g_held = 0;
    uint64_t g_repeat_at = 0;

    std::mutex g_picture_mutex;
    std::vector<uint32_t> g_picture;
    int g_width = 0, g_height = 0;
    uint32_t g_version = 0;

    // ---- The picture ------------------------------------------------------------------------------
    constexpr uint32_t kYellow = 0xFF1FC7FAu, kText = 0xFFE6E6E6u, kBlue = 0xFFF0D010u, kGrey = 0xFF9A8A80u;
    constexpr int kPanel = 820, kRowHeight = 58, kTop = 112, kBottom = 72;

    void rect(std::vector<uint32_t>& p, int stride, int x, int y, int w, int h, uint32_t colour) {
        for (int row = y; row < y + h; row++) {
            std::fill_n(p.begin() + (size_t)row * stride + x, w, colour);
        }
    }

    void draw() {
        const GameFont& font = game_font();
        const int width = kPanel, height = kTop + (int)g_rows.size() * kRowHeight + kBottom;
        std::vector<uint32_t> p((size_t)width * height);
        rect(p, width, 0, 0, width, height, kYellow);
        for (int y = 3; y < height - 3; y++) {      // the dark blue of the start-up notice
            const float t = (float)y / (float)height;
            rect(p, width, 3, y, width - 6, 1, 0xFF000000u | (uint32_t)(78.0f - 34.0f * t) << 16 | (uint32_t)(30.0f - 14.0f * t) << 8 | 20u);
        }
        const auto text = [&](float x, float y, float size, uint32_t colour, const std::string& s) {
            font.draw(p.data(), width, height, width, x, y, size, colour, s);
        };
        const auto centred = [&](float y, float size, uint32_t colour, const std::string& s) {
            text(((float)width - font.width(s, size)) * 0.5f, y, size, colour, s);
        };
        centred(36.0f, 32.0f, kYellow, "PORT MENU");
        constexpr float kSize = 21.0f, kValueRight = kPanel - 48.0f;
        for (size_t i = 0; i < g_rows.size(); i++) {
            const Row& row = g_rows[i];
            const int y = kTop + (int)i * kRowHeight;
            const bool selected = (int)i == g_selected;
            if (selected) rect(p, width, 22, y, width - 44, kRowHeight - 8, 0xFF8C4A2Au);
            const uint32_t colour = selected ? kYellow : kText;
            const float text_y = (float)y + 13.0f;
            std::string name, value;
            switch (row.kind) {
                case kRumble: {
                    const int percent = rumble_now(row.port);
                    name = "Rumble - Player " + std::to_string(row.port + 1);
                    value = percent > 0 ? std::to_string(percent) : "Off";
                    constexpr int kSteps = 10, kStep = 20;
                    const int left = (int)kValueRight - 90 - kSteps * kStep;
                    for (int s = 0; s < kSteps; s++) {
                        const bool lit = percent >= (s + 1) * 100 / kSteps;
                        const int h = 10 + s * 2;
                        rect(p, width, left + s * kStep, y + 39 - h, kStep - 6, h, lit ? kYellow : 0xFF5A4A40u);
                    }
                    break;
                }
                case kAntialias:
                    name = "Anti-Aliasing";
                    value = antialias_now() ? "On" : "Off";
                    break;
                case kHdTextures:
                    name = "HD Graphics Pack";
                    value = !g_have_hd ? "Not Installed" : hd_textures_now() ? "On" : "Off";
                    break;
                case kClose:
                    name = selected && g_asked_to_close ? "Press A again to close the game" : "Close Game";
                    break;
            }
            const bool dead = row.kind == kHdTextures && !g_have_hd;
            text(48.0f, text_y, kSize, dead ? kGrey : colour, name);
            text(kValueRight - font.width(value, kSize), text_y, kSize, dead ? kGrey : colour, value);
        }
        centred((float)(height - 46), 17.0f, kBlue, "B = Back to the game");
        std::lock_guard lock{g_picture_mutex};
        g_picture = std::move(p);
        g_width = width;
        g_height = height;
        g_version++;
    }

    void close() {
        std::printf("[bar-nx] menu: closed\n");
        ultramodern::set_paused(false);
        g_open.store(false);
    }

    void change(const Row& row, int step) {
        switch (row.kind) {
            case kRumble: {
                const int before = rumble_now(row.port);
                const int now = std::clamp((before / 10 + step) * 10, 0, 100);
                if (now != before) {
                    set_rumble(row.port, now);
                    rumble_test(row.port);
                }
                break;
            }
            case kAntialias:
                set_antialias(!antialias_now());
                break;
            case kHdTextures:
                if (g_have_hd) set_hd_textures(!hd_textures_now());
                break;
            case kClose:
                break;
        }
    }
}

bool bar::nx::port_menu_open() {
    return g_open.load();
}

void bar::nx::port_menu_show(unsigned players, unsigned keys, uint64_t now) {
    if (!ultramodern::is_game_started() || !game_font().loaded()) {
        return;
    }
    g_rows.clear();
    for (int port = 0; port < 4; port++) {
        if (players & (1u << port)) g_rows.push_back({kRumble, port});
    }
    g_rows.push_back({kAntialias, 0});
    g_rows.push_back({kHdTextures, 0});
    g_rows.push_back({kClose, 0});
    g_selected = 0;
    g_asked_to_close = false;
    std::error_code error;
    g_have_hd = std::filesystem::exists(data_dir() / "hd_textures.bin", error);
    g_held = keys;
    g_repeat_at = now + 400000000ull;
    draw();
    ultramodern::set_paused(true);
    g_open.store(true);
    std::printf("[bar-nx] menu: open, players %X\n", players);
}

void bar::nx::port_menu_keys(unsigned keys, uint64_t now) {
    unsigned pressed = keys & ~g_held;
    constexpr unsigned kRepeating = kMenuUp | kMenuDown | kMenuLeft | kMenuRight;
    if (pressed != 0) {
        g_repeat_at = now + 400000000ull;
    } else if ((keys & kRepeating) != 0 && now >= g_repeat_at) {
        g_repeat_at = now + 130000000ull;
        pressed = keys & kRepeating;
    }
    g_held = keys;
    if (pressed == 0) {
        return;
    }
    if (pressed & kMenuBack) {
        close();
        return;
    }
    const int count = (int)g_rows.size(), before = g_selected;
    if (pressed & kMenuUp) g_selected = (g_selected + count - 1) % count;
    if (pressed & kMenuDown) g_selected = (g_selected + 1) % count;
    const Row row = g_rows[g_selected];
    if (g_selected != before) {
        g_asked_to_close = false;
    } else if (row.kind == kClose) {
        if (pressed & kMenuAccept) {
            if (g_asked_to_close) input_request_exit();
            g_asked_to_close = true;
        }
    } else if (pressed & kMenuLeft) {
        change(row, -1);
    } else if (pressed & kMenuRight) {
        change(row, 1);
    } else if ((pressed & kMenuAccept) && row.kind != kRumble) {
        change(row, 1);
    }
    draw();
}

bool bar::nx::port_menu_picture(uint32_t& version, std::vector<uint32_t>& pixels, int& width, int& height) {
    std::lock_guard lock{g_picture_mutex};
    if (version == g_version) {
        return false;
    }
    version = g_version;
    pixels = g_picture;
    width = g_width;
    height = g_height;
    return true;
}
