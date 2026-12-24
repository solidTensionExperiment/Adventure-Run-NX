// platform/language.h - the language of the port's own screens (settings_switch.cpp).
#pragma once

namespace bar::nx {

bool portuguese_now();
int language_now();         // 0 English, 1 German, 2 French, as in the game, 3 Portuguese
void load_language();       // before load_settings(), for the notice
// Accents in Latin-1, as in the fonts (src/main/bar_accents.cpp).
inline const char* in_language(const char* english, const char* portuguese) { return portuguese_now() ? portuguese : english; }
// Only "Loading" and its tips have German and French so far.
inline const char* in_language(const char* english, const char* portuguese, const char* german, const char* french) {
    const char* const texts[] = {english, german, french, portuguese};
    return texts[language_now()];
}

}
