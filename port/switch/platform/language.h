// platform/language.h - the language of the port's own screens (settings_switch.cpp).
#pragma once

namespace bar::nx {

int translation_now();      // 0 none, 1 Portuguese, 2 Spanish: on the game's English (src/main/bar_portuguese.cpp)
int language_now();         // 0 English, 1 German, 2 French, as in the game, 3 Portuguese, 4 Spanish
void load_language();       // before load_settings(), for the notice
// Accents in Latin-1, as in the fonts (src/main/bar_accents.cpp).
template <typename T> T in_language(T english, T portuguese, T spanish) {
    const int t = translation_now();
    return t == 2 ? spanish : t == 1 ? portuguese : english;
}
// Only "Loading" and its tips have German and French so far.
inline const char* in_language(const char* english, const char* portuguese, const char* german, const char* french, const char* spanish) {
    const char* const texts[] = {english, german, french, portuguese, spanish};
    return texts[language_now()];
}

}
