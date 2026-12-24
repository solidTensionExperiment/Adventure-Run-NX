// platform/platform_filters.h - the screen filters ("Shaders", a beta, in Options > Video > More Options and in the
// port's menu): screen_filter.cpp.
#pragma once

#include <cstdint>

namespace bar::nx {

constexpr int kScreenFilters = 6;           // with "Off", 0
const char* screen_filter_name(int filter);
int screen_filter_now();                    // settings_switch.cpp
void set_screen_filter(int filter);
constexpr int kPictureMiddle = 5, kPictureMost = 10;    // Brightness and Contrast: 0 to 10, 5 = as the game draws it
int brightness_now();
int contrast_now();
// Graphics thread, before a present: the filtered picture into the window. `replaced`: the window has another ("Loading").
void draw_screen_filter(bool replaced);
uint32_t finished_picture();                // until then: the framebuffer that has the picture, 0 = the window

}
