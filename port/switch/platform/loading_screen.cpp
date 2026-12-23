// platform/loading_screen.cpp - "Loading" and its progress bar, on a picture of the game with tips (loading_tips.cpp).
//
// The start-up notice comes first (disclaimer_switch.cpp), in the same place: while it waits for its
// button, its picture is drawn instead of the bar, and loading goes on behind it.
//
// From the notice until the game draws something of its own: while GLideN64 compiles the combiners it
// remembers (about 190 ms each on the console, 15 s in all), called from its progress messages
// (DisplayLoadProgress.cpp, patch), and then on the black frames the game shows while it starts, called
// from the buffer swap (core_switch.cpp).
//
// Picture and letters are put together by the CPU (loading_tips.cpp) and copied to the window with a blit, so nothing
// here needs a shader. Cleared with glClear: on Mesa (host test, 2026-12-20) glClearBufferfv left the
// window's framebuffer unchanged.
#include <algorithm>
#include <cstdint>

#include <EGL/egl.h>

#include "DisplayWindow.h"
#include "Graphics/OpenGLContext/GLFunctions.h"

namespace bar::nx {
void draw_loading(float percent);
bool loading_frame();
void draw_first_picture(const uint32_t* pixels);
void loading_done();
uint32_t gl_bound_texture();        // gl_batch.cpp
const uint32_t* notice_picture();   // 1280x720, null once its button was pressed
constexpr int kPictureWidth = 1280, kPictureHeight = 720, kPanelRow = 490;     // platform.h, as the next two
const uint32_t* loading_picture(bool* changed);
void loading_picture_free();
}

namespace {
    bool g_done = false;
    float g_percent = 0.0f;

    // One of the two pictures as a texture. `from_row`: the rows from there on are new.
    struct Picture {
        GLuint texture = 0, source = 0;

        void draw(const uint32_t* pixels, int from_row, int width, int height) {
            constexpr int kWidth = bar::nx::kPictureWidth, kHeight = bar::nx::kPictureHeight;
            if (texture == 0 || from_row < kHeight) {
                const uint32_t bound = bar::nx::gl_bound_texture();
                GLint alignment = 4;
                glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                if (texture == 0) {
                    glGenTextures(1, &texture);
                    glBindTexture(GL_TEXTURE_2D, texture);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kWidth, kHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                    glGenFramebuffers(1, &source);
                    glBindFramebuffer(GL_READ_FRAMEBUFFER, source);
                    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
                } else {
                    glBindTexture(GL_TEXTURE_2D, texture);
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, from_row, kWidth, kHeight - from_row, GL_RGBA, GL_UNSIGNED_BYTE,
                                    pixels + (size_t)from_row * kWidth);
                }
                glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
                glBindTexture(GL_TEXTURE_2D, bound);
            }
            glDisable(GL_SCISSOR_TEST);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, source);
            glBlitFramebuffer(0, 0, kWidth, kHeight, 0, height, width, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
    } g_notice, g_loading;

    void clear_rect(int x, int y, int w, int h, float r, float g, float b) {
        glScissor(x, y, w, h);
        glClearColor(r, g, b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }

    // The picture with the tips, and the bar to the right of "Loading".
    void draw_bar(float percent, int width, int height) {
        bool changed = false;
        const uint32_t* pixels = bar::nx::loading_picture(&changed);
        g_loading.draw(pixels, changed ? bar::nx::kPanelRow : bar::nx::kPictureHeight, width, height);
        glEnable(GL_SCISSOR_TEST);
        const int x = width * 380 / 1280, bar_width = width * (1280 - 72) / 1280 - x, bar_height = height / 90;
        const int y = height * (720 - 690) / 720;       // the window's row 0 is at the bottom
        clear_rect(x, y, bar_width, bar_height, 0.30f, 0.30f, 0.32f);
        const int filled = (int)((float)bar_width * percent / 100.0f);
        if (filled > 0) {
            clear_rect(x, y, filled, bar_height, 0.98f, 0.78f, 0.12f);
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
        g_notice.draw(notice, bar::nx::kPictureHeight, width, height);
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
    if (!g_done) {
        g_done = true;
        loading_picture_free();
    }
}
