// platform/gliden64_glue.cpp - the few calls into GLideN64 internals the port makes. Compiled as
// part of the GLideN64 library so it sees GLideN64's private headers.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "Combiner.h"
#include "Config.h"
#include "DisplayWindow.h"
#include "FrameBuffer.h"
#include "RSP.h"
#include "Textures.h"
#include "VI.h"
#include "gDP.h"
#include "hd_pack.h"
#include "platform_filters.h"
#include "scene_pass.h"
#include "Graphics/Context.h"
#include "Graphics/OpenGLContext/GLFunctions.h"

namespace bar::nx {
void save_gliden64_shaders();
void log_gliden64_info(double rom_open_ms);
void set_gliden64_aspect(int aspect);
void set_gliden64_hud_anchor(bool on, bool battle, bool race43);
void set_gliden64_blend(float t);
void set_gliden64_resolution(int factor);
void show_gliden64_again();
void use_hd_textures(bool on, const std::string& path);
int sample_picture_lit_percent();
uint32_t gliden64_dl_position(uint32_t* stack);
void begin_gliden64_scene(bool cracks, int antialias);
void end_gliden64_scene();
void loading_done();
void gl_batch_end_list();
void query_sun(const FrameBuffer& buffer, float squeeze);
void gl_batch_measure_uploads();
}

// g_barHudAnchor is in GraphicsDrawer.cpp (patch): while set, GLideN64 pins the race HUD to the side
// edges in adjust mode instead of centring it.
extern bool g_barHudAnchor, g_barBattle, g_barRace43;
// Textures.cpp (patch): the number of the display list being drawn.
extern u32 g_barDisplayList;

// Called on the gfx thread before UpdateScreen. DisplayWindow::setAspectNow comes from the patch.
void bar::nx::set_gliden64_aspect(int aspect) {
    dwnd().setAspectNow(static_cast<u32>(aspect));
}

// Called on the gfx thread before UpdateScreen, once per step of the animated 4:3 <-> 16:9 change.
// DisplayWindow::setAdjustBlend comes from the patch; 0 is plain 4:3.
void bar::nx::set_gliden64_blend(float t) {
    dwnd().setAdjustBlend(t);
}

// Called on the gfx thread before UpdateScreen. Combiners and textures do not depend on the scale, so
// nothing is compiled or loaded again. FrameBufferList::setScaleChanged comes from the patch.
void bar::nx::set_gliden64_resolution(int factor) {
    config.frameBufferEmulation.nativeResFactor = static_cast<u32>(factor);
    config.validate();
    frameBufferList().setScaleChanged();
}

// Called on the gfx thread before UpdateScreen: the same picture once more, for the menu over it. GLideN64 presents
// only when the game has moved to another framebuffer. Not -1, which it takes for "never presented".
void bar::nx::show_gliden64_again() {
    if (VI.lastOrigin != static_cast<u32>(-1)) {
        VI.lastOrigin = 1;
    }
}

// Called on the gfx thread before every UpdateScreen, between two display lists: with or without the HD textures from
// now on. GLideN64's cache forgets what it has; the pack's own textures stay in video memory.
void bar::nx::use_hd_textures(bool on, const std::string& path) {
    if (hd_pack_use(on, path)) {
        textureCache().clear();
        std::printf("[bar-nx] HD textures: %s\n", on ? "on" : "off");
    }
}

// Called on the gfx thread before every UpdateScreen.
void bar::nx::set_gliden64_hud_anchor(bool on, bool battle, bool race43) {
    g_barHudAnchor = on;
    g_barBattle = battle;
    g_barRace43 = race43;
}

// Called on the gfx thread (from the buffer swap), where the OpenGL context is current.
// CombinerInfo::saveShadersStorageIfChanged() comes from port/switch/patches/gliden64-switch.patch.
// Each save is logged with its duration: a console report of the picture freezing for about 5 s in
// a race (2026-12-19) came from a build that saved here without saying so.
// Not before GLideN64 has finished starting: it swaps buffers while it compiles the stored
// combiners (its progress screen), and a save from that swap wrote the list as loaded so far (console
// 2026-12-20: "shader storage saved: 52 combiners" before "71 combiners compiled"), so a close in the
// middle of a start lost keys.
static bool g_gliden64_started = false;

void bar::nx::save_gliden64_shaders() {
    if (!g_gliden64_started) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    if (!CombinerInfo::get().saveShadersStorageIfChanged()) {
        return;
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("[bar-nx] shader storage saved: %zu combiners in %.1f ms\n", CombinerInfo::get().combinerCount(), ms);
}

// Called on the gfx thread once RomOpen returned: which OpenGL the console's Mesa gives, and how
// long GLideN64 took to start, which includes compiling every combiner of the shader storage.
void bar::nx::log_gliden64_info(double rom_open_ms) {
    g_gliden64_started = true;
    const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const char* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    std::printf("[bar-nx] OpenGL %s (%s)\n", version ? version : "?", renderer ? renderer : "?");
    std::printf("[bar-nx] GLideN64 started in %.0f ms, %zu combiners compiled (shader storage and base)%s\n", rom_open_ms,
                CombinerInfo::get().combinerCount(),
                graphics::Context::ShaderProgramBinary ? " (program binaries)" : " (keys only)");
    GLint binaryFormats = 0;
    glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &binaryFormats);
    gl_batch_measure_uploads();
    hd_pack_ready();
    std::printf("[bar-nx] driver: %d program binary formats\n", static_cast<int>(binaryFormats));
}

// Called on the gfx thread right before a present, every few seconds: the share of pixels on the
// middle row of the frame about to be shown that are not black. A console report of a black screen
// with the game running (2026-12-20) could not tell a black picture from no picture; this can.
int bar::nx::sample_picture_lit_percent() {
    const int width = static_cast<int>(dwnd().getScreenWidth());
    const int height = static_cast<int>(dwnd().getScreenHeight());
    if (width <= 0 || height <= 0 || width > 4096) {
        return -1;
    }
    GLint readFb = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFb);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, finished_picture());
    static uint8_t row[4096 * 4];
    glReadPixels(0, height / 2, width, 1, GL_RGBA, GL_UNSIGNED_BYTE, row);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(readFb));
    int lit = 0;
    for (int x = 0; x < width; x++) {
        if (row[x * 4] + row[x * 4 + 1] + row[x * 4 + 2] > 24) {
            lit++;
        }
    }
    return lit * 100 / width;
}

// Called from GLideN64's log callback on the gfx thread, while the interpreter is mid-list. The
// position already points past the command being executed (RSP.cpp advances it first).
uint32_t bar::nx::gliden64_dl_position(uint32_t* stack) {
    const uint32_t depth = RSP.PCi < 18 ? RSP.PCi : 17;
    for (uint32_t i = 0; i <= depth; i++) {
        stack[i] = RSP.PC[i];
    }
    return depth;
}

// ---- The passes over the finished 3D scene -----------------------------------------------------------
// The crack fill and the anti-aliasing work on the scene alone, so they have to run between its last
// triangle and the first thing of the 2D layer. GraphicsDrawer (patch) says before each draw what it is.
// Orders measured in the menus, the races and the intro (BAR_DBG_DRAWS=1 prints one display list in 30):
//     race with fog   fill 3D depth-rectangles rectangles         race   fill 3D rectangles
//     intro           fill 3D fill (the black bars)               menu   fill rectangles 3D rectangles
// The fog's rectangles read the depth buffer and belong to the scene.
enum BarDraw { BAR_DRAW_SCENE, BAR_DRAW_FLAT, BAR_DRAW_FILL, BAR_DRAW_RECT, BAR_DRAW_DEPTH_RECT };

namespace {
    bool g_cracks = false;
    int g_antialias = 0;
    struct Scene {
        bool pending = false;       // drawn, and the passes have not run over it
        bool over_2d = false;       // 2D drawn before it, other than fills
        u32 address = 0;
        gDPScissor scissor{};
        bar::nx::Region region, done;
    } g_scene;

    // The GL scissor box is still that of the scene's last draw: its place on the framebuffer.
    void grow_region() {
        GLint box[4] = {};
        glGetIntegerv(GL_SCISSOR_BOX, box);
        bar::nx::Region& r = g_scene.region;
        const bar::nx::Region now{box[0], box[1], box[0] + box[2], box[1] + box[3]};
        r = r.empty() ? now
                      : bar::nx::Region{std::min(r.left, now.left), std::min(r.top, now.top),
                                        std::max(r.right, now.right), std::max(r.bottom, now.bottom)};
    }

    // BAR_DBG_SCENE=<folder>: the finished 3D scene without the 2D layer, at the resolution it is drawn in, as a PPM
    // every BAR_DBG_SCENE_EVERY seconds (1). The start-up picture was made from these (scripts/make-loading-art.py).
    void dump_scene(const FrameBuffer& buffer) {
        static const char* const folder = std::getenv("BAR_DBG_SCENE");
        if (folder == nullptr) {
            return;
        }
        static const char* const every = std::getenv("BAR_DBG_SCENE_EVERY");
        static const auto start = std::chrono::steady_clock::now();
        static double next = 0.0;
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (now < next) {
            return;
        }
        next = now + (every != nullptr ? std::atof(every) : 1.0);
        const int width = buffer.m_pTexture->width, height = buffer.m_pTexture->height;
        std::vector<uint8_t> pixels((size_t)width * height * 4);
        GLint read = 0, alignment = 4;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
        glGetIntegerv(GL_PACK_ALIGNMENT, &alignment);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(buffer.m_FBO));
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        glPixelStorei(GL_PACK_ALIGNMENT, alignment);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(read));
        char name[64];
        std::snprintf(name, sizeof(name), "/scene_%07.2f.ppm", now);
        if (std::FILE* file = std::fopen((std::string(folder) + name).c_str(), "wb")) {
            std::fprintf(file, "P6\n%d %d\n255\n", width, height);
            for (size_t i = 0; i < (size_t)width * height; i++) {
                std::fwrite(&pixels[i * 4], 1, 3, file);
            }
            std::fclose(file);
        }
    }

    void run_passes() {
        const FrameBuffer* buffer = frameBufferList().getCurrent();
        if (buffer == nullptr || buffer->m_isDepthBuffer || buffer->m_startAddress != g_scene.address ||
            buffer->m_pTexture == nullptr) {
            return;   // something else is being drawn: later, or at the end of the list
        }
        g_scene.pending = false;
        bar::nx::Region r = g_scene.region;
        g_scene.region = {};
        r.left = std::max(r.left, 0);
        r.top = std::max(r.top, 0);
        r.right = std::min<int>(r.right, buffer->m_pTexture->width);
        r.bottom = std::min<int>(r.bottom, buffer->m_pTexture->height);
        // A 3D piece of the 2D layer, over a scene that is done: twice would blur the layer. Two
        // players' pictures only share an edge.
        const bar::nx::Region& d = g_scene.done;
        if (r.empty() || buffer->m_width != 320 ||
            (std::min(r.right, d.right) - std::max(r.left, d.left) > (r.right - r.left) / 8 &&
             std::min(r.bottom, d.bottom) - std::max(r.top, d.top) > (r.bottom - r.top) / 8)) {
            return;
        }
        g_scene.done = r;
        bar::nx::query_sun(*buffer, dwnd().isAdjustScreen() ? dwnd().getAdjustScale() : 1.0f);
        if (g_cracks) {
            bar::nx::fill_cracks(*buffer, r);
        }
        if (g_antialias > 0) {
            bar::nx::anti_alias(*buffer, r, g_scene.over_2d, g_antialias);
        }
        dump_scene(*buffer);
    }

    // BAR_DBG_DRAWS=1.
    std::string g_order;
    int g_order_kind = -1, g_order_count = 0;
    bool trace_draws() {
        static const bool on = std::getenv("BAR_DBG_DRAWS") != nullptr;
        return on;
    }
    void trace_end() {
        static const char* const names[] = {"3D", "flat", "fill", "rect", "depth-rect"};
        if (g_order_kind >= 0) {
            g_order += std::string(names[g_order_kind]) + "x" + std::to_string(g_order_count) + " ";
        }
        g_order_kind = -1;
        g_order_count = 0;
    }
}

void barBeforeDraw(int kind) {
    if (trace_draws()) {
        if (kind != g_order_kind) {
            trace_end();
            g_order_kind = kind;
        }
        g_order_count++;
    }
    if (kind != BAR_DRAW_FILL) {
        bar::nx::loading_done();
    }
    if (kind == BAR_DRAW_SCENE) {
        if (!g_scene.pending) {
            const FrameBuffer* buffer = frameBufferList().getCurrent();
            g_scene.pending = true;
            g_scene.address = buffer != nullptr ? buffer->m_startAddress : 0;
            g_scene.scissor = gDP.scissor;
        } else if (gDP.scissor.ulx != g_scene.scissor.ulx || gDP.scissor.uly != g_scene.scissor.uly ||
                   gDP.scissor.lrx != g_scene.scissor.lrx || gDP.scissor.lry != g_scene.scissor.lry) {
            grow_region();
            g_scene.scissor = gDP.scissor;
        }
    } else if (!g_scene.pending) {
        g_scene.over_2d |= kind == BAR_DRAW_RECT || kind == BAR_DRAW_FLAT;
    } else if (kind != BAR_DRAW_DEPTH_RECT) {
        grow_region();
        run_passes();
    }
}

void bar::nx::begin_gliden64_scene(bool cracks, int antialias) {
    g_cracks = cracks;
    g_antialias = antialias;
    g_scene = {};
    g_barDisplayList++;
}

void bar::nx::end_gliden64_scene() {
    if (g_scene.pending) {
        grow_region();
        run_passes();
    }
    gl_batch_end_list();
    if (trace_draws()) {
        static int lists = 0;
        trace_end();
        if (lists++ % 30 == 0) {
            std::printf("[bar-nx] draws: %s\n", g_order.c_str());
        }
        g_order.clear();
    }
}
