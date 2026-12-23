// platform/language.h - the language of the port's own screens (settings_switch.cpp).
#pragma once

namespace bar::nx {

bool portuguese_now();
void load_language();       // before load_settings(), for the notice
// Accents in Latin-1, as in the fonts (src/main/bar_accents.cpp).
inline const char* in_language(const char* english, const char* portuguese) { return portuguese_now() ? portuguese : english; }

}
