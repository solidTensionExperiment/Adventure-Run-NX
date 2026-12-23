// platform/menu_overlay.cpp - the port's menu (port_menu.cpp) over the picture about to be presented. Compiled with
// GLideN64, like loading_screen.cpp, and like it only copies: no shader, and GLideN64's bindings stay as they were.
#include <cstdint>
#include <vector>

#include "DisplayWindow.h"
#include "Graphics/OpenGLContext/GLFunctions.h"
#include "port_menu.h"

namespace bar::nx {
uint32_t gl_bound_texture();    // gl_batch.cpp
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
