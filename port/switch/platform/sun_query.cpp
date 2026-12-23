// platform/sun_query.cpp - whether something stands in front of the sun. Compiled into the GLideN64 library.
//
// The game draws a glare and lens flares over a race when the sun is on the screen (its module "glare"). How bright they
// are it finds out on the N64 by reading 25 pixels around the sun in the depth buffer: the share that is still
// cleared, sky, is the share of the sun one sees. GLideN64 keeps the depth on the GPU, so the game read an empty
// buffer and saw the sun through hills and cave walls. Bringing the depth to memory every frame would make
// the CPU wait for the GPU. Instead the GPU counts the pixels that are still sky in the same place, with an occlusion
// query over a small square at the far end of the depth range, once the scene is drawn; the answer is fetched when it is
// there, a frame or two later. src/main/bar_frustum.cpp (bar_glare_visibility) gives it to the game.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include <EGL/egl.h>

#include "DepthBuffer.h"
#include "FrameBuffer.h"
#include "Textures.h"
#include "scene_pass.h"

namespace bar::nx {
    float sun_visibility(bool on_screen, float x, float y);
    void query_sun(const FrameBuffer& buffer, float squeeze);
}

namespace {
    const char* const kVertex = R"(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID & 1) * 4 - 1, (gl_VertexID & 2) * 2 - 1);
    gl_Position = vec4(p, 0.99998, 1.0);
}
)";
    const char* const kFragment = R"(#version 330 core
void main() {}
)";
    constexpr float kReach = 6.0f;          // the game's 25 points lie within 6 pixels of the sun

    std::atomic<bool> g_wanted{false};
    std::atomic<float> g_x{0.0f}, g_y{0.0f}, g_share{0.0f};

    // On the gfx thread.
    struct Query { GLuint name = 0; float pixels = 0.0f; bool sent = false; } g_queries[3];
    int g_next = 0;
    GLuint g_program = 0, g_vertices = 0;
    bool g_failed = false;

    // The driver's own functions, past gl_batch.cpp: it would hold the draw back until after the query.
    PFNGLGENQUERIESPROC gen_queries;
    PFNGLBEGINQUERYPROC begin_query;
    PFNGLENDQUERYPROC end_query;
    PFNGLGETQUERYOBJECTUIVPROC query_result;
    PFNGLDRAWARRAYSPROC draw_arrays;
    PFNGLCOLORMASKPROC color_mask;
    PFNGLGETBOOLEANVPROC get_booleans;
    template <typename F> bool load(F& function, const char* name) {
        function = reinterpret_cast<F>(eglGetProcAddress(name));
        return function != nullptr;
    }

    bool prepare() {
        if (g_program != 0 || g_failed) return g_program != 0;
        const bool loaded = load(gen_queries, "glGenQueries") && load(begin_query, "glBeginQuery") &&
                            load(end_query, "glEndQuery") && load(query_result, "glGetQueryObjectuiv") &&
                            load(draw_arrays, "glDrawArrays") && load(color_mask, "glColorMask") &&
                            load(get_booleans, "glGetBooleanv");
        const GLuint vertex = bar::nx::pass::compile(GL_VERTEX_SHADER, kVertex, "sun"),
                     fragment = bar::nx::pass::compile(GL_FRAGMENT_SHADER, kFragment, "sun");
        GLint ok = 0;
        if (loaded && vertex != 0 && fragment != 0) {
            g_program = glCreateProgram();
            glAttachShader(g_program, vertex);
            glAttachShader(g_program, fragment);
            glLinkProgram(g_program);
            glGetProgramiv(g_program, GL_LINK_STATUS, &ok);
        }
        if (ok == 0) {
            std::fprintf(stderr, "[bar-nx] sun: no program, its glare stays off\n");
            g_program = 0;
            g_failed = true;
            return false;
        }
        glGenVertexArrays(1, &g_vertices);
        for (Query& q : g_queries) gen_queries(1, &q.name);
        return true;
    }

    void collect() {
        for (int i = 0; i < 3; i++) {
            Query& q = g_queries[(g_next + i) % 3];       // the oldest first
            if (!q.sent) continue;
            GLuint ready = 0, passed = 0;
            query_result(q.name, GL_QUERY_RESULT_AVAILABLE, &ready);
            if (ready == 0) break;
            query_result(q.name, GL_QUERY_RESULT, &passed);
            q.sent = false;
            g_share.store(std::min(1.0f, float(passed) / q.pixels), std::memory_order_relaxed);
        }
    }
}

// On the game's thread. x and y in pixels of the N64's 320x240 picture, y from the top.
float bar::nx::sun_visibility(bool on_screen, float x, float y) {
    g_x.store(x, std::memory_order_relaxed);
    g_y.store(y, std::memory_order_relaxed);
    if (!on_screen) g_share.store(0.0f, std::memory_order_relaxed);
    g_wanted.store(on_screen, std::memory_order_relaxed);
    return g_share.load(std::memory_order_relaxed);
}

// A scene is complete in `buffer`. `squeeze`: 0.75 while the scene is drawn for 16:9, else 1.
void bar::nx::query_sun(const FrameBuffer& buffer, float squeeze) {
    if (!g_wanted.load(std::memory_order_relaxed) || buffer.m_pTexture == nullptr || buffer.m_pDepthBuffer == nullptr ||
        buffer.m_pDepthBuffer->m_pDepthBufferTexture == nullptr) {
        return;
    }
    const pass::State state;
    if (!prepare()) return;
    collect();
    Query& q = g_queries[g_next];
    if (q.sent) return;             // three on their way: the GPU is far behind
    const float scale = buffer.m_scale;
    const float x = (160.0f + (g_x.load(std::memory_order_relaxed) - 160.0f) * squeeze) * scale;
    const float y = g_y.load(std::memory_order_relaxed) * scale;
    const Region r{std::max(0, int(std::lround(x - kReach * squeeze * scale))), std::max(0, int(std::lround(y - kReach * scale))),
                   std::min<int>(buffer.m_pTexture->width, int(std::lround(x + kReach * squeeze * scale))),
                   std::min<int>(buffer.m_pTexture->height, int(std::lround(y + kReach * scale)))};
    if (r.empty()) return;

    GLint function = GL_LESS;
    GLboolean colour[4] = {}, depth = GL_TRUE;
    glGetIntegerv(GL_DEPTH_FUNC, &function);
    get_booleans(GL_DEPTH_WRITEMASK, &depth);
    get_booleans(GL_COLOR_WRITEMASK, colour);
    state.begin(r, buffer.m_pTexture->width, buffer.m_pTexture->height);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glUseProgram(g_program);
    glBindVertexArray(g_vertices);          // also sends the scene's last draw, if gl_batch.cpp still has it
    color_mask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    begin_query(GL_SAMPLES_PASSED, q.name);
    draw_arrays(GL_TRIANGLES, 0, 3);
    end_query(GL_SAMPLES_PASSED);
    color_mask(colour[0], colour[1], colour[2], colour[3]);
    glDepthFunc(GLenum(function));
    glDepthMask(depth);
    glDisable(GL_DEPTH_TEST);               // `state` puts back what was enabled
    q.pixels = float((r.right - r.left) * (r.bottom - r.top));
    q.sent = true;
    g_next = (g_next + 1) % 3;
}
