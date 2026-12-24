// installer/screens.cpp - the installer's pages, drawn into plain memory with the console's own font. The host test draws
// the same pages into picture files.
#include "setup.h"

#include <algorithm>
#include <cmath>
#include <map>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma GCC diagnostic pop

namespace {
    using namespace setup;

    // Every text, in the order of Language.
    struct Text { const char* in[kLanguages]; };
    constexpr Text kSubtitle{{"Installation", "Instalação", "Instalación", "Installation", "Installation"}};
    constexpr Text kWelcome[] = {
        {{"This puts the game on your console, ready to play:", "Isto deixa o jogo pronto para jogar no seu console:",
          "Esto deja el juego listo para jugar en tu consola:", "Das Spiel wird spielfertig auf deiner Konsole eingerichtet:",
          "Ceci installe le jeu sur votre console, prêt à jouer :"}},
        {{"•  the game and a copy of your ROM, in their folder", "•  o jogo e uma cópia da sua ROM, na pasta deles",
          "•  el juego y una copia de tu ROM, en su carpeta", "•  das Spiel und eine Kopie deines ROMs, in ihrem Ordner",
          "•  le jeu et une copie de votre ROM, dans leur dossier"}},
        {{"•  the shaders, made from your ROM, so the first races do not stutter", "•  os shaders, feitos da sua ROM, para as primeiras corridas não travarem",
          "•  los shaders, hechos de tu ROM, para que las primeras carreras no den tirones", "•  die Shader, aus deinem ROM, damit die ersten Rennen nicht ruckeln",
          "•  les shaders, tirés de votre ROM, pour des premières courses sans saccades"}},
        {{"•  an icon on the HOME menu", "•  um ícone no menu HOME", "•  un icono en el menú HOME", "•  ein Symbol im HOME-Menü", "•  une icône dans le menu HOME"}},
    };
    constexpr Text kNeeds{{"You need your own dump of the USA cartridge on the SD card (.z64, .n64 or .v64). No game data is included.",
        "Você precisa da sua própria cópia do cartucho americano (USA) no cartão SD (.z64, .n64 ou .v64). Nenhum dado do jogo vem incluído.",
        "Necesitas tu propia copia del cartucho de EE. UU. (USA) en la tarjeta SD (.z64, .n64 o .v64). No se incluye ningún dato del juego.",
        "Du brauchst deine eigene Kopie des US-Moduls (USA) auf der SD-Karte (.z64, .n64 oder .v64). Spieldaten sind nicht enthalten.",
        "Il vous faut votre propre copie de la cartouche américaine (USA) sur la carte SD (.z64, .n64 ou .v64). Aucune donnée du jeu n'est incluse."}};
    constexpr Text kWhere{{"Where is your ROM?", "Onde está a sua ROM?", "¿Dónde está tu ROM?", "Wo ist dein ROM?", "Où est votre ROM ?"}};
    constexpr Text kEmpty{{"No folders and no ROMs here", "Nenhuma pasta e nenhuma ROM aqui", "Aquí no hay carpetas ni ROMs", "Hier gibt es keine Ordner und keine ROMs", "Aucun dossier ni ROM ici"}};
    constexpr Text kReading{{"Checking the ROM...", "Conferindo a ROM...", "Comprobando la ROM...", "ROM wird geprüft...", "Vérification de la ROM..."}};
    constexpr Text kRefused[] = {
        {{"", "", "", "", ""}},
        {{"The file cannot be read.", "Não foi possível ler o arquivo.", "No se puede leer el archivo.", "Die Datei kann nicht gelesen werden.", "Le fichier ne peut pas être lu."}},
        {{"This is not a Nintendo 64 ROM.", "Isto não é uma ROM de Nintendo 64.", "Esto no es una ROM de Nintendo 64.", "Das ist kein Nintendo-64-ROM.", "Ce n'est pas une ROM de Nintendo 64."}},
        {{"This is not Beetle Adventure Racing! (USA), or the dump was changed.", "Esta não é a Beetle Adventure Racing! (USA), ou a cópia foi alterada.",
          "Esta no es Beetle Adventure Racing! (USA), o la copia fue modificada.", "Das ist nicht Beetle Adventure Racing! (USA), oder die Kopie wurde verändert.",
          "Ce n'est pas Beetle Adventure Racing! (USA), ou la copie a été modifiée."}},
    };
    constexpr Text kFound{{"This is the right ROM", "É a ROM certa", "Es la ROM correcta", "Das ist das richtige ROM", "C'est la bonne ROM"}};
    constexpr Text kConfirm[] = {
        {{"Your file stays where it is; the game gets a copy in", "Seu arquivo fica onde está; o jogo recebe uma cópia em",
          "Tu archivo se queda donde está; el juego recibe una copia en", "Deine Datei bleibt, wo sie ist; das Spiel bekommt eine Kopie in",
          "Votre fichier reste où il est ; le jeu en reçoit une copie dans"}},
        {{"sdmc:/switch/adventurerunnx", "sdmc:/switch/adventurerunnx", "sdmc:/switch/adventurerunnx", "sdmc:/switch/adventurerunnx", "sdmc:/switch/adventurerunnx"}},
        {{"Saves and settings that are already there are kept.", "Jogos salvos e configurações que já estiverem lá são mantidos.",
          "Las partidas y los ajustes que ya estén ahí se conservan.", "Vorhandene Spielstände und Einstellungen bleiben erhalten.",
          "Les sauvegardes et réglages déjà présents sont conservés."}},
    };
    constexpr Text kWorking{{"Installing...", "Instalando...", "Instalando...", "Wird installiert...", "Installation en cours..."}};
    constexpr Text kSteps_[] = {
        {{"Game", "Jogo", "Juego", "Spiel", "Jeu"}},
        {{"Copy of the ROM", "Cópia da ROM", "Copia de la ROM", "Kopie des ROMs", "Copie de la ROM"}},
        {{"Shaders", "Shaders", "Shaders", "Shader", "Shaders"}},
        {{"Icon on the HOME menu", "Ícone no menu HOME", "Icono en el menú HOME", "Symbol im HOME-Menü", "Icône du menu HOME"}},
    };
    constexpr Text kKept{{"already there", "já estava lá", "ya estaba", "schon vorhanden", "déjà là"}};
    constexpr Text kGood{{"done", "pronto", "listo", "fertig", "terminé"}};
    constexpr Text kFailed{{"failed", "falhou", "falló", "fehlgeschlagen", "échec"}};
    constexpr Text kReady{{"Ready to race!", "Pronto para correr!", "¡Listo para correr!", "Bereit zum Rennen!", "Prêt pour la course !"}};
    constexpr Text kStart{{"Start Adventure Run NX from its icon on the HOME menu. If it does not open, the console lacks sigpatches.",
        "Abra o Adventure Run NX pelo ícone no menu HOME. Se ele não abrir, faltam os sigpatches no console.",
        "Abre Adventure Run NX desde su icono en el menú HOME. Si no se abre, a la consola le faltan los sigpatches.",
        "Starte Adventure Run NX über das Symbol im HOME-Menü. Öffnet es sich nicht, fehlen der Konsole Sigpatches.",
        "Lancez Adventure Run NX depuis son icône du menu HOME. S'il ne s'ouvre pas, il manque les sigpatches."}};
    constexpr Text kNoIcon{{"The game is installed, but its icon could not be made.", "O jogo está instalado, mas não foi possível criar o ícone.",
        "El juego está instalado, pero no se pudo crear el icono.", "Das Spiel ist installiert, aber das Symbol konnte nicht erstellt werden.",
        "Le jeu est installé, mais son icône n'a pas pu être créée."}};
    constexpr Text kHbmenu{{"It also starts from hbmenu, opened by holding R while you start any game.", "Ele também abre pelo hbmenu, aberto segurando R ao iniciar qualquer jogo.",
        "También se abre desde hbmenu, manteniendo R al iniciar cualquier juego.", "Es startet auch im hbmenu: beim Start eines Spiels R gedrückt halten.",
        "Il se lance aussi depuis hbmenu, ouvert en maintenant R au lancement d'un jeu."}};
    constexpr Text kNotDone{{"The installation is not complete", "A instalação não foi concluída", "La instalación no se completó", "Die Installation ist nicht vollständig", "L'installation n'est pas complète"}};
    constexpr Text kSpace{{"The SD card may be full: about 48 MB must be free. Then run the installer again.",
        "O cartão SD pode estar cheio: são precisos cerca de 48 MB livres. Depois, abra o instalador de novo.",
        "La tarjeta SD puede estar llena: hacen falta unos 48 MB libres. Luego abre el instalador otra vez.",
        "Die SD-Karte ist vielleicht voll: etwa 48 MB müssen frei sein. Danach das Installationsprogramm neu starten.",
        "La carte SD est peut-être pleine : il faut environ 48 Mo libres. Relancez ensuite l'installateur."}};
    constexpr Text kContinue{{"Continue", "Continuar", "Continuar", "Weiter", "Continuer"}};
    constexpr Text kOpen{{"Open", "Abrir", "Abrir", "Öffnen", "Ouvrir"}};
    constexpr Text kBack{{"Back", "Voltar", "Volver", "Zurück", "Retour"}};
    constexpr Text kInstall{{"Install", "Instalar", "Instalar", "Installieren", "Installer"}};
    constexpr Text kLeave{{"Exit", "Sair", "Salir", "Beenden", "Quitter"}};
    constexpr Text kDoNotClose{{"Please do not turn the console off.", "Não desligue o console.", "No apagues la consola.", "Bitte die Konsole nicht ausschalten.", "N'éteignez pas la console."}};

    constexpr uint32_t kYellow = 0xFF1FC7FA, kWhite = 0xFFFFFFFF, kGrey = 0xFFC8BEB4, kGreen = 0xFF6EDC78, kRed = 0xFF6E78FF, kBlue = 0xFFF0D010;

    struct Font {
        Bytes data;
        stbtt_fontinfo info{};
        bool good = false;
        void open(Bytes bytes) {
            data = std::move(bytes);
            const int at = data.size() > 1000 ? stbtt_GetFontOffsetForIndex(data.data(), 0) : -1;
            good = at >= 0 && stbtt_InitFont(&info, data.data(), at) != 0;
        }
    };
    struct Glyph {
        int x = 0, y = 0, w = 0, h = 0;
        float advance = 0;
        Bytes cover;
    };
    Font g_font, g_buttons;
    std::vector<uint32_t> g_back;
    std::map<uint64_t, Glyph> g_glyphs;     // by size and character

    uint32_t next(const char*& s) {         // UTF-8
        const auto c = static_cast<uint8_t>(*s++);
        if (c < 0x80) return c;
        const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        uint32_t v = c & (0x3F >> more);
        for (int i = 0; i < more && (*s & 0xC0) == 0x80; i++) v = v << 6 | (static_cast<uint8_t>(*s++) & 0x3F);
        return v;
    }

    const Glyph& glyph(uint32_t character, int size) {
        const auto [it, fresh] = g_glyphs.try_emplace(uint64_t(size) << 32 | character);
        Glyph& g = it->second;
        if (fresh) {
            const bool other = stbtt_FindGlyphIndex(&g_font.info, (int)character) == 0 && g_buttons.good;
            const stbtt_fontinfo* const f = other ? &g_buttons.info : &g_font.info;
            const float scale = stbtt_ScaleForMappingEmToPixels(f, (float)size);
            int advance = 0, bearing = 0;
            stbtt_GetCodepointHMetrics(f, (int)character, &advance, &bearing);
            g.advance = (float)advance * scale;
            if (uint8_t* const b = stbtt_GetCodepointBitmap(f, scale, scale, (int)character, &g.w, &g.h, &g.x, &g.y)) {
                g.cover.assign(b, b + g.w * g.h);
                stbtt_FreeBitmap(b, nullptr);
            }
        }
        return g;
    }

    struct Canvas {
        uint32_t* pixels;
        int stride;

        void blend(int x, int y, uint32_t colour, int cover) const {
            if (x < 0 || y < 0 || x >= kWidth || y >= kHeight) return;
            uint32_t& p = pixels[y * stride + x];
            uint32_t out = 0xFF000000;
            for (int s = 0; s < 24; s += 8) {
                const int from = p >> s & 0xFF, to = colour >> s & 0xFF;
                out |= (uint32_t)(from + (to - from) * cover / 255) << s;
            }
            p = out;
        }
        void box(int x, int y, int w, int h, uint32_t colour, int cover) const {
            for (int j = y; j < y + h; j++) {
                for (int i = x; i < x + w; i++) blend(i, j, colour, cover);
            }
        }
        static float width(const std::string& text, int size) {
            float w = 0;
            for (const char* s = text.c_str(); *s != 0;) w += glyph(next(s), size).advance;
            return w;
        }
        // `y` is the line the letters stand on. Returns where the text ends.
        float text(float x, int y, int size, uint32_t colour, const std::string& text) const {
            for (const char* s = text.c_str(); *s != 0;) {
                const Glyph& g = glyph(next(s), size);
                const int left = (int)std::lround(x) + g.x;
                for (int j = 0; j < g.h; j++) {
                    for (int i = 0; i < g.w; i++) {
                        if (const int c = g.cover[(size_t)(j * g.w + i)]; c != 0) blend(left + i, y + g.y + j, colour, c);
                    }
                }
                x += g.advance;
            }
            return x;
        }
        // Over as many lines as it needs; returns the line after.
        int paragraph(int x, int y, int wide, int size, uint32_t colour, const std::string& words) const {
            std::string line;
            for (size_t at = 0; at < words.size();) {
                size_t end = words.find(' ', at);
                if (end == std::string::npos) end = words.size();
                const std::string longer = line + (line.empty() ? "" : " ") + words.substr(at, end - at);
                if (!line.empty() && width(longer, size) > (float)wide) {
                    text((float)x, y, size, colour, line);
                    y += size * 3 / 2;
                    line = words.substr(at, end - at);
                } else {
                    line = longer;
                }
                at = end + 1;
            }
            text((float)x, y, size, colour, line);
            return y + size * 3 / 2;
        }
    };

    // Cut at the front, where a path says the least.
    std::string shorten(std::string text, int size, float wide) {
        if (Canvas::width(text, size) <= wide) return text;
        while (!text.empty() && Canvas::width("…" + text, size) > wide) {
            size_t n = 1;
            while (n < text.size() && (text[n] & 0xC0) == 0x80) n++;
            text.erase(0, n);
        }
        return "…" + text;
    }

    constexpr int kLeft = 130, kWide = kWidth - 2 * kLeft;

    void keys(const Canvas& c, std::initializer_list<std::pair<const char*, std::string>> list) {
        float x = (float)kLeft;
        for (const auto& [button, what] : list) {
            // Nintendo's extension font has the buttons from U+E0E0 on.
            const std::string name = button;
            const uint32_t picture = name == "A" ? 0xE0E0 : name == "B" ? 0xE0E1 : 0xE0EF;
            if (g_buttons.good && stbtt_FindGlyphIndex(&g_buttons.info, (int)picture) != 0) {
                const std::string utf8 = {(char)0xEE, (char)(0x80 | (picture >> 6 & 0x3F)), (char)(0x80 | (picture & 0x3F))};
                x = c.text(x, 638, 30, kWhite, utf8);
            } else {
                x = c.text(x, 636, 26, kYellow, name);
            }
            x = c.text(x + 10, 636, 24, kWhite, what) + 44;
        }
    }
}

bool setup::screens_begin(Bytes font, Bytes buttons, std::vector<uint32_t> picture) {
    g_font.open(std::move(font));
    g_buttons.open(std::move(buttons));
    // The picture behind everything, darkened once: the panel over it is darker still.
    g_back.assign((size_t)kWidth * kHeight, 0xFF30180F);
    for (size_t i = 0; i < g_back.size(); i++) {
        const int x = (int)(i % kWidth), y = (int)(i / kWidth);
        const bool panel = x >= 90 && x < kWidth - 90 && y >= 50 && y < kHeight - 50;
        if (picture.size() != g_back.size()) continue;
        uint32_t out = 0xFF000000;
        const int dark[3] = {14, 20, 40};
        for (int s = 0; s < 3; s++) {
            const int v = picture[i] >> (8 * s) & 0xFF;
            out |= (uint32_t)(panel ? (v * 13 + dark[s] * 87) / 100 : v * 75 / 100) << (8 * s);
        }
        g_back[i] = out;
    }
    return g_font.good;
}

void setup::draw(const View& view, uint32_t* pixels, int stride) {
    for (int y = 0; y < kHeight; y++) std::copy_n(&g_back[(size_t)y * kWidth], kWidth, pixels + y * stride);
    const Canvas c{pixels, stride};
    const auto say = [&](const Text& t) { return std::string(t.in[view.language]); };

    const float x = c.text((float)kLeft, 112, 40, kYellow, "Adventure Run NX");
    c.text(x + 18, 112, 24, kBlue, say(kSubtitle));
    c.box(kLeft, 130, kWide, 2, kYellow, 150);

    switch (view.page) {
        case Page::Welcome: {
            int y = 200;
            for (const Text& t : kWelcome) y = c.paragraph(kLeft, y, kWide, 27, &t == kWelcome ? kWhite : kGrey, say(t)) + 14;
            c.paragraph(kLeft, y + 34, kWide, 23, kWhite, say(kNeeds));
            keys(c, {{"A", say(kContinue)}, {"+", say(kLeave)}});
            break;
        }
        case Page::Browse: {
            c.text((float)kLeft, 180, 30, kWhite, say(kWhere));
            c.text((float)kLeft, 212, 20, kGrey, shorten(view.folder, 20, (float)kWide));
            constexpr int kTop = 228, kLine = 36;
            for (int row = 0; row < kRows && view.top + row < (int)view.entries.size(); row++) {
                const Entry& e = view.entries[(size_t)(view.top + row)];
                const int y = kTop + row * kLine;
                const bool chosen = view.top + row == view.chosen;
                if (chosen) c.box(kLeft - 14, y, kWide + 28, kLine, kYellow, 235);
                const uint32_t colour = chosen ? 0xFF281408 : e.folder ? kGrey : kWhite;
                if (e.folder) {         // a small folder
                    c.box(kLeft, y + 9, 10, 4, colour, 255);
                    c.box(kLeft, y + 12, 24, 15, colour, 255);
                } else {                // a small cartridge
                    c.box(kLeft + 2, y + 9, 20, 18, colour, 255);
                    c.box(kLeft + 7, y + 13, 10, 7, chosen ? kYellow : 0xFF3C2314, 255);
                }
                c.text((float)kLeft + 38, y + 26, 23, colour, shorten(e.name, 23, (float)kWide - 50));
            }
            if (view.entries.empty()) c.text((float)kLeft, kTop + 40, 24, kGrey, say(kEmpty));
            if ((int)view.entries.size() > kRows) {
                const int all = kRows * kLine, count = (int)view.entries.size();
                c.box(kWidth - 108, kTop, 6, all, kWhite, 50);
                c.box(kWidth - 108, kTop + all * view.top / count, 6, std::max(12, all * kRows / count), kYellow, 255);
            }
            if (view.reading) c.text((float)kLeft, 590, 24, kBlue, say(kReading));
            else if (view.refused != Rom::Good) c.text((float)kLeft, 590, 24, kRed, say(kRefused[(int)view.refused]));
            keys(c, {{"A", say(kOpen)}, {"B", say(kBack)}, {"+", say(kLeave)}});
            break;
        }
        case Page::Confirm: {
            c.text((float)kLeft, 200, 32, kGreen, say(kFound));
            c.text((float)kLeft, 246, 23, kWhite, shorten(view.rom, 23, (float)kWide));
            c.paragraph(kLeft, 330, kWide, 24, kGrey, say(kConfirm[0]));
            c.text((float)kLeft, 366, 24, kWhite, say(kConfirm[1]));
            c.paragraph(kLeft, 430, kWide, 24, kGrey, say(kConfirm[2]));
            keys(c, {{"A", say(kInstall)}, {"B", say(kBack)}, {"+", say(kLeave)}});
            break;
        }
        case Page::Working:
        case Page::Done: {
            const bool done = view.page == Page::Done;
            const bool playable = view.steps[StepRom] == State::Good || view.steps[StepRom] == State::Kept;
            c.text((float)kLeft, 190, 32, !done ? kWhite : playable ? kGreen : kRed, say(!done ? kWorking : playable ? kReady : kNotDone));
            for (int i = 0; i < kSteps; i++) {
                const int y = 252 + i * 54;
                const State s = view.steps[i];
                c.text((float)kLeft, y, 26, s == State::Waiting ? kGrey : kWhite, say(kSteps_[i]));
                if (s == State::Now) {
                    c.box(640, y - 16, 460, 14, kWhite, 50);
                    c.box(640, y - 16, 460 * std::clamp(view.percent, 0, 100) / 100, 14, kYellow, 255);
                } else if (s != State::Waiting) {
                    c.text(640, y, 24, s == State::Failed ? kRed : kGreen, say(s == State::Failed ? kFailed : s == State::Kept ? kKept : kGood));
                }
            }
            if (!done) {
                c.text((float)kLeft, 636, 24, kGrey, say(kDoNotClose));
                break;
            }
            if (!playable) {
                c.paragraph(kLeft, 510, kWide, 23, kWhite, say(kSpace));
            } else if (view.steps[StepIcon] == State::Good) {
                c.paragraph(kLeft, 490, kWide, 23, kWhite, say(kStart) + " " + say(kHbmenu));
            } else {
                const int y = c.paragraph(kLeft, 490, kWide, 23, kWhite, say(kNoIcon) + (view.problem.empty() ? "" : " (" + view.problem + ")"));
                c.paragraph(kLeft, y, kWide, 23, kGrey, say(kHbmenu));
            }
            keys(c, {{"+", say(kLeave)}});
            break;
        }
    }
}
