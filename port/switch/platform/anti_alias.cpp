// platform/anti_alias.cpp - smooths the stair-stepped edges of the 3D scene.
//
// The N64 anti-aliases its picture with the coverage of each pixel, which GLideN64 does not reproduce,
// so edges were hard at every resolution. This is a pass over the finished scene in the manner of
// FXAA (Timothy Lottes, 2009): where the brightness changes sharply it finds the direction and the
// ends of the edge and moves the pixel's sample towards the other side by how far along the step it
// is; and it softens single stray pixels a little. At medium strength edges below an eighth of the local
// brightness are left alone, and textures keep their detail. Low takes only the strong edges and hardly touches
// single pixels; high takes fainter ones too and follows long, nearly level edges further.
//
// It runs before the 2D layer is drawn (gliden64_glue.cpp), so the speed, the lap times and the menu
// texts stay sharp, and in the same pixels as the scene: one copy of the picture and one draw,
// whatever the resolution. Not multisampling: the fog and the crack fill read the depth buffer as one
// value for each pixel, and textures with holes (fences, trees) would keep their steps.
#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "Config.h"
#include "DepthBuffer.h"
#include "FrameBuffer.h"
#include "Textures.h"
#include "scene_pass.h"

namespace {
    const char* const kFragment = R"(#version 330 core
uniform sampler2D uColor;   // linear, clamped
uniform sampler2D uDepth;
uniform int uMask;          // 1 = only where the scene has depth, and one pixel around it
uniform int uShow;          // 1 = paint what changes (BAR_AA_SHOW=1)
uniform float uSubpixel;
uniform vec2 uLeast;         // the smallest edge: a share of the brightness around it, and at least so much
uniform int uSteps;
out vec4 fragColor;

const float kSky = 0.99999;

float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
float at(vec2 uv) { return luma(textureLod(uColor, uv, 0.0).rgb); }

bool covered(ivec2 p) {
    ivec2 last = textureSize(uDepth, 0) - 1;
    float z = texelFetch(uDepth, p, 0).r;
    z = min(z, texelFetch(uDepth, clamp(p + ivec2(1, 0), ivec2(0), last), 0).r);
    z = min(z, texelFetch(uDepth, clamp(p - ivec2(1, 0), ivec2(0), last), 0).r);
    z = min(z, texelFetch(uDepth, clamp(p + ivec2(0, 1), ivec2(0), last), 0).r);
    z = min(z, texelFetch(uDepth, clamp(p - ivec2(0, 1), ivec2(0), last), 0).r);
    return z < kSky;
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec2 px = 1.0 / vec2(textureSize(uColor, 0));
    vec2 uv = gl_FragCoord.xy * px;
    vec4 center = texelFetch(uColor, p, 0);
    float m = luma(center.rgb);
    float n = at(uv + vec2(0.0, -px.y)), s = at(uv + vec2(0.0, px.y));
    float w = at(uv + vec2(-px.x, 0.0)), e = at(uv + vec2(px.x, 0.0));
    float hi = max(m, max(max(n, s), max(w, e))), lo = min(m, min(min(n, s), min(w, e)));
    float range = hi - lo;
    if (range < max(uLeast.y, hi * uLeast.x)) discard;
    if (uMask != 0 && !covered(p)) discard;

    float nw = at(uv - px), se = at(uv + px);
    float ne = at(uv + vec2(px.x, -px.y)), sw = at(uv + vec2(-px.x, px.y));

    // How much the pixel stands out from its neighbourhood.
    float around = (2.0 * (n + s + w + e) + nw + ne + sw + se) / 12.0;
    float stray = smoothstep(0.0, 1.0, clamp(abs(around - m) / range, 0.0, 1.0));
    float subpixel = stray * stray * uSubpixel;

    // Along the edge, and across it towards the steeper side.
    float rows = abs(nw + sw - 2.0 * w) + 2.0 * abs(n + s - 2.0 * m) + abs(ne + se - 2.0 * e);
    float columns = abs(nw + ne - 2.0 * n) + 2.0 * abs(w + e - 2.0 * m) + abs(sw + se - 2.0 * s);
    bool horizontal = rows >= columns;
    float before = horizontal ? n : w, after = horizontal ? s : e;
    vec2 across = horizontal ? vec2(0.0, px.y) : vec2(px.x, 0.0);
    vec2 along = horizontal ? vec2(px.x, 0.0) : vec2(0.0, px.y);
    float slope = max(abs(before - m), abs(after - m));
    if (abs(before - m) >= abs(after - m)) {
        across = -across;
        after = before;
    }
    float middle = 0.5 * (after + m), end = 0.25 * slope;

    // To both ends of the edge, in growing steps.
    const float kSteps[12] = float[12](1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 3.0, 4.0, 8.0, 8.0, 8.0, 8.0);
    vec2 a = uv + across * 0.5, b = a;
    float da = 0.0, db = 0.0, la = 0.0, lb = 0.0;
    bool enda = false, endb = false;
    for (int i = 0; i < uSteps && !(enda && endb); i++) {
        if (!enda) {
            da += kSteps[i];
            la = at(a - along * da) - middle;
            enda = abs(la) >= end;
        }
        if (!endb) {
            db += kSteps[i];
            lb = at(b + along * db) - middle;
            endb = abs(lb) >= end;
        }
    }
    bool nearer = da < db;
    float reach = nearer ? la : lb;
    float shift = 0.0;
    if ((reach < 0.0) != (m - middle < 0.0)) shift = 0.5 - min(da, db) / (da + db);
    shift = max(shift, subpixel);
    if (shift <= 0.0) discard;
    fragColor = vec4(textureLod(uColor, uv + across * shift, 0.0).rgb, center.a);
    if (uShow != 0) fragColor = vec4(1.0, 1.0 - 2.0 * shift, 0.0, 1.0);
}
)";

    GLuint g_program = 0, g_target = 0, g_copy_target = 0, g_vertices = 0, g_copy = 0;
    GLint g_mask = -1, g_show = -1, g_subpixel = -1, g_least = -1, g_steps = -1;

    // `subpixel` at 320x240 and above it: there a texture's detail is as small as a stair step, so single pixels are softened less.
    struct Level { float threshold, dark, subpixel_native, subpixel; int steps; };
    constexpr Level kLevels[3] = {{0.25f, 0.08f, 0.15f, 0.25f, 6}, {0.125f, 0.04f, 0.35f, 0.6f, 9}, {0.063f, 0.025f, 0.5f, 0.85f, 12}};
    int g_copy_width = 0, g_copy_height = 0;
    bool g_failed = false;

    // Leaves the copy's texture bound to the active unit.
    void size_copy(int width, int height) {
        if (g_copy == 0) {
            glGenTextures(1, &g_copy);
        }
        glBindTexture(GL_TEXTURE_2D, g_copy);
        if (width == g_copy_width && height == g_copy_height) {
            return;
        }
        g_copy_width = width;
        g_copy_height = height;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        std::printf("[bar-nx] anti-aliasing: %dx%d\n", width, height);
    }

    bool prepare() {
        if (g_program == 0 && !g_failed) {
            g_program = bar::nx::pass::link(kFragment, "anti-aliasing");
            g_failed = g_program == 0;
            if (!g_failed) {
                glGenFramebuffers(1, &g_target);
                glGenFramebuffers(1, &g_copy_target);
                glGenVertexArrays(1, &g_vertices);
                glUseProgram(g_program);
                glUniform1i(glGetUniformLocation(g_program, "uColor"), 0);
                glUniform1i(glGetUniformLocation(g_program, "uDepth"), 1);
                g_mask = glGetUniformLocation(g_program, "uMask");
                g_show = glGetUniformLocation(g_program, "uShow");
                g_subpixel = glGetUniformLocation(g_program, "uSubpixel");
                g_least = glGetUniformLocation(g_program, "uLeast");
                g_steps = glGetUniformLocation(g_program, "uSteps");
            }
        }
        return g_program != 0;
    }
}

void bar::nx::anti_alias(const FrameBuffer& buffer, const Region& region, bool over_2d, int level) {
    static const int show = std::getenv("BAR_AA_SHOW") != nullptr ? std::atoi(std::getenv("BAR_AA_SHOW")) : 0;
    if (g_failed || config.video.multisampling != 0 || buffer.m_pTexture == nullptr) {
        return;
    }
    const CachedTexture* color = buffer.m_pTexture;
    const CachedTexture* depth =
        buffer.m_pDepthBuffer != nullptr ? buffer.m_pDepthBuffer->m_pDepthBufferTexture : nullptr;
    if (depth != nullptr && (depth->width != color->width || depth->height != color->height)) {
        depth = nullptr;
    }
    if (over_2d && depth == nullptr) {
        return;
    }
    const pass::State state;
    if (!prepare()) {
        return;
    }
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, depth != nullptr ? GLuint(depth->name) : 0);
    glActiveTexture(GL_TEXTURE0);
    size_copy(color->width, color->height);

    glDisable(GL_SCISSOR_TEST);   // the copy too would stop at it
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_target);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, GLuint(color->name), 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_copy_target);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_copy, 0);
    glBlitFramebuffer(0, 0, color->width, color->height, 0, 0, color->width, color->height, GL_COLOR_BUFFER_BIT, GL_NEAREST);

    Region place = region;
    if (show == 2) {
        place.right = std::min(place.right, color->width / 2);   // the left half, to compare
    }
    state.begin(place, color->width, color->height);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_target);
    glBindVertexArray(g_vertices);
    glUseProgram(g_program);
    glUniform1i(g_mask, over_2d ? 1 : 0);
    glUniform1i(g_show, show == 1 ? 1 : 0);
    const Level& how = kLevels[std::clamp(level, 1, 3) - 1];
    glUniform1f(g_subpixel, buffer.m_scale < 1.5f ? how.subpixel_native : how.subpixel);
    glUniform2f(g_least, how.threshold, how.dark);
    glUniform1i(g_steps, how.steps);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
}
