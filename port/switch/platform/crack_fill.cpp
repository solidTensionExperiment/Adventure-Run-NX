// platform/crack_fill.cpp - closes the hairline cracks between neighbouring pieces of road and ground.
//
// The tracks are built from pieces whose shared edges do not have the same vertices on both sides
// (T-junctions), so after rounding a row of single pixels between two pieces belongs to neither and
// shows the sky: thin, dashed, bluish lines that come and go on most tracks (console screenshots of
// 2026-12-22 in Coventry Cove; emulators have them too). The N64 hides them with the coverage bits of
// its anti-aliased picture (docs/SEAM_FIX_PLAN.md), which GLideN64 does not reproduce.
//
// Once the scene of a race's frame is drawn, one pass over the picture looks for exactly that: a pixel whose
// depth is still the cleared one (nothing but sky was drawn there), between two opposite neighbours at
// most 3 pixels apart that both belong to a surface seen from above - its depth falls steadily towards
// the bottom of the screen, which rules out trees, fences and signs, whose gaps are real - and that lie
// in the same plane. It gets the average of the two. Every other pixel is discarded, almost all after
// a single depth read.
//
// Walls have the same cracks (Inferno Isle, console and host 2026-12-23: upright lines of sky in the rock): wall() below.
//
// The picture is read and written in one pass: only sky pixels are written and only the others are
// read, which OpenGL allows with a texture barrier.
#include <cstdio>
#include <cstdlib>

#include "Config.h"
#include "DepthBuffer.h"
#include "FrameBuffer.h"
#include "Textures.h"
#include "scene_pass.h"

namespace {
    // Row 0 of the framebuffer textures is the top of the picture.
    const char* const kFragment = R"(#version 330 core
uniform sampler2D uColor;
uniform sampler2D uDepth;
uniform float uSteep;       // the least change of depth from one row to the next that counts as ground
uniform int uShow;          // 1 = paint what is filled (BAR_CRACK_SHOW)
out vec4 fragColor;
const float kSky = 0.99999;
ivec2 last;
float depth(ivec2 p) { return texelFetch(uDepth, clamp(p, ivec2(0), last), 0).r; }

// The depth at p and how fast it falls towards the bottom of the screen; false for sky.
bool surface(ivec2 p, out float z, out float fall) {
    z = depth(p);
    if (z >= kSky) return false;
    float above = depth(p - ivec2(0, 1)), below = depth(p + ivec2(0, 1));
    if (above >= kSky) {
        if (below >= kSky) return false;
        fall = z - below;
    } else {
        fall = below >= kSky ? above - z : (above - below) * 0.5;
    }
    return fall > uSteep;
}

bool fill(ivec2 p, ivec2 a, ivec2 b) {
    float za, zb, fa, fb;
    if (!surface(p + a, za, fa) || !surface(p + b, zb, fb)) return false;
    float fall = (fa + fb) * 0.5;
    if (max(fa, fb) > 4.0 * min(fa, fb)) return false;
    if (abs((za - zb) - fall * float(b.y - a.y)) > 3.0 * fall) return false;
    fragColor = vec4((texelFetch(uColor, p + a, 0).rgb + texelFetch(uColor, p + b, 0).rgb) * 0.5, 1.0);
    if (uShow != 0) fragColor = vec4(1.0, 0.0, 1.0, 1.0);
    return true;
}

// The same in a wall, where the depth need not fall towards the bottom: a gap one or two pixels wide along `d`, with
// four pixels of something on both sides, which are equally far away. Fences and thin leaves have no four in a row.
bool wall(ivec2 p, ivec2 d) {
    int a = depth(p - d) < kSky ? 1 : 2, b = depth(p + d) < kSky ? 1 : 2;
    if (a + b > 3) return false;
    float za = depth(p - d * a), zb = depth(p + d * b);
    if (za >= kSky || zb >= kSky || abs(za - zb) > 0.03 * (1.0 - max(za, zb))) return false;
    for (int i = 1; i < 4; i++) {
        if (depth(p - d * (a + i)) >= kSky || depth(p + d * (b + i)) >= kSky) return false;
    }
    int length = 1;                         // and it goes on as a line, which a hole between leaves does not
    for (int way = -1; way <= 1; way += 2) {
        ivec2 q = p, along = ivec2(-d.y, d.x) * way;
        for (int i = 0; i < 5; i++) {
            q += along;
            if (depth(q) < kSky) {
                if (depth(q - d) >= kSky) q -= d;
                else if (depth(q + d) >= kSky) q += d;
                else break;
            }
            length++;
        }
    }
    if (length < 6) return false;
    fragColor = vec4((texelFetch(uColor, p - d * a, 0).rgb + texelFetch(uColor, p + d * b, 0).rgb) * 0.5, 1.0);
    if (uShow != 0) fragColor = vec4(0.0, 1.0, 1.0, 1.0);
    return true;
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    if (texelFetch(uDepth, p, 0).r < kSky) discard;
    last = textureSize(uDepth, 0) - 1;
    if (any(lessThan(p, ivec2(2))) || any(greaterThan(p, last - 2))) discard;
    if (fill(p, ivec2(0, -1), ivec2(0, 1)) || fill(p, ivec2(-1, 0), ivec2(1, 0)) ||
        fill(p, ivec2(-1, -1), ivec2(1, 1)) || fill(p, ivec2(1, -1), ivec2(-1, 1)) ||
        fill(p, ivec2(0, -1), ivec2(0, 2)) || fill(p, ivec2(0, -2), ivec2(0, 1)) ||
        fill(p, ivec2(-1, 0), ivec2(2, 0)) || fill(p, ivec2(-2, 0), ivec2(1, 0))) return;
    if (wall(p, ivec2(1, 0)) || wall(p, ivec2(0, 1)) || wall(p, ivec2(1, 1)) || wall(p, ivec2(1, -1))) return;
    discard;
}
)";

    GLuint g_program = 0, g_framebuffer = 0, g_vertices = 0;
    GLint g_steep = -1, g_show = -1;
    bool g_failed = false;

    // With the program bound in the end.
    bool prepare() {
        if (g_program != 0) {
            glUseProgram(g_program);
            return true;
        }
        if (g_failed) {
            return false;
        }
        g_failed = true;
        if (ptrTextureBarrier == nullptr && ptrTextureBarrierNV == nullptr) {
            std::fprintf(stderr, "[bar-nx] crack fill: no texture barrier, off\n");
            return false;
        }
        const GLuint program = bar::nx::pass::link(kFragment, "crack fill");
        if (program == 0) {
            return false;
        }
        glGenFramebuffers(1, &g_framebuffer);
        glGenVertexArrays(1, &g_vertices);
        glUseProgram(program);
        glUniform1i(glGetUniformLocation(program, "uColor"), 0);
        glUniform1i(glGetUniformLocation(program, "uDepth"), 1);
        g_steep = glGetUniformLocation(program, "uSteep");
        g_show = glGetUniformLocation(program, "uShow");
        g_program = program;
        g_failed = false;
        return true;
    }

    void barrier() {
        if (ptrTextureBarrier != nullptr) glTextureBarrier();
        else glTextureBarrierNV();
    }
}

void bar::nx::fill_cracks(const FrameBuffer& buffer, const Region& region) {
    static const bool off = std::getenv("BAR_NO_CRACK_FILL") != nullptr;
    static const int show = std::getenv("BAR_CRACK_SHOW") != nullptr ? 1 : 0;
    if (off || g_failed || config.video.multisampling != 0 || buffer.m_pTexture == nullptr ||
        buffer.m_pDepthBuffer == nullptr) {
        return;
    }
    const CachedTexture* color = buffer.m_pTexture;
    const CachedTexture* depth = buffer.m_pDepthBuffer->m_pDepthBufferTexture;
    if (depth == nullptr || depth->width != color->width || depth->height != color->height) {
        return;
    }
    const pass::State state;
    if (!prepare()) {
        return;
    }
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, GLuint(depth->name));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, GLuint(color->name));

    // The colour alone: the depth buffer is only read.
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_framebuffer);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, GLuint(color->name), 0);
    glBindVertexArray(g_vertices);
    state.begin(region, color->width, color->height);
    // Flat ground falls by 1 / (focal length in pixels x height of the camera) a row, with the near
    // plane at 1: about 0.0016 / height at 320x240. A tenth of that for a camera 4 up.
    glUniform1f(g_steep, 0.00004f / buffer.m_scale);
    glUniform1i(g_show, show);
    barrier();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    barrier();
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
}
