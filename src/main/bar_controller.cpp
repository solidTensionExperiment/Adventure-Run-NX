// bar_controller.cpp - the Switch build's controls: button patterns, button names, controller screen.
//
// The game has its own controller options (Options > Controller): a pattern per player - Standard,
// Trigger, Wheel or Custom - each a table of nine N64 button masks, and a Custom list that assigns
// buttons one by one. The Switch build keeps that machinery and gives it Switch content:
//
//   * port/switch/platform/input_switch.cpp puts every Switch button on an N64 button of its own
//     (A A, B B, X C-up, Y C-left, L L, R R, ZL Z, ZR C-right, - C-down, + Start), so an N64 mask
//     names exactly one Switch button and the Custom list can tell them all apart. R3 has no N64
//     button left: it is 0x80, a bit of the controller's answer that the N64 never sets;
//   * Standard is ZR gas, ZL brake, Y / B shift up / down, X camera, A hand brake, R3 mirror, L and R
//     horn, - abort. Custom starts from the same;
//   * the Custom list knows entries the game's has not: R3, "L / R" and the right stick's four directions
//     (custom_* below). A direction has no N64 button at all: while driving, input_switch.cpp reports it as
//     one that no action uses (apply_pattern), and the stick leaves the camera alone on that axis;
//   * there are three Customs, "Custom 1" to "Custom 3". For the game all of them are its pattern 3; which one it is, and
//     the maps of the other two, are kept here ("Profiles", below) and in settings.ini;
//   * every profile has its own settings for steering by tilting the controller (bar_gyro.h, input_switch.cpp). Y switches
//     that on, and opens the page for it (bar_menus.cpp), or off;
//   * the game's Wheel is gone, which took gas and brake from the stick; so is Trigger, which would be Standard once more;
//   * the names in the Custom list and the labels on the controller screen are the Switch's, and the
//     controller in the picture is a Switch one (bar_pad_picture.cpp).
//
// Nintendo's N64 controller for the Switch has the game's own buttons, so a player who holds one gets the
// game's own buttons: Standard (A gas, B brake), Trigger and three Customs, with the game's names, labels and picture. It has
// no gyro. Which one a port has can change at any time (adopt below), and each kind keeps its profiles.
//
// The game's Setup Controller knows players 1 and 2, and so does this. From 0.5.6 to 1.1.3 it went on to 3 and 4, who are only
// in a Beetle Battle, whose buttons are fixed. Rule S of the script, which made that possible, stays: save states of those
// versions have its tables.
//
// All of it hangs on hooks that scripts/fix-recompiled.sh (rule L) puts into the selection, plyr and
// uvblit modules. On other platforms every hook here does nothing and the game is unchanged.
//
// Addresses: "selection + 0x....." is the offset in the relocatable selection module, whose data
// symbols the decomp calls D_selection_00400000 + offset; the others are fixed RDRAM.
#include <cstring>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "recomp.h"

#if defined(__SWITCH__)

#include "bar_controls.h"
#include "bar_pad_picture.h"
#include "bar_portuguese.h"

// port/switch/platform/input_switch.cpp: a player's gyro settings (bar_gyro.h, packed), 0 for none. `steers`: it moves the stick;
// otherwise the tilt is only measured, for the page that shows it.
extern "C" void bar_nx_set_gyro(int port, uint32_t gyro, int steers);
// port/switch/platform/settings_switch.cpp: the vibration, on or off, kept in settings.ini.
extern "C" int bar_nx_vibration(int port);
extern "C" void bar_nx_set_vibration(int port, int on);
// The same file, for each kind of controller and player: a line of numbers, and how many there are (kValues below). And the
// two keys that the old Wheel pattern had: how many degrees were full lock, and whether it was inverted.
extern "C" int bar_nx_controls_get(int kind, int port, uint32_t* values, int most);
extern "C" void bar_nx_controls_set(int kind, int port, const uint32_t* values, int count);
extern "C" int bar_nx_old_wheel(int inverted);
// input_switch.cpp: 1 when the port's controller is the N64 one; the right stick's directions held now (bits up, down,
// left, right); and the N64 buttons that stand for those directions while driving, 0 for none.
extern "C" int bar_nx_pad_kind(int port);
extern "C" unsigned bar_nx_right_stick_directions(int port);
extern "C" void bar_nx_set_stick_buttons(int port, const uint16_t buttons[4]);
extern "C" void bar_nx_set_driving(int driving);

// Tables of the selection module that the game made for two players and the hooks of rule S read from here: the Custom
// list's indices (s32 [port][11]), and what the stick and A were doing in the frame before (s32 [port] each).
extern "C" { int32_t bar_port_tables[3] = {}; }

extern "C" {
    // The game's line and text helpers (selection module, lib/bar-decomp).
    void func_selection_0041088C(uint8_t* rdram, recomp_context* ctx);   // the name of the action on a button (mask)
    void func_selection_00410BD0(uint8_t* rdram, recomp_context* ctx);   // horizontal line (x0, x1, y)
    void func_selection_00410D20(uint8_t* rdram, recomp_context* ctx);   // vertical line (y0, y1, x)
    void func_selection_00410E78(uint8_t* rdram, recomp_context* ctx);   // text ending at (x, y)
    void func_selection_00411038(uint8_t* rdram, recomp_context* ctx);   // text starting at (x, y)
}

namespace {
    using namespace bar::pad_picture;
    constexpr int kSelectionSection = 167;          // the module's section index in the recompiled ELF

    // Offsets in the selection module.
    constexpr int kPatternNames = 0x204D0;          // char* [language][4]
    constexpr int kButtonNames = 0x20A7C;           // char* [language][15]
    constexpr int kPrompts = 0x20B30;               // char* [language][3], right after the names' strings
    constexpr int kCurrentPort = 0x20DF0;           // s16: the player whose controller screen is open
    constexpr int kCustomRow = 0x20E38;             // s16: the Custom list's selected row
    constexpr int kCustomWaiting = 0x20E3C;         // s32: it waits for a button
    constexpr int kCustomBlink = 0x20E40;           // f32: since when the prompt shows
    constexpr int kPatternMasks = 0x21670;          // u32 [pattern][9]
    constexpr int kButtonMasks = 0x21768;           // u32 [13]: Custom list index -> N64 button
    constexpr int kDefaultCustom = 0x2179C;         // s32 [9]: Custom list indices of the default
    constexpr int kPakLines = 0x20524;              // char* [5][language]: the page after the transmission (below)
    constexpr int kEmpty = 0x1EF50;                 // ""
    constexpr int kPage = 0x21CE4;                  // s32: which page's title is drawn
    constexpr int kActionNames = 0x217C8;           // char* [language][11]
    constexpr int kSteerNames = kActionNames + 0x28;    // the last of them
    constexpr int kPortTables[3] = {0x21C70, 0x21854, 0x2185C};   // bar_port_tables, in the module
    constexpr int kListedPort = 0x20E48;            // s16: the player of the Options menu's "Setup Controller"
    constexpr int kListedPorts = 0x21BA0;           // 0x34 bytes a port, s16 first: a controller is connected
    constexpr int kAcceptSound = 0x20F38, kNextPage = 0x21D28, kLeavePage = 0x21CDC;    // accepting the Custom list

    // Fixed addresses (gGameSettings and the Controller Pak block).
    constexpr uint32_t kGameSettings = 0x80025CF0;
    constexpr uint32_t kLanguage = kGameSettings + 0x174;        // gOptionsLanguage
    constexpr uint32_t kActiveMasks = kGameSettings + 0x6FC0;    // u32 [port][9]: what a race reads
    constexpr uint32_t kPattern = kGameSettings + 0x7050;        // s32 [port]: gOptionsControllerLayoutMenu
    constexpr uint32_t kSavedCustom = 0x8002D01C;                // u32 [2][9]: gCustomButtonMap
    constexpr uint32_t kSavedPattern = 0x8002D064;               // s8 [2]: gControllerLayout
    constexpr uint32_t kFontExports = 0x80025C00;                // gUvFontExports
    constexpr uint32_t kContExports = 0x80025BE8;                // gUvContExports
    constexpr int kSavedPorts = 2;                               // the game knows the settings of players 1 and 2
    constexpr int kPorts = 4;

    enum Pattern { kWheel = 2, kCustom = 3 };        // the game's; 0 and 1 are the profiles Standard and Trigger
    constexpr int kActions = 9;
    constexpr int kButtons = 13;

    // N64 masks, by the Switch button that input_switch.cpp puts on them.
    constexpr uint32_t kA = 0x8000, kB = 0x4000, kZL = 0x2000, kPlus = 0x1000;
    constexpr uint32_t kUp = 0x0800, kDown = 0x0400, kLeft = 0x0200, kRight = 0x0100;
    constexpr uint32_t kL = 0x0020, kR = 0x0010;
    constexpr uint32_t kX = 0x0008, kMinus = 0x0004, kY = 0x0002, kZR = 0x0001;
    constexpr uint32_t kR3 = 0x0080;
    constexpr uint32_t kN64ZR = 0x0040;     // the N64 controller's own ZR, another bit the N64 never sets
    // In Custom maps only: the right stick up, down, left and right.
    constexpr uint32_t kRightStick[4] = {0x00100000, 0x00200000, 0x00400000, 0x00800000};
    constexpr uint32_t kStick = 0x10000, kStickPedals = 0x20000;   // label ids only

    //                                 gas  brake hand  up  down horn abort   camera mirror
    constexpr uint32_t kSwitchMap[kActions] = {kZR, kZL, kA, kY, kB, kL | kR, kMinus, kX, kR3};
    // The same in 0.5.4 and 0.5.3, whose saves may have it as their Custom map.
    constexpr uint32_t kMap054[kActions] = {kZR, kZL, kA, kR, kL, kB, kMinus, kX, kY};
    constexpr uint32_t kMap053[kActions] = {kZR, kZL, kY, kR, kL, kB, kMinus, kX, kA};
    // The game's own Standard, which is also its default Custom map.
    constexpr uint32_t kN64Map[kActions] = {kA, kB, kMinus, kR, kZL, kZR, kL, kX, kY};

    // In the order of the game's list. ASCII only: the game's font has its accents on other codes.
    const char* const kNames[3][15] = {
        {"L Button", "D-Pad Up", "D-Pad Left", "D-Pad Down", "D-Pad Right", "ZL Button", "Y Button", "R Button",
         "X Button", "ZR Button", "- Button", "A Button", "B Button", "+ Button", "Left Stick"},
        {"L-Knopf", "Kreuz oben", "Kreuz links", "Kreuz unten", "Kreuz rechts", "ZL-Knopf", "Y-Knopf", "R-Knopf",
         "X-Knopf", "ZR-Knopf", "- Knopf", "A-Knopf", "B-Knopf", "+ Knopf", "Linker Stick"},
        {"Bouton L", "Croix haut", "Croix gauche", "Croix bas", "Croix droite", "Bouton ZL", "Bouton Y", "Bouton R",
         "Bouton X", "Bouton ZR", "Bouton -", "Bouton A", "Bouton B", "Bouton +", "Stick gauche"}};
    // The two entries after the game's thirteen, and what an unknown mask shows.
    constexpr int kIndexL = 0, kIndexR = 7, kIndexZR = 9, kIndexR3 = 13, kIndexBoth = 14, kIndexRightStick = 15, kIndexN64ZR = 19,
                  kIndices = 20;
    constexpr int kMore = 7;
    const char* const kMoreNames[3][kMore] = {
        {"R3 Button", "L / R Button", "R-Stick Up", "R-Stick Down", "R-Stick Left", "R-Stick Right", "-"},
        {"R3-Knopf", "L / R-Knopf", "R-Stick oben", "R-Stick unten", "R-Stick links", "R-Stick rechts", "-"},
        {"Bouton R3", "Bouton L / R", "Stick D haut", "Stick D bas", "Stick D gauche", "Stick D droite", "-"}};
    constexpr uint32_t kMoreStrings = 0x80FFEA00;   // after bar_menus.cpp's, above the N64's memory
    constexpr int kMoreStringSize = 16;

    // On the controller's screen, by whether the vibration is on; X changes it.
    const char* const kVibration[2][3][2] = {{{"X = Vibration Off", "X = Vibration On"},
                                              {"X = Vibration aus", "X = Vibration ein"},
                                              {"X = Vibration non", "X = Vibration oui"}},
                                             {{"C Up = Vibration Off", "C Up = Vibration On"},
                                              {"C oben = Vibr. aus", "C oben = Vibr. ein"},
                                              {"C haut = Vibr. non", "C haut = Vibr. oui"}}};
    constexpr uint32_t kVibrationStrings = kMoreStrings + 3 * kMore * kMoreStringSize;
    constexpr int kVibrationStringSize = 24;
    constexpr uint32_t kN64Strings = kVibrationStrings + 2 * 6 * kVibrationStringSize;  // the game's own button names
    // On the same screen, for Switch controllers: Y switches the gyro. And the numbered Customs, made of the game's word.
    const char* const kGyroLine[3][2] = {{"Y = Gyro Off", "Y = Gyro On"}, {"Y = Gyro aus", "Y = Gyro ein"}, {"Y = Gyro non", "Y = Gyro oui"}};
    constexpr uint32_t kGyroStrings = 0x80FFF900, kNameString = kGyroStrings + 6 * 16;
    constexpr uint32_t kStringsEnd = 0x80FFFC00;
    static_assert(kNameString + 0x40 <= kStringsEnd);
    constexpr uint32_t kPortMemory = kStringsEnd;   // bar_port_tables for four players, then "3" and "4"
    constexpr uint32_t kPortDigits = kPortMemory + 4 * 0x2C + 2 * 4 * 4;

    bool g_tables_ready = false;
    uint32_t g_unused[3] = {};              // was in save states until 1.1.3 (bar_controls_state)

    enum PadKind { kSwitchPad = 0, kN64Pad = 1 };
    int g_pad[kPorts] = {};                 // whose pattern and map a player's settings hold now
    bool g_loaded = false;                  // the settings have been read from the pak, if there were any
    bool g_indices_stale[kPorts] = {};      // the Custom list's table does not show the map yet
    uint32_t g_game_masks[3][kActions] = {};    // the game's own patterns: Standard, Trigger, Wheel
    uint32_t g_game_names[3][15] = {};          // and button names

    gpr at(uint32_t address) { return (gpr)(int32_t)address; }
    gpr sel(int offset) { return (gpr)(int32_t)((uint32_t)section_addresses[kSelectionSection] + (uint32_t)offset); }

    int language(uint8_t* rdram) {
        const int l = MEM_W(0, at(kLanguage));
        return l >= 0 && l < 3 ? l : 0;
    }

    int current_port(uint8_t* rdram) {
        const int p = MEM_H(0, sel(kCurrentPort));
        return p >= 0 && p < kPorts ? p : 0;
    }

    uint32_t button_mask(uint8_t* rdram, int index) {
        return index == kIndexR3 ? kR3 : index == kIndexBoth ? kL | kR : index == kIndexN64ZR ? kN64ZR
             : index >= kIndexRightStick && index < kIndexRightStick + 4 ? kRightStick[index - kIndexRightStick]
             : index >= 0 && index < kButtons ? (uint32_t)MEM_W(index * 4, sel(kButtonMasks)) : 0;
    }

    int button_index(uint8_t* rdram, uint32_t mask) {
        for (int i = 0; i < kIndices; i++) {
            if (mask != 0 && button_mask(rdram, i) == mask) return i;
        }
        return -1;
    }

    gpr custom_index(int port, int action) { return at((uint32_t)bar_port_tables[0] + port * 0x2C + action * 4); }

    // A player's Custom map: in the pak's block for 1 and 2.
    int32_t g_custom_more[kPorts - kSavedPorts][kActions] = {};
    int32_t& custom_map(uint8_t* rdram, int port, int action) {
        return port < kSavedPorts ? MEM_W(0, at(kSavedCustom + port * 0x24 + action * 4)) : g_custom_more[port - kSavedPorts][action];
    }

    const uint32_t* default_map(int kind) { return kind == kN64Pad ? kN64Map : kSwitchMap; }

    // A button's name in the Custom list, for the controller the player holds.
    uint32_t button_name(int kind, int lang, int index) {
        if (index >= 0 && index < 15 && index != kIndexR3 && index != kIndexBoth && kind == kN64Pad) {
            return g_game_names[lang][index];
        }
        const int more = index == kIndexR3 ? 0 : index == kIndexBoth ? 1
                       : index >= kIndexRightStick && index < kIndexRightStick + 4 ? 2 + index - kIndexRightStick : kMore - 1;
        return kMoreStrings + (lang * kMore + more) * kMoreStringSize;
    }

    // Gives the race a player's masks. A direction of the right stick becomes a button that no action has: there are
    // eleven besides the D-pad and Start, and nine actions.
    void set_masks(uint8_t* rdram, int port, const uint32_t masks[kActions]) {
        uint32_t used = 0;
        for (int i = 0; i < kActions; i++) used |= masks[i];
        uint16_t buttons[4] = {};
        for (int i = 0; i < kActions; i++) {
            uint32_t mask = masks[i];
            for (int d = 0; d < 4; d++) {
                if (mask != kRightStick[d]) continue;
                mask = 0;
                for (const uint32_t free : {kN64ZR, kR3, kMinus, kX, kY, kL, kR, kB, kA, kZL, kZR}) {
                    if ((used & free) == 0) {
                        mask = free;
                        used |= free;
                        break;
                    }
                }
                buttons[d] = (uint16_t)mask;
            }
            MEM_W(0, at(kActiveMasks + port * 0x24 + i * 4)) = (int32_t)mask;
        }
        bar_nx_set_stick_buttons(port, buttons);
    }

    // Puts a player's pattern into the masks that the race reads.
    void apply_pattern(uint8_t* rdram, int port) {
        const int pattern = MEM_W(0, at(kPattern + port * 4));
        uint32_t masks[kActions];
        for (int i = 0; i < kActions; i++) {
            masks[i] = pattern == kCustom ? (uint32_t)custom_map(rdram, port, i)
                     : g_pad[port] == kSwitchPad ? kSwitchMap[i]
                     : g_game_masks[pattern == 1 ? 1 : 0][i];
        }
        set_masks(rdram, port, masks);
    }

    // A Custom map nobody changed is a default, the N64's or some version's.
    bool untouched(const uint32_t masks[kActions]) {
        for (const uint32_t* map : {kN64Map, kSwitchMap, kMap053, kMap054}) {
            if (std::equal(masks, masks + kActions, map)) return true;
        }
        return false;
    }

    // ---- Profiles ---------------------------------------------------------------------------------
    using namespace bar::controls;
    constexpr int kSlots = 3;                                   // Customs
    constexpr int kValues = 1 + kSlots * kActions + 1 + kSlots; // in settings.ini: the profile, the maps, the gyro of Standard and of each Custom
    struct Profiles {
        int chosen = kStandard;
        uint32_t map[kSlots][kActions];
        bar::Gyro gyro[1 + kSlots];

        int slot() const { return chosen >= kCustom1 ? chosen - kCustom1 : 0; }
        bar::Gyro& its_gyro() { return gyro[chosen >= kCustom1 ? 1 + slot() : 0]; }
    };
    Profiles g_profiles[2][kPorts];             // [PadKind]
    bool g_read[2][kPorts] = {}, g_kept[2][kPorts] = {};       // from settings.ini; and there was something

    // Until 1.1.3 a pattern of its own: Standard, and tilting steered.
    void take_old_wheel(Profiles& p) {
        p.gyro[0].on = true;
        p.gyro[0].sensitivity = bar::Gyro::level_for(bar_nx_old_wheel(0));
        p.gyro[0].inverted = bar_nx_old_wheel(1) != 0;
    }

    void keep_profiles(int kind, int port) {
        const Profiles& p = g_profiles[kind][port];
        uint32_t now[kValues], kept[kValues];
        now[0] = (uint32_t)p.chosen;
        for (int s = 0; s < kSlots; s++) std::copy_n(p.map[s], kActions, now + 1 + s * kActions);
        for (int g = 0; g < 1 + kSlots; g++) now[1 + kSlots * kActions + g] = p.gyro[g].pack();
        g_kept[kind][port] = true;
        if (bar_nx_controls_get(kind, port, kept, kValues) != kValues || !std::equal(now, now + kValues, kept)) {
            bar_nx_controls_set(kind, port, now, kValues);
        }
    }

    void read_profiles(int kind, int port) {
        g_read[kind][port] = true;
        Profiles& p = g_profiles[kind][port];
        p = Profiles{};
        for (auto& map : p.map) std::copy_n(default_map(kind), kActions, map);
        uint32_t v[kValues] = {};
        const int count = bar_nx_controls_get(kind, port, v, kValues);
        g_kept[kind][port] = count == kValues || count == 1 + kActions;
        if (!g_kept[kind][port]) return;
        const auto take = [&](int slot, const uint32_t* map) {
            if (!untouched(map)) std::copy_n(map, kActions, p.map[slot]);
        };
        if (count == kValues) {
            p.chosen = v[0] < (uint32_t)kProfiles ? (int)v[0] : kStandard;
            for (int s = 0; s < kSlots; s++) take(s, v + 1 + s * kActions);
            for (int g = 0; g < 1 + kSlots; g++) p.gyro[g] = bar::Gyro::unpack(v[1 + kSlots * kActions + g]);
        } else {                                // until 1.1.3: the game's pattern and one map
            p.chosen = v[0] == kCustom ? kCustom1 : v[0] == kTrigger ? kTrigger : kStandard;
            take(0, v + 1);
            if (v[0] == kWheel && kind == kSwitchPad) take_old_wheel(p);
        }
        if (kind == kSwitchPad && p.chosen == kTrigger) p.chosen = kStandard;
        if (count != kValues) keep_profiles(kind, port);        // settings.ini loses the old Wheel's keys on this start
    }
    Profiles& profiles(int kind, int port) {
        if (!g_read[kind][port]) read_profiles(kind, port);
        return g_profiles[kind][port];
    }
    Profiles& profiles(int port) { return profiles(g_pad[port], port); }

    void keep_profiles(int port) { keep_profiles(g_pad[port], port); }

    // What the player has chosen goes where the game and the race read it: one of the game's patterns, and one map.
    void put_controls(uint8_t* rdram, int port) {
        const Profiles& p = profiles(port);
        const int pattern = std::min(p.chosen, p.chosen >= kCustom1 ? (int)kCustom : p.chosen);
        MEM_W(0, at(kPattern + port * 4)) = pattern;
        if (port < kSavedPorts) MEM_B(0, at(kSavedPattern + port)) = (int8_t)pattern;
        for (int i = 0; i < kActions; i++) custom_map(rdram, port, i) = (int32_t)p.map[p.slot()][i];
        g_indices_stale[port] = true;
        apply_pattern(rdram, port);
    }

    // Nothing in settings.ini yet: what the game has read from the Controller Pak, which is the Switch controller's.
    void take_from_pak(uint8_t* rdram, int port) {
        Profiles& p = profiles(kSwitchPad, port);
        if (g_kept[kSwitchPad][port]) return;
        uint32_t map[kActions];
        for (int i = 0; i < kActions; i++) map[i] = (uint32_t)custom_map(rdram, port, i);
        if (!untouched(map)) std::copy_n(map, kActions, p.map[0]);
        const int pattern = MEM_W(0, at(kPattern + port * 4));
        p.chosen = pattern == kCustom ? kCustom1 : kStandard;
        if (pattern == kWheel) take_old_wheel(p);
        if (pattern != kStandard || !untouched(map)) keep_profiles(kSwitchPad, port);
    }

    // The player has the other kind of controller now: its own profiles.
    void adopt(uint8_t* rdram, int port, int kind) {
        g_pad[port] = kind;
        put_controls(rdram, port);
        std::fprintf(stderr, "[bar] controls: player %d has %s, profile %d\n", port + 1,
                     kind == kN64Pad ? "the N64 controller" : "a Switch controller", profiles(port).chosen);
    }

    // The name of the player's Custom, with its number, where the controller screen takes it from.
    void name_custom(uint8_t* rdram, int port) {
        static const char* const kCustomWord[3] = {"Custom", "Individuell", "Perso"};
        const int lang = language(rdram);
        const std::string name = std::string(kCustomWord[lang]) + " " + std::to_string(profiles(port).slot() + 1);
        uint32_t to = kNameString;
        for (size_t i = 0; i <= name.size(); i++) MEM_B(0, at(to++)) = i < name.size() ? name[i] : '\0';
        MEM_W(lang * 0x10 + kCustom * 4, sel(kPatternNames)) = (int32_t)kNameString;
    }

    // Whether a button has just gone down.
    bool pressed(uint8_t* rdram, const recomp_context* ctx, int port, uint32_t button) {
        recomp_context c = *ctx;
        c.f_odd = &c.f0.u32h;
        c.r29 = ADD32(c.r29, -0X30);
        c.r4 = (gpr)port;
        c.r5 = (gpr)(int32_t)button;
        LOOKUP_FUNC(MEM_W(0x18, (gpr)MEM_W(0, at(kContExports))))(rdram, &c);
        return (int32_t)c.r2 != 0;
    }

    // What the Custom list shows, from the player's map.
    void show_custom(uint8_t* rdram, int port) {
        g_indices_stale[port] = false;
        for (int i = 0; i < kActions; i++) MEM_W(0, custom_index(port, i)) = button_index(rdram, (uint32_t)custom_map(rdram, port, i));
    }

    // The menu module's tables, for the player whose screen is open.
    void refresh_menu(uint8_t* rdram, int port) {
        for (int pattern = 0; pattern < 3; pattern++) {
            for (int i = 0; i < kActions; i++) {
                MEM_W(pattern * 0x24 + i * 4, sel(kPatternMasks)) =
                    (int32_t)(g_pad[port] == kN64Pad ? g_game_masks[pattern][i] : kSwitchMap[i]);
            }
        }
        if (g_indices_stale[port]) show_custom(rdram, port);
    }

    // ---- The digit after "Controller" in the title of the two controller screens -----------------------------------
    // It is a texture, and the game has a "1" and a "2" (UVTX 0x5B6, 0x5B7: RGBA5551, upside down, 12 texels a row, odd
    // rows with the halves of each 64 bits swapped). A "3" and a "4" go into the memory of the "2" while the screen of
    // player 3 or 4 is open. Theirs are drawn here: the digit's own cover, 0 to 9, and the title's glow around it, which
    // is these four parts in red, green and blue: the cover, it blurred a little and a little more, and its surroundings.
    // The factors come from the game's "1" and "2" (least squares, 3.3 of 255 off).
    constexpr int kDigitWidth = 11, kDigitHeight = 15, kDigitRow = 12;
    constexpr uint32_t kDigitTwo = 0x623BEF28u;     // checksum() of the "2"
    constexpr float kGlow[4][3] = {{0.444f, 0.594f, 0.398f}, {0.418f, 0.312f, -0.076f}, {-0.307f, -0.297f, 0.047f}, {0.492f, 0.223f, 0.001f}};
    const char* const kDigits[2][7] = {{"028940", "096593", "010792", "003971", "010594", "084695", "059962"},
                                       {"000490", "003990", "007990", "068490", "389595", "699896", "000490"}};
    struct Digit {
        uint32_t pixels = 0;
        uint32_t written = 0;               // checksum of what is in memory
        int port = 1;                       // whose digit that is
        std::vector<uint16_t> two;          // the game's
    };
    Digit g_digit;

    gpr digit_texel(uint32_t pixels, int i) {
        const int x = i % kDigitWidth, y = i / kDigitWidth;
        return at(pixels + (y * kDigitRow + (x ^ ((y & 1) * 2))) * 2);
    }
    std::vector<uint16_t> read_digit(uint8_t* rdram, uint32_t pixels) {
        std::vector<uint16_t> image(kDigitWidth * kDigitHeight);
        for (size_t i = 0; i < image.size(); i++) image[i] = MEM_HU(0, digit_texel(pixels, (int)i));
        return image;
    }
    std::vector<uint16_t> draw_digit(const char* const rows[7]) {
        constexpr int w = kDigitWidth, h = kDigitHeight, kLeft = 2, kTop = 4;
        std::vector<float> cover(w * h, 0.0f);
        for (int y = 0; y < 7; y++) {
            for (int x = 0; x < 6; x++) cover[(kTop + y) * w + kLeft + x] = (float)(rows[y][x] - '0') / 9.0f;
        }
        const auto blurred = [&](float sigma) {
            float total = 0.0f;
            for (int d = -6; d <= 6; d++) total += std::exp(-(float)(d * d) / (2.0f * sigma * sigma));
            std::vector<float> out(w * h, 0.0f);
            for (int i = 0; i < w * h; i++) {
                for (int j = 0; j < w * h; j++) {
                    const int dx = i % w - j % w, dy = i / w - j / w;
                    if (std::abs(dx) <= 6 && std::abs(dy) <= 6) out[i] += cover[j] * std::exp(-(float)(dx * dx + dy * dy) / (2.0f * sigma * sigma));
                }
                out[i] /= total * total;
            }
            return out;
        };
        const std::vector<float> near = blurred(1.2f), far = blurred(1.4f);
        std::vector<uint16_t> image(w * h);
        for (int i = 0; i < w * h; i++) {
            const float parts[4] = {cover[i], near[i], far[i], std::min(far[i] * 7.0f, 1.0f)};
            uint16_t texel = 1;
            for (int c = 0; c < 3; c++) {
                float v = 0.0f;
                for (int p = 0; p < 4; p++) v += parts[p] * kGlow[p][c];
                texel |= (uint16_t)(std::clamp((int)(v * 31.0f + 0.5f), 0, 31) << (11 - 5 * c));
            }
            image[(h - 1 - i / w) * w + i % w] = texel;
        }
        return image;
    }

    // The two pictures with a controller, as the game loaded them, to change it when the controller changes.
    struct Picture {
        uint32_t pixels = 0;
        int shown = kN64Pad;
        std::vector<uint16_t> image;        // the game's
        uint32_t written = 0;               // checksum of what is in memory
    };
    Picture g_pictures[2];                  // the controller screen's, the Custom list's

    // A picture's pixels, `row` to a line of a tile. One narrower than the picture means tiles, each as large as texture
    // memory takes, one after the other. Odd lines have the two halves of each 64 bits swapped.
    struct Shape { int width, height, row; };
    constexpr Shape kScreenShape = {bar::pad_picture::kWidth, bar::pad_picture::kHeight, 256};    // both controller screens'
    constexpr Shape kBattleShape = {bar::pad_picture::kBattleWidth, bar::pad_picture::kBattleHeight, bar::pad_picture::kBattleTile};
    int picture_offset(const Shape& s, int i) {
        const int x = i % s.width, y = i / s.width;
        if (s.row >= s.width) return (y * s.row + (x ^ ((y & 1) * 2))) * 2;
        const int lines = 2048 / s.row & ~1, tile_y = y / lines * lines, tile_lines = std::min(lines, s.height - tile_y);
        const int tile = tile_y * ((s.width + s.row - 1) / s.row * s.row) + x / s.row * s.row * tile_lines, line = y - tile_y;
        return (tile + line * s.row + ((x % s.row) ^ ((line & 1) * 2))) * 2;
    }
    std::vector<uint16_t> read_picture(uint8_t* rdram, const Shape& s, uint32_t pixels) {
        std::vector<uint16_t> image(s.width * s.height);
        for (size_t i = 0; i < image.size(); i++) image[i] = MEM_HU(picture_offset(s, (int)i), at(pixels));
        return image;
    }
    void write_picture(uint8_t* rdram, const Shape& s, uint32_t pixels, const std::vector<uint16_t>& image, const char* name) {
        for (size_t i = 0; i < image.size(); i++) MEM_H(picture_offset(s, (int)i), at(pixels)) = (int16_t)image[i];
        // BAR_DUMP_PICTURES=<folder>: for scripts/make-hd-textures.py, which cannot find these in the ROM.
        static const char* const folder = std::getenv("BAR_DUMP_PICTURES");
        if (folder == nullptr) return;
        const int lines = 2048 / s.row & ~1;
        const std::string path = std::string(folder) + "/repainted_" + name + "_" + std::to_string(s.width) + "x" +
                                 std::to_string(s.height) + "_" + std::to_string(s.row) + "x" + std::to_string(lines) + ".rgba16";
        if (std::FILE* f = std::fopen(path.c_str(), "wb")) {
            std::fwrite(image.data(), 2, image.size(), f);
            std::fclose(f);
        }
    }
    // The same folder: the Battle page's picture in parts.
    void dump_battle(const BattleParts& parts) {
        const char* const folder = std::getenv("BAR_DUMP_PICTURES");
        if (folder == nullptr) return;
        const auto file = [&](const char* name) { return std::fopen((std::string(folder) + "/battle_" + name).c_str(), "wb"); };
        for (const auto& [name, image] : {std::pair{"base.rgba16", &parts.base}, std::pair{"background.rgba16", &parts.background}}) {
            if (std::FILE* f = file(name)) {
                std::fwrite(image->data(), 2, image->size(), f);
                std::fclose(f);
            }
        }
        if (std::FILE* f = file("parts.txt")) {
            for (const auto& w : parts.words) std::fprintf(f, "word %d %d %d %d %d %d\n", w.x, w.y, w.w, w.h, w.to_x, w.to_y);
            for (const auto& l : parts.lines) std::fprintf(f, "line %.2f %.2f %.2f %.2f\n", l.x0, l.y0, l.x1, l.y1);
            for (const auto& c : parts.letters) std::fprintf(f, "letter %.2f %.2f %c\n", c.x, c.y, c.name);
            std::fclose(f);
        }
    }
    void show_controller(uint8_t* rdram, int which, int kind) {
        Picture& p = g_pictures[which];
        if (p.pixels == 0 || p.shown == kind) return;
        if (bar::pad_picture::checksum(read_picture(rdram, kScreenShape, p.pixels)) != p.written) {
            p.pixels = 0;       // the page is gone, and its memory has something else
            return;
        }
        std::vector<uint16_t> image = p.image;
        if (kind == kSwitchPad) bar::pad_picture::draw(image, which == 1);
        write_picture(rdram, kScreenShape, p.pixels, image, kind == kN64Pad ? "n64" : which == 1 ? "custom" : "controller");
        p.written = bar::pad_picture::checksum(image);
        p.shown = kind;
    }

    // Writes a C string to RDRAM and returns the address after it.
    uint32_t put_string(uint8_t* rdram, uint32_t address, const char* s) {
        do {
            MEM_B(0, at(address++)) = *s;
        } while (*s++ != '\0');
        return address;
    }

    void call(void (*function)(uint8_t*, recomp_context*), uint8_t* rdram, recomp_context* ctx, int a, int b, int c) {
        ctx->r4 = (gpr)(int32_t)a;
        ctx->r5 = (gpr)(int32_t)b;
        ctx->r6 = (gpr)(int32_t)c;
        function(rdram, ctx);
    }

    // A label: the row its text is on, and the point on its button the line goes to. The line leaves
    // the text horizontally and turns once if the button is not on that row.
    struct Label {
        uint32_t button;
        bool right;     // text to the right of the controller
        int row;        // screen y, from the bottom
        float x, y;     // the end on the button, in the picture's pixels
    };
    const Label kLabels[] = {
        {kMinus, false, 190, kCentreX - kPlusStep, kPlusY - 4},
        {kZL, false, 176, kCentreX - kShoulderX, kShoulderY},
        {kL, false, 161, kCentreX - kBumperX, kBumperY},
        {kStick, false, 143, kStickX - 7, kStickY - 2},
        {kUp, false, 131, kDpadX, kDpadY - 8},
        {kLeft, false, 120, kDpadX - 8, kDpadY + 2},
        {kDown, false, 109, kDpadX, kDpadY + 8},
        {kRight, false, 97, kDpadX + 7, kDpadY + 2},
        {kPlus, true, 190, kCentreX + kPlusStep, kPlusY - 4},
        {kZR, true, 176, kCentreX + kShoulderX, kShoulderY},
        {kR, true, 161, kCentreX + kBumperX, kBumperY},
        {kX, true, 149, kFaceX + 4, kFaceY - kFaceStepY},
        {kA, true, 137, kFaceX + kFaceStep + 4, kFaceY + 1},
        {kB, true, 125, kFaceX + 1, kFaceY + kFaceStepY + 4},
        {kY, true, 113, kFaceX - kFaceStep + 1, kFaceY + 4},
        {kR3, true, 101, kRightStickX, kRightStickY + 7},
    };
    constexpr int kTextLeft = 113;     // where the lines meet the left and the right column's text;
    constexpr int kTextRight = 208;    // "Hand Brake" just fits between the right one and the picture's edge

    void draw_label(uint8_t* rdram, recomp_context* ctx, const Label& label, uint32_t text) {
        const int x = (int)(kScreenLeft + label.x), y = (int)(kScreenTop - label.y);
        const bool straight = y - label.row <= 3 && label.row - y <= 3;
        const int text_x = label.right ? kTextRight : kTextLeft;
        call(func_selection_00410BD0, rdram, ctx, label.right ? x : text_x, label.right ? text_x : x, label.row);
        if (!straight) {
            call(func_selection_00410D20, rdram, ctx, y < label.row ? y : label.row, y < label.row ? label.row : y, x);
        }
        call(label.right ? func_selection_00411038 : func_selection_00410E78, rdram, ctx, text_x, label.row, (int)text);
    }

    // One line of text in the middle of the screen, or from `left`, in the labels' font.
    void draw_centred(uint8_t* rdram, recomp_context* ctx, int y, uint32_t text, int left = -1) {
        const gpr font = (gpr)MEM_W(0, at(kFontExports));
        ctx->r4 = 0xB;
        LOOKUP_FUNC(MEM_W(0x4, font))(rdram, ctx);
        ctx->r4 = (gpr)(int32_t)text;
        LOOKUP_FUNC(MEM_W(0x18, font))(rdram, ctx);
        const int width = (int)(int32_t)ctx->r2;
        call(func_selection_00411038, rdram, ctx, left >= 0 ? left : (320 - width) / 2 - 5, y, (int)text);
    }
}

// __entrypoint_func_selection_400000, before it does anything: the module's tables are fresh.
extern "C" void bar_controls_tables(uint8_t* rdram) {
    const gpr z_name = (gpr)MEM_W(5 * 4, sel(kButtonNames));
    if (g_tables_ready && MEM_B(0, z_name) == 'Z' && MEM_B(1, z_name) == 'L') {
        return;   // the module was started again without being loaded again
    }
    g_tables_ready = false;
    for (int i = 0; i < 3; i++) bar_port_tables[i] = (int32_t)sel(kPortTables[i]);
    for (int i = 0; i < kActions; i++) {
        if ((uint32_t)MEM_W(i * 4, sel(kPatternMasks)) != kN64Map[i]) {
            std::fprintf(stderr, "[bar] controls: the pattern table is not where it should be; the game's own controls stay\n");
            return;
        }
    }
    const uint32_t pool = (uint32_t)MEM_W(0, sel(kButtonNames));
    const uint32_t pool_end = (uint32_t)MEM_W(0, sel(kPrompts));
    size_t needed = 0;
    for (int l = 0; l < 3; l++) {
        for (const char* name : kNames[l]) needed += std::char_traits<char>::length(name) + 1;
    }
    if (pool_end < pool || pool_end - pool < needed) {
        std::fprintf(stderr, "[bar] controls: %u bytes of button names, %zu needed; the game's own controls stay\n",
                     (unsigned)(pool_end - pool), needed);
        return;
    }

    for (int pattern = 0; pattern < 3; pattern++) {
        for (int i = 0; i < kActions; i++) {
            g_game_masks[pattern][i] = (uint32_t)MEM_W(pattern * 0x24 + i * 4, sel(kPatternMasks));
            MEM_W(pattern * 0x24 + i * 4, sel(kPatternMasks)) = (int32_t)kSwitchMap[i];
        }
    }
    uint32_t n64_next = kN64Strings;
    for (int l = 0; l < 3; l++) {
        for (int b = 0; b < 15; b++) {
            std::string name;
            for (gpr c = (gpr)MEM_W(l * 0x3C + b * 4, sel(kButtonNames)); MEM_B(0, c) != 0 && name.size() < 40; c = ADD32(c, 1)) {
                name += (char)MEM_B(0, c);
            }
            if (n64_next + name.size() + 1 >= kGyroStrings) name.clear();
            g_game_names[l][b] = n64_next;
            n64_next = put_string(rdram, n64_next, name.c_str());
        }
    }
    for (int i = 0; i < kActions; i++) {
        for (int b = 0; b < kButtons; b++) {
            // The game's own table cannot name R3 and L / R: it gets the map of 0.5.4, which the hooks
            // replace wherever the game takes it (bar_controls_loaded, bar_custom_reset).
            if ((uint32_t)MEM_W(b * 4, sel(kButtonMasks)) == kMap054[i]) MEM_W(i * 4, sel(kDefaultCustom)) = b;
        }
    }
    uint32_t next = pool;
    for (int l = 0; l < 3; l++) {
        for (int b = 0; b < 15; b++) {
            MEM_W(l * 0x3C + b * 4, sel(kButtonNames)) = (int32_t)next;
            next = put_string(rdram, next, kNames[l][b]);
        }
        for (int on = 0; on < 2; on++) put_string(rdram, kGyroStrings + (l * 2 + on) * 16, kGyroLine[l][on]);
        for (int n = 0; n < kMore; n++) {
            put_string(rdram, kMoreStrings + (l * kMore + n) * kMoreStringSize, kMoreNames[l][n]);
        }
        for (int v = 0; v < 4; v++) {
            put_string(rdram, kVibrationStrings + (l * 4 + v) * kVibrationStringSize, kVibration[v / 2][l][v % 2]);
        }
    }
    // "If Rumble Paks are to be used, please insert them into the Controllers now." has no meaning here: the page
    // keeps "Press A Button or Start Button to continue.", its last two lines, on the second and third.
    for (int l = 0; l < 3; l++) {
        const gpr lines = sel(kPakLines + l * 4);
        MEM_W(0x0C, lines) = MEM_W(0x24, lines);
        MEM_W(0x18, lines) = MEM_W(0x30, lines);
        MEM_W(0x00, lines) = MEM_W(0x24, lines) = MEM_W(0x30, lines) = (int32_t)sel(kEmpty);
    }
    // Players 1 and 2 are set by the game's own defaults and the pak; this is all 3 and 4 have until bar_controls_loaded.
    for (int port = kSavedPorts; port < kPorts; port++) put_controls(rdram, port);
    bar_port_tables[0] = (int32_t)kPortMemory;
    bar_port_tables[1] = (int32_t)(kPortMemory + 4 * 0x2C);
    bar_port_tables[2] = (int32_t)(kPortMemory + 4 * 0x2C + 4 * 4);
    for (uint32_t a = kPortMemory; a < kPortDigits; a += 4) MEM_W(0, at(a)) = 0;
    put_string(rdram, kPortDigits, "3");
    put_string(rdram, kPortDigits + 4, "4");
    std::fill_n(g_indices_stale, kPorts, true);
    g_tables_ready = true;
}

// func_selection_00413FC4 draws a page's title, a picture: none for the Rumble Pak page. Non-zero: do not draw.
extern "C" int bar_page_title(uint8_t* rdram) {
    return g_tables_ready && MEM_W(0, sel(kPage)) == 0xE ? 1 : 0;
}

// func_pause_0040423C draws the same request between two races of a championship, after the save: three lines, then the
// blinking "Press Start". The module "pause" is read from the ROM each time, so its table is changed when it is used.
extern "C" void bar_rumble_page(uint8_t* rdram) {
    constexpr int kPauseSection = 128, kLines = 0x5CFC, kLastLine = 0x5270;     // char* [3][language]; "Controllers now."
    const auto pause = [](int offset) { return (gpr)(int32_t)((uint32_t)section_addresses[kPauseSection] + (uint32_t)offset); };
    for (int i = 0; i < 9; i++) MEM_W(i * 4, pause(kLines)) = (int32_t)pause(kLastLine + 16);      // its end: ""
}

// func_selection_00416FF4 (reads the settings from the Controller Pak), as it returns `loaded`.
extern "C" void bar_controls_loaded(uint8_t* rdram, int loaded) {
    if (!g_tables_ready) {
        return;
    }
    g_loaded = true;        // from here on bar_controls_poll follows the controllers
    for (int port = 0; port < kPorts; port++) {
        const int saved = MEM_W(0, at(kPattern + port * 4));
        if (loaded == 1 && port < kSavedPorts) take_from_pak(rdram, port);
        g_pad[port] = bar_nx_pad_kind(port);
        put_controls(rdram, port);
        // The game rebuilds what the list shows for empty entries only.
        if (port < kSavedPorts) refresh_menu(rdram, port);
        if (port < kSavedPorts || profiles(port).chosen != kStandard) {
            std::fprintf(stderr, "[bar] controls: player %d has profile %d (the game's pattern was %d)\n", port + 1, profiles(port).chosen, saved);
        }
    }
}

// func_selection_00410614 (the pattern chooser) after a step: `direction` is 1 for the next
// pattern (D-pad left, as in the original), 2 for the previous one, 0 for none. Returns the pattern to show.
extern "C" int bar_pattern_step(uint8_t* rdram, int pattern, int direction) {
    if (!g_tables_ready) return pattern;
    const int port = current_port(rdram);
    if (direction == 1 || direction == 2) step_profile(rdram, port, direction == 1 ? 1 : -1);
    name_custom(rdram, port);
    return MEM_W(0, at(kPattern + port * 4));
}

// func_selection_00410614, as it returns. The game sets the race's masks only on A or B, and for
// Custom only when its list is accepted; following the choice at once leaves no way out without it.
// It runs once a frame while the pattern is being chosen. X, which the game does not use there, switches the vibration
// on or off; Y the gyro, whose page opens when it goes on.
extern "C" void bar_pattern_chosen(uint8_t* rdram, recomp_context* ctx) {
    if (!g_tables_ready) {
        return;
    }
    const int port = current_port(rdram);
    apply_pattern(rdram, port);
    refresh_menu(rdram, port);
    name_custom(rdram, port);
    show_controller(rdram, 0, g_pad[port]);
    if (pressed(rdram, ctx, port, kX)) {
        const int on = bar_nx_vibration(port) ? 0 : 1;
        bar_nx_set_vibration(port, on);
        std::fprintf(stderr, "[bar] controls: player %d, vibration %s\n", port + 1, on ? "on" : "off");
    }
    if (g_pad[port] == kSwitchPad && MEM_W(0, sel(kLeavePage)) == 0 && pressed(rdram, ctx, port, kY)) {
        bar::Gyro g = gyro(port);
        g.on = !g.on;
        set_gyro(port, g);
        std::fprintf(stderr, "[bar] controls: player %d, profile %d, gyro %s\n", port + 1, profiles(port).chosen, g.on ? "on" : "off");
        if (g.on) bar_menus_open_gyro(rdram, port);
    }
}

// ---- For bar_menus.cpp ------------------------------------------------------------------------------
bool bar::controls::n64_pad(int port) { return g_pad[port] == kN64Pad; }
bar::controls::Profile bar::controls::profile(int port) { return (Profile)profiles(port).chosen; }
bar::Gyro bar::controls::gyro(int port) { return n64_pad(port) ? bar::Gyro{} : profiles(port).its_gyro(); }

void bar::controls::set_gyro(int port, const Gyro& gyro) {
    if (n64_pad(port)) return;
    profiles(port).its_gyro() = gyro;
    keep_profiles(port);
}

void bar::controls::step_profile(uint8_t* rdram, int port, int step) {
    Profiles& p = profiles(port);
    do {
        p.chosen = (p.chosen + step + kProfiles) % kProfiles;
    } while (p.chosen == kTrigger && !n64_pad(port));
    keep_profiles(port);
    put_controls(rdram, port);
}

// The label functions of the controller screen, one per button: draws the Switch's instead.
// Non-zero when it did.
extern "C" int bar_pad_label(uint8_t* rdram, recomp_context* ctx, unsigned button) {
    if (!g_tables_ready) {
        return 0;
    }
    const int port = current_port(rdram), kind = g_pad[port];
    const uint32_t vibration = kVibrationStrings + (language(rdram) * 4 + kind * 2 + (bar_nx_vibration(port) ? 1 : 0)) * kVibrationStringSize;
    // The game looks for a button's action in 11 masks, but a player has 9: the last two are the next player's gas and
    // brake, and a button without an action that is one of those gets the name "Pause" or "Steer".
    const auto wrong_name = [&](uint32_t name, uint32_t of) {
        const gpr steer = sel(kSteerNames) + language(rdram) * 0x2C;
        return of != kPlus && of != kStick && (name == (uint32_t)MEM_W(0, steer) || name == (uint32_t)MEM_W(-4, steer));
    };
    if (button != kStickPedals && button != kStick && wrong_name((uint32_t)ctx->r4, button)) {
        return 1;
    }
    recomp_context saved = *ctx;
    if (kind == kN64Pad) {          // the game's own label, and one more line
        if (button == kStick) {
            ctx->r29 = ADD32(ctx->r29, -0X30);
            draw_centred(rdram, ctx, 187, vibration, 162);   // right of the line to Start: free in every pattern
            *ctx = saved;
        }
        return 0;
    }
    if (button == kStickPedals) {   // "Gas/Brake" on the stick, the game's own Wheel
        return 1;
    }
    const uint32_t text = button == kStick ? (uint32_t)MEM_W(language(rdram) * 0x2C, sel(kSteerNames)) : (uint32_t)ctx->r4;
    ctx->r29 = ADD32(ctx->r29, -0X30);   // the callees store their arguments in the caller's frame
    // With directions of the right stick assigned, the right column moves together to make room for them.
    int stick_actions = 0;
    for (int i = 0; i < kActions && MEM_W(0, at(kPattern + port * 4)) == kCustom; i++) {
        for (const uint32_t d : kRightStick) stick_actions += (uint32_t)custom_map(rdram, port, i) == d ? 1 : 0;
    }
    constexpr int kFirstRow = 149, kLastRow = 101, kLowestRow = 78;
    const int below = (kFirstRow - kLastRow) / 12 + stick_actions;
    const int step = stick_actions == 0 ? 12 : std::min(12, (kFirstRow - kLowestRow) / below);
    const auto placed = [&](Label label) {
        if (label.right && label.row <= kFirstRow) label.row = kFirstRow - (kFirstRow - label.row) / 12 * step;
        return label;
    };
    for (const Label& label : kLabels) {
        if (label.button == button) {
            draw_label(rdram, ctx, placed(label), text);
        }
    }
    if (button == kStick) {
        // The game has no label function for R3 and the right stick: ask it which action each has, and draw it here.
        const auto draw_action = [&](const Label& label) {
            ctx->r4 = (gpr)(int32_t)label.button;
            func_selection_0041088C(rdram, ctx);
            const uint32_t action = (uint32_t)ctx->r2;
            if (action == 0 || wrong_name(action, label.button)) return false;
            draw_label(rdram, ctx, label, action);
            return true;
        };
        int row = kFirstRow - below * step;     // the lowest one, going up
        const Label directions[4] = {{kRightStick[1], true, 0, kRightStickX - 2, kRightStickY + 7}, {kRightStick[2], true, 0, kRightStickX - 7, kRightStickY},
                                     {kRightStick[3], true, 0, kRightStickX + 7, kRightStickY}, {kRightStick[0], true, 0, kRightStickX + 2, kRightStickY - 7}};
        for (int d = 0; d < 4 && stick_actions != 0; d++) {
            Label label = directions[d];
            label.row = row;
            if (draw_action(label)) row += step;
        }
        for (const Label& label : kLabels) {
            if (label.button == kR3) draw_action(placed(label));
        }
        // Two more lines above the game's "Reverse = ...", or three: Custom has the way to its list.
        const bool custom = MEM_W(0, at(kPattern + port * 4)) == kCustom;
        draw_centred(rdram, ctx, custom ? 96 : 84, vibration);
        draw_centred(rdram, ctx, custom ? 84 : 72, kGyroStrings + (uint32_t)(language(rdram) * 2 + (gyro(port).on ? 1 : 0)) * 16);
        if (custom) draw_centred(rdram, ctx, 72, (uint32_t)MEM_W(language(rdram) * 0xC, sel(kPrompts)));
    }
    *ctx = saved;
    return 1;
}

// ---- The Custom list with more entries -------------------------------------------------------------
// The list keeps an index into the table of 13 button masks for each action. These hooks (rule O of
// scripts/fix-recompiled.sh) stand in for the five functions that turn indices into masks and names, so
// that index 13 is R3, 14 is L or R, 15 to 18 are the right stick's directions and 19 the N64 controller's ZR.

// func_selection_0040F430: mask -> index. False: the game's own runs.
extern "C" int bar_custom_find(uint8_t* rdram, recomp_context* ctx) {
    if (!g_tables_ready) {
        return 0;
    }
    ctx->r2 = (gpr)button_index(rdram, (uint32_t)ctx->r4);
    return 1;
}

// func_selection_0040F704: a row waits for a button; takes the one pressed, and the action that had it
// gets this row's.
extern "C" int bar_custom_press(uint8_t* rdram, recomp_context* ctx) {
    if (!g_tables_ready) {
        return 0;
    }
    const int port = current_port(rdram), row = MEM_H(0, sel(kCustomRow));
    if (row < 0 || row >= kActions) {
        return 0;
    }
    recomp_context saved = *ctx;
    ctx->r29 = ADD32(ctx->r29, -0X30);
    int pressed = -1;
    for (int i = 0; i < kIndices && pressed < 0; i++) {
        if (i >= kIndexBoth && i < kIndexN64ZR) {
            continue;
        }
        ctx->r4 = (gpr)port;
        ctx->r5 = (gpr)(int32_t)button_mask(rdram, i);
        const gpr controllers = (gpr)MEM_W(0, at(kContExports));
        LOOKUP_FUNC(MEM_W(0x18, controllers))(rdram, ctx);   // has it just gone down?
        if ((int32_t)ctx->r2 != 0) {
            pressed = i;
        }
    }
    *ctx = saved;
    // The stick has to be pushed anew: it may still be held from the row before.
    static std::chrono::steady_clock::time_point asked{};
    static unsigned stick_before = 0xF;
    const auto now = std::chrono::steady_clock::now();
    const unsigned stick = bar_nx_right_stick_directions(port);
    if (now - asked > std::chrono::milliseconds(200)) stick_before = 0xF;
    for (int d = 0; d < 4 && pressed < 0; d++) {
        if (stick & ~stick_before & (1u << d)) pressed = kIndexRightStick + d;
    }
    asked = now;
    stick_before = stick;
    if (pressed < 0) {
        return 1;
    }
    MEM_W(0, sel(kCustomWaiting)) = 0;
    MEM_W(0, sel(kCustomBlink)) = 0;
    const int before = MEM_W(0, custom_index(port, row));
    for (int i = 0; i < kActions; i++) {
        if (i == row) {
            continue;
        }
        const int other = MEM_W(0, custom_index(port, i));
        if (other == pressed) {
            MEM_W(0, custom_index(port, i)) = before;
        } else if (other == kIndexBoth && (pressed == kIndexL || pressed == kIndexR)) {
            MEM_W(0, custom_index(port, i)) = pressed == kIndexL ? kIndexR : kIndexL;   // keeps the other one
        }
    }
    MEM_W(0, custom_index(port, row)) = pressed;
    return 1;
}

// func_selection_0040F294, as it returns: the list has been accepted.
extern "C" void bar_custom_accepted(uint8_t* rdram) {
    if (!g_tables_ready) {
        return;
    }
    const int port = current_port(rdram);
    uint32_t masks[kActions];
    for (int i = 0; i < kActions; i++) {
        masks[i] = button_mask(rdram, MEM_W(0, custom_index(port, i)));
        custom_map(rdram, port, i) = (int32_t)masks[i];
    }
    set_masks(rdram, port, masks);
    Profiles& p = profiles(port);
    std::copy_n(masks, kActions, p.map[p.slot()]);
    keep_profiles(port);
}

// func_selection_0040F4BC(port): back to the default. Reset in the list, and the module when it starts, before the profiles are
// read. The game goes to its Standard as well; here the Custom whose list it is stays.
extern "C" int bar_custom_reset(uint8_t* rdram, int port) {
    if (!g_tables_ready || port < 0 || port >= kPorts) {
        return 0;
    }
    const uint32_t* const map = default_map(g_pad[port]);
    for (int i = 0; i < kActions; i++) {
        MEM_W(0, custom_index(port, i)) = button_index(rdram, map[i]);
        custom_map(rdram, port, i) = (int32_t)map[i];
    }
    if (!g_loaded) {
        MEM_W(0, at(kPattern + port * 4)) = 0;
        apply_pattern(rdram, port);
        return 1;
    }
    Profiles& p = profiles(port);
    std::copy_n(map, kActions, p.map[p.slot()]);
    keep_profiles(port);
    apply_pattern(rdram, port);
    return 1;
}

// func_selection_0040FDB4 draws the list: names[index of the row], and for the two fixed rows
// names[default index of the row]. While it runs every row's index is the row's own number and the
// names are in the rows' order, so any index can have a name.
extern "C" void bar_custom_draw(uint8_t* rdram, int done) {
    static bool swapped = false;
    static int port = 0, lang = 0;
    static int32_t names[kActions + 2], indices[kActions], fixed[2];
    if (done == 0) {
        if (!g_tables_ready || swapped) {
            return;
        }
        swapped = true;
        port = current_port(rdram);
        lang = language(rdram);
        const int kind = g_pad[port];
        show_controller(rdram, 1, kind);
        const gpr table = sel(kButtonNames + lang * 0x3C);
        for (int i = 0; i < 2; i++) fixed[i] = MEM_W((kActions + i) * 4, sel(kDefaultCustom));
        int32_t shown[kActions + 2];
        for (int i = 0; i < kActions; i++) {
            const int index = indices[i] = MEM_W(0, custom_index(port, i));
            shown[i] = index == kIndexN64ZR ? MEM_W(kIndexZR * 4, table)
                     : kind == kSwitchPad && index >= 0 && index < kButtons ? MEM_W(index * 4, table)
                     : (int32_t)button_name(kind, lang, index);
        }
        // Start and the stick, which cannot be changed.
        for (int i = 0; i < 2; i++) shown[kActions + i] = kind == kN64Pad ? (int32_t)g_game_names[lang][fixed[i]] : MEM_W(fixed[i] * 4, table);
        for (int i = 0; i < kActions + 2; i++) {
            names[i] = MEM_W(i * 4, table);
            MEM_W(i * 4, table) = shown[i];
            if (i < kActions) MEM_W(0, custom_index(port, i)) = i;
            else MEM_W(i * 4, sel(kDefaultCustom)) = i;
        }
    } else if (swapped) {
        swapped = false;
        for (int i = 0; i < kActions + 2; i++) {
            MEM_W(i * 4, sel(kButtonNames + lang * 0x3C)) = names[i];
            if (i < kActions) MEM_W(0, custom_index(port, i)) = indices[i];
            else MEM_W(i * 4, sel(kDefaultCustom)) = fixed[i - kActions];
        }
    }
}

// ---- Setup Controller ---------------------------------------------------------------------------------
// Rule S of scripts/fix-recompiled.sh: its hooks were for players 3 and 4, who had their settings here until 1.1.3. A save
// state of that time can still have one of them on the screen.

// func_selection_0040705C (Options), left or right on "Setup Controller": from 1 to 2 and back, which is `game`.
extern "C" int bar_next_port(uint8_t*, int, int, int game) { return game; }

// The same function: the number it writes there, a string ("1" or "2" from the game).
extern "C" uint32_t bar_port_digit(uint8_t* rdram, uint32_t game) {
    const int port = MEM_H(0, sel(kListedPort));
    return g_tables_ready && port >= kSavedPorts && port < kPorts ? kPortDigits + (port - kSavedPorts) * 4 : game;
}

// func_selection_00410614 is about to store the pattern ($a1) of player $a0 in the pak's block.
extern "C" void bar_pattern_saved(uint8_t* rdram, recomp_context* ctx) {
    if ((int32_t)ctx->r4 >= kSavedPorts) {
        ctx->r4 = kSavedPorts - 1;
        ctx->r5 = (gpr)(int32_t)MEM_B(0, at(kSavedPattern + kSavedPorts - 1));
    }
}

// func_selection_0041088C: the name of the action that a button (mask $a0) has, null for none. It reads the pak's map for
// Custom.
extern "C" int bar_action_name(uint8_t* rdram, recomp_context* ctx) {
    const int port = current_port(rdram);
    if (!g_tables_ready || port < kSavedPorts || MEM_W(0, at(kPattern + port * 4)) != kCustom) {
        return 0;
    }
    const uint32_t button = (uint32_t)ctx->r4;
    ctx->r2 = 0;
    for (int i = kActions; i-- > 0;) {
        if ((uint32_t)custom_map(rdram, port, i) & button) ctx->r2 = (gpr)MEM_W(i * 4, sel(kActionNames + language(rdram) * 0x2C));
    }
    return 1;
}

// func_selection_004103CC, as it returns: the Custom list opens, for the player whose screen it is.
extern "C" void bar_custom_opened(uint8_t* rdram) {
    if (g_tables_ready) show_custom(rdram, current_port(rdram));
}

// func_selection_0040F64C(port): the list goes back to the map there was.
extern "C" int bar_custom_undo(uint8_t* rdram, int port) {
    if (!g_tables_ready || port < 0 || port >= kPorts) {
        return 0;
    }
    show_custom(rdram, port);
    return 1;
}

// func_selection_0040F294: the list is accepted. All it does besides the map is leave the page.
extern "C" int bar_custom_accept(uint8_t* rdram) {
    if (!g_tables_ready) {
        return 0;
    }
    MEM_W(0, sel(kNextPage)) = MEM_W(0, sel(kAcceptSound));
    MEM_W(0, sel(kLeavePage)) = 1;
    bar_custom_accepted(rdram);
    return 1;
}

// func_uvtextureld_rom_004002E8, with the texture it has just loaded.
extern "C" void bar_texture_loaded(uint8_t* rdram, uint32_t texture) {
    const gpr t = at(texture);
    bar::portuguese::texture_loaded(rdram, texture);
    if (texture == 0 || MEM_H(0x1C, t) != kDigitWidth || MEM_H(0x1E, t) != kDigitHeight) {
        return;
    }
    const uint32_t pixels = (uint32_t)MEM_W(0xC, t);
    std::vector<uint16_t> image = read_digit(rdram, pixels);
    if (checksum(image) == kDigitTwo) g_digit = Digit{pixels, kDigitTwo, 1, std::move(image)};
}

// func_selection_00413FC4, before it draws the "2" of a controller screen's title.
extern "C" void bar_title_digit(uint8_t* rdram) {
    const int port = current_port(rdram);
    if (g_digit.pixels == 0 || port == 0 || port == g_digit.port) {
        return;
    }
    if (checksum(read_digit(rdram, g_digit.pixels)) != g_digit.written) {
        g_digit.pixels = 0;     // the texture is gone, and its memory has something else
        return;
    }
    const std::vector<uint16_t> image = port == 1 ? g_digit.two : draw_digit(kDigits[port - kSavedPorts]);
    for (size_t i = 0; i < image.size(); i++) MEM_H(0, digit_texel(g_digit.pixels, (int)i)) = (int16_t)image[i];
    g_digit.written = checksum(image);
    g_digit.port = port;
}

// func_plyr_00401484 reads the pattern to decide whether the stick is the pedals (2, the game's Wheel, which nobody has).
extern "C" int bar_pedal_pattern(int pattern, int) { return pattern == kWheel ? 0 : pattern; }

// uvParseBlit, with the picture it has just loaded.
extern "C" void bar_picture_loaded(uint8_t* rdram, uint32_t picture) {
    const gpr p = at(picture);
    bar::portuguese::picture_loaded(rdram, picture);
    if (picture == 0 || MEM_H(0x4, p) != 16) {
        return;
    }
    const uint32_t pixels = (uint32_t)MEM_W(0x10, p);
    const auto is = [&](const Shape& s) {
        return MEM_H(0x6, p) == s.width && MEM_H(0x8, p) == s.height && MEM_H(0xA, p) == s.row;
    };
    if (is(kBattleShape)) {
        std::vector<uint16_t> image = read_picture(rdram, kBattleShape, pixels);
        const uint32_t sum = checksum(image);
        if (sum == kBattlePicture) {
            // With nothing but N64 controllers the game's own picture is right: they keep its buttons.
            bool n64_only = true;
            for (int port = 0; port < kPorts; port++) {
                n64_only = n64_only && (bar_nx_pad_kind(port) == kN64Pad || (port != 0 && MEM_H(port * 0x34, sel(kListedPorts)) == 0));
            }
            const bool portuguese = bar::portuguese::chosen(rdram);
            if (n64_only && !portuguese) return;
            BattleParts parts;
            if (!n64_only) draw_battle(image, &parts, portuguese ? bar::portuguese::battle_words : nullptr);
            if (portuguese) bar::portuguese::battle(image, !n64_only);
            write_picture(rdram, kBattleShape, pixels, image, !portuguese ? "battle" : bar::portuguese::spanish(rdram) ? (n64_only ? "battleesn64" : "battlees") : n64_only ? "battleptn64" : "battlept");
            if (!portuguese) dump_battle(parts);
        } else {
            std::fprintf(stderr, "[bar] a picture like the Battle page's, but not that: %08X\n", sum);
        }
        return;
    }
    if (!is(kScreenShape)) {
        return;
    }
    std::vector<uint16_t> image = read_picture(rdram, kScreenShape, pixels);
    const uint32_t sum = checksum(image);
    if (sum != kControllerPicture && sum != kCustomPicture) {
        return;
    }
    const int which = sum == kCustomPicture ? 1 : 0;
    g_pictures[which] = Picture{pixels, kN64Pad, std::move(image), sum};
    show_controller(rdram, which, g_pad[current_port(rdram)]);
}

// Every controller read (src/main/os_unimpl_stubs.cpp): who steers by tilting. Only while driving, so
// that a tilted controller never moves a menu.
static bool g_put_again = false;            // a save state has been loaded: it has the controls of its time
extern "C" void bar_controls_poll(uint8_t* rdram, int driving) {
    const bool ready = g_tables_ready && g_loaded;
    for (int port = 0; ready && port < kPorts; port++) {
        const int kind = bar_nx_pad_kind(port);
        if (kind != g_pad[port]) adopt(rdram, port, kind);
        else if (g_put_again) put_controls(rdram, port);
    }
    if (ready) g_put_again = false;
    for (int port = 0; port < kPorts; port++) {
        const bar::Gyro g = ready ? gyro(port) : bar::Gyro{};
        bar_nx_set_gyro(port, ready && !n64_pad(port) ? g.pack() : 0, driving != 0 && g.on ? 1 : 0);
    }
    bar_nx_set_driving(driving);
}

// Save states (bar_savestate.cpp): what is remembered here about the settings and tables in the N64's memory goes with
// that memory. Returns its size; copies it out, or in, when `data` has that size. The size is that of version 1.1.3, or its save
// states would be refused. The profiles are not in it: they stay as they are.
extern "C" uint32_t bar_controls_state(uint8_t* data, uint32_t size, int load) {
    struct Part { void* data; size_t size; };
    const Part parts[] = {{&g_tables_ready, sizeof(g_tables_ready)}, {g_unused, sizeof(g_unused)}, {g_pad, sizeof(g_pad)},
                          {&g_loaded, sizeof(g_loaded)}, {g_indices_stale, sizeof(g_indices_stale)},
                          {g_game_masks, sizeof(g_game_masks)}, {g_game_names, sizeof(g_game_names)},
                          {g_custom_more, sizeof(g_custom_more)}, {bar_port_tables, sizeof(bar_port_tables)}};
    size_t total = 0;
    for (const Part& part : parts) total += part.size;
    if (data != nullptr && size == total) {
        for (const Part& part : parts) {
            if (load != 0) std::memcpy(part.data, data, part.size);
            else std::memcpy(data, part.data, part.size);
            data += part.size;
        }
        if (load != 0) g_put_again = true;
    }
    return (uint32_t)total;
}

#else

extern "C" uint32_t bar_controls_state(uint8_t*, uint32_t, int) { return 0; }

// The game's own tables for two players, wherever the selection module is.
extern "C" { int32_t bar_port_tables[3] = {}; }
extern "C" void bar_controls_tables(uint8_t*) {
    constexpr int32_t kOffsets[3] = {0x21C70, 0x21854, 0x2185C};
    for (int i = 0; i < 3; i++) bar_port_tables[i] = section_addresses[167] + kOffsets[i];
}
extern "C" int bar_next_port(uint8_t*, int, int, int game) { return game; }
extern "C" uint32_t bar_port_digit(uint8_t*, uint32_t game) { return game; }
extern "C" void bar_pattern_saved(uint8_t*, recomp_context*) {}
extern "C" int bar_action_name(uint8_t*, recomp_context*) { return 0; }
extern "C" void bar_custom_opened(uint8_t*) {}
extern "C" int bar_custom_undo(uint8_t*, int) { return 0; }
extern "C" int bar_custom_accept(uint8_t*) { return 0; }
extern "C" void bar_texture_loaded(uint8_t*, uint32_t) {}
extern "C" void bar_title_digit(uint8_t*) {}
extern "C" void bar_controls_loaded(uint8_t*, int) {}
extern "C" int bar_page_title(uint8_t*) { return 0; }
extern "C" void bar_rumble_page(uint8_t*) {}
extern "C" int bar_pattern_step(uint8_t*, int pattern, int) { return pattern; }
extern "C" void bar_pattern_chosen(uint8_t*, recomp_context*) {}
extern "C" int bar_pad_label(uint8_t*, recomp_context*, unsigned) { return 0; }
extern "C" int bar_custom_find(uint8_t*, recomp_context*) { return 0; }
extern "C" int bar_custom_press(uint8_t*, recomp_context*) { return 0; }
extern "C" void bar_custom_accepted(uint8_t*) {}
extern "C" int bar_custom_reset(uint8_t*, int) { return 0; }
extern "C" void bar_custom_draw(uint8_t*, int) {}
extern "C" int bar_pedal_pattern(int pattern, int) { return pattern; }
extern "C" void bar_picture_loaded(uint8_t*, uint32_t) {}
extern "C" void bar_controls_poll(uint8_t*, int) {}

#endif
