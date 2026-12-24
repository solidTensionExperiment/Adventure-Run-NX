// platform/disclaimer_switch.cpp - the notice shown when the game starts: an unofficial port, no
// game data included, not affiliated with the rights holders. A to continue.
//
// In the game's own menu font, read from the user's ROM (game_font.cpp). The game loads behind it:
//   * notice_begin(), first thing in main(), opens the window, draws it with OpenGL and starts a thread that waits for
//     A or +;
//   * from GLideN64's first progress message on, loading_screen.cpp draws the same picture in the same window, until the
//     button is pressed; pressed earlier, "Loading" with its picture and tips (loading_tips.cpp) comes with that first message;
//   * main_switch.cpp starts the game once everything is loaded and the button was pressed.
// Until 0.5.7 the first picture was on a libnx framebuffer, which had to be closed before EGL could have the window: the
// screen went black until GLideN64 drew, a flash a second after the start.
//
// Before there is a ROM in the folder there is no font and nothing to load: libnx's text console (its
// built-in 16x16 font, 80 x 45 cells at 1280x720) shows the text, before init_logging() redirects stdout
// to bar.log (the console reads stdout), and notice_begin() waits for the button itself.
#include "platform.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <SDL.h>

#include "game_font.h"

#include <switch.h>

namespace {
    // Text lines, centred. An empty string is a blank line. Kept within 76 columns.
    const char* const kLines[] = {
        "ADVENTURE RUN NX",
        "An unofficial port of the Beetle Adventure Racing!",
        "",
        "This is a free, non-commercial fan project. It is not made, endorsed",
        "or supported by Electronic Arts, Paradigm Entertainment, Nintendo or",
        "Volkswagen. All trademarks belong to their respective owners.",
        "",
        "No game data is included. The game runs from your own copy of the",
        "original Nintendo 64 cartridge, recompiled to run natively on Switch.",
        "",
        "It is a modification of the original game and may have bugs.",
        "Do not sell it, and do not share the game's ROM.",
        "",
        "",
        "Press A to continue",
    };
    // The same in Portuguese, line for line.
    const char* const kLinhas[] = {
        "ADVENTURE RUN NX",
        "Um port n\xE3o oficial de Beetle Adventure Racing!",
        "",
        "Este \xE9 um projeto de f\xE3s, gr\xE1tis e sem fins comerciais. N\xE3o foi feito,",
        "aprovado nem apoiado por Electronic Arts, Paradigm Entertainment, Nintendo",
        "ou Volkswagen. Todas as marcas pertencem aos seus donos.",
        "",
        "Nenhum dado do jogo vem inclu\xED""do. Ele roda a partir da sua pr\xF3pria c\xF3pia do",
        "cartucho original de Nintendo 64, recompilada para rodar direto no Switch.",
        "",
        "Este port modifica o jogo original e pode ter bugs.",
        "N\xE3o venda este port e n\xE3o compartilhe a ROM do jogo.",
        "",
        "",
        "Aperte A para continuar",
    };
    const char* const kLineas[] = {      // and in Spanish
        "ADVENTURE RUN NX",
        "\xA1Un port no oficial de Beetle Adventure Racing!",
        "",
        "Este es un proyecto de fans, gratuito y sin fines comerciales. No fue hecho,",
        "aprobado ni respaldado por Electronic Arts, Paradigm Entertainment, Nintendo",
        "ni Volkswagen. Todas las marcas pertenecen a sus due\xF1os.",
        "",
        "No incluye ning\xFAn dato del juego. Funciona con tu propia copia del cartucho",
        "original de Nintendo 64, recompilada para correr directamente en la Switch.",
        "",
        "Este port modifica el juego original y puede tener errores.",
        "No lo vendas y no compartas la ROM del juego.",
        "",
        "",
        "Pulsa A para continuar",
    };
    static_assert(sizeof(kLinhas) == sizeof(kLines) && sizeof(kLineas) == sizeof(kLines));
    constexpr int kTitleLines = 2;
    constexpr int kLineCount = static_cast<int>(sizeof(kLines) / sizeof(kLines[0]));
    constexpr int kColumns = 80;
    constexpr int kRows = 45;
    constexpr int kWidth = 1280, kHeight = 720;

    // The game's menu colours: yellow for the title and the choice, grey-white for the text.
    void draw_notice(const bar::nx::GameFont& font, uint32_t* pixels, int stride) {
        constexpr uint32_t kYellow = 0xFF1FC7FAu, kText = 0xFFE6E6E6u, kBlue = 0xFFF0D010u;
        for (int y = 0; y < kHeight; y++) {
            for (int x = 0; x < kWidth; x++) {
                // The dark blue of the menu pictures, fading to black at the top and the bottom.
                const float fade = 1.0f - 4.0f * ((float)y / kHeight - 0.5f) * ((float)y / kHeight - 0.5f);
                pixels[(size_t)y * stride + x] = 0xFF000000u | (uint32_t)(72.0f * fade) << 16 | (uint32_t)(28.0f * fade) << 8 | (uint32_t)(24.0f * fade);
            }
        }
        float y = 66.0f;
        for (int i = 0; i < kLineCount; i++) {
            const float size = i == 0 ? 44.0f : i == 1 ? 25.0f : i == kLineCount - 1 ? 26.0f : 19.0f;
            const uint32_t colour = i == 0 || i == kLineCount - 1 ? kYellow : i == 1 ? kBlue : kText;
            const std::string text = bar::nx::in_language(kLines[i], kLinhas[i], kLineas[i]);
            if (!text.empty()) {
                font.draw(pixels, kWidth, kHeight, stride, (kWidth - font.width(text, size)) * 0.5f, y, size, colour, text);
            }
            y += text.empty() ? 20.0f : size * 2.05f;
        }
    }

    std::vector<uint32_t> g_picture;        // written before g_pending is set, then only read
    std::atomic<bool> g_pending{false};

    // A or +, pressed after this started: the A that chose the game in hbmenu may still be held. After the notice, left and
    // right too, by D-pad or stick, for the tips.
    struct Button {
        PadState pad;
        u64 held = ~0ull;
        int side = 0, turned = 0;       // -1 left, 1 right: held, and pressed since the last look
        Button() { padInitializeAny(&pad); }
        bool pressed() {
            padUpdate(&pad);
            u64 now = padGetButtons(&pad);
            s32 x = padGetStickPos(&pad, 0).x;
            // libnx's pad does not know the N64 controller (input_switch.cpp).
            for (int id = 0; id < 4; id++) {
                HidNpadFullKeyState state{};
                if ((hidGetNpadStyleSet((HidNpadIdType)id) & HidNpadStyleTag_NpadLagon) != 0 &&
                    hidGetNpadStatesFullKey((HidNpadIdType)id, &state, 1) != 0) {
                    now |= state.buttons;
                    if (std::abs(state.analog_stick_l.x) > std::abs(x)) x = state.analog_stick_l.x;
                }
            }
            const u64 down = now & ~held;
            held = now;
            const int before = side;
            side = (now & HidNpadButton_Left) != 0 || x < -18000 ? -1 : (now & HidNpadButton_Right) != 0 || x > 18000 ? 1 : 0;
            turned = side != before ? side : 0;
            return (down & (HidNpadButton_A | HidNpadButton_Plus)) != 0;
        }
    };

    // One picture in the window, with the context GLideN64 gets afterwards.
    void show(const std::vector<uint32_t>& picture) {
        if (!bar::nx::open_window() || !bar::nx::make_gl_context()) {
            return;
        }
        bar::nx::draw_first_picture(picture.data());
        SDL_GL_SwapWindow(bar::nx::window);
        SDL_GL_MakeCurrent(bar::nx::window, nullptr);       // the graphics thread takes it
    }

    void wait_on_thread() {
        g_pending.store(true, std::memory_order_release);
        std::thread([] {
            Button button;
            while (!button.pressed()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
            bar::nx::loading_shown();
            g_pending.store(false, std::memory_order_release);
            while (!bar::nx::loading_over()) {
                if (button.pressed()) bar::nx::loading_skip();
                if (button.turned != 0) bar::nx::loading_step(button.turned);
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
        }).detach();
    }
}

bool bar::nx::notice_pending() {
    return g_pending.load(std::memory_order_acquire);
}

const uint32_t* bar::nx::notice_picture() {
    return notice_pending() ? g_picture.data() : nullptr;
}

bool bar::nx::notice_begin() {
    const GameFont& font = game_font();
    if (font.loaded()) {
        g_picture.resize((size_t)kWidth * kHeight);
        draw_notice(font, g_picture.data(), kWidth);
    }
#if defined(BAR_HOSTTEST)
    // BAR_HOSTTEST_NOTICE=file.ppm: the picture. BAR_HOSTTEST_NOTICE_WAIT=1: wait for the scripted button,
    // as on the console; otherwise the game starts by itself.
    if (const char* path = std::getenv("BAR_HOSTTEST_NOTICE"); path != nullptr && font.loaded()) {
        if (std::FILE* file = std::fopen(path, "wb")) {
            std::fprintf(file, "P6\n%d %d\n255\n", kWidth, kHeight);
            for (uint32_t p : g_picture) {
                const uint8_t rgb[3] = {(uint8_t)p, (uint8_t)(p >> 8), (uint8_t)(p >> 16)};
                std::fwrite(rgb, 1, 3, file);
            }
            std::fclose(file);
        }
    }
    if (font.loaded() && std::getenv("BAR_HOSTTEST_NOTICE_WAIT") != nullptr) {
        show(g_picture);
        wait_on_thread();
    }
    return true;
#else
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    if (font.loaded()) {
        show(g_picture);
        wait_on_thread();
        return true;
    }
    PrintConsole* console = consoleInit(nullptr);
    if (console == nullptr) {
        return true;
    }
    const int top = (kRows - kLineCount) / 2;
    std::printf("\x1b[2J");
    for (int i = 0; i < kLineCount; i++) {
        const int len = static_cast<int>(std::strlen(kLines[i]));
        if (len == 0) {
            continue;
        }
        const int col = (kColumns - len) / 2 + 1;
        const char* colour = i < kTitleLines ? (i == 0 ? "\x1b[33;1m" : "\x1b[33m")
                             : i == kLineCount - 1 ? "\x1b[36;1m"
                                              : "\x1b[37m";
        std::printf("\x1b[%d;%dH%s%s\x1b[0m", top + i + 1, col, colour, kLines[i]);
    }
    consoleUpdate(nullptr);

    bool proceed = false;
    Button button;
    while (!proceed && appletMainLoop()) {
        proceed = button.pressed();
        svcSleepThread(16'000'000);
    }
    std::printf("\x1b[2J");
    consoleUpdate(nullptr);
    consoleExit(nullptr);
    return proceed;
#endif
}
