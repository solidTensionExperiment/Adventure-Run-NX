// installer/setup.h - what the installer does with files (setup.cpp) and what it shows (screens.cpp).
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace setup {

using Bytes = std::vector<uint8_t>;

// ---- Files ----------------------------------------------------------------------------------------------------------
struct Entry {
    std::string name;
    bool folder;
};
// Folders first, then ROMs (.z64, .n64, .v64), by name.
std::vector<Entry> list_folder(const std::string& folder);

enum class Rom { Good, Unreadable, NotARom, OtherGame };
Rom read_rom(const std::string& path, Bytes& rom);          // Good: `rom` has the cartridge's bytes

using Progress = std::function<void(int percent)>;
enum class Copied { Yes, Kept, NoSpace, Failed };
void adopt_old_folder();                                    // of versions up to 1.1.9
bool enough_space();
Copied copy_game(const std::string& from, const Progress& progress);     // Kept: the one there is as new or newer
Copied copy_rom(const Bytes& rom, const Progress& progress);             // Kept: it was there
bool make_shaders(const Bytes& rom, int& count);
Bytes read_file(const std::string& path);

// ---- Screens --------------------------------------------------------------------------------------------------------
enum Language { English, Portuguese, Spanish, German, French, kLanguages };
enum class Page { Welcome, Browse, Confirm, Working, Done };
enum class State { Waiting, Now, Good, Kept, Failed };
enum Step { StepGame, StepRom, StepShaders, StepIcon, kSteps };

struct View {
    Page page = Page::Welcome;
    Language language = English;
    std::string folder = "sdmc:/";          // Browse
    std::vector<Entry> entries;
    int chosen = 0, top = 0;
    Rom refused = Rom::Good;                // why the last file was not taken
    bool reading = false;
    std::string rom;                        // Confirm: the file's path
    State steps[kSteps] = {};
    int percent = 0;
    std::string problem;                    // Done
};
constexpr int kWidth = 1280, kHeight = 720, kRows = 9;

// `font`: any TrueType font; `buttons`: Nintendo's with the buttons' pictures, or empty. `picture`: 1280x720 RGBA, or empty.
bool screens_begin(Bytes font, Bytes buttons, std::vector<uint32_t> picture);
void draw(const View& view, uint32_t* pixels, int stride);

}
