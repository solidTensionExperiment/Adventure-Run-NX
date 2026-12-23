// platform/platform_filters.h - the screen filters ("Shaders" in the port's menu): screen_filter.cpp.
#pragma once

namespace bar::nx {

// Kept, but not offered: to come back in a better form. Until then the picture is never filtered.
constexpr bool kShadersEnabled = false;
constexpr int kScreenFilters = 6;           // with "Off", 0
const char* screen_filter_name(int filter);
int screen_filter_now();                    // settings_switch.cpp
void set_screen_filter(int filter);
void draw_screen_filter();                  // graphics thread, over the window's picture before a present

}
