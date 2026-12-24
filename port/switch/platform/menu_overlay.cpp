// platform/menu_overlay.cpp - the port's menu (port_menu.cpp) over the picture about to be presented. Compiled with
// GLideN64, like loading_screen.cpp, and like it only copies: no shader, and GLideN64's bindings stay as they were.
#include <cstdint>
#include <vector>

#include "DisplayWindow.h"
#include "Graphics/OpenGLContext/GLFunctions.h"
#include "platform_filters.h"
#include "port_menu.h"

namespace bar::nx {
uint32_t gl_bound_texture();    // gl_batch.cpp
bool driving_now();             // render_gliden64.cpp
}

void bar::nx::take_menu_picture() {
    // While a race is driven its picture is kept every few frames, on the graphics chip only: once it is paused, the menu
    // is in every picture. Read back when a slot is about to be saved.
    static bool kept = false;
    static int presents = 0;
    if (scene_was_replaced()) kept = false;
    const bool wanted = state_picture_wanted(), driving = driving_now() && !state_picture_held();
    const bool keep = driving && (wanted || (!port_menu_open() && presents++ % 6 == 0));
    if (wanted && !keep && !kept && take_loaded_picture()) return;
    const bool fresh = keep || (wanted && !kept);
    if (!fresh && !wanted) {
        return;
    }
    if (keep) kept = true;
    static GLuint textures[2] = {}, targets[2] = {};
    constexpr int kWidth[2] = {kThumbWidth * 2, kThumbWidth}, kHeight[2] = {kThumbHeight * 2, kThumbHeight};
    GLint draw = 0, read = 0, scissor = 0, pack = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    glGetIntegerv(GL_SCISSOR_TEST, &scissor);
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
    glDisable(GL_SCISSOR_TEST);
    for (int i = 0; i < 2; i++) {       // in two halves, so that every pixel counts
        if (textures[i] != 0) continue;
        const uint32_t bound = gl_bound_texture();
        glGenTextures(1, &textures[i]);
        glGenFramebuffers(1, &targets[i]);
        glBindTexture(GL_TEXTURE_2D, textures[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kWidth[i], kHeight[i], 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glBindTexture(GL_TEXTURE_2D, bound);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, targets[i]);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, textures[i], 0);
    }
    if (fresh) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, finished_picture());
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, targets[0]);
        glBlitFramebuffer(0, 0, static_cast<int>(dwnd().getScreenWidth()), static_cast<int>(dwnd().getScreenHeight()),
                          0, 0, kWidth[0], kHeight[0], GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
    if (wanted) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, targets[0]);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, targets[1]);
        glBlitFramebuffer(0, 0, kWidth[0], kHeight[0], 0, 0, kThumbWidth, kThumbHeight, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, targets[1]);
        constexpr int width = kThumbWidth, height = kThumbHeight;
        std::vector<uint32_t> bottom_up(static_cast<size_t>(width) * height), pixels;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, bottom_up.data());
        glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(pack));
        for (int y = height - 1; y >= 0; y--) pixels.insert(pixels.end(), bottom_up.begin() + y * width, bottom_up.begin() + (y + 1) * width);
        take_state_picture(std::move(pixels));
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read));
    if (scissor != 0) glEnable(GL_SCISSOR_TEST);
}

void bar::nx::draw_port_menu() {
    static GLuint texture = 0, source = 0;
    static uint32_t version = 0;
    static int width = 0, height = 0;
    static std::vector<uint32_t> pixels;
    if (!port_menu_open()) {
        return;
    }
    const int screen_width = static_cast<int>(dwnd().getScreenWidth()), screen_height = static_cast<int>(dwnd().getScreenHeight());
    GLint draw = 0, read = 0, scissor = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    glGetIntegerv(GL_SCISSOR_TEST, &scissor);
    if (port_menu_picture(version, pixels, width, height)) {
        const uint32_t bound = gl_bound_texture();
        GLint alignment = 4;
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);     // GLideN64 remembers what it set
        if (texture == 0) {
            glGenTextures(1, &texture);
            glGenFramebuffers(1, &source);
        }
        glBindTexture(GL_TEXTURE_2D, texture);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
        glBindTexture(GL_TEXTURE_2D, bound);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, source);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    }
    if (width > 0 && height > 0) {
        const int w = width * screen_width / kMenuScreenWidth, h = height * screen_height / kMenuScreenHeight;
        const int left = (screen_width - w) / 2, bottom = (screen_height - h) / 2;
        glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, source);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        // The window's row 0 is at the bottom, the picture's at the top.
        glBlitFramebuffer(0, 0, width, height, left, bottom + h, left + w, bottom, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(draw));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read));
    if (scissor != 0) glEnable(GL_SCISSOR_TEST);
}
