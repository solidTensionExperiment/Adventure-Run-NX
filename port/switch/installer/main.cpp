// installer/main.cpp - Adventure Run NX's installer for the first time: asks for the ROM, puts the game, a copy of the ROM and the list
// of shaders where they belong, and makes the icon on the HOME menu. Run from hbmenu; it works in the Album's too.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <png.h>
#include <switch.h>

#include "setup.h"
#include "title.h"

namespace {
    using namespace setup;

    View g_view;
    Framebuffer g_framebuffer;
    PadState g_pad;

    void show() {
        u32 stride = 0;
        auto* const pixels = static_cast<uint32_t*>(framebufferBegin(&g_framebuffer, &stride));
        draw(g_view, pixels, (int)(stride / 4));
        framebufferEnd(&g_framebuffer);
    }

    Language system_language() {
        u64 code = 0;
        SetLanguage language = SetLanguage_ENUS;
        if (R_SUCCEEDED(setInitialize())) {
            if (R_SUCCEEDED(setGetSystemLanguage(&code))) setMakeLanguage(code, &language);
            setExit();
        }
        switch (language) {
            case SetLanguage_PT: case SetLanguage_PTBR: return Portuguese;
            case SetLanguage_ES: case SetLanguage_ES419: return Spanish;
            case SetLanguage_DE: return German;
            case SetLanguage_FR: case SetLanguage_FRCA: return French;
            default: return English;
        }
    }

    Bytes shared_font(PlSharedFontType type) {
        PlFontData font;
        if (R_FAILED(plGetSharedFontByType(&font, type))) return {};
        const auto* const data = static_cast<const uint8_t*>(font.address);
        return Bytes(data, data + font.size);
    }

    std::vector<uint32_t> picture(const char* path) {
        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        std::vector<uint32_t> pixels;
        if (!png_image_begin_read_from_file(&image, path)) return pixels;
        image.format = PNG_FORMAT_RGBA;
        if (image.width == (unsigned)kWidth && image.height == (unsigned)kHeight) {
            pixels.resize((size_t)kWidth * kHeight);
            if (!png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr)) pixels.clear();
        }
        png_image_free(&image);
        return pixels;
    }

    void enter(const std::string& folder, const std::string& chosen = "") {
        g_view.folder = folder;
        g_view.entries = list_folder(folder);
        g_view.chosen = g_view.top = 0;
        for (size_t i = 0; i < g_view.entries.size(); i++) {
            if (!chosen.empty() && g_view.entries[i].name == chosen) g_view.chosen = (int)i;
        }
        g_view.top = std::max(0, g_view.chosen - kRows + 1);
    }

    void move(int by) {
        const int count = (int)g_view.entries.size();
        if (count == 0) return;
        g_view.refused = Rom::Good;
        if (std::abs(by) == 1) g_view.chosen = (g_view.chosen + by + count) % count;
        else g_view.chosen = std::clamp(g_view.chosen + by, 0, count - 1);
        g_view.top = std::clamp(g_view.top, g_view.chosen - kRows + 1, g_view.chosen);
    }

    State state(Copied c) { return c == Copied::Yes ? State::Good : c == Copied::Kept ? State::Kept : State::Failed; }

    void install(const Bytes& rom) {
        g_view.page = Page::Working;
        std::fill(std::begin(g_view.steps), std::end(g_view.steps), State::Waiting);
        g_view.problem.clear();
        const Progress progress = [](int percent) {
            g_view.percent = percent;
            show();
        };
        const auto begin = [&](Step step) {
            g_view.steps[step] = State::Now;
            progress(0);
        };
        appletLockExit();
        appletSetMediaPlaybackState(true);      // no sleep halfway
        adopt_old_folder();
        begin(StepGame);
        g_view.steps[StepGame] = enough_space() ? state(copy_game("romfs:/BeetleAdventureRacing.nro", progress)) : State::Failed;
        if (g_view.steps[StepGame] != State::Failed) {
            begin(StepRom);
            g_view.steps[StepRom] = state(copy_rom(rom, progress));
        }
        if (g_view.steps[StepRom] == State::Good || g_view.steps[StepRom] == State::Kept) {
            begin(StepShaders);
            int count = 0;
            g_view.steps[StepShaders] = make_shaders(rom, count) ? State::Good : State::Failed;
            begin(StepIcon);
            g_view.problem = install_title(read_file("romfs:/program.nca"), read_file("romfs:/control.nca"));
            g_view.steps[StepIcon] = g_view.problem.empty() ? State::Good : State::Failed;
        }
        fsdevCommitDevice("sdmc");
        appletSetMediaPlaybackState(false);
        appletUnlockExit();
        g_view.page = Page::Done;
    }
}

int main() {
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    padInitializeAny(&g_pad);
    romfsInit();
    plInitialize(PlServiceType_User);
    g_view.language = system_language();
    const bool fonts = screens_begin(shared_font(PlSharedFontType_Standard), shared_font(PlSharedFontType_NintendoExt), picture("romfs:/loading_art.png"));
    if (!fonts) {
        consoleInit(nullptr);
        std::printf("The console's font cannot be read. Press + to leave.\n");
        while (appletMainLoop()) {
            padUpdate(&g_pad);
            if ((padGetButtonsDown(&g_pad) & HidNpadButton_Plus) != 0) break;
            consoleUpdate(nullptr);
        }
        consoleExit(nullptr);
        plExit();
        romfsExit();
        return EXIT_FAILURE;
    }
    framebufferCreate(&g_framebuffer, nwindowGetDefault(), kWidth, kHeight, PIXEL_FORMAT_RGBA_8888, 2);
    framebufferMakeLinear(&g_framebuffer);

    Bytes rom;
    int held = 0;
    while (appletMainLoop()) {
        padUpdate(&g_pad);
        u64 down = padGetButtonsDown(&g_pad);
        const u64 now = padGetButtons(&g_pad);
        // Up and down repeat while they are held.
        held = (now & (HidNpadButton_AnyUp | HidNpadButton_AnyDown)) != 0 ? held + 1 : 0;
        if (held > 24 && held % 5 == 0) down |= now & (HidNpadButton_AnyUp | HidNpadButton_AnyDown);
        if ((down & HidNpadButton_Plus) != 0) break;
        const bool a = (down & HidNpadButton_A) != 0, b = (down & HidNpadButton_B) != 0;

        if (g_view.page == Page::Welcome) {
            if (a) {
                enter("sdmc:/");
                g_view.page = Page::Browse;
            }
        } else if (g_view.page == Page::Browse) {
            if ((down & HidNpadButton_AnyUp) != 0) move(-1);
            if ((down & HidNpadButton_AnyDown) != 0) move(1);
            if ((down & (HidNpadButton_AnyLeft | HidNpadButton_L)) != 0) move(-kRows);
            if ((down & (HidNpadButton_AnyRight | HidNpadButton_R)) != 0) move(kRows);
            if (a && !g_view.entries.empty()) {
                const Entry entry = g_view.entries[(size_t)g_view.chosen];
                if (entry.folder) {
                    enter(g_view.folder + entry.name + "/");
                } else {
                    g_view.rom = g_view.folder + entry.name;
                    g_view.reading = true;
                    show();
                    g_view.refused = read_rom(g_view.rom, rom);
                    g_view.reading = false;
                    if (g_view.refused == Rom::Good) g_view.page = Page::Confirm;
                }
            } else if (b) {
                g_view.refused = Rom::Good;
                const std::string path = g_view.folder.substr(0, g_view.folder.size() - 1);
                const size_t slash = path.rfind('/');
                if (slash == std::string::npos) g_view.page = Page::Welcome;        // it was the card's root
                else enter(path.substr(0, slash + 1), path.substr(slash + 1));
            }
        } else if (g_view.page == Page::Confirm) {
            if (a) install(rom);
            else if (b) g_view.page = Page::Browse;
        }
        show();
    }
    framebufferClose(&g_framebuffer);
    plExit();
    romfsExit();
    return EXIT_SUCCESS;
}
