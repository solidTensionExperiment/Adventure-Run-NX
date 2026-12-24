// bar_menus.cpp - the Switch build's options and save states inside the game's own menus.
//
//   Main menu       Load State, after Records; Update, a page that opens by itself when there is a newer version
//                   (port/switch/platform/updater_switch.cpp)
//   Language        Portuguese, the fourth: English for the game, and bar_portuguese.cpp translates what it writes
//   Options         "Video" with More Options, the first row; then Graphics, Audio, Setup: Resolution, Frame Rate, Screen, Anti-Aliasing, HD Graphics
//                   Pack, Shaders, Auto Overclock. They are kept twice, for handheld mode and for the dock (settings_switch.cpp)
//   Controller      Gyro: the steering by tilting of a player's profile (bar_controller.cpp, bar_gyro.h), when Y switches it on
//   Pause           Load State and Save State after Restart; Options also in a Beetle Battle
//   After a race    of a championship: Create a Save State?, when the game has asked about the Controller Pak
//   Pause, Options  Video, Graphics, Audio, Controls. Video as above. Controls: the player, the profile, the strength of the
//                   rumble, the gyro and its page. In a Beetle Battle, whose buttons are fixed, Rumble instead: the strength, or
//                   Select Controller with more than one connected
//
// Nothing here imitates the game's menus: they are its own. A page of the modules "selection" (menus) and "pause" is a node
//     { s16 lists, s16, node* previous, list*, pos*, s16 update, s16 draw, s16 enter, s16 exit, s32 font, s32 spacing, s32 shown }
// with a list { s16 count, s16 alignment, s16 selected, s16, item* } of items
//     { s16 kind, s16 enabled, s16 action, s16, char* text[3] }       (English, German, French)
// kind 0 = its action when A is pressed, 1 = its action every frame while selected; enabled 0 = grey, 2 = not there.
// The module "menuslct" moves the selection and draws the names; update, draw, enter, exit and action are indices into
// the module's table of functions. So a new row is one more item in a longer copy of the array, a new page is one more
// node, and their functions are the native ones below, under addresses that only the recompiled code's function map
// knows (kNative). They stand in entries of the tables that no page uses (every node and item read from a save state,
// 2026-12-23) and still do what was there before when the page is not one of ours.
//
// The only function of the game that needs hooks is the one that draws the values of Options in the menus, which
// knows its rows by number (scripts/fix-recompiled.sh, rule M). On other platforms the hooks do nothing.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "recomp.h"

#if defined(__SWITCH__)

#include "bar_controls.h"
#include "bar_portuguese.h"
#include "librecomp/overlays.hpp"

// port/switch/platform/settings_switch.cpp, input_switch.cpp, game_slots.cpp
extern "C" {
    int bar_nx_resolution();
    void bar_nx_set_resolution(int factor);
    int bar_nx_option(int option);
    void bar_nx_set_option(int option, int value);
    int bar_nx_rumble(int port);
    void bar_nx_set_rumble(int port, int percent);
    unsigned bar_nx_controllers();
    int bar_nx_tilt(int port);
    int bar_nx_slot(int slot, char* title, int title_size, char* when, int when_size, uint16_t* picture);
    void bar_nx_slots_wanted();
    void bar_nx_slot_start(int save, int slot);
    int bar_nx_slot_result();
    int bar_nx_update_state();              // updater_switch.cpp
    int bar_nx_update_percent();
    int bar_nx_update_megabytes();          // of the whole program
    void bar_nx_update_version(char* text, int size);
    void bar_nx_update_answer(int answer);

    void func_selection_00402E34(uint8_t* rdram, recomp_context* ctx);   // leaves the page
    void func_selection_00402E98(uint8_t* rdram, recomp_context* ctx);   // goes to the page a0
    void func_selection_00401964(uint8_t* rdram, recomp_context* ctx);   // left and right on a row: value's address, min, max
    void func_selection_0041ABFC(uint8_t* rdram, recomp_context* ctx);   // the language page: takes the selected one
    void func_selection_004078D4(uint8_t* rdram, recomp_context* ctx);   // Options: enter, exit
    void func_selection_00408304(uint8_t* rdram, recomp_context* ctx);
    void func_selection_00402D84(uint8_t* rdram, recomp_context* ctx);   // back
    void func_selection_004116E0(uint8_t* rdram, recomp_context* ctx);   // a bar: value, of, x, y
    void func_pause_004026C4(uint8_t* rdram, recomp_context* ctx);       // a bar: value, of, x, y
    void func_pause_004020F0(uint8_t* rdram, recomp_context* ctx);       // opens Options
    void func_pause_0040048C(uint8_t* rdram, recomp_context* ctx);       // back
    void func_pause_00404160(uint8_t* rdram, recomp_context* ctx);       // leaves the Rumble Pak page
    void bar_text_behind();                                              // bar_text.cpp
    void bar_text_room(int left, int right);
    void bar_nx_hold_picture();                                          // game_slots.cpp
    void func_pause_004001F0(uint8_t* rdram, recomp_context* ctx);
    void func_pause_00403E6C(uint8_t* rdram, recomp_context* ctx);
    void uvLoadFile(uint8_t* rdram, recomp_context* ctx);
    void uvUnloadFile(uint8_t* rdram, recomp_context* ctx);
}

namespace {
    constexpr int kSelection = 167, kPause = 128;       // section indices in the recompiled ELF

    // ---- The game's -------------------------------------------------------------------------------
    constexpr uint32_t kSettings = 0x80025CF0;          // gGameSettings
    constexpr uint32_t kLanguage = kSettings + 0x174;
    constexpr uint32_t kFont = 0x80025C00, kGfxMgr = 0x80025C08, kGfxState = 0x80025C44, kInput = 0x80025C90, kReplay = 0x80025C74;
    constexpr int32_t kUVTX = 0x55565458;
    enum Item { kKind = 0, kEnabled = 2, kAction = 4, kText = 8, kItemSize = 0x14 };
    enum List { kCount = 0, kAlignment = 2, kSelected = 4, kItems = 8, kListSize = 0xC };
    enum Node { kPrevious = 4, kList = 8, kPos = 0xC, kUpdate = 0x10, kDraw = 0x12, kEnter = 0x14, kExit = 0x16, kFontId = 0x18,
                kSpacing = 0x1C, kShown = 0x20, kNodeSize = 0x24 };

    // The module "selection".
    constexpr int kSelNode = 0x21D1C, kSelTable = 0x20F18, kSelMenus = 0x21B90, kSelNext = 0x21D28, kSelGo = 0x21CDC, kSelFade = 0x21CE0;
    constexpr int kMainNode = 0x1F808, kMainList = 0x1F7FC, kMainItems = 0x1F794, kMainPos = 0x1F7F8;
    constexpr int kOptionsNode = 0x1F904, kOptionsList = 0x1F8F8, kOptionsItems = 0x1F82C;
    constexpr int kLanguageList = 0x202D8, kLanguageItems = 0x20298, kLanguageItem = 7;     // the page's; its row among the game's in Options
    constexpr int kHeadingRows = 0x21488;               // s32[3]: the rows of Audio, Graphics and Setup
    constexpr int kControllerNode = 0x1F94C, kCurrentPort = 0x20DF0, kSelLatch = 0x21CF0;     // the controller screen; s16: whose
    constexpr int kBackground = 0x20DF8;                // s16: the sprite of the page's picture
    constexpr int kBack = 1, kPlainUpdate = 25;         // entries of its table
    // The module "pause".
    constexpr int kPauseNode = 0x5E50, kPauseTable = 0x5D48, kPauseMenus = 0x5E44, kPauseLatch = 0x5E58;
    constexpr int kRaceNode = 0x54B4, kRaceList = 0x54A8, kRaceItems = 0x5440, kRacePos = 0x54A4;
    constexpr int kBattleNode = 0x554C, kBattleList = 0x5540, kBattleItems = 0x54EC, kBattlePos = 0x553C;
    constexpr int kPauseOptionsNode = 0x5734, kPauseOptionsList = 0x5728, kPauseOptionsItems = 0x5698, kPauseOptionsPos = 0x5724;
    constexpr int kSureNode = 0x55BC, kSureTitles = 0x5864, kOptionsTitles = 0x5870, kHeadings = 0x584C, kValues = 0x57C8, kMaps = 0x5828;
    constexpr int kColumn = 0x5344;                     // the string whose width is that of the names
    constexpr int kSavingNode = 0x5B58, kPaksNode = 0x5BA0, kSavingTitles = 0x5C60;     // char*[2][3]: Save Progress?, Save Game Data?
    constexpr int kSavingStep = 0x6F98, kAnsweredStep = 8, kRaceType = 0x6F74, kChampionship = 2;       // in gGameSettings
    constexpr int kStandard = 11, kDrawPage = 1, kDrawOptions = 12, kNothing = 22;      // entries of its table

    // ---- Ours: above the N64's 8 MB ---------------------------------------------------------------
    // In save states (bar_savestate.cpp, 0x80FFE000 up): what the game changes. Version 1.0 had its longer lists here.
    constexpr uint32_t kMemory = 0x80FFE000;
    constexpr uint32_t kMenuItems = kMemory, kMainMenuItems = kMenuItems + 11 * kItemSize;
    constexpr uint32_t kMoreItems = kMainMenuItems + 6 * kItemSize;     // room for ten: func_selection_004078D4 writes to the tenth
    constexpr uint32_t kRaceRows = kMoreItems + 10 * kItemSize, kBattleRows = kRaceRows + 7 * kItemSize;
    constexpr uint32_t kPauseOptionsRows = kBattleRows + 7 * kItemSize, kRumbleRows = kPauseOptionsRows + 9 * kItemSize;
    constexpr uint32_t kSureRows = kRumbleRows + 4 * kItemSize, kPages = kSureRows + 2 * kItemSize;
    constexpr uint32_t kPageSize = kNodeSize + kListSize + 4;
    constexpr uint32_t kMenuMore = kPages, kMenuLoad = kMenuMore + kPageSize, kPauseMore = kMenuLoad + kPageSize,
                       kPauseLoad = kPauseMore + kPageSize, kPauseSave = kPauseLoad + kPageSize, kPauseSure = kPauseSave + kPageSize,
                       kPauseRumble = kPauseSure + kPageSize, kPagesEnd = kPauseRumble + kPageSize;
    constexpr uint32_t kLanguageRows = kPagesEnd, kStep = kLanguageRows + 4 * kItemSize;
    constexpr uint32_t kAskRows = kStep + 4, kPauseAsk = kAskRows + 2 * kItemSize, kPauseAfter = kPauseAsk + kPageSize,
                       kAsked = kPauseAfter + kPageSize;
    constexpr uint32_t kGyroItems = kAsked + 4, kControlsItems = kGyroItems + 8 * kItemSize, kMenuGyro = kControlsItems + 5 * kItemSize,
                       kPauseControls = kMenuGyro + kPageSize, kPauseGyro = kPauseControls + kPageSize;
    constexpr uint32_t kUpdateItems = kPauseGyro + kPageSize, kMenuUpdate = kUpdateItems + 3 * kItemSize;
    constexpr uint32_t kFiveLanguages = kMenuUpdate + kPageSize, kEnd = kFiveLanguages + 5 * kItemSize;     // kLanguageRows had room for four
    constexpr uint32_t kMark = kMemory + 0x9F8, kMarkValue = 0x42413132;    // the lists are those of version 1.1.1
    static_assert(kEnd <= kMark);
    // Not in save states: always the same, or made again. The addresses of the native functions are in saved tables,
    // so they have to stay as they are.
    constexpr uint32_t kStrings = 0x80FFC000, kStringsEnd = 0x80FFDE00, kNative = 0x80FFDF00;
    // The slots' pictures and the display lists that show them, for the N64's graphics: inside its 8 MB, above all that
    // the game's memory was ever seen to use (0x80419000, two players, 2026-12-23).
    // Three lists in turn: the graphics may still be reading that of the frame before.
    constexpr uint32_t kPictures = 0x80780000, kCardLists = 0x807E0000, kCardListSize = 0x4000;
    constexpr uint32_t kGaugeList = 0x3000;         // in the same three, behind the cards

    constexpr int kSlots = 4;
    constexpr int kWidth = 288, kHeight = 162;          // kThumbWidth, kThumbHeight
    constexpr int kCardWidth = 96, kCardHeight = 54;    // in the N64's pixels: a third

    gpr at(uint32_t address) { return (gpr)(int32_t)address; }
    uint32_t sel(int offset) { return (uint32_t)section_addresses[kSelection] + (uint32_t)offset; }
    uint32_t pau(int offset) { return (uint32_t)section_addresses[kPause] + (uint32_t)offset; }

    int language(uint8_t* rdram) {
        const int l = MEM_W(0, at(kLanguage));
        return l >= 0 && l < 3 ? l : 0;
    }

    // ---- Words, in the font's codes: ) e acute, ( e grave, # o umlaut, $ u umlaut, @ a umlaut, * c cedilla ----------
    enum Word {
        kwLoadState, kwSaveState, kwOptions, kwMoreOptions, kwVideo, kwResolution, kwScreen, kwAntialias, kwHd,
        kwLow, kwMedium, kwHigh, kwVeryHigh, kwWide, kwNarrow, kwOn, kwOff, kwNotInstalled, kwShaders, kwAutoClock, kwSysClk,
        kwNoShader, kwScanlines, kwCrt, kwCurvedCrt, kwComposite, kwVivid, kwNote1, kwNote2,
        kwRumble, kwIntensity, kwSelectController, kwController1, kwController2, kwController3, kwController4,
        kwEmpty, kwLoading, kwSaving, kwSaved, kwNotSaved, kwNotNow, kwCannotLoad, kwIsEmpty, kwPortuguese,
        // New ones only here, and none above changed: lists in save states have the addresses of these.
        kwSaveToPak, kwAskState, kwMonitor,
        kwFrameRate, kwFps30, kwFps45, kwFps60, kwHandheld, kwDocked,
        kwControls, kwPlayer, kwOne, kwTwo, kwProfile, kwStandard, kwTrigger, kwCustom1, kwCustom2, kwCustom3,
        kwGyro, kwGyroSettings, kwSensitivity, kwDeadZone, kwResponse, kwLinear, kwPrecise, kwDirection, kwNormal, kwInverted,
        kwLeftStick, kwSetCentre, kwRestore,
        kwHelpGyro, kwHelpSensitivity, kwHelpDeadZone, kwHelpResponse, kwHelpDirection, kwHelpStick, kwHelpCentre, kwHelpRestore,
        kwCentreSet, kwRestored, kwNoSensor,
        kwBrightness, kwContrast, kwAaLow, kwAaMedium, kwAaHigh,
        kwUpdateNow, kwNotThisTime, kwNeverThis, kwCancel, kwTryAgain,
        kwUpdateThere, kwUpdateRestart1, kwUpdateRestart2, kwDownloading, kwInstalling, kwRestarting, kwUpdateFailed, kwUpdateNoRoom, kwUpdateSame, kwSpanish,
        kWords
    };
    const char* const kWord[kWords][3] = {
        {"Load State", "Stand laden", "Charger"},
        {"Save State", "Stand speichern", "Sauvegarder"},
        {"Options", "Optionen", "Options"},
        {"More Options", "Mehr Optionen", "Autres Options"},
        {"Video", "Video", "Vid)o"},
        {"Resolution", "Aufl#sung", "R)solution"},
        {"Screen", "Bildformat", "Format"},
        {"Anti-Aliasing", "Anti-Aliasing", "Anti-Aliasing"},
        {"HD Graphics Pack", "HD-Grafikpaket", "Pack HD"},
        {"Low", "Niedrig", "Basse"},
        {"Medium", "Mittel", "Moyenne"},
        {"High", "Hoch", "Haute"},
        {"Very High", "Sehr Hoch", "Tr(s haute"},
        {"16:9", "16:9", "16:9"},
        {"4:3", "4:3", "4:3"},
        {"On", "Ein", "Avec"},
        {"Off", "Aus", "Sans"},
        {"Not Installed", "Fehlt", "Absent"},
        {"Shaders - Beta", "Shader - Beta", "Shaders - B)ta"},
        {"Auto Overclock", "Auto-Overclock", "Overclock auto"},
        {"sys-clk", "sys-clk", "sys-clk"},
        {"Off", "Aus", "Sans"},
        {"Scanlines", "Scanlines", "Scanlines"},
        {"CRT TV", "R#hren-TV", "TV cathodique"},
        {"Curved CRT", "Gew#lbte R#hre", "TV bomb)e"},
        {"Composite Video", "Composite", "Vid)o composite"},
        {"HD Vivid", "HD lebhaft", "HD vif"},
        {"Shaders can cause glitches", "Shader k#nnen Bildfehler", "Les shaders peuvent causer"},
        {"and slow the game down", "und Ruckeln verursachen", "des bugs et des ralentissements"},
        {"Rumble", "Vibration", "Vibration"},
        {"Intensity", "St@rke", "Intensit)"},
        {"Select Controller", "Controller w@hlen", "Choisir manette"},
        {"Controller 1", "Controller 1", "Manette 1"},
        {"Controller 2", "Controller 2", "Manette 2"},
        {"Controller 3", "Controller 3", "Manette 3"},
        {"Controller 4", "Controller 4", "Manette 4"},
        {"Empty", "Leer", "Vide"},
        {"Loading...", "Laden...", "Chargement..."},
        {"Saving...", "Speichern...", "Sauvegarde..."},
        {"Saved", "Gespeichert", "Sauvegard)"},
        {"Not saved: SD card full?", "Nicht gespeichert: SD-Karte voll?", "Non sauvegard): carte SD pleine?"},
        {"Not possible now, try again", "Jetzt nicht m#glich", "Impossible pour le moment"},
        {"This state cannot be loaded", "Kann nicht geladen werden", "Chargement impossible"},
        {"This slot is empty", "Dieser Platz ist leer", "Cet emplacement est vide"},
        {"Portugu\xEAs", "Portugu\xEAs", "Portugu\xEAs"},
        {"Save to Controller Pak?", "Auf Controller Pak sichern?", "Sauver sur Controller Pak ?"},
        {"Create a Save State?", "Save State anlegen?", "Cr)er un Save State ?"},
        {"PVM Monitor", "PVM-Monitor", "Moniteur PVM"},
        {"Frame Rate", "Bildrate", "Fluidit)"},
        {"30 FPS", "30 FPS", "30 FPS"},
        {"45 FPS", "45 FPS", "45 FPS"},
        {"60 FPS", "60 FPS", "60 FPS"},
        {"Handheld Mode", "Handheld-Modus", "Mode portable"},
        {"Docked Mode", "TV-Modus", "Mode TV"},
        {"Controls", "Steuerung", "Commandes"},
        {"Controller", "Controller", "Manette"},
        {"1", "1", "1"},
        {"2", "2", "2"},
        {"Profile", "Profil", "Profil"},
        {"Standard", "Standard", "Standard"},
        {"Trigger", "Schiessw$tig", "Sympa"},
        {"Custom 1", "Individuell 1", "Perso 1"},
        {"Custom 2", "Individuell 2", "Perso 2"},
        {"Custom 3", "Individuell 3", "Perso 3"},
        {"Gyro", "Gyro", "Gyro"},
        {"Gyro Settings", "Gyro einstellen", "R)glages gyro"},
        {"Sensitivity", "Empfindlichkeit", "Sensibilit)"},
        {"Dead Zone", "Totzone", "Zone morte"},
        {"Response", "Reaktion", "R)ponse"},
        {"Linear", "Linear", "Lin)aire"},
        {"Precise", "Pr@zise", "Pr)cise"},
        {"Direction", "Richtung", "Direction"},
        {"Normal", "Normal", "Normale"},
        {"Inverted", "Umgekehrt", "Invers)e"},
        {"Left Stick", "Linker Stick", "Stick gauche"},
        {"Set Center", "Mitte setzen", "R)gler le centre"},
        {"Restore Defaults", "Zur$cksetzen", "R)tablir"},
        {"Tilt the controller to steer", "Controller neigen zum Lenken", "Inclinez la manette pour diriger"},
        {"Higher: less tilt is needed", "Mehr: weniger Neigung n#tig", "Plus: inclinez moins"},
        {"Tilt ignored around the center", "Neigung ohne Wirkung", "Inclinaison ignor)e au centre"},
        {"Precise: gentler near the center", "Pr@zise: sanfter in der Mitte", "Pr)cise: plus doux au centre"},
        {"Inverted steers the other way", "Umgekehrt lenkt anders herum", "Invers)e: dans l'autre sens"},
        {"Steer with the left stick too", "Auch mit dem Stick lenken", "Diriger aussi avec le stick"},
        {"Hold it straight and press A", "Gerade halten und A dr$cken", "Tenez-la droite et appuyez sur A"},
        {"Press A for the original settings", "A: zur$ck zum Standard", "A: revenir aux valeurs de base"},
        {"Center set", "Mitte gesetzt", "Centre r)gl)"},
        {"Defaults restored", "Zur$ckgesetzt", "R)glages r)tablis"},
        {"No motion sensor found", "Kein Bewegungssensor", "Aucun capteur d)tect)"},
        {"Brightness", "Helligkeit", "Luminosit)"},
        {"Contrast", "Kontrast", "Contraste"},
        // How strong the anti-aliasing is. The space at the end: Portuguese has other words here than for the resolution.
        {"Low ", "Niedrig", "Faible"},
        {"Medium ", "Mittel", "Moyen"},
        {"High ", "Hoch", "Fort"},
        {"Update Now", "Jetzt aktualisieren", "Mettre \xE0 jour"},
        {"Not Now", "Nicht jetzt", "Plus tard"},
        {"Skip This Version", "Diese Version auslassen", "Ignorer cette version"},
        {"Cancel", "Abbrechen", "Annuler"},
        {"Try Again", "Nochmal versuchen", "R)essayer"},
        {"A new version is available", "Eine neue Version ist da", "Une nouvelle version est disponible"},
        {"The game will restart", "Das Spiel startet neu,", "Le jeu red)marrera"},
        {"when the update is done", "sobald alles fertig ist", "une fois la mise \xE0 jour termin)e"},
        {"Downloading...", "Wird geladen...", "T)l)chargement..."},
        {"Installing...", "Wird installiert...", "Installation..."},
        {"Restarting...", "Neustart...", "Red)marrage..."},
        {"The download failed", "Download fehlgeschlagen", "Le t)l)chargement a )chou)"},
        {"The SD card is full", "Die SD-Karte ist voll", "La carte SD est pleine"},
        {"Your game has not changed", "Dein Spiel ist unver@ndert", "Votre jeu n'a pas chang)"},
        {"Spanish", "Spanisch", "Espagnol"},
    };
    uint32_t g_word[kWords][3];
    uint32_t g_text = 0;        // where a string made on the spot goes
    constexpr int kTextSize = 48;

    void put_string(uint8_t* rdram, uint32_t address, const char* s) {
        int i = 0;
        do {
            MEM_B(i, at(address)) = s[i];
        } while (s[i++] != '\0');
    }

    void put_words(uint8_t* rdram) {
        uint32_t next = kStrings;
        for (int w = 0; w < kWords; w++) {
            for (int l = 0; l < 3; l++) {
                g_word[w][l] = next;
                put_string(rdram, next, kWord[w][l]);
                next += (uint32_t)std::string(kWord[w][l]).size() + 1;
            }
        }
        g_text = (next + 3) & ~3u;
        if (g_text + 8 * kTextSize > kStringsEnd) std::fprintf(stderr, "[bar] menus: no room for the words\n");
    }

    // ---- Calling the game -------------------------------------------------------------------------
    // One value of a call: a whole number, or the bits of a float.
    struct Arg {
        int32_t v;
        Arg(int32_t i) : v(i) {}
        Arg(uint32_t u) : v((int32_t)u) {}
        Arg(float f) { static_assert(sizeof(f) == sizeof(v)); __builtin_memcpy(&v, &f, sizeof(v)); }
    };

    struct Game {
        uint8_t* rdram;
        recomp_context* ctx;

        template <typename... Args> int32_t call(recomp_func_t* function, Args... args) const {
            const Arg list[sizeof...(args) + 1] = {Arg(args)..., Arg(0)};
            recomp_context c = *ctx;
            c.f_odd = &c.f0.u32h;
            c.r29 = ADD32(c.r29, -0x50);
            for (size_t i = 0; i < sizeof...(args); i++) {
                const gpr value = (gpr)list[i].v;
                if (i == 0) c.r4 = value;
                else if (i == 1) c.r5 = value;
                else if (i == 2) c.r6 = value;
                else if (i == 3) c.r7 = value;
                else MEM_W((int)i * 4, c.r29) = (int32_t)value;
            }
            function(rdram, &c);
            return (int32_t)c.r2;
        }
        // A function of a module's exports.
        template <typename... Args> int32_t exported(uint32_t pointer, int offset, Args... args) const {
            return call(LOOKUP_FUNC(MEM_W(offset, (gpr)MEM_W(0, at(pointer)))), args...);
        }
        // An entry of a module's table of functions.
        void entry(uint32_t table, int index) const { call(LOOKUP_FUNC(MEM_W(index * 4, at(table)))); }

        void font(int id) const { exported(kFont, 0x4, id); }
        int width(uint32_t text) const { return exported(kFont, 0x18, text); }
        int height() const { return exported(kFont, 0x1C); }
    };

    struct Colour { int r, g, b; };
    constexpr Colour kNormal = {0xD2, 0xD2, 0xD2}, kChosen = {0xFB, 0xCC, 0x1E}, kTitle = {0x1E, 0xE3, 0xFF}, kHeading = {0xFF, 0x7F, 0x1E},
                     kGrey = {0x78, 0x78, 0xBE};

    // Drawing on a page of either module, with its "menuslct".
    struct Page : Game {
        uint32_t menus;     // the pointer to menuslct's exports

        // With the shadow that the names of the lists have.
        void text(int x, int y, int id, Colour c, uint32_t s) const { exported(menus, 0x40, x, y, id, c.r, c.g, c.b, 0xFF, s, 1); }
        void centred(int x, int y, int id, Colour c, uint32_t s) const {
            font(id);
            text(x - width(s) / 2, y, id, c, s);
        }
        void box(int left, int top, int right, int bottom, Colour c, int alpha) const {
            exported(menus, 0x24, left, top, right, bottom, c.r, c.g, c.b, alpha);
        }
        // 0 none, 1 left, 2 right.
        int side(uint32_t node, int port) const { return exported(menus, 0xC, port, node); }
    };

    Page menu_page(uint8_t* rdram, recomp_context* ctx) { return Page{{rdram, ctx}, sel(kSelMenus)}; }
    Page pause_page(uint8_t* rdram, recomp_context* ctx) { return Page{{rdram, ctx}, pau(kPauseMenus)}; }

    uint32_t current(uint8_t* rdram, bool paused) { return (uint32_t)MEM_W(0, at(paused ? pau(kPauseNode) : sel(kSelNode))); }
    uint32_t list_of(uint8_t* rdram, uint32_t node) { return (uint32_t)MEM_W(kList, at(node)); }
    int selected_in(uint8_t* rdram, uint32_t node) { return MEM_H(kSelected, at(list_of(rdram, node))); }

    // ---- What the rows do -------------------------------------------------------------------------
    // Left or right once, and again after a while when it is held. -1, 0, 1.
    int turned(const Page& page, uint32_t node, int port = 0) {
        static int last = 0, frames = 0;
        static uint32_t where = 0;
        const int side = page.side(node, port);
        uint8_t* const rdram = page.rdram;
        const uint32_t row = node + (uint32_t)selected_in(rdram, node) * 0x10000000u;
        const bool again = side == last && side != 0 && row == where && ++frames >= 24 && frames % 8 == 0;
        const bool fresh = side != last || row != where;
        if (fresh) frames = 0;
        last = side;
        where = row;
        return side != 0 && (fresh || again) ? (side == 1 ? -1 : 1) : 0;
    }

    enum Option { kScreen = 0, kAntialias = 1, kHd = 2, kHdThere = 3, kShader = 4, kAutoClock = 5, kClockTaken = 6, kTranslation = 7,
                  kFrameRate = 8, kDocked = 9, kBrightness = 10, kContrast = 11, kGameLanguage = 12 };    // bar_nx_option
    enum { kResolutionRow, kFrameRateRow, kScreenRow, kAntialiasRow, kHdRow, kBrightnessRow, kContrastRow, kShaderRow, kClockRow, kMoreRows };
    constexpr Word kMoreNames[kMoreRows] = {kwResolution, kwFrameRate, kwScreen, kwAntialias, kwHd, kwBrightness, kwContrast,
                                           kwShaders, kwAutoClock};
    static_assert(kMoreRows <= 10);         // kMoreItems
    constexpr int kAaLevels = 4, kPictureLevels = 10;       // off and three; brightness and contrast 0 to 10, 5 = as drawn
    constexpr int kShaders = kwVivid - kwNoShader + 1;

    Word more_value(int row) {
        switch (row) {
            case kResolutionRow: {
                const int factor = bar_nx_resolution();     // settings.ini also allows 0: shown as High
                return (Word)(kwLow + (factor >= 1 && factor <= 4 ? factor - 1 : 2));
            }
            case kFrameRateRow: return bar_nx_option(kFrameRate) <= 30 ? kwFps30 : bar_nx_option(kFrameRate) < 60 ? kwFps45 : kwFps60;
            case kScreenRow: return bar_nx_option(kScreen) ? kwWide : kwNarrow;
            case kAntialiasRow: return bar_nx_option(kAntialias) ? (Word)(kwAaLow + bar_nx_option(kAntialias) - 1) : kwOff;
            case kShaderRow: {
                const int shader = bar_nx_option(kShader);
                return shader == 1 ? kwMonitor : (Word)(kwNoShader + shader);       // kwScanlines until 1.1.2
            }
            // On, but sys-clk sets the clocks itself: that is what it says then.
            case kClockRow: return !bar_nx_option(kAutoClock) ? kwOff : bar_nx_option(kClockTaken) ? kwSysClk : kwOn;
            default: return !bar_nx_option(kHdThere) ? kwNotInstalled : bar_nx_option(kHd) ? kwOn : kwOff;
        }
    }

    void more_step(const Page& page, uint32_t node) {
        uint8_t* const rdram = page.rdram;
        const int step = turned(page, node);
        if (step == 0) return;
        switch (selected_in(rdram, node)) {
            case kResolutionRow: bar_nx_set_resolution((more_value(kResolutionRow) - kwLow + step + 4) % 4 + 1); break;
            case kFrameRateRow: bar_nx_set_option(kFrameRate, 30 + (more_value(kFrameRateRow) - kwFps30 + step + 3) % 3 * 15); break;
            case kScreenRow: bar_nx_set_option(kScreen, !bar_nx_option(kScreen)); break;
            case kAntialiasRow: bar_nx_set_option(kAntialias, (bar_nx_option(kAntialias) + step + kAaLevels) % kAaLevels); break;
            case kBrightnessRow: bar_nx_set_option(kBrightness, std::clamp(bar_nx_option(kBrightness) + step, 0, kPictureLevels)); break;
            case kContrastRow: bar_nx_set_option(kContrast, std::clamp(bar_nx_option(kContrast) + step, 0, kPictureLevels)); break;
            case kHdRow: bar_nx_set_option(kHd, !bar_nx_option(kHd)); break;
            case kShaderRow: bar_nx_set_option(kShader, (bar_nx_option(kShader) + step + kShaders) % kShaders); break;
            case kClockRow: bar_nx_set_option(kAutoClock, !bar_nx_option(kAutoClock)); break;
        }
    }

    // Above the rows the mode of the console that they are for, the values beside the names, and below them what to know about
    // the shaders while one is on.
    void more_draw(const Page& page, uint32_t node, int note_x, bool paused) {
        uint8_t* const rdram = page.rdram;
        const int lang = language(rdram), selected = selected_in(rdram, node);
        const gpr pos = at((uint32_t)MEM_W(kPos, at(node)));
        MEM_H(kHdRow * kItemSize + kEnabled, at(kMoreItems)) = bar_nx_option(kHdThere) ? 1 : 0;
        MEM_H(kClockRow * kItemSize + kEnabled, at(kMoreItems)) = bar_nx_option(kDocked) ? 0 : 1;      // the dock has the power for it
        page.font(1);
        const int row = page.height() + MEM_W(kSpacing, at(node));
        page.centred(note_x, MEM_H(2, pos) + row + 3, 1, kHeading, g_word[bar_nx_option(kDocked) ? kwDocked : kwHandheld][lang]);
        int column = 0;
        for (int i = 0; i < kMoreRows; i++) {
            const int width = page.width((uint32_t)MEM_W(i * kItemSize + kText + lang * 4, at(kMoreItems)));
            if (width > column) column = width;
        }
        // Brightness and contrast as the game shows its volumes.
        page.exported(kGfxState, 0x50);
        page.exported(kGfxState, 0xC, 0x800000);
        page.exported(kGfxState, 0x10, 0xBE7C0000u);
        for (const int i : {kBrightnessRow, kContrastRow}) {
            page.call(paused ? func_pause_004026C4 : func_selection_004116E0, bar_nx_option(i == kBrightnessRow ? kBrightness : kContrast),
                      kPictureLevels, MEM_H(0, pos) + column + 10, MEM_H(2, pos) - i * row - 1);
        }
        page.exported(kGfxState, 0x54);
        for (int i = 0; i < kMoreRows; i++) {
            if (i == kBrightnessRow || i == kContrastRow) continue;
            const bool there = MEM_H(i * kItemSize + kEnabled, at(kMoreItems)) == 1;
            page.text(MEM_H(0, pos) + column + 10, MEM_H(2, pos) - i * row, 1, !there ? kGrey : i == selected ? kChosen : kNormal,
                      g_word[more_value(i)][lang]);
        }
        if (bar_nx_option(kShader) == 0) return;
        const int note_y = MEM_H(2, pos) - kMoreRows * row;
        page.centred(note_x, note_y, 1, kHeading, g_word[kwNote1][lang]);
        page.centred(note_x, note_y - row + 1, 1, kHeading, g_word[kwNote2][lang]);
    }

    // ---- The slots --------------------------------------------------------------------------------
    enum class State { Choose, Working };
    State g_state = State::Choose;
    bool g_ready = false;               // what is below is that of the page on the screen
    int g_slot = 0;
    bool g_used[kSlots] = {};
    std::string g_title[kSlots], g_when[kSlots];
    int g_message = -1;                 // a Word, until the next press
    bool g_message_good = false;
    unsigned g_held = 0;

    enum Key : unsigned { kUp = 1, kDown = 2, kLeft = 4, kRight = 8, kAccept = 16, kReturn = 32 };

    void read_slots(uint8_t* rdram) {
        static uint16_t picture[kWidth * kHeight];
        for (int i = 0; i < kSlots; i++) {
            char title[32] = "", when[32] = "";
            g_used[i] = bar_nx_slot(i, title, sizeof(title), when, sizeof(when), picture) != 0;
            g_title[i] = title;
            g_when[i] = when;
            const gpr to = at(kPictures + (uint32_t)i * sizeof(picture));
            for (int p = 0; g_used[i] && p < kWidth * kHeight; p++) MEM_H(p * 2, to) = (int16_t)picture[p];
        }
    }

    void open_slots(uint8_t* rdram) {
        read_slots(rdram);
        g_state = State::Choose;
        g_message = -1;
        g_held = ~0u;           // A opened the page
        g_ready = true;
        bar_nx_slots_wanted();
    }

    int card_x(int slot, int x) { return x + slot % 2 * (kCardWidth + 16); }
    int card_top(int slot, int y) { return y - slot / 2 * (kCardHeight + 17); }    // from the bottom of the screen

    // The cards: a frame, and the picture as strips of six rows, what fits in the texture memory with the row that the filter
    // needs below them. In a list of our own, because each of the game's boxes takes one of a few viewports of the frame.
    void draw_cards(const Page& page, int x, int y) {
        uint8_t* const rdram = page.rdram;
        static uint32_t turn = 0;
        const uint32_t list = kCardLists + ++turn % 3 * kCardListSize;
        gpr to = at(list);
        const auto put = [&](uint32_t a, uint32_t b) {
            MEM_W(0, to) = (int32_t)a;
            MEM_W(4, to) = (int32_t)b;
            to = ADD32(to, 8);
        };
        const auto fill = [&](int left, int top, int right, int bottom, uint32_t colour) {     // y from the top of the screen
            put(0xFA000000, colour);                                // gDPSetPrimColor
            put(0xF6000000 | (uint32_t)right << 14 | (uint32_t)bottom << 2, (uint32_t)left << 14 | (uint32_t)top << 2);
        };
        put(0xE7000000, 0);                                         // gDPPipeSync
        put(0xE3000A01, 0x00000000);                                // gDPSetCycleType(G_CYC_1CYCLE)
        put(0xE2001E01, 0x00000000);                                // gDPSetAlphaCompare(G_AC_NONE)
        put(0xE200001C, 0x00504240);                                // gDPSetRenderMode(G_RM_XLU_SURF, G_RM_XLU_SURF2)
        put(0xFCFFFFFF, 0xFFFDF6FB);                                // gDPSetCombineMode(G_CC_PRIMITIVE, G_CC_PRIMITIVE)
        for (int i = 0; i < kSlots; i++) {
            const int left = card_x(i, x), top = 240 - card_top(i, y);
            fill(left - 2, top - 2, left + kCardWidth + 2, top + kCardHeight + 2, i == g_slot ? 0xFBCC1EFF : 0x00000090);
            if (!g_used[i]) fill(left, top, left + kCardWidth, top + kCardHeight, 0x101028FF);
        }
        put(0xE7000000, 0);
        put(0xE3000C00, 0x00000000);                                // gDPSetTexturePersp(G_TP_NONE)
        put(0xE3001001, 0x00000000);                                // gDPSetTextureLUT(G_TT_NONE)
        put(0xE3000F00, 0x00000000);                                // gDPSetTextureLOD(G_TL_TILE)
        put(0xE3000D01, 0x00000000);                                // gDPSetTextureDetail(G_TD_CLAMP)
        put(0xE3001201, 0x00002000);                                // gDPSetTextureFilter(G_TF_BILERP)
        put(0xD7000002, 0xFFFFFFFF);                                // gSPTexture(tile 0, on)
        put(0xFCFFFFFF, 0xFFFCF279);                                // gDPSetCombineMode(G_CC_DECALRGBA, G_CC_DECALRGBA)
        constexpr uint32_t kLine = kWidth * 2 / 8, kRows = 6;
        for (int i = 0; i < kSlots; i++) {
            if (!g_used[i]) continue;
            const uint32_t left = (uint32_t)card_x(i, x), top = (uint32_t)(240 - card_top(i, y));
            for (uint32_t row = 0; row < (uint32_t)kHeight; row += kRows) {
                const uint32_t last = row + kRows < (uint32_t)kHeight ? row + kRows : kHeight - 1;
                const uint32_t y0 = top + row / 3, y1 = y0 + kRows / 3;
                put(0xFD100000 | (kWidth - 1), (kPictures & 0x7FFFFF) + (uint32_t)i * kWidth * kHeight * 2);    // gDPSetTextureImage
                put(0xF5100000 | kLine << 9, 0x07080200);           // gDPSetTile(load)
                put(0xE6000000, 0);                                 // gDPLoadSync
                put(0xF4000000 | row << 2, 0x07000000 | (kWidth - 1) << 14 | last << 2);    // gDPLoadTile
                put(0xE7000000, 0);
                put(0xF5100000 | kLine << 9, 0x00080200);           // gDPSetTile(0, clamped)
                put(0xF2000000 | row << 2, (kWidth - 1) << 14 | last << 2);                 // gDPSetTileSize
                put(0xE4000000 | (left + kCardWidth) << 14 | y1 << 2, left << 14 | y0 << 2);    // gSPTextureRectangle
                put(0xE1000000, row << 5);
                put(0xF1000000, 3u << 26 | 3u << 10);
            }
        }
        put(0xE7000000, 0);
        put(0xDF000000, 0);                                         // gSPEndDisplayList
        static_assert((25 + 4 * 27 * 10) * 8 <= kGaugeList);

        // As the game does it around its own pictures (func_selection_0040705C).
        page.exported(kGfxState, 0x50);
        page.exported(kGfxState, 0xC, 0x800000);
        page.exported(kGfxState, 0x10, 0xBE7C0000u);
        page.exported(kGfxMgr, 0xC, list & 0x7FFFFF);
        page.exported(kGfxState, 0x58);
        page.exported(kGfxState, 0x54);
    }

    // The four cards, two by two: x is the left edge of the first, y the top.
    void draw_slots(const Page& page, int x, int y) {
        uint8_t* const rdram = page.rdram;
        const int lang = language(rdram);
        if (!g_ready) open_slots(rdram);
        const bool working = g_state == State::Working;
        draw_cards(page, x, y);
        page.font(1);
        const int height = page.height(), middle = x + kCardWidth + 8;
        uint32_t text = g_text;
        for (int i = 0; i < kSlots; i++) {
            const int centre = card_x(i, x) + kCardWidth / 2, top = card_top(i, y);
            if (!g_used[i]) page.centred(centre, top - (kCardHeight + height) / 2, 1, kNormal, g_word[kwEmpty][lang]);
            put_string(rdram, text, (std::to_string(i + 1) + (g_used[i] ? ". " + g_title[i] : ".")).c_str());
            bar_text_room(centre - kCardWidth / 2 - 5, centre + kCardWidth / 2 + 5);        // the next one's name is beside it
            page.centred(centre, top - kCardHeight - 3 - height, 1, i == g_slot ? kChosen : kNormal, text);
            bar_text_room(0, 0);
            text += kTextSize;
        }
        const int line = card_top(2, y) - kCardHeight - 8 - 2 * height;
        if (working) {
            page.centred(middle, line, 1, kTitle, g_word[g_message][lang]);
        } else if (g_message >= 0) {
            page.centred(middle, line, 1, g_message_good ? kTitle : kHeading, g_word[g_message][lang]);
        } else if (g_used[g_slot]) {
            put_string(rdram, text, g_when[g_slot].c_str());
            page.centred(middle, line, 1, kTitle, text);
        }
    }

    // What has been pressed since the last frame, as menuslct reads it (player 1).
    unsigned pressed_keys(const Page& page) {
        uint8_t* const rdram = page.rdram;
        if (page.exported(kReplay, 0x24) != 0) return 0;
        const auto stick = [&](int axis) {
            recomp_context c = *page.ctx;
            c.f_odd = &c.f0.u32h;
            c.r29 = ADD32(c.r29, -0x50);
            c.r4 = 0;
            c.r5 = axis;
            LOOKUP_FUNC(MEM_W(0x2C, (gpr)MEM_W(0, at(kInput))))(rdram, &c);
            return c.f0.fl;
        };
        const float x = stick(0), y = stick(1);
        const auto held = [&](int mask) { return page.exported(kInput, 0x1C, 0, mask) != 0; };
        unsigned keys = 0;
        if (y > 0.5f || held(0x800)) keys |= kUp;
        if (y < -0.5f || held(0x400)) keys |= kDown;
        if (x < -0.5f || held(0x200)) keys |= kLeft;
        if (x > 0.5f || held(0x100)) keys |= kRight;
        if (held(0x8000) || held(0x1000)) keys |= kAccept;
        if (held(0x4000)) keys |= kReturn;
        const unsigned pressed = keys & ~g_held;
        g_held = keys;
        return pressed;
    }

    void say(Word word, bool good) {
        g_state = State::Choose;
        g_message = word;
        g_message_good = good;
    }

    void start(bool save) {
        g_state = State::Working;
        g_message = save ? kwSaving : kwLoading;
        bar_nx_slot_start(save ? 1 : 0, g_slot);
    }

    // One frame of a page with slots. True when B was pressed; `accept` when A was, on a slot that can be used.
    bool update_slots(const Page& page, bool save, bool& accept) {
        uint8_t* const rdram = page.rdram;
        accept = false;
        if (!g_ready) open_slots(rdram);
        const unsigned pressed = pressed_keys(page);
        if (g_state == State::Working) {
            enum { kBusy = 0, kDoneSaving = 1, kNoRoom = 2, kNotAtThisMoment = 3, kUnusable = 4, kDoneLoading = 5 };    // game_slots.cpp
            switch (bar_nx_slot_result()) {
                case kBusy: return false;
                case kDoneSaving: read_slots(rdram); say(kwSaved, true); break;
                case kNoRoom: say(kwNotSaved, false); break;
                case kNotAtThisMoment: say(kwNotNow, false); break;
                case kUnusable: say(kwCannotLoad, false); break;
                default: say(kwLoading, true); g_message = -1; break;
            }
            return false;
        }
        if (pressed != 0) g_message = -1;
        if (pressed & (kLeft | kRight)) g_slot ^= 1;
        if (pressed & (kUp | kDown)) g_slot ^= 2;
        if (pressed & kReturn) return true;
        if (pressed & kAccept) {
            if (!save && !g_used[g_slot]) say(kwIsEmpty, false);
            else accept = true;
        }
        return false;
    }

    // ---- Pages of rows with values: Controls and Gyro ---------------------------------------------
    struct Value { int word = -1, bar = 0; };       // a Word, or how many of ten

    // The values, right of the longest name. Returns where the next row would be.
    template <typename F> int draw_values(const Page& page, uint32_t node, uint32_t items, int count, bool paused, F value) {
        uint8_t* const rdram = page.rdram;
        const int lang = language(rdram), selected = selected_in(rdram, node);
        const gpr pos = at((uint32_t)MEM_W(kPos, at(node)));
        const auto enabled = [&](int row) { return (int)MEM_H(row * kItemSize + kEnabled, at(items)); };
        page.font(1);
        const int height = page.height() + MEM_W(kSpacing, at(node));
        int column = 0, y = MEM_H(2, pos);
        for (int i = 0; i < count; i++) {
            const Value v = value(i);
            if (enabled(i) != 2 && (v.word >= 0 || v.bar > 0)) column = std::max(column, page.width((uint32_t)MEM_W(i * kItemSize + kText + lang * 4, at(items))));
        }
        const int x = MEM_H(0, pos) + column + 12;
        page.exported(kGfxState, 0x50);
        page.exported(kGfxState, 0xC, 0x800000);
        page.exported(kGfxState, 0x10, 0xBE7C0000u);
        for (int i = 0; i < count; i++) {
            if (enabled(i) == 2) continue;
            const Value v = value(i);
            if (v.word < 0 && v.bar > 0) page.call(paused ? func_pause_004026C4 : func_selection_004116E0, v.bar, 10, x, y - 1);
            y -= height;
        }
        page.exported(kGfxState, 0x54);
        y = MEM_H(2, pos);
        for (int i = 0; i < count; i++) {
            if (enabled(i) == 2) continue;
            const Value v = value(i);
            if (v.word >= 0) page.text(x, y, 1, enabled(i) == 0 ? kGrey : i == selected ? kChosen : kNormal, g_word[v.word][lang]);
            y -= height;
        }
        return y;
    }

    // ---- Gyro ---------------------------------------------------------------------------------------
    using bar::Gyro;
    enum { kGyroRow, kSensitivityRow, kDeadZoneRow, kResponseRow, kDirectionRow, kStickRow, kCentreRow, kRestoreRow, kGyroRows };
    constexpr Word kGyroNames[kGyroRows] = {kwGyro, kwSensitivity, kwDeadZone, kwResponse, kwDirection, kwLeftStick, kwSetCentre, kwRestore};
    constexpr int kNoTilt = 10000;
    int g_player = 0;                       // whose settings Controls and Gyro show
    int g_note = -1, g_note_row = 0;        // a Word instead of the row's help, for a moment
    std::chrono::steady_clock::time_point g_note_since;

    void note(Word word, int row) {
        g_note = word;
        g_note_row = row;
        g_note_since = std::chrono::steady_clock::now();
    }

    Value gyro_value(const Gyro& g, int row) {
        switch (row) {
            case kGyroRow: return {g.on ? kwOn : kwOff};
            case kSensitivityRow: return {-1, g.sensitivity};
            case kDeadZoneRow: return g.dead_zone > 0 ? Value{-1, g.dead_zone} : Value{kwOff};
            case kResponseRow: return {g.precise ? kwPrecise : kwLinear};
            case kDirectionRow: return {g.inverted ? kwInverted : kwNormal};
            case kStickRow: return {g.stick ? kwOn : kwOff};
            default: return {};
        }
    }

    // Left and right on a row, every frame.
    void gyro_step(const Page& page, uint32_t node, int port) {
        const int step = turned(page, node, port);
        if (step == 0) return;
        Gyro g = bar::controls::gyro(g_player);
        switch (selected_in(page.rdram, node)) {
            case kGyroRow: g.on = !g.on; break;
            case kSensitivityRow: g.sensitivity = std::clamp(g.sensitivity + step, 1, Gyro::kLevels); break;
            case kDeadZoneRow: g.dead_zone = std::clamp(g.dead_zone + step, 0, Gyro::kLevels); break;
            case kResponseRow: g.precise = !g.precise; break;
            case kDirectionRow: g.inverted = !g.inverted; break;
            case kStickRow: g.stick = !g.stick; break;
        }
        bar::controls::set_gyro(g_player, g);
    }

    // A on one of the last two rows.
    void gyro_press(int row) {
        Gyro g = bar::controls::gyro(g_player);
        if (row == kCentreRow) {
            const int tilt = bar_nx_tilt(g_player);
            if (tilt == kNoTilt) return note(kwNoSensor, row);
            g.centre = std::clamp((tilt + (tilt < 0 ? -5 : 5)) / 10, -45, 45);
            note(kwCentreSet, row);
        } else if (row == kRestoreRow) {
            const bool on = g.on;
            g = Gyro{};
            g.on = on;
            note(kwRestored, row);
        }
        bar::controls::set_gyro(g_player, g);
    }

    // What the tilt does now: the stick's place from full left to full right, on a scale with its middle marked.
    void draw_gauge(const Page& page, int middle, int y, int steer) {
        uint8_t* const rdram = page.rdram;
        static uint32_t turn = 0;
        const uint32_t list = kCardLists + ++turn % 3 * kCardListSize + kGaugeList;
        gpr to = at(list);
        const auto put = [&](uint32_t a, uint32_t b) {
            MEM_W(0, to) = (int32_t)a;
            MEM_W(4, to) = (int32_t)b;
            to = ADD32(to, 8);
        };
        const auto fill = [&](int left, int bottom, int right, int top, uint32_t colour) {      // y from the bottom of the screen
            put(0xFA000000, colour);
            put(0xF6000000 | (uint32_t)right << 14 | (uint32_t)(240 - bottom) << 2, (uint32_t)left << 14 | (uint32_t)(240 - top) << 2);
        };
        put(0xE7000000, 0);
        put(0xE3000A01, 0x00000000);        // as in draw_cards
        put(0xE2001E01, 0x00000000);
        put(0xE200001C, 0x00504240);
        put(0xFCFFFFFF, 0xFFFDF6FB);
        constexpr int kHalf = 80;
        const int at_x = middle + steer * kHalf / Gyro::kStickMax;
        fill(middle - kHalf - 4, y - 1, middle + kHalf + 4, y + 9, 0x000000C0);
        fill(middle - kHalf - 3, y, middle + kHalf + 3, y + 8, 0x283C78FF);
        if (at_x != middle) fill(std::min(at_x, middle), y + 2, std::max(at_x, middle), y + 6, 0xFF7F1EFF);
        fill(middle, y, middle + 1, y + 8, 0xD2D2D2FF);
        fill(at_x - 2, y - 2, at_x + 3, y + 10, 0xFBCC1EFF);
        put(0xE7000000, 0);
        put(0xDF000000, 0);
        page.exported(kGfxState, 0x50);
        page.exported(kGfxState, 0xC, 0x800000);
        page.exported(kGfxState, 0x10, 0xBE7C0000u);
        page.exported(kGfxMgr, 0xC, list & 0x7FFFFF);
        page.exported(kGfxState, 0x58);
        page.exported(kGfxState, 0x54);
    }

    Word profile_word(int port) { return (Word)(kwStandard + bar::controls::profile(port)); }

    void gyro_draw(const Page& page, uint32_t node, bool paused) {
        uint8_t* const rdram = page.rdram;
        const int lang = language(rdram), row = selected_in(rdram, node);
        const Gyro g = bar::controls::gyro(g_player);
        const gpr pos = at((uint32_t)MEM_W(kPos, at(node)));
        const int tilt = bar_nx_tilt(g_player);
        page.font(1);
        const int height = page.height() + MEM_W(kSpacing, at(node));
        page.centred(160, MEM_H(2, pos) + height + 2, 1, kHeading, g_word[profile_word(g_player)][lang]);
        const int below = draw_values(page, node, kGyroItems, kGyroRows, paused, [&](int i) { return gyro_value(g, i); });
        if (g_note >= 0 && (row != g_note_row || std::chrono::steady_clock::now() - g_note_since > std::chrono::milliseconds(2000))) g_note = -1;
        page.centred(160, below - 2, 1, g_note >= 0 ? kChosen : kTitle, g_word[g_note >= 0 ? g_note : kwHelpGyro + row][lang]);
        if (tilt == kNoTilt) page.centred(160, below - 3 - height, 1, kGrey, g_word[kwNoSensor][lang]);
        else draw_gauge(page, 160, below - 1 - height, g.steer((float)tilt / 10.0f));
    }

    // ---- Making the pages -------------------------------------------------------------------------
    enum Native { knSelAction, knSelDraw, knSelUpdate, knSelEnter, knSelExit, knPauseAction, knPauseDraw, knPauseSlots, knPauseUpdate,
                  knPausePage, knPauseOptions, knSelLanguage, knSelLanguageRow,
                  knPauseSaving, knPausePaks, knPausePaksDraw, kNatives,
                  knOpenGyro = kNatives, knOpenUpdate, kAllNatives };         // called by its address, and in no table
    // Which entry of its table each has, and what the game had there.
    struct Place { bool paused; int index, original; };
    constexpr Place kPlace[kNatives] = {{false, 3, 0x2F80}, {false, 7, 0x319C}, {false, 10, 0x3284}, {false, 13, 0x38E0}, {false, 14, 0x3AC8},
                                        {true, 10, 0x21BC}, {true, 18, 0x23A4}, {true, 21, 0x2470}, {true, kStandard, 0x544},
                                        {true, kDrawPage, 0xEEC}, {true, kDrawOptions, 0x197C},
                                        {false, 15, 0x3B40}, {false, 16, 0x390C},
                                        {true, 30, 0x2914}, {true, 40, 0x41A0}, {true, 41, 0x423C}};

    // What the game had there.
    void original(uint8_t* rdram, recomp_context* ctx, Native which) {
        const Place& place = kPlace[which];
        LOOKUP_FUNC((int32_t)(place.paused ? pau(place.original) : sel(place.original)))(rdram, ctx);
    }

    void put_item(uint8_t* rdram, uint32_t items, int row, int kind, int action, const uint32_t text[3]) {
        const gpr item = at(items + (uint32_t)row * kItemSize);
        MEM_H(kKind, item) = (int16_t)kind;
        MEM_H(kEnabled, item) = 1;
        MEM_H(kAction, item) = (int16_t)action;
        MEM_H(6, item) = 2;
        for (int l = 0; l < 3; l++) MEM_W(kText + l * 4, item) = (int32_t)text[l];
    }

    void copy_item(uint8_t* rdram, uint32_t to, int to_row, uint32_t from, int from_row) {
        for (int i = 0; i < kItemSize; i += 4) MEM_W(to_row * kItemSize + i, at(to)) = MEM_W(from_row * kItemSize + i, at(from));
    }

    struct PageSpec { uint32_t node, items, previous; int count, alignment, x, y, update, draw, enter, exit; };
    void put_page(uint8_t* rdram, const PageSpec& p) {
        const gpr node = at(p.node), list = at(p.node + kNodeSize), pos = at(p.node + kNodeSize + kListSize);
        MEM_H(0, node) = 1;
        MEM_H(2, node) = 0;
        MEM_W(kPrevious, node) = (int32_t)p.previous;
        MEM_W(kList, node) = (int32_t)list;
        MEM_W(kPos, node) = (int32_t)pos;
        MEM_H(kUpdate, node) = (int16_t)p.update;
        MEM_H(kDraw, node) = (int16_t)p.draw;
        MEM_H(kEnter, node) = (int16_t)p.enter;
        MEM_H(kExit, node) = (int16_t)p.exit;
        MEM_W(kFontId, node) = 1;
        MEM_W(kSpacing, node) = 4;
        MEM_W(kShown, node) = 1;
        MEM_H(kCount, list) = (int16_t)p.count;
        MEM_H(kAlignment, list) = (int16_t)p.alignment;
        MEM_H(kSelected, list) = 0;
        MEM_H(6, list) = 0;
        MEM_W(kItems, list) = (int32_t)p.items;
        MEM_H(0, pos) = (int16_t)p.x;
        MEM_H(2, pos) = (int16_t)p.y;
    }

    void put_native(uint8_t* rdram, bool paused);

    bool as_expected(uint8_t* rdram, uint32_t list, int count, uint32_t items, const char* name) {
        if (MEM_H(kCount, at(list)) == count && (uint32_t)MEM_W(kItems, at(list)) == items) return true;
        std::fprintf(stderr, "[bar] menus: the %s list is not where it should be; it stays as it is\n", name);
        return false;
    }

    // Whether a module is in memory: its address stays when it has left, so by the list of its Options. The items are its own,
    // this version's, or those of version 1.0 (`before`).
    bool in_memory(uint8_t* rdram, int section, int list, int items, int count, uint32_t now, uint32_t before) {
        const uint32_t base = (uint32_t)section_addresses[section];
        if (base - 0x80000000u >= 0x700000u) return false;
        const uint32_t there = (uint32_t)MEM_W(kItems, at(base + (uint32_t)list));
        const int rows = MEM_H(kCount, at(base + (uint32_t)list));
        return rows >= count && rows <= count + 2 && (there == base + (uint32_t)items || there == now || there == before);
    }
    bool menu_in_memory(uint8_t* rdram) { return in_memory(rdram, kSelection, kOptionsList, kOptionsItems, 10, kMenuItems, kMemory); }
    bool pause_in_memory(uint8_t* rdram) {
        return in_memory(rdram, kPause, kPauseOptionsList, kPauseOptionsItems, 7, kPauseOptionsRows, kMemory + 0x200);
    }

    void set_list(uint8_t* rdram, uint32_t list, int count, uint32_t items) {
        MEM_H(kCount, at(list)) = (int16_t)count;
        MEM_W(kItems, at(list)) = (int32_t)items;
    }

    void put_more_items(uint8_t* rdram, int action) {
        for (int i = 0; i < 10; i++) put_item(rdram, kMoreItems, i, 1, action, g_word[i < kMoreRows ? kMoreNames[i] : kwResolution]);
    }

    void put_gyro_items(uint8_t* rdram, int action) {
        for (int i = 0; i < kGyroRows; i++) put_item(rdram, kGyroItems, i, i < kCentreRow ? 1 : 0, action, g_word[kGyroNames[i]]);
    }

    // Options in the menus: Video, Graphics, Audio, Setup. The game has Speech, Effects, Music, Sound, Display, Map, Speed, Language,
    // Controller and Cheats, in this order, and its functions know them by these numbers.
    enum { kMoreRow, kMenuDisplayRow, kMenuMapRow, kMenuSpeedRow, kMenuSpeechRow, kMenuSoundRow = kMenuSpeechRow + 3, kMenuLanguageRow, kMenuControllerRow,
           kMenuCheatsRow, kMenuRows };
    constexpr int kGameRow[kMenuRows] = {-1, 4, 5, 6, 0, 1, 2, 3, 7, 8, 9};
    constexpr int kMainRow = 5;         // after One Player, Two Player, Beetle Battle, Options and Records

    // Also into a save state that has been put back: an older version's pages have fewer rows.
    void put_menu_pages(uint8_t* rdram) {
        const int action = kPlace[knSelAction].index, update = kPlace[knSelUpdate].index, draw = kPlace[knSelDraw].index,
                  enter = kPlace[knSelEnter].index, exit = kPlace[knSelExit].index;
        put_more_items(rdram, action);
        put_gyro_items(rdram, action);
        put_page(rdram, {kMenuMore, kMoreItems, sel(kOptionsNode), kMoreRows, 1, 50, 168, kPlainUpdate, draw, enter, exit});
        MEM_W(kSpacing, at(kMenuMore)) = 2;     // nine rows, and the two lines about the shaders below them
        put_page(rdram, {kMenuLoad, kMoreItems, sel(kMainNode), 0, 1, 0, 0, update, draw, enter, exit});
        put_page(rdram, {kMenuGyro, kGyroItems, sel(kControllerNode), kGyroRows, 1, 70, 170, update, draw, enter, exit});
        MEM_W(kSpacing, at(kMenuGyro)) = 3;     // the slide is not as high as the pause's box
        for (int i = 0; i < 3; i++) put_item(rdram, kUpdateItems, i, 0, action, g_word[kwUpdateNow + i]);
        put_page(rdram, {kMenuUpdate, kUpdateItems, sel(kMainNode), 3, 0, 160, 100, update, draw, enter, exit});
    }

    // The rows of Options, from the module's own. `cheats`: whether that row is shown.
    void put_option_rows(uint8_t* rdram, int cheats) {
        for (int row = 0; row < kMenuRows; row++) {
            if (kGameRow[row] >= 0) copy_item(rdram, kMenuItems, row, sel(kOptionsItems), kGameRow[row]);
        }
        put_item(rdram, kMenuItems, kMoreRow, 0, kPlace[knSelAction].index, g_word[kwMoreOptions]);
        MEM_H(kMenuLanguageRow * kItemSize + kAction, at(kMenuItems)) = (int16_t)kPlace[knSelLanguageRow].index;
        MEM_H(kMenuCheatsRow * kItemSize + kEnabled, at(kMenuItems)) = (int16_t)cheats;
        set_list(rdram, sel(kOptionsList), kMenuRows, kMenuItems);
        MEM_W(0, at(sel(kHeadingRows))) = kMenuSpeechRow;       // Audio, Graphics and Setup go with their rows
        MEM_W(4, at(sel(kHeadingRows))) = kMenuDisplayRow;
        MEM_W(8, at(sel(kHeadingRows))) = kMenuLanguageRow;
    }

    void install_menu(uint8_t* rdram) {
        put_words(rdram);
        if (as_expected(rdram, sel(kOptionsList), 10, sel(kOptionsItems), "options")) {
            put_option_rows(rdram, MEM_H(kGameRow[kMenuCheatsRow] * kItemSize + kEnabled, at(sel(kOptionsItems))));
        }
        if (as_expected(rdram, sel(kMainList), 5, sel(kMainItems), "main menu")) {
            for (int row = 0; row < 5; row++) copy_item(rdram, kMainMenuItems, row, sel(kMainItems), row);
            put_item(rdram, kMainMenuItems, kMainRow, 0, kPlace[knSelAction].index, g_word[kwLoadState]);
            MEM_H(6, at(kMainMenuItems + kMainRow * kItemSize)) = 0;
            set_list(rdram, sel(kMainList), 6, kMainMenuItems);
            MEM_W(kSpacing, at(sel(kMainNode))) = 3;    // closer together, and higher
            MEM_H(2, at(sel(kMainPos))) = 152;
        }
        if (as_expected(rdram, sel(kLanguageList), 3, sel(kLanguageItems), "language")) {
            for (int row = 0; row < 5; row++) {
                copy_item(rdram, kFiveLanguages, row, sel(kLanguageItems), std::min(row, 2));
                MEM_H(row * kItemSize + kAction, at(kFiveLanguages)) = (int16_t)kPlace[knSelLanguage].index;
                if (row < 3) continue;
                for (int l = 0; l < 3; l++) MEM_W(row * kItemSize + kText + l * 4, at(kFiveLanguages)) = (int32_t)g_word[row == 3 ? kwPortuguese : kwSpanish][l];
            }
            set_list(rdram, sel(kLanguageList), 5, kFiveLanguages);
        }
        put_menu_pages(rdram);
        put_native(rdram, false);
        MEM_W(0, at(kMark)) = (int32_t)kMarkValue;
    }

    // A pause menu's rows: Continue and Restart, the two new ones, the rest; in a Beetle Battle also Options.
    void add_state_rows(uint8_t* rdram, uint32_t to, uint32_t from, int count, bool options) {
        const int action = kPlace[knPauseAction].index;
        int row = 0;
        for (int i = 0; i < count; i++) {
            if (i == count - 1 && options) put_item(rdram, to, row++, 0, action, g_word[kwOptions]);
            copy_item(rdram, to, row++, from, i);
            if (i == 1) {
                put_item(rdram, to, row++, 0, action, g_word[kwLoadState]);
                put_item(rdram, to, row++, 0, action, g_word[kwSaveState]);
            }
        }
    }
    enum { kLoadRow = 2, kSaveRow = 3, kTrackRow = 4, kBattleOptionsRow = 5 };
    // Options in the pause: Video, Graphics, Audio, Rumble. The game's are Speech, Effects, Music, Sound, Display, Map, Speed.
    enum { kPauseMoreRow, kDisplayRow, kMapRow, kSpeedRow, kSpeechRow, kSoundRow = kSpeechRow + 3, kRumbleRow, kPauseRows };

    // Controls in the pause.
    enum { kPlayerRow, kProfileRow, kStrengthRow, kGyroOnRow, kGyroPageRow, kControlsRows };
    constexpr Word kControlsNames[kControlsRows] = {kwPlayer, kwProfile, kwRumble, kwGyro, kwGyroSettings};

    void put_pause_pages(uint8_t* rdram, bool battle) {
        const int action = kPlace[knPauseAction].index, draw = kPlace[knPauseDraw].index;
        const uint32_t root = battle ? pau(kBattleNode) : pau(kRaceNode), options = pau(kPauseOptionsNode);
        put_more_items(rdram, action);
        put_gyro_items(rdram, action);
        for (int i = 0; i < kControlsRows; i++) put_item(rdram, kControlsItems, i, i == kGyroPageRow ? 0 : 1, action, g_word[kControlsNames[i]]);
        for (int port = 0; port < 4; port++) put_item(rdram, kRumbleRows, port, 1, action, g_word[kwController1 + port]);
        const uint32_t sure = (uint32_t)MEM_W(kItems, at(list_of(rdram, pau(kSureNode))));
        for (int i = 0; i < 2; i++) {       // Yes and No
            copy_item(rdram, kSureRows, i, sure, i);
            MEM_H(i * kItemSize + kAction, at(kSureRows)) = (int16_t)action;
        }
        put_page(rdram, {kPauseMore, kMoreItems, options, kMoreRows, 1, 46, 154, kStandard, draw, kNothing, kNothing});
        MEM_W(kSpacing, at(kPauseMore)) = 2;
        put_page(rdram, {kPauseControls, kControlsItems, options, kControlsRows, 1, 70, 150, kStandard, draw, kNothing, kNothing});
        put_page(rdram, {kPauseGyro, kGyroItems, kPauseControls, kGyroRows, 1, 70, 154, kStandard, draw, kNothing, kNothing});
        put_page(rdram, {kPauseRumble, kRumbleRows, options, 4, 1, 80, 140, kStandard, draw, kNothing, kNothing});
        put_page(rdram, {kPauseLoad, kMoreItems, root, 0, 1, 0, 0, kPlace[knPauseSlots].index, draw, kNothing, kNothing});
        put_page(rdram, {kPauseSave, kMoreItems, root, 0, 1, 0, 0, kPlace[knPauseSlots].index, draw, kNothing, kNothing});
        put_page(rdram, {kPauseSure, kSureRows, kPauseSave, 2, 0, 160, 100, kStandard, draw, kNothing, kNothing});
    }

    void install_pause(uint8_t* rdram) {
        put_words(rdram);
        const int action = kPlace[knPauseAction].index;
        const bool battle = MEM_W(0xA4, at(kSettings)) == 6;
        if (as_expected(rdram, pau(kRaceList), 5, pau(kRaceItems), "race's pause")) {
            add_state_rows(rdram, kRaceRows, pau(kRaceItems), 5, false);
            set_list(rdram, pau(kRaceList), 7, kRaceRows);
            MEM_H(2, at(pau(kRacePos))) = 146;
        }
        if (as_expected(rdram, pau(kBattleList), 4, pau(kBattleItems), "battle's pause")) {
            add_state_rows(rdram, kBattleRows, pau(kBattleItems), 4, true);
            set_list(rdram, pau(kBattleList), 7, kBattleRows);
            MEM_H(2, at(pau(kBattlePos))) = 146;
        }
        if (as_expected(rdram, pau(kPauseOptionsList), 7, pau(kPauseOptionsItems), "pause options")) {
            for (int row = 0; row < 7; row++) copy_item(rdram, kPauseOptionsRows, row < 4 ? kSpeechRow + row : kDisplayRow + row - 4, pau(kPauseOptionsItems), row);
            put_item(rdram, kPauseOptionsRows, kPauseMoreRow, 0, action, g_word[kwMoreOptions]);
            put_item(rdram, kPauseOptionsRows, kRumbleRow, 1, action, g_word[kwIntensity]);
            // Display, Map and Speed are the race's instruments.
            for (int row = kDisplayRow; battle && row <= kSpeedRow; row++) MEM_H(row * kItemSize + kEnabled, at(kPauseOptionsRows)) = 2;
            set_list(rdram, pau(kPauseOptionsList), kPauseRows, kPauseOptionsRows);
            MEM_H(2, at(pau(kPauseOptionsPos))) = battle ? 140 : 160;
            if (battle) MEM_W(kPrevious, at(pau(kPauseOptionsNode))) = (int32_t)pau(kBattleNode);
        }
        put_pause_pages(rdram, battle);
        put_native(rdram, true);
        MEM_W(0, at(kMark)) = (int32_t)kMarkValue;
    }

    // ---- The menus --------------------------------------------------------------------------------
    void go_to(const Game& game, uint32_t node) {
        uint8_t* const rdram = game.rdram;
        MEM_W(0, at(sel(kSelFade))) = 0;
        game.call(func_selection_00402E34);
        game.call(func_selection_00402E98, node);
    }

    void sel_action(uint8_t* rdram, recomp_context* ctx) {
        const uint32_t node = current(rdram, false);
        const Page page = menu_page(rdram, ctx);
        if (node == sel(kMainNode) && selected_in(rdram, node) == kMainRow) {
            go_to(page, kMenuLoad);
        } else if (node == sel(kOptionsNode) && selected_in(rdram, node) == kMoreRow) {
            go_to(page, kMenuMore);
        } else if (node == kMenuMore) {
            more_step(page, node);
        } else {
            original(rdram, ctx, knSelAction);
        }
    }

    // ---- The language: 3 is Portuguese, 4 Spanish ------------------------------------------------------------
    int chosen_language(uint8_t* rdram) { return bar::portuguese::chosen(rdram) ? 2 + bar_nx_option(kTranslation) : language(rdram); }

    // English counts in miles, the others in kilometres (gOptionsSpeed, as func_selection_00403E78 sets it).
    void after_language(uint8_t* rdram, int now) {
        bar_nx_set_option(kTranslation, now >= 3 ? now - 2 : 0);
        bar_nx_set_option(kGameLanguage, now >= 3 ? 0 : now);
        MEM_B(0x179, at(kSettings)) = now == 0 ? 1 : 0;
    }

    // The language page: A on one of the five.
    void sel_language(uint8_t* rdram, recomp_context* ctx) {
        const gpr list = at(sel(kLanguageList));
        const int before = chosen_language(rdram), now = MEM_H(kSelected, list);
        if ((uint32_t)MEM_W(kItems, list) != kFiveLanguages) return original(rdram, ctx, knSelLanguage);
        if (now >= 3) MEM_H(kSelected, list) = 0;       // the game's function takes the number that is selected
        Game{rdram, ctx}.call(func_selection_0041ABFC);
        MEM_H(kSelected, list) = (int16_t)now;
        if (now != before) after_language(rdram, now);
    }

    // Language in Options, left and right: func_selection_00403E78 for five. It changes the titles' pictures, of which each
    // of the game's languages has its own.
    void sel_language_row(uint8_t* rdram, recomp_context* ctx) {
        if (current(rdram, false) != sel(kOptionsNode)) return original(rdram, ctx, knSelLanguageRow);
        constexpr int kTitles[3][13] = {{0x31, 0x4A, 0x6, 0x3C, 0x14, 0x4B, 0x1C, 0x41, 0x3F, 0x44, 0x15, 0x18, 0x56F},
                                        {0x57C, 0x5A1, 0x58D, 0x599, 0x58F, 0x5A3, 0x595, 0x59F, 0x591, 0x593, 0x597, 0x59D, 0x44},
                                        {0x57B, 0x5A0, 0x58C, 0x598, 0x58E, 0x5A2, 0x594, 0x59E, 0x590, 0x592, 0x596, 0x59C, 0x44}};
        const Game game{rdram, ctx};
        const int before = chosen_language(rdram), old = language(rdram);
        MEM_W(0, at(kStep)) = before;
        game.call(func_selection_00401964, kStep, 0, 4);
        const int now = MEM_W(0, at(kStep)), fresh = now >= 3 ? 0 : now;
        if (now == before) return;
        if (fresh != old) {
            game.exported(kGfxMgr, 0x74);
            for (const int id : kTitles[old]) game.call(uvUnloadFile, kUVTX, id);
            MEM_W(0, at(kLanguage)) = fresh;
            game.exported(kGfxMgr, 0x74);
            for (const int id : kTitles[fresh]) game.call(uvLoadFile, kUVTX, id);
        }
        after_language(rdram, now);
    }

    // The five pictures that the titles of our pages are made of. The game loads those of its own language only.
    constexpr int kTitleMainMenu = 0x31, kTitleTrackSelect = 0x4A, kTitleRecords = 0x41, kTitleRaceType = 0x3F, kTitleOptions = 0x3D,
                  kTitleController = 0x18;
    constexpr int kTitlePictures[] = {kTitleMainMenu, kTitleTrackSelect, kTitleRecords, kTitleRaceType, kTitleOptions, kTitleController};

    // Both have the picture behind Options, which its functions load and free.
    void sel_enter(uint8_t* rdram, recomp_context* ctx) {
        const uint32_t node = current(rdram, false);
        if (node != kMenuMore && node != kMenuLoad && node != kMenuGyro && node != kMenuUpdate) return original(rdram, ctx, knSelEnter);
        const Game game{rdram, ctx};
        for (const int id : kTitlePictures) game.call(uvLoadFile, kUVTX, id);
        g_ready = false;
        game.call(func_selection_004078D4);
        if (node == kMenuLoad) open_slots(rdram);
    }
    void sel_exit(uint8_t* rdram, recomp_context* ctx) {
        const uint32_t node = current(rdram, false);
        if (node != kMenuMore && node != kMenuLoad && node != kMenuGyro && node != kMenuUpdate) return original(rdram, ctx, knSelExit);
        const Game game{rdram, ctx};
        for (const int id : kTitlePictures) game.call(uvUnloadFile, kUVTX, id);
        g_ready = false;
        game.call(func_selection_00408304);
    }

    void draw_update(const Page& page);

    void sel_draw(uint8_t* rdram, recomp_context* ctx) {
        const uint32_t node = current(rdram, false);
        if (node != kMenuMore && node != kMenuLoad && node != kMenuGyro && node != kMenuUpdate) return original(rdram, ctx, knSelDraw);
        const Page page = menu_page(rdram, ctx);
        page.exported(kGfxState, 0x50);
        page.exported(kGfxState, 0xC, 0x800000);
        page.exported(kGfxState, 0x10, 0xBE7C0000u);
        page.exported(0x80025C14, 0x10, (int32_t)MEM_H(0, at(sel(kBackground))));       // uvsprt: draws one
        page.exported(kGfxState, 0x54);
        if (node == kMenuMore) more_draw(page, node, 160, false);
        else if (node == kMenuGyro) gyro_draw(page, node, false);
        else if (node == kMenuUpdate) draw_update(page);
        else draw_slots(page, 56, 193);
        page.exported(kFont, 0x28);
    }

    // ---- A newer version ----------------------------------------------------------------------------
    enum UpdateState { kNoUpdate, kUpdateThere, kUpdateLoading, kUpdatePlacing, kUpdatePlaced, kUpdateFailed, kUpdateNoRoom };     // updater_switch.cpp
    enum UpdateAnswer { kYes = 0, kStop = 1, kNotNow = 2, kNever = 3, kSaid = 4 };
    int g_update_shown = -1;                // the state that the page's rows are for

    // The rows go with the state: a question, a download that can be stopped, or nothing to choose.
    void set_update_rows(uint8_t* rdram, int state) {
        if (state == g_update_shown) return;
        g_update_shown = state;
        const bool failed = state == kUpdateFailed || state == kUpdateNoRoom;
        const int rows = state == kUpdateThere ? 3 : failed ? 2 : state == kUpdateLoading ? 1 : 0;
        const Word words[3] = {state == kUpdateThere ? kwUpdateNow : failed ? kwTryAgain : kwCancel, kwNotThisTime, kwNeverThis};
        for (int i = 0; i < 3; i++) put_item(rdram, kUpdateItems, i, 0, kPlace[knSelAction].index, g_word[words[i]]);
        const gpr list = at(list_of(rdram, kMenuUpdate));
        MEM_H(kCount, list) = (int16_t)rows;
        MEM_H(kSelected, list) = 0;
        MEM_H(2, at((uint32_t)MEM_W(kPos, at(kMenuUpdate)))) = (int16_t)(state == kUpdateThere ? 96 : failed ? 104 : 88);
    }

    void draw_update(const Page& page) {
        uint8_t* const rdram = page.rdram;
        const int lang = language(rdram), state = bar_nx_update_state();
        set_update_rows(rdram, state);
        char version[24] = "";
        bar_nx_update_version(version, sizeof(version));
        page.box(48, 178, 272, 48, {0, 0, 0}, 0x90);
        const auto line = [&](int y, Colour c, Word word) { page.centred(160, y, 1, c, g_word[word][lang]); };
        if (state == kUpdateThere) {
            line(158, kHeading, kwUpdateThere);
            put_string(rdram, g_text, version);
            page.centred(160, 142, 1, kChosen, g_text);
            line(126, kNormal, kwUpdateRestart1);
            line(114, kNormal, kwUpdateRestart2);
        } else if (state == kUpdateLoading) {
            const int percent = bar_nx_update_percent();
            line(150, kHeading, kwDownloading);
            page.font(1);
            put_string(rdram, g_text, (std::to_string(percent * bar_nx_update_megabytes() / 100) + " / " + std::to_string(bar_nx_update_megabytes()) + " MB").c_str());
            page.exported(kGfxState, 0x50);
            page.exported(kGfxState, 0xC, 0x800000);
            page.exported(kGfxState, 0x10, 0xBE7C0000u);
            page.call(func_selection_004116E0, (percent + 5) / 10, 10, 134, 128);
            page.exported(kGfxState, 0x54);
            page.centred(160, 108, 1, kChosen, g_text);
        } else if (state == kUpdateFailed || state == kUpdateNoRoom) {
            line(150, kHeading, state == kUpdateNoRoom ? kwUpdateNoRoom : kwUpdateFailed);
            line(132, kNormal, kwUpdateSame);
        } else {
            line(130, kHeading, state == kUpdatePlacing ? kwInstalling : kwRestarting);
            if (state == kUpdatePlaced) bar_nx_update_answer(kSaid);
        }
    }

    void menu_back(uint8_t* rdram);

    // A and B, for any state of it.
    void update_update(const Page& page) {
        uint8_t* const rdram = page.rdram;
        const int state = bar_nx_update_state();
        set_update_rows(rdram, state);
        const uint32_t latch = sel(kSelLatch), list = list_of(rdram, kMenuUpdate);
        if (state == kNoUpdate) return menu_back(rdram);        // answered, stopped, or a save state from this page
        if (state == kUpdatePlacing || state == kUpdatePlaced) return;
        page.exported(page.menus, 0x4, latch, 0, list);
        enum { kB = 7, kA = 8 };
        const int key = page.exported(page.menus, 0x8, 0, list), row = MEM_H(kSelected, at(list));
        const auto once = [&](int button, int byte) {
            const bool down = key == button, before = MEM_BU(byte, at(latch)) != 0;
            MEM_B(byte, at(latch)) = down ? 1 : 0;
            return down && !before;
        };
        const bool back = once(kB, 1), accept = once(kA, 0);
        if (!back && !accept) return;
        if (state == kUpdateLoading) bar_nx_update_answer(kStop);
        else bar_nx_update_answer(back || row == 1 ? kNotNow : row == 2 ? kNever : kYes);
    }

    void open_update(uint8_t* rdram, recomp_context* ctx) {
        g_update_shown = -1;
        go_to(Game{rdram, ctx}, kMenuUpdate);
    }

    void menu_back(uint8_t* rdram) {        // as func_selection_00401FB0 does it
        MEM_W(0, at(sel(kSelNext))) = MEM_W(kBack * 4, at(sel(kSelTable)));
        MEM_W(0, at(sel(kSelGo))) = 1;
        MEM_W(0, at(sel(kSelFade))) = 1;
    }

    // func_selection_00401FB0 for the controller of the player whose page it is, as the controller screen has it.
    void gyro_update(const Page& page) {
        uint8_t* const rdram = page.rdram;
        const uint32_t latch = sel(kSelLatch) + (uint32_t)g_player * 8, list = list_of(rdram, kMenuGyro);
        MEM_H(0, at(sel(kCurrentPort))) = (int16_t)g_player;
        page.exported(page.menus, 0x4, latch, g_player, list);
        if (selected_in(rdram, kMenuGyro) < kCentreRow) gyro_step(page, kMenuGyro, g_player);
        enum { kB = 7, kA = 8 };
        const int key = page.exported(page.menus, 0x8, g_player, list);
        const auto once = [&](int button, int byte) {
            const bool down = key == button, before = MEM_BU(byte, at(latch)) != 0;
            MEM_B(byte, at(latch)) = down ? 1 : 0;
            return down && !before;
        };
        const bool back = once(kB, 1), accept = once(kA, 0);
        if (back) menu_back(rdram);
        else if (accept && selected_in(rdram, kMenuGyro) >= kCentreRow) gyro_press(selected_in(rdram, kMenuGyro));
    }

    // The controller screen has been left for it.
    void open_gyro(uint8_t* rdram, recomp_context* ctx) {
        MEM_H(kSelected, at(list_of(rdram, kMenuGyro))) = 0;
        g_note = -1;
        go_to(Game{rdram, ctx}, kMenuGyro);
    }

    void sel_update(uint8_t* rdram, recomp_context* ctx) {
        const uint32_t node = current(rdram, false);
        const Page page = menu_page(rdram, ctx);
        if (node == kMenuGyro) return gyro_update(page);
        if (node == kMenuUpdate) return update_update(page);
        if (node != kMenuLoad) return original(rdram, ctx, knSelUpdate);
        bool accept = false;
        if (update_slots(page, false, accept)) {
            menu_back(rdram);
        } else if (accept) {
            start(false);
        }
    }

    // ---- The pause --------------------------------------------------------------------------------
    // func_pause_00400E48 sets the race's rows by their old numbers: what it says of New Track is on Load State now.
    void set_rows(uint8_t* rdram) {
        if ((uint32_t)MEM_W(kItems, at(pau(kRaceList))) == kRaceRows) {
            const bool championship = MEM_W(0x6F74, at(kSettings)) == 2;
            MEM_H(kLoadRow * kItemSize + kEnabled, at(kRaceRows)) = 1;
            MEM_H(kTrackRow * kItemSize + kEnabled, at(kRaceRows)) = championship ? 2 : 1;
        }
    }

    int controllers(int ports[4]) {
        const unsigned there = bar_nx_controllers();
        int count = 0;
        for (int port = 0; port < 4; port++) {
            if (there & (1u << port)) ports[count++] = port;
        }
        if (count == 0) ports[count++] = 0;
        return count;
    }

    // Controls: players 1 and 2, and only who has a controller. The N64 controller has no gyro.
    void set_controls_rows(uint8_t* rdram) {
        const unsigned there = bar_nx_controllers() & 3;
        if (there != 0 && (g_player > 1 || (there & (1u << g_player)) == 0)) g_player = (there & 1) ? 0 : 1;
        if (g_player > 1) g_player = 0;
        const auto enable = [rdram](int row, int enabled) { MEM_H(row * kItemSize + kEnabled, at(kControlsItems)) = (int16_t)enabled; };
        const bool n64 = bar::controls::n64_pad(g_player);
        enable(kPlayerRow, there == 3 ? 1 : 2);
        enable(kGyroOnRow, n64 ? 2 : 1);
        enable(kGyroPageRow, n64 ? 2 : bar::controls::gyro(g_player).on ? 1 : 0);
        const gpr list = at(list_of(rdram, kPauseControls));
        if (MEM_H(MEM_H(kSelected, list) * kItemSize + kEnabled, at(kControlsItems)) != 1) MEM_H(kSelected, list) = kProfileRow;
    }

    // One row for each controller; with one, its strength is on the Options page itself.
    void set_rumble_rows(uint8_t* rdram) {
        int ports[4];
        const int count = controllers(ports), lang_words = count > 1 ? kwSelectController : kwIntensity;
        const gpr row = at(kPauseOptionsRows + kRumbleRow * kItemSize), list = at(kPauseRumble + kNodeSize);
        if (MEM_W(0xA4, at(kSettings)) != 6) {      // a race: Controls
            MEM_H(kKind, row) = 0;
            for (int l = 0; l < 3; l++) MEM_W(kText + l * 4, row) = (int32_t)g_word[kwMoreOptions][l];
            return;
        }
        MEM_H(kKind, row) = count > 1 ? 0 : 1;
        for (int l = 0; l < 3; l++) MEM_W(kText + l * 4, row) = (int32_t)g_word[lang_words][l];
        MEM_H(kCount, list) = (int16_t)count;
        if (MEM_H(kSelected, list) >= count) MEM_H(kSelected, list) = 0;
        for (int i = 0; i < count; i++) {
            for (int l = 0; l < 3; l++) MEM_W(i * kItemSize + kText + l * 4, at(kRumbleRows)) = (int32_t)g_word[kwController1 + ports[i]][l];
        }
    }

    void rumble_step(const Page& page, uint32_t node, int port) {
        const int step = turned(page, node);
        if (step == 0) return;
        const int before = bar_nx_rumble(port), now = (before / 10 + step) * 10;
        if (now >= 0 && now <= 100 && now != before) bar_nx_set_rumble(port, now);
    }

    void controls_step(const Page& page, uint32_t node) {
        const int row = selected_in(page.rdram, node);
        if (row == kStrengthRow) return rumble_step(page, node, g_player);
        const int step = turned(page, node);
        if (step == 0) return;
        if (row == kPlayerRow) {
            g_player ^= 1;
        } else if (row == kProfileRow) {
            bar::controls::step_profile(page.rdram, g_player, step);
        } else if (row == kGyroOnRow) {
            Gyro g = bar::controls::gyro(g_player);
            g.on = !g.on;
            bar::controls::set_gyro(g_player, g);
        }
        set_controls_rows(page.rdram);
    }

    void open_page(uint8_t* rdram, uint32_t node) {
        MEM_W(0, at(pau(kPauseNode))) = (int32_t)node;
        MEM_H(kSelected, at(list_of(rdram, node))) = 0;
    }

    // In a Beetle Battle the volume bars' two pictures are not loaded.
    void battle_bars(const Game& game, bool load) {
        for (const int id : {0x11, 0x12}) game.call(load ? uvLoadFile : uvUnloadFile, kUVTX, id);
    }
    bool g_battle_bars = false;

    // ---- After a race of a championship ------------------------------------------------------------
    // The game asks about the Controller Pak (the page kSavingNode, func_pause_00402914) and goes on once kSavingStep is
    // kAnsweredStep. Then comes the question about a save state; kAsked, in the N64's memory, says where that is.
    enum { kNotAsked, kAsking, kDone };

    void ask_for_state(uint8_t* rdram) {
        const uint32_t sure = (uint32_t)MEM_W(kItems, at(list_of(rdram, pau(kSureNode))));
        for (int i = 0; i < 2; i++) {       // Yes and No
            copy_item(rdram, kAskRows, i, sure, i);
            MEM_H(i * kItemSize + kAction, at(kAskRows)) = (int16_t)kPlace[knPauseAction].index;
        }
        const int draw = kPlace[knPauseDraw].index;
        put_page(rdram, {kPauseAsk, kAskRows, 0, 2, 0, 160, 100, kStandard, draw, kNothing, kNothing});
        put_page(rdram, {kPauseAfter, kMoreItems, kPauseAsk, 0, 1, 0, 0, kPlace[knPauseSlots].index, draw, kNothing, kNothing});
        MEM_W(0, at(kAsked)) = kAsking;
        open_page(rdram, kPauseAsk);
        MEM_B(0, at(pau(kPauseLatch))) = 1;         // the button that answered the game is not for this page
        MEM_B(1, at(pau(kPauseLatch))) = 1;
    }

    // Nothing to ask about Rumble Paks: on to what comes after that page, as its Press Start does.
    void leave_paks(const Game& game) {
        uint8_t* const rdram = game.rdram;
        if (current(rdram, true) == pau(kPaksNode)) game.call(func_pause_00404160);
    }

    void pause_saving(uint8_t* rdram, recomp_context* ctx) {
        bar_nx_hold_picture();
        const bool answered = MEM_H(kSavingStep, at(kSettings)) == kAnsweredStep;
        if (answered && MEM_W(kRaceType, at(kSettings)) == kChampionship && MEM_W(0, at(kAsked)) != kDone) return ask_for_state(rdram);
        MEM_W(0, at(kAsked)) = kNotAsked;
        original(rdram, ctx, knPauseSaving);
        leave_paks({rdram, ctx});
    }

    void state_answered(uint8_t* rdram, recomp_context* ctx) {
        g_ready = false;
        g_message = -1;
        MEM_W(0, at(kAsked)) = kDone;
        MEM_W(0, at(pau(kPauseNode))) = (int32_t)pau(kSavingNode);
        pause_saving(rdram, ctx);
    }

    void pause_paks(uint8_t* rdram, recomp_context* ctx) { leave_paks({rdram, ctx}); }
    void pause_paks_draw(uint8_t*, recomp_context*) {}

    void pause_action(uint8_t* rdram, recomp_context* ctx) {
        const uint32_t node = current(rdram, true);
        const Page page = pause_page(rdram, ctx);
        const int row = selected_in(rdram, node);
        const bool battle = node == pau(kBattleNode);
#if defined(BAR_HOSTTEST)
        // BAR_HOSTTEST_SAVE_PAGE=1: Save State opens the championship's page after a race.
        static const bool save_page = std::getenv("BAR_HOSTTEST_SAVE_PAGE") != nullptr;
        if (save_page && node == pau(kRaceNode) && row == kSaveRow) {
            MEM_H(0x88, at(kSettings)) = 1;         // no HUD: a championship's has a picture that this race did not load
            MEM_W(kRaceType, at(kSettings)) = kChampionship;
            MEM_H(0x6F96, at(kSettings)) = 1;
            MEM_W(0x6F90, at(kSettings)) = 0;
            page.call(func_pause_004001F0, 6);
            page.call(func_pause_00403E6C);
            return;
        }
#endif
        if (node == kPauseAsk) {
            if (row != 0) return state_answered(rdram, ctx);
            open_page(rdram, kPauseAfter);
            open_slots(rdram);
        } else if ((battle || node == pau(kRaceNode)) && (row == kLoadRow || row == kSaveRow)) {
            open_page(rdram, row == kLoadRow ? kPauseLoad : kPauseSave);
            open_slots(rdram);
        } else if (battle && row == kBattleOptionsRow) {
            page.call(func_pause_004020F0);
        } else if (node == pau(kPauseOptionsNode) && row == kPauseMoreRow) {
            open_page(rdram, kPauseMore);
        } else if (node == pau(kPauseOptionsNode) && row == kRumbleRow && MEM_W(0xA4, at(kSettings)) != 6) {
            open_page(rdram, kPauseControls);
            set_controls_rows(rdram);
            if (MEM_H(kPlayerRow * kItemSize + kEnabled, at(kControlsItems)) == 1) MEM_H(kSelected, at(list_of(rdram, kPauseControls))) = kPlayerRow;
        } else if (node == kPauseControls) {
            if (row != kGyroPageRow) {
                controls_step(page, node);
            } else {
                g_note = -1;
                open_page(rdram, kPauseGyro);
            }
        } else if (node == kPauseGyro) {
            if (row < kCentreRow) gyro_step(page, node, 0);
            else gyro_press(row);
        } else if (node == pau(kPauseOptionsNode) && row == kRumbleRow) {
            int ports[4];
            if (controllers(ports) == 1) {
                if (MEM_H(kRumbleRow * kItemSize + kKind, at(kPauseOptionsRows)) == 1) rumble_step(page, node, ports[0]);
            } else {
                set_rumble_rows(rdram);
                open_page(rdram, kPauseRumble);
            }
        } else if (node == kPauseMore) {
            more_step(page, node);
        } else if (node == kPauseRumble) {
            int ports[4];
            if (row >= 0 && row < controllers(ports)) rumble_step(page, node, ports[row]);
        } else if (node == kPauseSure) {
            page.call(func_pause_0040048C);     // back to the slots
            g_held = ~0u;
            if (row == 0) start(true);
        } else {
            original(rdram, ctx, knPauseAction);
        }
    }

    void pause_slots(uint8_t* rdram, recomp_context* ctx) {
        const uint32_t node = current(rdram, true);
        const bool after = node == kPauseAfter;     // a race of a championship
        if (node != kPauseLoad && node != kPauseSave && !after) return original(rdram, ctx, knPauseSlots);
        const Page page = pause_page(rdram, ctx);
        const bool save = node == kPauseSave || after;
        if (after) {
            bar_nx_hold_picture();
            // Saved: that stays for a moment, or until the next press.
            static std::chrono::steady_clock::time_point since;
            static bool saved = false;
            const bool now = g_ready && g_state == State::Choose && g_message == kwSaved;
            if (now && !saved) since = std::chrono::steady_clock::now();
            saved = now;
            if (now) {
                if (pressed_keys(page) != 0 || std::chrono::steady_clock::now() - since > std::chrono::milliseconds(1500)) {
                    saved = false;
                    state_answered(rdram, ctx);
                }
                return;
            }
        }
        bool accept = false;
        if (update_slots(page, save, accept)) {
            g_ready = false;
            MEM_B(1, at(pau(kPauseLatch))) = 1;         // the B that is still held is not for the page before
            page.call(func_pause_0040048C);
            if (!after) MEM_H(kSelected, at(list_of(rdram, current(rdram, true)))) = save ? kSaveRow : kLoadRow;
        } else if (accept && save && g_used[g_slot]) {
            open_page(rdram, kPauseSure);
            MEM_W(kPrevious, at(kPauseSure)) = (int32_t)node;
            MEM_H(kSelected, at(list_of(rdram, kPauseSure))) = 1;       // No
            MEM_B(0, at(pau(kPauseLatch))) = 1;
        } else if (accept) {
            start(save);
        }
    }

    // The standard update, for every page that does not have its own.
    void pause_update(uint8_t* rdram, recomp_context* ctx) {
        set_rows(rdram);
        const uint32_t node = current(rdram, true);
        if (node == pau(kPauseOptionsNode)) set_rumble_rows(rdram);
        if (node == kPauseControls) set_controls_rows(rdram);
        original(rdram, ctx, knPauseUpdate);
        const uint32_t now = current(rdram, true);
        if (node == now) return;
        const uint32_t options = pau(kPauseOptionsNode);
        if (now == kPauseControls && node == kPauseGyro) {
            MEM_H(kSelected, at(list_of(rdram, now))) = bar::controls::gyro(g_player).on ? kGyroPageRow : kGyroOnRow;
        }
        if (now == options && (node == kPauseMore || node == kPauseRumble || node == kPauseControls)) {
            MEM_H(kSelected, at(list_of(rdram, now))) = node == kPauseMore ? kPauseMoreRow : kRumbleRow;
        }
        const bool wanted = MEM_W(0xA4, at(kSettings)) == 6 && (now == options || now == kPauseRumble || now == kPauseMore);
        if (wanted != g_battle_bars) {
            g_battle_bars = wanted;
            battle_bars(Game{rdram, ctx}, wanted);
        }
    }

    void pause_page_draw(uint8_t* rdram, recomp_context* ctx) {
        set_rows(rdram);
        original(rdram, ctx, knPausePage);
    }

    void draw_backdrop(const Page& page, uint32_t title, int y, int alpha = 0x80) {
        bar_text_behind();
        page.exported(kFont, 0x28);     // the race's words, so that there is room for the page's: the font keeps 49
        page.box(0x16, 0xE1, 0x12A, 0x10, {0, 0, 0}, alpha);
        page.centred(0xA0, y, 0, kTitle, title);
    }

    void bar(const Page& page, int value, int of, int x, int y) { page.call(func_pause_004026C4, value, of, x, y - 1); }

    void begin_bars(const Page& page) {
        page.exported(kGfxState, 0x50);
        page.exported(kGfxState, 0xC, 0x800000);
        page.exported(kGfxState, 0x10, 0xBE7C0000u);
    }

    // Options in the pause: func_pause_0040197C with two rows more.
    void pause_options(uint8_t* rdram, recomp_context* ctx) {
        const Page page = pause_page(rdram, ctx);
        const uint32_t node = pau(kPauseOptionsNode), items = list_of(rdram, node) != 0 ? (uint32_t)MEM_W(kItems, at(list_of(rdram, node))) : 0;
        if (items != kPauseOptionsRows) return original(rdram, ctx, knPauseOptions);
        set_rumble_rows(rdram);
        const int lang = language(rdram), selected = selected_in(rdram, node);
        const gpr pos = at((uint32_t)MEM_W(kPos, at(node)));
        const auto setting = [rdram](int offset) { return (int)MEM_BU(offset, at(kSettings)); };
        const bool display = setting(0x17C) != 0;
        if (MEM_H(kMapRow * kItemSize + kEnabled, at(items)) != 2) MEM_H(kMapRow * kItemSize + kEnabled, at(items)) = display ? 1 : 0;

        page.font(1);
        const int height = page.height(), row_height = height + 4;
        const int left = MEM_H(0, pos), x = left + page.width(pau(kColumn));
        int y[kPauseRows], next = MEM_H(2, pos);
        for (int row = 0; row < kPauseRows; row++) {
            y[row] = next;
            if (MEM_H(row * kItemSize + kEnabled, at(items)) != 2) next -= row_height;
        }
        draw_backdrop(page, (uint32_t)MEM_W(lang * 4, at(pau(kOptionsTitles))), MEM_H(2, pos) + 2 * height - 4);

        int ports[4];
        const bool battle = MEM_W(0xA4, at(kSettings)) == 6, one = controllers(ports) == 1 && battle;
        begin_bars(page);
        constexpr int kVolumes[3] = {0x20, 0x1C, 0x18};     // Speech, Effects, Music
        for (int i = 0; i < 3; i++) bar(page, MEM_W(kVolumes[i], at(kSettings)), 8, x, y[kSpeechRow + i]);
        const bool rumbles = bar_nx_rumble(ports[0]) > 0;
        if (one && rumbles) bar(page, bar_nx_rumble(ports[0]) / 10, 10, x, y[kRumbleRow]);
        page.exported(kGfxState, 0x54);

        const auto value = [&](int row, uint32_t text) {
            if (MEM_H(row * kItemSize + kEnabled, at(items)) != 2) page.text(x, y[row], 1, row == selected ? kChosen : kNormal, text);
        };
        const auto word = [&](int index, bool first) { return (uint32_t)MEM_W(lang * 0x20 + index * 8 + (first ? 0 : 4), at(pau(kValues))); };
        if (one && !rumbles) value(kRumbleRow, g_word[kwOff][lang]);
        value(kSoundRow, word(0, setting(0x178) != 0));
        value(kDisplayRow, word(1, display));
        value(kMapRow, (uint32_t)MEM_W((lang * 3 + (display ? setting(0x17B) : 0)) * 4, at(pau(kMaps))));
        value(kSpeedRow, word(3, setting(0x179) != 0));

        const auto heading = [&](int row, uint32_t text) {
            page.font(1);
            page.text(left - page.width(text) - 10, y[row], 1, kHeading, text);
        };
        heading(kSpeechRow, (uint32_t)MEM_W(lang * 8, at(pau(kHeadings))));
        heading(kPauseMoreRow, g_word[kwVideo][lang]);
        if (MEM_H(kDisplayRow * kItemSize + kEnabled, at(items)) != 2) heading(kDisplayRow, (uint32_t)MEM_W(lang * 8 + 4, at(pau(kHeadings))));
        heading(kRumbleRow, g_word[battle ? kwRumble : kwControls][lang]);
        page.exported(kFont, 0x28);     // and again: the names are still to come
    }

    void pause_draw(uint8_t* rdram, recomp_context* ctx) {
        const uint32_t node = current(rdram, true);
        const Page page = pause_page(rdram, ctx);
        const int lang = language(rdram);
        constexpr int kTitleY = 198;
        if (node == kPauseMore) {
            draw_backdrop(page, g_word[kwMoreOptions][lang], kTitleY - 14);
            more_draw(page, node, 160, true);
            page.exported(kFont, 0x28);     // the names are still to come, and the font keeps 49 texts
        } else if (node == kPauseControls) {
            set_controls_rows(rdram);
            draw_backdrop(page, g_word[kwControls][lang], kTitleY - 20);
            const int strength = bar_nx_rumble(g_player) / 10;
            draw_values(page, node, kControlsItems, kControlsRows, true, [&](int row) {
                switch (row) {
                    case kPlayerRow: return Value{g_player == 0 ? kwOne : kwTwo};
                    case kProfileRow: return Value{profile_word(g_player)};
                    case kStrengthRow: return strength > 0 ? Value{-1, strength} : Value{kwOff};
                    case kGyroOnRow: return Value{bar::controls::gyro(g_player).on ? kwOn : kwOff};
                    default: return Value{};
                }
            });
        } else if (node == kPauseGyro) {
            draw_backdrop(page, g_word[kwGyro][lang], kTitleY - 6);
            gyro_draw(page, node, true);
        } else if (node == kPauseAsk) {
            draw_backdrop(page, g_word[kwAskState][lang], 124);
        } else if (node == kPauseLoad || node == kPauseSave || node == kPauseAfter) {
            draw_backdrop(page, g_word[node == kPauseLoad ? kwLoadState : kwSaveState][lang], kTitleY, 0xB4);
            draw_slots(page, 56, 189);
        } else if (node == kPauseSure) {
            draw_backdrop(page, (uint32_t)MEM_W(lang * 4, at(pau(kSureTitles))), 124);
        } else if (node == kPauseRumble) {
            draw_backdrop(page, g_word[kwRumble][lang], kTitleY - 24);
            set_rumble_rows(rdram);
            int ports[4];
            const int count = controllers(ports);
            const gpr pos = at((uint32_t)MEM_W(kPos, at(node)));
            page.font(1);
            const int row_height = page.height() + 4, x = MEM_H(0, pos) + page.width(g_word[kwController4][lang]) + 16;
            begin_bars(page);
            for (int i = 0; i < count; i++) {
                if (bar_nx_rumble(ports[i]) > 0) bar(page, bar_nx_rumble(ports[i]) / 10, 10, x, MEM_H(2, pos) - i * row_height);
            }
            page.exported(kGfxState, 0x54);
            const int selected = selected_in(rdram, node);
            for (int i = 0; i < count; i++) {
                if (bar_nx_rumble(ports[i]) <= 0) page.text(x, MEM_H(2, pos) - i * row_height, 1, i == selected ? kChosen : kNormal, g_word[kwOff][lang]);
            }
        } else {
            original(rdram, ctx, knPauseDraw);
        }
    }

    void put_native(uint8_t* rdram, bool paused) {
        constexpr recomp_func_t* kFunctions[kAllNatives] = {sel_action, sel_draw, sel_update, sel_enter, sel_exit, pause_action, pause_draw,
                                                         pause_slots, pause_update, pause_page_draw, pause_options, sel_language, sel_language_row,
                                                         pause_saving, pause_paks, pause_paks_draw, open_gyro, open_update};
        for (int i = 0; i < kAllNatives; i++) {
            const uint32_t address = kNative + (uint32_t)i * 4;
            recomp::overlays::add_loaded_function((int32_t)address, kFunctions[i]);
            if (i < kNatives && kPlace[i].paused == paused) MEM_W(kPlace[i].index * 4, at(paused ? pau(kPauseTable) : sel(kSelTable))) = (int32_t)address;
        }
        // Which of the two ways to save the game's own question is about.
        for (int i = 0; paused && i < 6; i++) MEM_W(i * 4, at(pau(kSavingTitles))) = (int32_t)g_word[kwSaveToPak][i % 3];
    }

    // ---- Options in the menus: the values ---------------------------------------------------------
    int g_selected = -1, g_cheats_row = 0, g_first_row = 0, g_row_height = 0;

    bool has_row(uint8_t* rdram) { return (uint32_t)MEM_W(kItems, at(sel(kOptionsList))) == kMenuItems; }

    // The titles of the menus' pages are pictures, the lowest row first. Ours are put together from the letters of others.
    struct Letters { int picture, from, to, up; };      // columns; how much higher its letters have to go
    void draw_title(const Game& game, const Letters* letters, int count, int x) {
        uint8_t* const rdram = game.rdram;
        struct Size { int id, width, height; };
        constexpr Size kSizes[] = {{kTitleMainMenu, 76, 19}, {kTitleTrackSelect, 81, 20}, {kTitleRecords, 58, 17}, {kTitleRaceType, 63, 16},
                                   {kTitleOptions, 58, 18}, {kTitleController, 77, 18}};
        // func_selection_00413FC4
        game.exported(kGfxState, 0x50);
        game.exported(kGfxState, 0xC, 0x800000);
        game.exported(kGfxState, 0x10, 0x1E600000);
        for (int i = 0; i < count; i++) {
            const Letters& l = letters[i];
            const int width = l.to - l.from;
            for (const Size& size : kSizes) {
                if (size.id != l.picture || l.picture == 0) continue;
                game.exported(kGfxState, 0x14, l.picture);
                // The function starts one column to the right and draws one more than it is told.
                const float w = (float)size.width, u = (float)(l.from - 1) / w;
                game.exported(kGfxState, 0x5C, x, x + width - 1, 0xCE + l.up, 0xCE + l.up + size.height - 1, u, u + (float)width / w, 0.0f, 1.0f);
            }
            x += width;
        }
        game.exported(kGfxState, 0x54);
    }
}

// __entrypoint_func_selection_400000 and __entrypoint_func_pause_400000: the modules have just been loaded.
extern "C" void bar_menus_menu_loaded(uint8_t* rdram) {
    g_ready = false;
    install_menu(rdram);
    bar::portuguese::put_language(rdram);       // before its pictures, of which each language has its own
}
extern "C" void bar_menus_pause_loaded(uint8_t* rdram) {
    g_ready = g_battle_bars = false;
    install_pause(rdram);
}

// bar_savestate.cpp: before the game is copied (true when something was put aside) and after. A state saved from the page Save
// State goes on in the pause menu, and does not have the slots' pictures in it.
namespace {
    uint32_t g_aside_node = 0;
    int g_aside_selected = 0;
    bool g_aside_asked = false;
}
extern "C" void bar_menus_saving(uint8_t* rdram, int done) {
    if (done == 0) {
        g_aside_node = 0;
        if (MEM_W(0, at(kMark)) == (int32_t)kMarkValue && pause_in_memory(rdram)) {
            const uint32_t node = current(rdram, true);
            g_aside_asked = MEM_W(0, at(kAsked)) == kAsking && (node == kPauseAsk || node == kPauseAfter || node == kPauseSure);
            if (g_aside_asked) {        // after a race: it goes on behind the question
                g_aside_node = node;
                g_aside_selected = MEM_H(kSelected, at(list_of(rdram, pau(kSavingNode))));
                MEM_W(0, at(pau(kPauseNode))) = (int32_t)pau(kSavingNode);
                MEM_W(0, at(kAsked)) = kDone;
            } else if (node == kPauseLoad || node == kPauseSave || node == kPauseSure) {
                const uint32_t root = (uint32_t)MEM_W(kPrevious, at(kPauseSave)), list = list_of(rdram, root);
                g_aside_node = node;
                g_aside_selected = MEM_H(kSelected, at(list));
                MEM_W(0, at(pau(kPauseNode))) = (int32_t)root;
                MEM_H(kSelected, at(list)) = 0;
            }
        }
        for (uint32_t a = kPictures; g_ready && a < 0x80800000; a += 4) MEM_W(0, at(a)) = 0;
    } else {
        if (g_aside_node != 0) {
            MEM_H(kSelected, at(list_of(rdram, current(rdram, true)))) = (int16_t)g_aside_selected;
            MEM_W(0, at(pau(kPauseNode))) = (int32_t)g_aside_node;
            if (g_aside_asked) MEM_W(0, at(kAsked)) = kAsking;
        }
        if (g_ready) read_slots(rdram);
    }
}

// After a state has been put back, perhaps one of version 1.0 or before: that had only a Resolution row in the two Options.
extern "C" void bar_menus_state_loaded(uint8_t* rdram) {
    const bool ours = MEM_W(0, at(kMark)) == (int32_t)kMarkValue;
    g_ready = false;
    g_state = State::Choose;
    g_message = -1;
    g_battle_bars = false;
    put_words(rdram);
    if (menu_in_memory(rdram)) {
        if (!ours) {
            constexpr int kCheats = 9 * kItemSize + kEnabled;       // rows as in 1.0
            if (MEM_H(kCount, at(sel(kOptionsList))) == 11) {
                MEM_H(kCheats, at(sel(kOptionsItems))) = MEM_H(kCheats + kItemSize, at((uint32_t)MEM_W(kItems, at(sel(kOptionsList)))));
            }
            set_list(rdram, sel(kOptionsList), 10, sel(kOptionsItems));
            install_menu(rdram);
        } else {
            // Until 1.1.7 More Options was the fifth row.
            const gpr list = at(sel(kOptionsList));
            if (MEM_W(4, at(sel(kHeadingRows))) != kMenuDisplayRow) MEM_H(kSelected, list) = 0;
            put_option_rows(rdram, MEM_H(kMenuCheatsRow * kItemSize + kEnabled, at(kMenuItems)));
            put_menu_pages(rdram);
            put_native(rdram, false);
        }
    }
    if (pause_in_memory(rdram)) {
        if (!ours) {
            set_list(rdram, pau(kPauseOptionsList), 7, pau(kPauseOptionsItems));
            install_pause(rdram);
        } else {
            put_pause_pages(rdram, MEM_W(0xA4, at(kSettings)) == 6);
            put_native(rdram, true);
            const uint32_t node = current(rdram, true);
            g_battle_bars = MEM_W(0xA4, at(kSettings)) == 6 && (node == pau(kPauseOptionsNode) || node == kPauseMore || node == kPauseRumble);
        }
    }
}

// bar_text.cpp: how far a text of the page that is on the screen may go to the left and right. False when there is none.
constexpr uint32_t kCheatsPage = 0x1FB58;
extern "C" int bar_menus_card(uint8_t* rdram, int* left, int* right, uint32_t* page) {
    const int state = MEM_W(0xA4, at(kSettings));
    if ((state == 5 || state == 6) && pause_in_memory(rdram) && current(rdram, true) != 0) {
        *page = current(rdram, true) < kMemory ? current(rdram, true) - pau(0) : current(rdram, true);
        *left = 0x16 + 10;          // the dark box, draw_backdrop
        *right = 0x12A - 10;
        return 1;
    }
    if (state == 14 && menu_in_memory(rdram)) {
        *page = current(rdram, false) < kMemory ? current(rdram, false) - sel(0) : current(rdram, false);
        *left = 34;                 // the slide's frame
        *right = *page == kCheatsPage ? 279 : 290;      // the cheats are cut off at the edge of the picture
        return 1;
    }
    return 0;
}

// func_selection_00413FC4: the title of a page of the menus. 1 when it has been drawn here.
extern "C" int bar_menus_title(uint8_t* rdram, recomp_context* ctx) {
    constexpr int R = kTitleRecords, C = kTitleController, T = kTitleTrackSelect, E = kTitleRaceType, M = kTitleMainMenu, O = kTitleOptions;
    // L (with the left edge of the R) O A D, S T A T E; M O R E, OPTIONS
    constexpr Letters kLoadTitle[] = {{R, 1, 5, 1}, {C, 48, 53, 0}, {C, 39, 47, 0}, {T, 17, 24, 0}, {R, 37, 44, 1}, {R, 50, 54, 1}, {0, 0, 1, 0},
                                      {T, 40, 47, 0}, {C, 28, 33, 0}, {T, 17, 24, 0}, {C, 28, 33, 0}, {E, 24, 32, 1}};
    constexpr Letters kMoreTitle[] = {{M, 0, 14, 0}, {C, 39, 47, 0}, {C, 33, 39, 0}, {E, 24, 32, 1}, {O, 3, 58, 0}};
    const uint32_t node = current(rdram, false);
    if (node == kMenuGyro) {        // no picture of the game has a G
        bar::portuguese::draw_title(rdram, ctx, "GYRO");
        return 1;
    }
    if (node == kMenuUpdate) {
        if (!bar::portuguese::title(rdram, ctx, bar::portuguese::kTitleUpdate)) bar::portuguese::draw_title(rdram, ctx, language(rdram) == 2 ? "MISE \xC0 JOUR" : "UPDATE");
        return 1;
    }
    if (bar::portuguese::title(rdram, ctx, node == kMenuLoad ? bar::portuguese::kTitleLoad : node == kMenuMore ? bar::portuguese::kTitleMore : bar::portuguese::kNoPortTitle)) return 1;
    if (node == kMenuLoad) draw_title({rdram, ctx}, kLoadTitle, sizeof(kLoadTitle) / sizeof(*kLoadTitle), 0x2D);
    else if (node == kMenuMore) draw_title({rdram, ctx}, kMoreTitle, sizeof(kMoreTitle) / sizeof(*kMoreTitle), 0x2B);
    else return 0;
    return 1;
}

// bar_controller.cpp: Y on a player's controller screen has switched the gyro on.
extern "C" void bar_menus_open_gyro(uint8_t* rdram, int port) {
    g_player = port;
    MEM_W(0, at(sel(kSelNext))) = (int32_t)(kNative + knOpenGyro * 4);
    MEM_W(0, at(sel(kSelGo))) = 1;
    MEM_W(0, at(sel(kSelFade))) = 0;
}

// func_selection_004078D4 opens the options page and shows the last row, Cheats, by its number (9): that is Controller's now.
extern "C" void bar_menus_open(uint8_t* rdram, int done) {
    if (!has_row(rdram)) return;
    const gpr items = at(kMenuItems);
    constexpr int kHiddenAs = 9 * kItemSize + kEnabled, kCheats = kMenuCheatsRow * kItemSize + kEnabled;
    if (done == 0) {
        g_cheats_row = MEM_H(kHiddenAs, items);
        MEM_H(kHiddenAs, items) = 0x55;
    } else {
        if (MEM_H(kHiddenAs, items) != 0x55) MEM_H(kCheats, items) = MEM_H(kHiddenAs, items);
        MEM_H(kHiddenAs, items) = (int16_t)g_cheats_row;
        // Back from More Options: on its row.
        if (current(rdram, false) == sel(kOptionsNode) && (uint32_t)MEM_W(0x21D20, at(sel(0))) == kMenuMore) {
            MEM_H(kSelected, at(sel(kOptionsList))) = kMoreRow;
        }
    }
}

// func_selection_0040705C, the values: first thing and last thing. Between them the selection is as without the new row.
extern "C" void bar_menus_draw(uint8_t* rdram, recomp_context* ctx, int done) {
    const gpr list = at(sel(kOptionsList));
    if (done == 0) {
        g_selected = -1;
        if (!has_row(rdram)) return;
        g_selected = MEM_H(kSelected, list);
        const int game_row = g_selected >= 0 && g_selected < kMenuRows ? kGameRow[g_selected] : -1;
        MEM_H(kSelected, list) = (int16_t)(game_row >= 0 ? game_row : 100);
        // It starts with the bars of Speech, Effects and Music at the first row's place, and puts the headings by it too.
        const Page page = menu_page(rdram, ctx);
        page.font(1);
        g_row_height = page.height() + 4;
        const gpr pos = at((uint32_t)MEM_W(kPos, at(sel(kOptionsNode))));
        g_first_row = MEM_H(2, pos);
        MEM_H(2, pos) = (int16_t)(g_first_row - kMenuSpeechRow * g_row_height);
        for (int i = 0; i < 3; i++) MEM_W(i * 4, at(sel(kHeadingRows))) = MEM_W(i * 4, at(sel(kHeadingRows))) - kMenuSpeechRow;
    } else if (g_selected >= 0) {
        MEM_H(kSelected, list) = (int16_t)g_selected;
        // The heading of the new row, as the function draws the other three.
        const Page page = menu_page(rdram, ctx);
        const gpr pos = at((uint32_t)MEM_W(kPos, at(sel(kOptionsNode))));
        MEM_H(2, pos) = (int16_t)g_first_row;
        for (int i = 0; i < 3; i++) MEM_W(i * 4, at(sel(kHeadingRows))) = MEM_W(i * 4, at(sel(kHeadingRows))) + kMenuSpeechRow;
        const uint32_t text = g_word[kwVideo][language(rdram)];
        page.font(0xB);
        const int width = page.width(text);
        page.font(1);
        page.text(MEM_H(0, pos) - width - 10, MEM_H(2, pos) - kMoreRow * (page.height() + 4), 0xB, kTitle, text);
        page.exported(kFont, 0x28);
    }
}

// The same function, where it has just greyed Map out by its number while Display is off: that is Effects' now.
extern "C" void bar_menus_flags(uint8_t* rdram) {
    if (has_row(rdram)) {
        constexpr int kSet = 5 * kItemSize + kEnabled;
        const gpr items = at(kMenuItems);
        MEM_H(kMenuMapRow * kItemSize + kEnabled, items) = MEM_H(kSet, items);
        MEM_H(kSet, items) = 1;
    }
}

// The same function, after each value: Sound (0), Display, Map, Speed (3), then Language and Controller. The height of the next one.
extern "C" int bar_menus_value(uint8_t* rdram, int index, int y, int row_height) {
    if (!has_row(rdram)) return y;
    if (index == 0) return g_first_row - kMenuDisplayRow * row_height;
    return index == 3 ? g_first_row - kMenuLanguageRow * row_height : y;
}

// Between two of the game's frames (bar_portuguese.cpp). When a newer version has been found and the main menu has been there
// for a moment, with nothing chosen yet, the page about it opens. So it does when a save state has been loaded over the page and a download
// goes on, or is done: the game only starts again from that page.
extern "C" void bar_menus_frame(uint8_t* rdram) {
    static int frames = 0;
    const bool idle = bar_nx_update_state() != kNoUpdate && MEM_W(0xA4, at(kSettings)) == 14 && menu_in_memory(rdram) &&
                      current(rdram, false) == sel(kMainNode) && MEM_W(0, at(sel(kSelGo))) == 0;
    frames = idle ? frames + 1 : 0;
    if (frames < 30) return;
    frames = 0;
    MEM_W(0, at(sel(kSelNext))) = (int32_t)(kNative + knOpenUpdate * 4);
    MEM_W(0, at(sel(kSelGo))) = 1;
    MEM_W(0, at(sel(kSelFade))) = 0;
}

#else

extern "C" void bar_menus_menu_loaded(uint8_t*) {}
extern "C" void bar_menus_pause_loaded(uint8_t*) {}
extern "C" void bar_menus_saving(uint8_t*, int) {}
extern "C" void bar_menus_state_loaded(uint8_t*) {}
extern "C" int bar_menus_title(uint8_t*, recomp_context*) { return 0; }
extern "C" void bar_menus_open(uint8_t*, int) {}
extern "C" void bar_menus_draw(uint8_t*, recomp_context*, int) {}
extern "C" void bar_menus_flags(uint8_t*) {}
extern "C" int bar_menus_value(uint8_t*, int, int y, int) { return y; }
extern "C" void bar_menus_frame(uint8_t*) {}

#endif
