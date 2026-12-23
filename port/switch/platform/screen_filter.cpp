// platform/screen_filter.cpp - "Shaders" in the port's menu: the finished picture as an old television shows it, or
// clearer than it is (HD Vivid).
//
// One copy of the window and one draw over it, just before the port's menu goes on top and the picture is presented.
// Off by default, and then it costs nothing. The N64's picture has 240 lines whatever the rendering resolution, so
// the lines here are those of a 320x240 picture filling the screen's height.
#include <cstdio>

#include "DisplayWindow.h"
#include "platform_filters.h"
#include "scene_pass.h"

namespace {
    // uKind: 1 Scanlines, 2 CRT TV, 3 Curved CRT, 4 Composite Video, 5 HD Vivid.
    const char* const kFragment = R"(#version 330 core
uniform sampler2D uPicture;     // linear, clamped
uniform vec2 uSize;
uniform int uKind;
out vec4 fragColor;

const float kLines = 240.0, kPi = 3.14159265;

vec3 at(vec2 uv) { return textureLod(uPicture, uv, 0.0).rgb; }

// Dark between two lines, and bright lines wider than dark ones, as a tube's beam draws them.
vec3 lines(vec3 c, float y, float depth) {
    float wave = 0.5 - 0.5 * cos(y * kLines * 2.0 * kPi);
    float glow = dot(c, vec3(0.299, 0.587, 0.114));
    return c * (1.0 - depth * (1.0 - 0.45 * glow) * (1.0 - wave));
}

// Red, green and blue stripes, three pixels to a triad.
vec3 stripes(vec3 c, float x, float depth) {
    float k = mod(floor(x), 3.0);
    vec3 mask = vec3(1.0 - depth);
    if (k < 0.5) mask.r = 1.0; else if (k < 1.5) mask.g = 1.0; else mask.b = 1.0;
    return c * mask;
}

vec3 tube(vec2 uv, vec2 pixel) {
    vec2 px = 1.0 / uSize;
    vec3 c = at(uv) * 0.5 + (at(uv + vec2(px.x, 0.0)) + at(uv - vec2(px.x, 0.0))) * 0.25;
    vec3 halo = (at(uv + px * vec2(4.0, 3.0)) + at(uv + px * vec2(-4.0, 3.0)) + at(uv + px * vec2(4.0, -3.0)) + at(uv + px * vec2(-4.0, -3.0))) * 0.25;
    c += halo * halo * 0.16;
    c = stripes(lines(c, uv.y, 0.5), pixel.x, 0.22);
    return c * 1.32;
}

// For a modern screen instead of an old one: sharper edges, more depth in the middle tones, fuller colours.
vec3 vivid(vec2 uv) {
    vec2 px = 1.0 / uSize;
    vec3 c = at(uv), n = at(uv + vec2(0.0, px.y)), s = at(uv - vec2(0.0, px.y)), e = at(uv + vec2(px.x, 0.0)), w = at(uv - vec2(px.x, 0.0));
    // Sharpened by as much as the neighbours leave room for, so that letters get no bright rims (after AMD's CAS).
    vec3 low = min(c, min(min(n, s), min(e, w))), high = max(c, max(max(n, s), max(e, w)));
    vec3 k = -0.19 * sqrt(clamp(min(low, 1.0 - high) / max(high, 0.001), 0.0, 1.0));
    vec3 sharp = clamp((c + (n + s + e + w) * k) / (1.0 + 4.0 * k), 0.0, 1.0);
    // The difference to the wider surroundings, a little stronger where it is neither dark nor bright.
    const vec3 kLuma = vec3(0.299, 0.587, 0.114);
    vec2 r = px * 9.0;
    vec3 round = (at(uv + vec2(r.x, 0.0)) + at(uv - vec2(r.x, 0.0)) + at(uv + vec2(0.0, r.y)) + at(uv - vec2(0.0, r.y)) +
                  at(uv + r * 0.7) + at(uv - r * 0.7) + at(uv + r * vec2(0.7, -0.7)) + at(uv + r * vec2(-0.7, 0.7))) * 0.125;
    float y = dot(sharp, kLuma), middle = 4.0 * y * (1.0 - y);
    sharp += clamp(y - dot(round, kLuma), -0.15, 0.15) * 0.35 * middle;
    // Pale colours gain the most, strong ones nearly nothing.
    float strength = max(sharp.r, max(sharp.g, sharp.b)) - min(sharp.r, min(sharp.g, sharp.b));
    sharp = mix(vec3(dot(sharp, kLuma)), sharp, 1.0 + 0.35 * (1.0 - clamp(strength, 0.0, 1.0)));
    sharp = pow(clamp(sharp, 0.0, 1.0), vec3(0.90));
    return mix(sharp, sharp * sharp * (3.0 - 2.0 * sharp), 0.35);
}

void main() {
    vec2 uv = gl_FragCoord.xy / uSize;
    vec3 c;
    if (uKind == 1) {
        c = lines(at(uv), uv.y, 0.5) * 1.12;
    } else if (uKind == 2) {
        c = tube(uv, gl_FragCoord.xy);
    } else if (uKind == 3) {
        vec2 p = uv * 2.0 - 1.0;
        p *= 1.0 + vec2(0.030, 0.045) * p.yx * p.yx;
        vec2 bent = p * 0.5 + 0.5;
        vec2 edge = (1.0 - abs(p)) * uSize * 0.5;
        float inside = clamp(min(edge.x, edge.y) / 1.5, 0.0, 1.0);
        vec2 corner = max(vec2(28.0) - edge, 0.0);
        inside *= clamp(28.5 - length(corner), 0.0, 1.0);
        float shade = 1.0 - 0.22 * dot(p * p, p * p) * 0.5;
        c = tube(bent, gl_FragCoord.xy) * shade * inside;
    } else if (uKind == 4) {
        // Brightness has half the detail of the picture, colour a sixth, and both lag to the right.
        vec2 step = vec2(1.6 / uSize.x, 0.0);
        const mat3 kToYiq = mat3(0.299, 0.596, 0.211, 0.587, -0.274, -0.523, 0.114, -0.322, 0.312);
        vec3 near = kToYiq * at(uv) * 0.42 + kToYiq * at(uv - step) * 0.29 + kToYiq * at(uv + step) * 0.29;
        vec2 colour = vec2(0.0);
        for (int i = -3; i <= 3; i++) colour += (kToYiq * at(uv + step * (float(i) * 2.6 - 2.0))).yz * (1.0 - abs(float(i)) * 0.22);
        colour /= 4.36;
        // Dots that crawl nowhere: the leftover of the colour carrier where the colour changes.
        float line = floor(uv.y * kLines), carrier = sin((gl_FragCoord.x * 0.75 + line * 1.0) * kPi);
        float y = near.x + carrier * 0.10 * length(near.yz - colour);
        c = vec3(y + 0.956 * colour.x + 0.621 * colour.y, y - 0.272 * colour.x - 0.647 * colour.y, y - 1.106 * colour.x + 1.703 * colour.y);
        c = lines(c, uv.y, 0.16) * 1.03;
    } else {
        c = vivid(uv);
    }
    fragColor = vec4(clamp(c, 0.0, 1.0), 1.0);
}
)";

    GLuint g_program = 0, g_source = 0, g_vertices = 0, g_copy = 0;
    GLint g_size = -1, g_kind = -1;
    int g_width = 0, g_height = 0;
    bool g_failed = false;
}

const char* bar::nx::screen_filter_name(int filter) {
    static const char* const kNames[kScreenFilters] = {"Off", "Scanlines", "CRT TV", "Curved CRT", "Composite Video", "HD Vivid"};
    return kNames[filter >= 0 && filter < kScreenFilters ? filter : 0];
}

void bar::nx::draw_screen_filter() {
    const int filter = screen_filter_now();
    if (filter <= 0 || g_failed) {
        return;
    }
    const int width = static_cast<int>(dwnd().getScreenWidth()), height = static_cast<int>(dwnd().getScreenHeight());
    if (width <= 0 || height <= 0) {
        return;
    }
    const pass::State state;
    if (g_program == 0) {
        g_program = pass::link(kFragment, "screen filter");
        g_failed = g_program == 0;
        if (g_failed) return;
        glGenFramebuffers(1, &g_source);
        glGenVertexArrays(1, &g_vertices);
        glGenTextures(1, &g_copy);
        glUseProgram(g_program);
        glUniform1i(glGetUniformLocation(g_program, "uPicture"), 0);
        g_size = glGetUniformLocation(g_program, "uSize");
        g_kind = glGetUniformLocation(g_program, "uKind");
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_copy);
    if (width != g_width || height != g_height) {
        g_width = width;
        g_height = height;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_source);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_copy, 0);
    glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    state.begin(Region{0, 0, width, height}, width, height);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBindVertexArray(g_vertices);
    glUseProgram(g_program);
    glUniform2f(g_size, static_cast<float>(width), static_cast<float>(height));
    glUniform1i(g_kind, filter);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}
