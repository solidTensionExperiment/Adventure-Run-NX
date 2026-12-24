// platform/port_menu.cpp - the port's own menu: - and + held for two seconds (Z or ZR and Start on the N64 controller).
//
// It pauses the game whatever it is doing: ultramodern stops sending it the console's picture interrupts, so
// it waits where it waits for every frame. The last picture stays on the screen, presented again with the menu on it
// (render_gliden64.cpp, menu_overlay.cpp). What is changed here is used at once and kept in settings.ini.
//
// Almost all of it is in the game's own menus too (src/main/bar_menus.cpp).
//
// Save State and Load State open a page with the four slots (state_slots.cpp), each with a picture, where and when. For the
// moment it takes the game runs on behind the menu, until it is where a state can be taken or put back
// (game_slots.cpp); after a load it stays paused until the player is ready.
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
#include "platform_filters.h"
#include "port_menu.h"
#include "state_slots.h"

extern "C" void bar_nx_set_resolution(int factor);      // settings_switch.cpp

namespace {
    using namespace bar::nx;

    enum Kind { kRumble, kAntialias, kHdTextures, kResolution, kFrameRate, kShaders, kAspect, kSave, kLoad, kClose };
    struct Row { Kind kind; int port; };

    std::atomic<bool> g_open{false};
    std::vector<Row> g_rows;
    int g_selected = 0;
    VideoMode g_mode = kHandheldMode;   // whose picture settings are shown
    bool g_asked_to_close = false;      // the first of the two presses
    bool g_have_hd = false;
    // Which page is open, and on the slots' pages what is going on there.
    enum class Page { Main, Save, Load, Ready };
    enum class Step { Choose, Overwrite, Saving, Loading };
    Page g_page = Page::Main;
    Step g_step = Step::Choose;
    int g_slot = 0;
    std::vector<StateSlot> g_slots;
    std::string g_message;              // under the slots, until the next press
    bool g_message_bad = false;
    unsigned g_held = 0;
    uint64_t g_repeat_at = 0;

    std::mutex g_picture_mutex;
    std::vector<uint32_t> g_picture;
    int g_width = 0, g_height = 0;
    uint32_t g_version = 0;

    // ---- The picture ------------------------------------------------------------------------------
    constexpr uint32_t kYellow = 0xFF1FC7FAu, kText = 0xFFE6E6E6u, kBlue = 0xFFF0D010u, kGrey = 0xFF9A8A80u;
    constexpr uint32_t kSelected = 0xFF8C4A2Au, kRed = 0xFF6060FFu, kOrange = 0xFF1E7FFFu, kGreen = 0xFF70E080u;
    constexpr int kPanel = 820, kTop = 104, kBottom = 122;
    const char* const kProject[] = {"github.com", "solidTensionExperiment", "Adventure-Run-NX"};

    void rect(std::vector<uint32_t>& p, int stride, int x, int y, int w, int h, uint32_t colour) {
        for (int row = y; row < y + h; row++) {
            std::fill_n(p.begin() + (size_t)row * stride + x, w, colour);
        }
    }

    std::vector<uint32_t> panel(int width, int height) {
        std::vector<uint32_t> p((size_t)width * height);
        rect(p, width, 0, 0, width, height, kYellow);
        for (int y = 3; y < height - 3; y++) {      // the dark blue of the start-up notice
            const float t = (float)y / (float)height;
            rect(p, width, 3, y, width - 6, 1, 0xFF000000u | (uint32_t)(78.0f - 34.0f * t) << 16 | (uint32_t)(30.0f - 14.0f * t) << 8 | 20u);
        }
        return p;
    }

    void show(std::vector<uint32_t> p, int width, int height) {
        std::lock_guard lock{g_picture_mutex};
        g_picture = std::move(p);
        g_width = width;
        g_height = height;
        g_version++;
    }

    // The four slots, two by two.
    void draw_slots() {
        const GameFont& font = game_font();
        constexpr int kCardWidth = 366, kCardHeight = 224, kGap = 20, kLeft = (kPanel - 2 * kCardWidth - kGap) / 2, kFirst = 84;
        const int width = kPanel, height = kFirst + 2 * kCardHeight + kGap + 66;
        std::vector<uint32_t> p = panel(width, height);
        const auto centred = [&](int left, int span, float y, float size, uint32_t colour, const std::string& s) {
            font.draw(p.data(), width, height, width, (float)left + ((float)span - font.width(s, size)) * 0.5f, y, size, colour, s);
        };
        centred(0, width, 28.0f, 30.0f, kYellow, g_page == Page::Save ? in_language("SAVE STATE", "SALVAR JOGO", "GUARDAR PARTIDA") : in_language("LOAD STATE", "CARREGAR JOGO", "CARGAR PARTIDA"));
        for (int i = 0; i < kStateSlots; i++) {
            const StateSlot& slot = g_slots[i];
            const int x = kLeft + i % 2 * (kCardWidth + kGap), y = kFirst + i / 2 * (kCardHeight + kGap);
            const bool selected = i == g_slot;
            rect(p, width, x, y, kCardWidth, kCardHeight, selected ? kYellow : 0xFF5A4A40u);
            rect(p, width, x + 3, y + 3, kCardWidth - 6, kCardHeight - 6, selected ? kSelected : 0xFF38241Au);
            const int left = x + (kCardWidth - kThumbWidth) / 2, top = y + 8;
            if (slot.used) {
                for (int row = 0; row < kThumbHeight; row++) {
                    std::copy_n(slot.picture.begin() + (size_t)row * kThumbWidth, kThumbWidth, p.begin() + (size_t)(top + row) * width + left);
                }
                centred(x, kCardWidth, (float)(top + kThumbHeight + 7), 17.0f, selected ? kYellow : kText, slot.title);
                centred(x, kCardWidth, (float)(top + kThumbHeight + 30), 14.0f, kText, slot.when);
            } else {
                rect(p, width, left, top, kThumbWidth, kThumbHeight, 0xFF20140Eu);
                centred(x, kCardWidth, (float)(top + kThumbHeight / 2 - 10), 20.0f, kGrey, in_language("Empty", "Vazio", "Vac\xEDo"));
            }
            rect(p, width, left, top, 34, 30, selected ? kYellow : 0xFF5A4A40u);
            centred(left, 34, (float)(top + 6), 18.0f, selected ? 0xFF301808u : kText, std::to_string(i + 1));
        }
        const float y = (float)(height - 44);
        const std::string number = std::to_string(g_slot + 1);
        switch (g_step) {
            case Step::Overwrite: centred(0, width, y, 18.0f, kYellow, in_language("Replace what is in slot ", "Substituir o que est\xE1 no espa\xE7o ", "\xBFReemplazar lo que hay en el espacio ") + number + in_language("?   A = Yes   B = No", "?   A = Sim   B = N\xE3o", "?   A = S\xED   B = No")); break;
            case Step::Saving: centred(0, width, y, 18.0f, kYellow, in_language("Saving...", "Salvando...", "Guardando...")); break;
            case Step::Loading: centred(0, width, y, 18.0f, kYellow, in_language("Loading...", "Carregando...", "Cargando...")); break;
            case Step::Choose:
                if (!g_message.empty()) centred(0, width, y, 18.0f, g_message_bad ? kRed : kGreen, g_message);
                else centred(0, width, y, 18.0f, kBlue, g_page == Page::Save ? in_language("A = Save here   B = Back", "A = Salvar aqui   B = Voltar", "A = Guardar aqu\xED   B = Volver") : in_language("A = Load   B = Back", "A = Carregar   B = Voltar", "A = Cargar   B = Volver"));
                break;
        }
        show(std::move(p), width, height);
    }

    // Over the race, not over the menu: in the colours of the game's pause.
    void draw_ready() {
        const GameFont& font = game_font();
        const int width = 560, height = 150;
        std::vector<uint32_t> p((size_t)width * height, 0xFF141414u);
        const auto centred = [&](float y, float size, uint32_t colour, const std::string& s) {
            font.draw(p.data(), width, height, width, ((float)width - font.width(s, size)) * 0.5f, y, size, colour, s);
        };
        centred(32.0f, 34.0f, 0xFFFFE31Eu, in_language("Slot ", "Jogo ", "Partida ") + std::to_string(g_slot + 1) + in_language(" loaded", " carregado", " cargada"));
        centred(94.0f, 21.0f, 0xFF1ECCFBu, in_language("Press A to continue", "Aperte A para continuar", "Pulsa A para continuar"));
        show(std::move(p), width, height);
    }

    void draw() {
        if (g_page == Page::Save || g_page == Page::Load) return draw_slots();
        if (g_page == Page::Ready) return draw_ready();
        g_mode = video_mode();
        const GameFont& font = game_font();
        // With four players there are thirteen rows, which have to be lower for the menu to fit.
        const int kRowHeight = std::min(58, (kMenuScreenHeight - 16 - kTop - kBottom) / (int)g_rows.size());
        const int width = kPanel, height = kTop + (int)g_rows.size() * kRowHeight + kBottom;
        std::vector<uint32_t> p = panel(width, height);
        const auto text = [&](float x, float y, float size, uint32_t colour, const std::string& s) {
            font.draw(p.data(), width, height, width, x, y, size, colour, s);
        };
        const auto centred = [&](float y, float size, uint32_t colour, const std::string& s) {
            text(((float)width - font.width(s, size)) * 0.5f, y, size, colour, s);
        };
        centred(26.0f, 32.0f, kYellow, in_language("PORT MENU", "MENU DO PORT", "MEN\xDA DEL PORT"));
        centred(70.0f, 17.0f, kBlue, g_mode == kDockedMode ? in_language("Video options of Docked Mode", "Op\xE7\xF5""es de v\xED""deo do Modo Dock", "Opciones de video del Modo TV")
                                                           : in_language("Video options of Handheld Mode", "Op\xE7\xF5""es de v\xED""deo do Modo Port\xE1til", "Opciones de video del Modo Port\xE1til"));
        constexpr float kSize = 21.0f, kValueRight = kPanel - 48.0f;
        for (size_t i = 0; i < g_rows.size(); i++) {
            const Row& row = g_rows[i];
            const int y = kTop + (int)i * kRowHeight;
            const bool selected = (int)i == g_selected;
            if (selected) rect(p, width, 22, y, width - 44, kRowHeight - 6, kSelected);
            const uint32_t colour = selected ? kYellow : kText;
            const float text_y = (float)y + (float)(kRowHeight - 6 - 24) * 0.5f;
            std::string name, value;
            switch (row.kind) {
                case kRumble: {
                    const int percent = rumble_now(row.port);
                    name = in_language("Rumble - Player ", "Vibra\xE7\xE3o - Jogador ", "Vibraci\xF3n - Jugador ") + std::to_string(row.port + 1);
                    value = percent > 0 ? std::to_string(percent) : in_language("Off", "Desligada", "No");
                    constexpr int kSteps = 10, kStep = 20;
                    const int left = (int)kValueRight - 90 - kSteps * kStep;
                    for (int s = 0; percent > 0 && s < kSteps; s++) {
                        const bool lit = percent >= (s + 1) * 100 / kSteps;
                        const int h = 10 + s * 2;
                        rect(p, width, left + s * kStep, y + (kRowHeight + 22) / 2 - h, kStep - 6, h, lit ? kYellow : 0xFF5A4A40u);
                    }
                    break;
                }
                case kAntialias:
                    name = "Anti-Aliasing";
                    {
                        static const char* const kNames[kAntialiasLevels] = {"Off", "Low", "Medium", "High"};
                        static const char* const kNomes[kAntialiasLevels] = {"Desligado", "Baixo", "M\xE9""dio", "Alto"};
                        static const char* const kNombres[kAntialiasLevels] = {"No", "Bajo", "Medio", "Alto"};
                        value = std::string("< ") + in_language(kNames, kNomes, kNombres)[antialias_now()] + " >";
                    }
                    break;
                case kHdTextures:
                    name = in_language("HD Graphics Pack", "Gr\xE1""ficos HD", "Gr\xE1""ficos HD");
                    value = !g_have_hd ? in_language("Not Installed", "Ausente", "No Instalado") : hd_textures_now() ? in_language("On", "Ligado", "S\xED") : in_language("Off", "Desligado", "No");
                    break;
                case kResolution: {
                    static const char* const kNames[] = {"High", "Low", "Medium", "High", "Very High"};    // 0: the screen's own
                    static const char* const kNomes[] = {"Alta", "Baixa", "M\xE9""dia", "Alta", "Muito Alta"};
                    static const char* const kNombres[] = {"Alta", "Baja", "Media", "Alta", "Muy Alta"};
                    name = in_language("Resolution", "Resolu\xE7\xE3o", "Resoluci\xF3n");
                    value = std::string("< ") + in_language(kNames, kNomes, kNombres)[std::clamp(resolution_now(), 0, 4)] + " >";
                    break;
                }
                case kFrameRate:
                    name = in_language("Frame Rate", "Quadros por Segundo", "Cuadros por Segundo");
                    value = "< " + std::to_string(frame_rate_now()) + " FPS >";
                    break;
                case kShaders:
                    name = "Shaders - Beta";
                    value = std::string("< ") + screen_filter_name(screen_filter_now()) + " >";
                    break;
                case kAspect:
                    name = in_language("Screen", "Tela", "Pantalla");
                    value = widescreen_now() ? "< 16:9 >" : "< 4:3 >";
                    break;
                case kSave:
                    name = in_language("Save State", "Salvar Jogo", "Guardar Partida");
                    break;
                case kLoad:
                    name = in_language("Load State", "Carregar Jogo", "Cargar Partida");
                    break;
                case kClose:
                    name = selected && g_asked_to_close ? in_language("Press A again to close the game", "Aperte A de novo para fechar o jogo", "Pulsa A otra vez para cerrar el juego") : in_language("Close Game", "Fechar o Jogo", "Cerrar el Juego");
                    break;
            }
            const bool dead = row.kind == kHdTextures && !g_have_hd;
            text(48.0f, text_y, kSize, dead ? kGrey : colour, name);
            text(kValueRight - font.width(value, kSize), text_y, kSize, dead ? kGrey : colour, value);
        }
        if (screen_filter_now() != 0) centred((float)(height - 114), 15.0f, kOrange, in_language("Shaders can cause glitches and slow the game down", "Os shaders podem causar falhas e deixar o jogo lento", "Los shaders pueden causar fallos y hacer el juego m\xE1s lento"));
        centred((float)(height - 90), 17.0f, kBlue, in_language("B = Back to the game", "B = Voltar ao jogo", "B = Volver al juego"));
        centred((float)(height - 56), 14.0f, kGrey, std::string(in_language("Adventure Run NX   Version ", "Adventure Run NX   Vers\xE3o ", "Adventure Run NX   Versi\xF3n ")) + kPortVersion);
        // The address of the project. The game's font has no slash.
        constexpr float kSmall = 14.0f;
        constexpr int kSlash = 8;
        float all = 2.0f * (kSlash + 4);
        for (const char* part : kProject) all += font.width(part, kSmall);
        float x = ((float)width - all) * 0.5f;
        for (int i = 0; i < 3; i++) {
            text(x, (float)(height - 34), kSmall, kGrey, kProject[i]);
            x += font.width(kProject[i], kSmall) + 2.0f;
            for (int row = 0; i < 2 && row < 16; row++) rect(p, width, (int)x + kSlash - 2 - row * (kSlash - 2) / 15, height - 35 + row, 2, 1, kGrey);
            x += kSlash + 2;
        }
        show(std::move(p), width, height);
    }

    // ---- Save states -----------------------------------------------------------------------------
    void open_slots(Page page) {
        g_page = page;
        g_step = Step::Choose;
        g_message.clear();
        g_slots.clear();
        for (int i = 0; i < kStateSlots; i++) g_slots.push_back(read_slot(i));
    }

    void say(const std::string& message, bool bad) {
        g_step = Step::Choose;
        g_message = message;
        g_message_bad = bad;
    }

    // The game goes on behind the menu until it answers (port_menu_tick).
    void start_save() {
        g_step = Step::Saving;
        slot_job_start(true, g_slot, true);
    }

    void slots_keys(unsigned pressed) {
        if (g_step == Step::Overwrite) {
            if (pressed & kMenuAccept) start_save();
            else if (pressed & kMenuBack) g_step = Step::Choose;
            return;
        }
        if (g_step != Step::Choose) {
            return;
        }
        g_message.clear();
        if (pressed & kMenuBack) {
            g_page = Page::Main;
        } else if (pressed & (kMenuLeft | kMenuRight)) {
            g_slot ^= 1;
        } else if (pressed & (kMenuUp | kMenuDown)) {
            g_slot ^= 2;
        } else if (pressed & kMenuAccept) {
            if (g_page == Page::Save) {
                if (g_slots[g_slot].used) g_step = Step::Overwrite;
                else start_save();
            } else if (!g_slots[g_slot].used) {
                say(in_language("Slot ", "O espa\xE7o ", "El espacio ") + std::to_string(g_slot + 1) + in_language(" is empty", " est\xE1 vazio", " est\xE1 vac\xEDo"), true);
            } else {
                g_step = Step::Loading;
                slot_job_start(false, g_slot, true);
            }
        }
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
                set_antialias((antialias_now() + step + kAntialiasLevels) % kAntialiasLevels);
                break;
            case kHdTextures:
                if (g_have_hd) set_hd_textures(!hd_textures_now());
                break;
            case kResolution:       // the same as in the game's Options
                bar_nx_set_resolution((std::clamp(resolution_now(), 0, 4) + (resolution_now() == 0 ? 2 : -1) + step + 4) % 4 + 1);
                break;
            case kFrameRate:
                set_frame_rate(30 + (((frame_rate_now() - 30) / 15 + step + 3) % 3) * 15);
                break;
            case kShaders:
                set_screen_filter((screen_filter_now() + step + kScreenFilters) % kScreenFilters);
                break;
            case kAspect:
                set_widescreen(!widescreen_now());
                break;
            case kSave: case kLoad: case kClose:
                break;
        }
    }
}

bool bar::nx::port_menu_open() {
    return g_open.load();
}

void bar::nx::port_menu_show(unsigned players, unsigned keys, uint64_t now) {
    if (!ultramodern::is_game_started() || !game_font().loaded() || slot_job_busy()) {
        return;
    }
    g_rows = {{kLoad, 0}, {kSave, 0}};
    for (int port = 0; port < 4; port++) {
        if (players & (1u << port)) g_rows.push_back({kRumble, port});
    }
    g_rows.push_back({kAntialias, 0});
    g_rows.push_back({kHdTextures, 0});
    g_rows.push_back({kResolution, 0});
    g_rows.push_back({kFrameRate, 0});
    g_rows.push_back({kShaders, 0});
    g_rows.push_back({kAspect, 0});
    g_rows.push_back({kClose, 0});
    g_page = Page::Main;
    g_step = Step::Choose;
    g_selected = 0;
    g_asked_to_close = false;
    std::error_code error;
    g_have_hd = std::filesystem::exists(data_dir() / "hd_textures.bin", error);
    g_held = keys;
    g_repeat_at = now + 400000000ull;
    draw();
    ultramodern::set_paused(true);
    want_state_picture();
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
    if (g_page == Page::Ready) {
        if (pressed & (kMenuAccept | kMenuBack)) close();
        return;
    }
    if (g_page != Page::Main) {
        slots_keys(pressed);
        draw();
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
    } else if (row.kind == kSave || row.kind == kLoad) {
        if (pressed & kMenuAccept) open_slots(row.kind == kSave ? Page::Save : Page::Load);
    } else if (pressed & kMenuLeft) {
        change(row, -1);
    } else if (pressed & kMenuRight) {
        change(row, 1);
    } else if ((pressed & kMenuAccept) && row.kind != kRumble) {
        change(row, 1);
    }
    draw();
}

void bar::nx::port_menu_tick() {
    if (!g_open.load()) {
        game_slots_tick();
        return;
    }
    if (g_page == Page::Main && g_mode != video_mode()) draw();     // into the dock, or out of it
    if (g_step != Step::Saving && g_step != Step::Loading) {
        return;
    }
    const std::string number = std::to_string(g_slot + 1);
    switch (slot_job_tick()) {
        case SlotResult::Working: return;
        case SlotResult::Saved:
            g_slots[g_slot] = read_slot(g_slot);
            say(in_language("Saved in slot ", "Salvo no espa\xE7o ", "Guardado en el espacio ") + number, false);
            break;
        case SlotResult::NotWritten: say(in_language("Not saved: is the SD card full?", "N\xE3o salvou: o cart\xE3o SD est\xE1 cheio?", "No se guard\xF3: \xBFla tarjeta SD est\xE1 llena?"), true); break;
        case SlotResult::NotNow: say(in_language("Not possible at this moment, try again", "Agora n\xE3o d\xE1, tente de novo", "Ahora no se puede, reintenta"), true); break;
        case SlotResult::Unreadable: say(in_language("Slot ", "N\xE3o foi poss\xEDvel ler o espa\xE7o ", "No se pudo leer el espacio ") + number + in_language(" cannot be read", "", ""), true); break;
        case SlotResult::CannotLoad: say(in_language("This state cannot be loaded here, try again", "N\xE3o foi poss\xEDvel carregar aqui, tente de novo", "No se pudo cargar aqu\xED, reintenta"), true); break;
        case SlotResult::Loaded:
            g_step = Step::Choose;
            g_page = Page::Ready;
            break;
    }
    draw();
}

void bar::nx::port_menu_ready(int slot) {
    g_page = Page::Ready;
    g_step = Step::Choose;
    g_slot = slot;
    g_held = ~0u;           // what is held now does not close it
    draw();
    g_open.store(true);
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
