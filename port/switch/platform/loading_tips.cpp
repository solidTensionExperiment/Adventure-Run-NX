// platform/loading_tips.cpp - what is behind "Loading": a picture of the game over the whole screen and, on it, tips on what
// this port does differently from the N64's game.
//
// The picture (loading_art.png, scripts/make-loading-art.py) is a scene the port itself has drawn. The texts are in the
// game's font, from the user's ROM. The tips change by themselves until left or right is pressed; from then on only by hand.
// loading_screen.cpp puts the result into the window; the buttons are read by the notice's thread (disclaimer_switch.cpp).
//
// The shaders are often ready while the notice is still up, so the picture stays for a few seconds more: kStay after the
// notice or the last left or right, or until A.
#include "platform.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <thread>
#include <vector>

#include <png.h>

#include "game_font.h"
#include "language.h"

__asm__(".section .rodata.loading_art,\"a\"\n"
        ".balign 16\n"
        ".global bar_loading_art\n"
        "bar_loading_art:\n"
        ".incbin \"" BAR_LOADING_ART "\"\n"
        ".global bar_loading_art_end\n"
        "bar_loading_art_end:\n"
        ".byte 0\n"
        ".previous\n");
extern "C" const uint8_t bar_loading_art[], bar_loading_art_end[];

namespace {
    using Clock = std::chrono::steady_clock;
    constexpr int kWidth = bar::nx::kPictureWidth, kHeight = bar::nx::kPictureHeight, kPanel = bar::nx::kPanelRow;
    constexpr int64_t kEach = 8000, kStay = 8000;      // ms
    constexpr uint32_t kYellow = 0xFF1FC7FAu, kText = 0xFFF4F4F4u, kDim = 0xFF8C8C8Cu;

    // The font has no plus sign and no slash. At most two lines each at the size below.
    struct Tip { const char *english, *portuguese; };
    constexpr Tip kTips[] = {
        {"The N64 drew 320 x 240 pixels. Here the resolution goes up to 1280 x 960: Options > Video > More Options.",
         "O N64 desenhava 320 x 240 pixels. Aqui a resolu\xE7\xE3o vai at\xE9 1280 x 960: Op\xE7\xF5""es > V\xED""deo > Mais Op\xE7\xF5""es."},
        {"The original was made for 4:3 TVs. The port shows the races in 16:9, with more of the track at both sides and nothing stretched.",
         "O original foi feito para TVs 4:3. O port mostra as corridas em 16:9, com mais pista dos dois lados e sem esticar a imagem."},
        {"New in the port: four save states. Save in the middle of a race, from the pause menu, and go on another day.",
         "Novidade do port: quatro jogos salvos. Salve no meio da corrida, pelo menu de pausa, e continue outro dia."},
        {"The N64 had only one stick. Here the right stick looks around the car while you drive.",
         "O N64 tinha s\xF3 um anal\xF3gico. Aqui o anal\xF3gico direito olha em volta do carro enquanto voc\xEA dirige."},
        {"The port shows trees, signs and shortcuts from farther away: by default, 1.5 times the distance of the original.",
         "O port mostra \xE1rvores, placas e atalhos de mais longe: por padr\xE3o, uma vez e meia a dist\xE2ncia do original."},
        {"On the N64 you needed a Controller Pak to save. Here your progress goes to the SD card by itself.",
         "No N64 era preciso ter um Controller Pak para salvar. Aqui seu progresso vai sozinho para o cart\xE3o SD."},
        {"No Rumble Pak needed: your controller vibrates in crashes, on rough ground and when the car lands on its wheels.",
         "N\xE3o precisa de Rumble Pak: o controle vibra nas batidas, no ch\xE3o irregular e quando o carro cai sobre as rodas."},
        {"Steer by tilting: press Y in Options > Controller. Each control profile keeps its own gyro settings.",
         "Vire inclinando o controle: aperte Y em Op\xE7\xF5""es > Controle. Cada perfil guarda seu pr\xF3prio ajuste de gyro."},
        {"There are two sets of video options: one for the dock and one for handheld mode. Each is kept, and changes by itself.",
         "As op\xE7\xF5""es de v\xED""deo s\xE3o salvas duas vezes: uma para o dock e outra para o modo port\xE1til. A troca \xE9 autom\xE1tica."},
        {"Choose 30, 45 or 60 frames per second in Options > Video > More Options. Fewer frames save battery.",
         "Escolha 30, 45 ou 60 quadros por segundo em Op\xE7\xF5""es > V\xED""deo > Mais Op\xE7\xF5""es. Com menos quadros, a bateria dura mais."},
        {"Three custom profiles for your buttons: Options > Controller. In a race, change them in the pause menu.",
         "Tr\xEAs perfis personalizados para os seus bot\xF5""es: Op\xE7\xF5""es > Controle. Na corrida, troque no menu de pausa."},
        {"With the optional HD graphics pack the textures are four times as sharp as on the N64. Turn it on or off in More Options.",
         "Com o pacote opcional de gr\xE1""ficos HD, as texturas t\xEAm quatro vezes a defini\xE7\xE3o do N64. Ligue ou desligue em Mais Op\xE7\xF5""es."},
        {"This version speaks Portuguese, which the original never did: Options > Language. The voices are still in English.",
         "Esta vers\xE3o tem portugu\xEAs, que o original nunca teve: Op\xE7\xF5""es > Idioma. As vozes continuam em ingl\xEAs."},
        {"Beetle Battle fills the 16:9 screen too, with two, three or four players.",
         "A Batalha de Fuscas tamb\xE9m ocupa a tela 16:9, com dois, tr\xEAs ou quatro jogadores."},
        {"Do you have the N64 controller for the Switch? It works here with the buttons of the original game.",
         "Voc\xEA tem o controle de N64 do Switch? Ele funciona aqui com os bot\xF5""es do jogo original."},
        {"Hold plus and minus for two seconds, anywhere in the game, to open the port's own menu.",
         "Segure mais e menos por dois segundos, em qualquer parte do jogo, para abrir o menu do port."},
        {"This is not an emulator: the code of the N64 game was translated and runs directly on your Switch.",
         "Isto n\xE3o \xE9 um emulador: o c\xF3""digo do jogo de N64 foi traduzido e roda direto no seu Switch."},
    };
    constexpr int kTipCount = (int)(sizeof(kTips) / sizeof(kTips[0]));

    std::atomic<int> g_first{0}, g_steps{0};    // the first tip, and how often left or right was pressed
    std::atomic<bool> g_by_hand{false}, g_loaded{false}, g_skip{false}, g_over{false};
    std::atomic<int64_t> g_since{-1}, g_stay{0};

    int64_t now_ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
    }

    int tip_now() {
        int tip = g_first.load() + g_steps.load();
        if (!g_by_hand.load() && g_since.load() >= 0) tip += (int)((now_ms() - g_since.load()) / kEach);
        return ((tip % kTipCount) + kTipCount) % kTipCount;
    }

    uint32_t mix(uint32_t from, uint32_t to, float t) {
        uint32_t out = 0xFF000000u;
        for (int shift = 0; shift < 24; shift += 8) {
            const float a = (float)((from >> shift) & 255), b = (float)((to >> shift) & 255);
            out |= (uint32_t)(a + (b - a) * t + 0.5f) << shift;
        }
        return out;
    }

    // The picture with the title and, below, the shade the tips stand on.
    std::vector<uint32_t> make_base(const bar::nx::GameFont& font) {
        std::vector<uint32_t> pixels((size_t)kWidth * kHeight, 0xFF481C18u);     // the notice's blue, should the picture fail
        png_image image{};
        image.version = PNG_IMAGE_VERSION;
        if (png_image_begin_read_from_memory(&image, bar_loading_art, (size_t)(bar_loading_art_end - bar_loading_art)) != 0) {
            image.format = PNG_FORMAT_RGBA;
            if (image.width != kWidth || image.height != kHeight || png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr) == 0) {
                std::printf("[bar-nx] loading picture: %s\n", image.message);
            }
        }
        png_image_free(&image);
        for (int y = kPanel; y < kHeight; y++) {
            const float t = std::min(1.0f, (float)(y - kPanel) / 90.0f), shade = 0.80f * t * t * (3.0f - 2.0f * t);
            for (int x = 0; x < kWidth; x++) {
                uint32_t& p = pixels[(size_t)y * kWidth + x];
                p = mix(p, 0xFF180A08u, shade);
            }
        }
        font.draw(pixels.data(), kWidth, kHeight, kWidth, 64.0f, 44.0f, 42.0f, kYellow, "ADVENTURE RUN NX");
        return pixels;
    }

    std::vector<std::string> wrap(const bar::nx::GameFont& font, const std::string& text, float size, float room) {
        std::vector<std::string> lines(1);
        for (size_t at = 0; at < text.size();) {
            const size_t end = std::min(text.find(' ', at), text.size());
            const std::string word = text.substr(at, end - at), longer = lines.back().empty() ? word : lines.back() + " " + word;
            if (font.width(longer, size) > room && !lines.back().empty()) lines.push_back(word);
            else lines.back() = longer;
            at = end + 1;
        }
        return lines;
    }

    // Points left (-1) or right (1), with the texts' shadow.
    void arrow(uint32_t* pixels, int cx, int cy, int direction) {
        constexpr int kLong = 9, kHalf = 13;
        for (int pass = 0; pass < 2; pass++) {
            const int shift = pass == 0 ? 2 : 0;
            for (int y = -kHalf; y <= kHalf; y++) {
                const float reach = 2.0f * kLong * (1.0f - (float)std::abs(y) / (kHalf + 1));
                for (int x = 0; x <= 2 * kLong; x++) {
                    const float cover = std::clamp(reach - (float)x + 0.5f, 0.0f, 1.0f);
                    uint32_t& p = pixels[(size_t)(cy + y + shift) * kWidth + cx + direction * (x - kLong) + shift];
                    p = mix(p, pass == 0 ? 0xFF000000u : kYellow, cover);
                }
            }
        }
    }

    std::vector<uint32_t> g_base, g_picture;
}

const uint32_t* bar::nx::loading_picture(bool* changed) {
    static int shown_tip = -1, shown_label = -1;
    const GameFont& font = game_font();
    if (g_base.empty()) {
        g_base = make_base(font);
        g_picture = g_base;
    }
    const int tip = tip_now(), label = g_loaded.load() && !g_over.load() ? 1 : 0;
    *changed = tip != shown_tip || label != shown_label;
    if (!*changed) {
        return g_picture.data();
    }
    shown_tip = tip;
    shown_label = label;
    uint32_t* const pixels = g_picture.data();
    std::copy(g_base.begin() + (size_t)kPanel * kWidth, g_base.end(), g_picture.begin() + (size_t)kPanel * kWidth);

    constexpr float kLeft = 72.0f, kSize = 18.0f;
    font.draw(pixels, kWidth, kHeight, kWidth, kLeft, 566.0f, 21.0f, kYellow, in_language("Tips", "Dicas"));
    for (int i = 0; i < kTipCount; i++) {           // one mark for each tip, at the right
        const int size = 8, x0 = kWidth - (int)kLeft - (kTipCount - i) * 18 + 10, y0 = 573;
        for (int y = 0; y < size; y++) {
            for (int x = 0; x < size; x++) {
                pixels[(size_t)(y0 + y) * kWidth + x0 + x] = i == tip ? kYellow : kDim;
            }
        }
    }
    float y = 604.0f;
    for (const std::string& line : wrap(font, in_language(kTips[tip].english, kTips[tip].portuguese), kSize, kWidth - 2.0f * kLeft)) {
        font.draw(pixels, kWidth, kHeight, kWidth, kLeft, y, kSize, kText, line);
        y += 32.0f;
    }
    arrow(pixels, 34, 626, -1);
    arrow(pixels, kWidth - 34, 626, 1);
    const char* const word = label == 1 ? in_language("Press A to play", "Aperte A para jogar") : in_language("Loading", "Carregando");
    font.draw(pixels, kWidth, kHeight, kWidth, kLeft, 678.0f, 16.0f, kYellow, word);
    return pixels;
}

void bar::nx::loading_picture_free() {
    std::vector<uint32_t>().swap(g_base);
    std::vector<uint32_t>().swap(g_picture);
}

void bar::nx::loading_shown() {
    g_first.store((int)(std::time(nullptr) % kTipCount));
#if defined(BAR_HOSTTEST)
    if (const char* first = std::getenv("BAR_HOSTTEST_TIP")) g_first.store(std::atoi(first));
#endif
    const int64_t now = now_ms();
    int64_t stay = kStay;
#if defined(BAR_HOSTTEST)
    if (const char* ms = std::getenv("BAR_HOSTTEST_TIPS_STAY_MS")) stay = std::atoll(ms);
#endif
    g_stay.store(now + stay);
    g_since.store(now);
}

void bar::nx::loading_step(int direction) {
    if (!g_by_hand.load()) {        // on from the one that is there
        g_first.store(tip_now());
        g_steps.store(0);
        g_by_hand.store(true);
    }
    g_steps.fetch_add(direction);
    g_stay.store(now_ms() + kStay);
}

void bar::nx::loading_skip() {
    if (g_loaded.load()) g_skip.store(true);
}

void bar::nx::loading_wait() {
    g_loaded.store(true);
    while (g_since.load() >= 0 && !g_skip.load() && now_ms() < g_stay.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    g_over.store(true);
}

bool bar::nx::loading_over() {
    return g_over.load();
}
