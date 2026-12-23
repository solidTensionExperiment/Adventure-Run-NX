// bar_resolution.cpp - the Switch build's Resolution row: Options, after Display, in the menus and in
// the pause menu.
//
// Low, Medium, High and Very High are 1x to 4x of the N64's 320x240 (settings.ini, resolution=1..4). The
// change shows at once: GLideN64 gives every framebuffer the size of the current scale when the game
// next draws into it (port/switch/platform/gliden64_glue.cpp, set_gliden64_resolution).
//
// Both options pages are the game's own lists: an array of 0x14-byte items
//     { u16 kind, u16 enabled, u16 action, u16, char* text[3] }        (English, German, French)
// behind a descriptor { s16 count, s16, s16 selected, s16, items }. The menu code draws the names and
// moves the selection for any count, so a row is one more item, in a longer copy of the array. The
// values to the right of the names are drawn by one function per page that knows its rows by number.
// The hooks (scripts/fix-recompiled.sh, rule M) let it run as if the new row were not there, and make
// room for it when it comes to it. On other platforms they do nothing.
#include <cstdint>
#include <cstdio>

#include "recomp.h"

#if defined(__SWITCH__)

// port/switch/platform/settings_switch.cpp
extern "C" int bar_nx_resolution();
extern "C" void bar_nx_set_resolution(int factor);

extern "C" {
    void func_selection_00401B1C(uint8_t* rdram, recomp_context* ctx);   // left / right on a u8 (&value, min, max)
    void func_pause_00402854(uint8_t* rdram, recomp_context* ctx);       // the same in the pause menu
}

namespace {
    constexpr int kSelection = 167, kPause = 128;       // section indices in the recompiled ELF
    constexpr int kRow = 5;                             // after Speech, Effects, Music, Sound, Display
    constexpr int kItemSize = 0x14;

    // What differs between the two pages; offsets in their modules.
    struct Page {
        const char* name;
        int section;
        int list;           // the descriptor
        int items;          // the original array
        int count;
        uint32_t memory;    // the longer array
    };
    // Memory above the N64's 8 MB, which the game and its microcode never see: between the PI handles
    // and patches (0x80800000 up) and the mods (0x81000000 up; librecomp/addresses.hpp).
    constexpr uint32_t kMemory = 0x80FFE000;
    constexpr uint32_t kStrings = kMemory + 0x400;
    constexpr uint32_t kChoice = kMemory + 0x800;       // u8: 0 Low, 1 Medium, 2 High, 3 Very High
    const Page kMenu = {"options", kSelection, 0x1F8F8, 0x1F82C, 10, kMemory};
    const Page kPaused = {"pause options", kPause, 0x5728, 0x5698, 7, kMemory + 0x200};

    // In the font's codes: ) is e acute, ( is e grave, # is o umlaut.
    const char* const kNames[3] = {"Resolution", "Aufl#sung", "R)solution"};
    constexpr int kChoices = 4;
    const char* const kValues[3][kChoices] = {{"Low", "Medium", "High", "Very High"},
                                              {"Niedrig", "Mittel", "Hoch", "Sehr Hoch"},
                                              {"Basse", "Moyenne", "Haute", "Tr(s haute"}};
    constexpr int kStringSize = 16;
    constexpr int kVeryHighLeft = 16;       // N64 pixels: at the column of the others it runs into the frame's edge

    constexpr uint32_t kLanguage = 0x80025CF0 + 0x174;
    constexpr uint32_t kFontExports = 0x80025C00;       // gUvFontExports

    gpr at(uint32_t address) { return (gpr)(int32_t)address; }
    gpr in(const Page& page, int offset) {
        return (gpr)(int32_t)((uint32_t)section_addresses[page.section] + (uint32_t)offset);
    }
    gpr name_string(int language) { return at(kStrings + language * kStringSize); }
    gpr value_string(int language, int value) { return at(kStrings + (3 + language * kChoices + value) * kStringSize); }

    int language(uint8_t* rdram) {
        const int l = MEM_W(0, at(kLanguage));
        return l >= 0 && l < 3 ? l : 0;
    }

    bool has_row(uint8_t* rdram, const Page& page) {
        return (uint32_t)MEM_W(0x8, in(page, page.list)) == page.memory;
    }

    int choice() {
        const int factor = bar_nx_resolution();
        return factor >= 1 && factor <= kChoices ? factor - 1 : 2;   // settings.ini also allows 0: shown as High
    }

    void put_string(uint8_t* rdram, gpr address, const char* s) {
        int i = 0;
        do {
            MEM_B(i, address) = s[i];
        } while (s[i++] != '\0');
    }

    void add_row(uint8_t* rdram, const Page& page) {
        const gpr list = in(page, page.list), items = in(page, page.items);
        if (has_row(rdram, page)) {
            return;   // started again without being loaded again
        }
        if (MEM_H(0x0, list) != page.count || MEM_W(0x8, list) != (int32_t)items || MEM_H((kRow - 1) * kItemSize, items) != 1) {
            std::fprintf(stderr, "[bar] resolution: the %s list is not where it should be; no Resolution row\n", page.name);
            return;
        }
        for (int l = 0; l < 3; l++) {
            put_string(rdram, name_string(l), kNames[l]);
            for (int v = 0; v < kChoices; v++) put_string(rdram, value_string(l, v), kValues[l][v]);
        }
        const gpr copy = at(page.memory);
        for (int row = 0; row <= page.count; row++) {
            const int from = row < kRow ? row : row - 1;   // the new row starts as a copy of Display's
            for (int i = 0; i < kItemSize; i += 4) {
                MEM_W(row * kItemSize + i, copy) = MEM_W(from * kItemSize + i, items);
            }
        }
        for (int l = 0; l < 3; l++) {
            MEM_W(kRow * kItemSize + 8 + l * 4, copy) = (int32_t)name_string(l);
        }
        MEM_H(0x0, list) = (int16_t)(page.count + 1);
        MEM_W(0x8, list) = (int32_t)copy;
    }

    // Before the page's own drawing: the selection as it would be without the new row.
    void hide_row(uint8_t* rdram, const Page& page, int* selected) {
        *selected = -1;
        if (!has_row(rdram, page)) {
            return;
        }
        const gpr list = in(page, page.list);
        *selected = MEM_H(0x4, list);
        if (*selected == kRow) {
            MEM_H(0x4, list) = 100;
        } else if (*selected > kRow) {
            MEM_H(0x4, list) = (int16_t)(*selected - 1);
        }
    }

    void show_row(uint8_t* rdram, const Page& page, int selected) {
        if (selected >= 0) {
            MEM_H(0x4, in(page, page.list)) = (int16_t)selected;
        }
    }

    // The page greys Map out by its row number while Display is off: that is the row after ours now.
    void move_map_flag(uint8_t* rdram, const Page& page) {
        if (has_row(rdram, page)) {
            const gpr items = at(page.memory);
            MEM_H((kRow + 1) * kItemSize + 2, items) = MEM_H(kRow * kItemSize + 2, items);
            MEM_H(kRow * kItemSize + 2, items) = 1;
        }
    }

    // Left / right on the new row, with the page's own stepping. True when it was this row's turn.
    bool step(uint8_t* rdram, recomp_context* ctx, const Page& page, void (*stepper)(uint8_t*, recomp_context*)) {
        if (!has_row(rdram, page) || MEM_H(0x4, in(page, page.list)) != kRow) {
            return false;
        }
        recomp_context saved = *ctx;
        const int before = choice();
        MEM_B(0, at(kChoice)) = (int8_t)before;
        ctx->r29 = ADD32(ctx->r29, -0X20);
        ctx->r4 = at(kChoice);
        ctx->r5 = 0;
        ctx->r6 = kChoices - 1;
        stepper(rdram, ctx);
        *ctx = saved;
        const int after = MEM_BU(0, at(kChoice));
        if (after != before) {
            bar_nx_set_resolution(after + 1);
        }
        return true;
    }

    void font_colour(uint8_t* rdram, recomp_context* ctx, int r, int g, int b, int a) {
        ctx->r4 = r; ctx->r5 = g; ctx->r6 = b; ctx->r7 = a;
        LOOKUP_FUNC(MEM_W(0xC, (gpr)MEM_W(0, at(kFontExports))))(rdram, ctx);
    }

    void font_text(uint8_t* rdram, recomp_context* ctx, int x, int y, gpr text) {
        ctx->r4 = (gpr)(int32_t)x; ctx->r5 = (gpr)(int32_t)y; ctx->r6 = text;
        LOOKUP_FUNC(MEM_W(0x24, (gpr)MEM_W(0, at(kFontExports))))(rdram, ctx);
    }

    int g_menu_selected = -1, g_pause_selected = -1;
    int g_cheats_row = 0;
}

// __entrypoint_func_selection_400000 and __entrypoint_func_pause_400000.
extern "C" void bar_resolution_menu_tables(uint8_t* rdram) {
    const bool had = has_row(rdram, kMenu);
    add_row(rdram, kMenu);
    // The rows of the three headings (Audio, Graphics, Setup): Setup moves down with Controller.
    if (!had && has_row(rdram, kMenu) && MEM_W(0x21490, in(kMenu, 0)) == 8) {
        MEM_W(0x21490, in(kMenu, 0)) = 9;
    }
}
extern "C" void bar_resolution_pause_tables(uint8_t* rdram) { add_row(rdram, kPaused); }

// func_selection_004078D4 opens the options page and shows the last row, Cheats, by its number (9).
extern "C" void bar_resolution_open(uint8_t* rdram, int done) {
    if (!has_row(rdram, kMenu)) {
        return;
    }
    const gpr items = at(kMenu.memory);
    const int hidden_as = 9 * kItemSize + 2, cheats = 10 * kItemSize + 2;
    if (done == 0) {
        g_cheats_row = MEM_H(hidden_as, items);
        MEM_H(hidden_as, items) = 0x55;
    } else {
        if (MEM_H(hidden_as, items) != 0x55) MEM_H(cheats, items) = MEM_H(hidden_as, items);
        MEM_H(hidden_as, items) = (int16_t)g_cheats_row;
    }
}

// The Display row's action, which the new row shares.
extern "C" int bar_resolution_menu_step(uint8_t* rdram, recomp_context* ctx) {
    return step(rdram, ctx, kMenu, func_selection_00401B1C);
}
extern "C" int bar_resolution_pause_step(uint8_t* rdram, recomp_context* ctx) {
    return step(rdram, ctx, kPaused, func_pause_00402854);
}

// func_selection_0040705C and func_pause_0040197C, the values: first thing and last thing.
extern "C" void bar_resolution_menu_draw(uint8_t* rdram, int done) {
    if (done == 0) hide_row(rdram, kMenu, &g_menu_selected);
    else show_row(rdram, kMenu, g_menu_selected);
}
extern "C" void bar_resolution_pause_draw(uint8_t* rdram, int done) {
    if (done == 0) hide_row(rdram, kPaused, &g_pause_selected);
    else show_row(rdram, kPaused, g_pause_selected);
}

// The same functions, where they have just set Map's flag.
extern "C" void bar_resolution_menu_flags(uint8_t* rdram) { move_map_flag(rdram, kMenu); }
extern "C" void bar_resolution_pause_flags(uint8_t* rdram) { move_map_flag(rdram, kPaused); }

// The same functions, after each value from Sound (0) on, with the height of the next one. After
// Display (1): draws the new row's value there and returns the height below it.
extern "C" int bar_resolution_menu_value(uint8_t* rdram, recomp_context* ctx, int index, int x, int y, int row_height) {
    if (index != 1 || !has_row(rdram, kMenu)) {
        return y;
    }
    recomp_context saved = *ctx;
    const bool on = g_menu_selected == kRow;
    ctx->r29 = ADD32(ctx->r29, -0X30);
    ctx->r4 = (gpr)(int32_t)(choice() == 3 ? x - kVeryHighLeft : x);
    ctx->r5 = (gpr)(int32_t)y;
    ctx->r6 = 1;                            // font
    ctx->r7 = on ? 0xFB : 0xD2;
    MEM_W(0x10, ctx->r29) = on ? 0xCC : 0xD2;
    MEM_W(0x14, ctx->r29) = on ? 0x1E : 0xD2;
    MEM_W(0x18, ctx->r29) = 0xFF;
    MEM_W(0x1C, ctx->r29) = (int32_t)value_string(language(rdram), choice());
    MEM_W(0x20, ctx->r29) = 1;              // with its shadow
    LOOKUP_FUNC(MEM_W(0x40, (gpr)MEM_W(0x21B90, in(kMenu, 0))))(rdram, ctx);
    *ctx = saved;
    return y - row_height;
}
extern "C" int bar_resolution_pause_value(uint8_t* rdram, recomp_context* ctx, int index, int x, int y, int row_height) {
    if (index != 1 || !has_row(rdram, kPaused)) {
        return y;
    }
    recomp_context saved = *ctx;
    const gpr text = value_string(language(rdram), choice());
    ctx->r29 = ADD32(ctx->r29, -0X30);
    font_colour(rdram, ctx, 0, 0, 0, 0xAF);
    font_text(rdram, ctx, x + 2, y - 2, text);
    if (g_pause_selected == kRow) {
        font_colour(rdram, ctx, 0xFB, 0xCC, 0x1E, 0xFF);
    } else {
        font_colour(rdram, ctx, 0xD2, 0xD2, 0xD2, 0xFF);
    }
    font_text(rdram, ctx, x, y, text);
    *ctx = saved;
    return y - row_height;
}

#else

extern "C" void bar_resolution_menu_tables(uint8_t*) {}
extern "C" void bar_resolution_pause_tables(uint8_t*) {}
extern "C" void bar_resolution_open(uint8_t*, int) {}
extern "C" int bar_resolution_menu_step(uint8_t*, recomp_context*) { return 0; }
extern "C" int bar_resolution_pause_step(uint8_t*, recomp_context*) { return 0; }
extern "C" void bar_resolution_menu_draw(uint8_t*, int) {}
extern "C" void bar_resolution_pause_draw(uint8_t*, int) {}
extern "C" void bar_resolution_menu_flags(uint8_t*) {}
extern "C" void bar_resolution_pause_flags(uint8_t*) {}
extern "C" int bar_resolution_menu_value(uint8_t*, recomp_context*, int, int, int y, int) { return y; }
extern "C" int bar_resolution_pause_value(uint8_t*, recomp_context*, int, int, int y, int) { return y; }

#endif
