// platform/loading_screen.cpp - "Loading", in the game's font, over a progress bar.
//
// The start-up notice comes first (disclaimer_switch.cpp), in the same place: while it waits for its
// button, its picture is drawn instead of the bar, and loading goes on behind it.
//
// From the notice until the game draws something of its own: while GLideN64 compiles the combiners it
// remembers (about 190 ms each on the console, 15 s in all), called from its progress messages
// (DisplayLoadProgress.cpp, patch), and then on the black frames the game shows while it starts, called
// from the buffer swap (core_switch.cpp).
//
// The letters are drawn by the CPU once (game_font.cpp) and copied to the window with a blit, so nothing
// here needs a shader. Cleared with glClear: on Mesa (host test, 2026-12-20) glClearBufferfv left the
// window's framebuffer unchanged.
#include <algorithm>
#include <cstdint>
#include <vector>

#include <EGL/egl.h>

#include "DisplayWindow.h"
#include "Graphics/OpenGLContext/GLFunctions.h"
#include "game_font.h"
#include "language.h"

namespace bar::nx {
void draw_loading(float percent);
bool loading_frame();
void draw_first_picture(const uint32_t* pixels);
void loading_done();
uint32_t gl_bound_texture();        // gl_batch.cpp
const uint32_t* notice_picture();   // 1280x720, null once its button was pressed
}

namespace {
    bool g_done = false;
    float g_percent = 0.0f;
    GLuint g_text = 0, g_text_source = 0;
    int g_width = 0, g_height = 0;

    void make_text(int screen_height) {
        const bar::nx::GameFont& font = bar::nx::game_font();
        if (g_text != 0 || !font.loaded()) {
            return;
        }
        const float size = (float)screen_height * 0.045f;
        g_width = (int)(font.width(bar::nx::in_language("Loading", "Carregando"), size) + size);
        g_height = (int)(size * 2.0f);
        std::vector<uint32_t> pixels((size_t)g_width * g_height, 0xFF000000u);
        font.draw(pixels.data(), g_width, g_height, g_width, size * 0.5f, size * 0.25f, size, 0xFF1FC7FAu, bar::nx::in_language("Loading", "Carregando"));
        const uint32_t bound = bar::nx::gl_bound_texture();
        GLint alignment = 4;
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
        glGenTextures(1, &g_text);
        glBindTexture(GL_TEXTURE_2D, g_text);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_width, g_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
        glBindTexture(GL_TEXTURE_2D, bound);
        glGenFramebuffers(1, &g_text_source);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, g_text_source);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_text, 0);
    }

    // The notice over the whole window.
    void draw_notice_picture(const uint32_t* pixels, int width, int height) {
        constexpr int kWidth = 1280, kHeight = 720;
        static GLuint texture = 0, source = 0;
        if (texture == 0) {
            const uint32_t bound = bar::nx::gl_bound_texture();
            GLint alignment = 4;
            glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kWidth, kHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
            glBindTexture(GL_TEXTURE_2D, bound);
            glGenFramebuffers(1, &source);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, source);
            glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        }
        glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, source);
        glBlitFramebuffer(0, 0, kWidth, kHeight, 0, height, width, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }

    void clear_rect(int x, int y, int w, int h, float r, float g, float b) {
        glScissor(x, y, w, h);
        glClearColor(r, g, b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }

    // "Loading" and the bar, on black.
    void draw_bar(float percent, int width, int height) {
        make_text(height);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glEnable(GL_SCISSOR_TEST);
        clear_rect(0, 0, width, height, 0.0f, 0.0f, 0.0f);
        const int bar_width = width * 2 / 5, bar_height = height / 60 + 4;
        const int x = (width - bar_width) / 2, y = height * 2 / 5;
        clear_rect(x - 2, y - 2, bar_width + 4, bar_height + 4, 0.45f, 0.45f, 0.45f);
        clear_rect(x, y, bar_width, bar_height, 0.0f, 0.0f, 0.0f);
        const int filled = (int)((float)bar_width * percent / 100.0f);
        if (filled > 0) {
            clear_rect(x, y, filled, bar_height, 0.98f, 0.78f, 0.12f);
        }
        if (g_text != 0) {
            // The window's row 0 is at the bottom, the text's at the top.
            const int left = (width - g_width) / 2, bottom = y + bar_height + height / 60;
            glDisable(GL_SCISSOR_TEST);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, g_text_source);
            glBlitFramebuffer(0, 0, g_width, g_height, left, bottom + g_height, left + g_width, bottom, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
    }
}

// The notice before GLideN64 has loaded any of OpenGL's functions (disclaimer_switch.cpp, main thread): 1280x720, the
// window's size, into the back buffer. Leaves nothing behind.
void bar::nx::draw_first_picture(const uint32_t* pixels) {
    constexpr int kWidth = 1280, kHeight = 720;
    const auto gl = [](const char* name) { return eglGetProcAddress(name); };
    const auto genTextures = reinterpret_cast<PFNGLGENTEXTURESPROC>(gl("glGenTextures"));
    const auto deleteTextures = reinterpret_cast<PFNGLDELETETEXTURESPROC>(gl("glDeleteTextures"));
    const auto bindTexture = reinterpret_cast<PFNGLBINDTEXTUREPROC>(gl("glBindTexture"));
    const auto texImage = reinterpret_cast<PFNGLTEXIMAGE2DPROC>(gl("glTexImage2D"));
    const auto texParameter = reinterpret_cast<PFNGLTEXPARAMETERIPROC>(gl("glTexParameteri"));
    const auto genFramebuffers = reinterpret_cast<PFNGLGENFRAMEBUFFERSPROC>(gl("glGenFramebuffers"));
    const auto deleteFramebuffers = reinterpret_cast<PFNGLDELETEFRAMEBUFFERSPROC>(gl("glDeleteFramebuffers"));
    const auto bindFramebuffer = reinterpret_cast<PFNGLBINDFRAMEBUFFERPROC>(gl("glBindFramebuffer"));
    const auto framebufferTexture = reinterpret_cast<PFNGLFRAMEBUFFERTEXTURE2DPROC>(gl("glFramebufferTexture2D"));
    const auto blit = reinterpret_cast<PFNGLBLITFRAMEBUFFERPROC>(gl("glBlitFramebuffer"));
    if (genTextures != nullptr && deleteTextures != nullptr && bindTexture != nullptr && texImage != nullptr &&
        texParameter != nullptr && genFramebuffers != nullptr && deleteFramebuffers != nullptr && bindFramebuffer != nullptr &&
        framebufferTexture != nullptr && blit != nullptr) {
        GLuint texture = 0, source = 0;
        genTextures(1, &texture);
        bindTexture(GL_TEXTURE_2D, texture);
        texParameter(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        texParameter(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        texImage(GL_TEXTURE_2D, 0, GL_RGBA8, kWidth, kHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        genFramebuffers(1, &source);
        bindFramebuffer(GL_READ_FRAMEBUFFER, source);
        framebufferTexture(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
        blit(0, 0, kWidth, kHeight, 0, kHeight, kWidth, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        bindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        deleteFramebuffers(1, &source);
        bindTexture(GL_TEXTURE_2D, 0);
        deleteTextures(1, &texture);
    }
}

// On the gfx thread; draws the window's back buffer and leaves the presenting to the caller.
void bar::nx::draw_loading(float percent) {
    g_percent = percent = std::clamp(percent, 0.0f, 100.0f);
    const int width = static_cast<int>(dwnd().getScreenWidth());
    const int height = static_cast<int>(dwnd().getScreenHeight());
    if (width <= 0 || height <= 0) {
        return;
    }
    GLint draw = 0, read = 0, scissor = 0, box[4] = {};
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    glGetIntegerv(GL_SCISSOR_TEST, &scissor);
    glGetIntegerv(GL_SCISSOR_BOX, box);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    if (const uint32_t* notice = notice_picture()) {
        draw_notice_picture(notice, width, height);
    } else {
        draw_bar(percent, width, height);
    }

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(draw));
    glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(read));
    if (scissor != 0) glEnable(GL_SCISSOR_TEST);
    else glDisable(GL_SCISSOR_TEST);
    glScissor(box[0], box[1], box[2], box[3]);
}

// Before a present: true when the game has nothing to show yet and "Loading" was drawn instead.
bool bar::nx::loading_frame() {
    if (g_done) {
        return false;
    }
    draw_loading(g_percent);
    return true;
}

// The game draws: gliden64_glue.cpp, at the first thing that is not a fill.
void bar::nx::loading_done() {
    g_done = true;
}
