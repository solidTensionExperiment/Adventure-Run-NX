// platform/screen_filter.cpp - "Shaders" in the port's menu: the finished picture as an old television shows it, or
// clearer than it is (HD Vivid); and Brightness and Contrast of More Options, which belong to the game alone, not to the
// console's screen.
//
// GLideN64 draws the finished picture into a texture instead of the window, and one draw takes it from there to the window,
// just before the port's menu goes on top and the picture is presented.
// Off by default and with both in the middle, and then it costs nothing. The N64's picture has 240 lines whatever the rendering resolution, so
// the lines here are those of a 320x240 picture filling the screen's height.
#include <cmath>
#include <cstdio>
#include <string>

#include "DisplayWindow.h"
#include "language.h"
#include "platform_filters.h"
#include "scene_pass.h"

namespace {
    // uKind: 1 PVM Monitor, 2 CRT TV, 3 Curved CRT, 4 Composite Video, 5 HD Vivid.
    const char* const kHead = R"(#version 330 core
uniform sampler2D uPicture;     // linear, clamped
uniform vec2 uSize;
uniform int uKind;
uniform vec2 uAdjust;           // the exponent of the brightness, and how much of an S the contrast is, -1 to 1
out vec4 fragColor;

// Black stays black and white stays white, so the bars beside a 4:3 picture do not turn grey and nothing is cut off.
vec3 adjust(vec3 c) {
    c = pow(clamp(c, 0.0, 1.0), vec3(uAdjust.x));
    return c + (c * c * (3.0 - 2.0 * c) - c) * uAdjust.y;
}
)";
    // Without a filter: a small program of its own, so that the first step in the menu does not wait for the big one.
    const char* const kPlain = R"(
void main() { fragColor = vec4(adjust(texelFetch(uPicture, ivec2(gl_FragCoord.xy), 0).rgb), 1.0); }
)";
    const char* const kFilters = R"(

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

// A studio monitor on RGB: each of the 240 lines is a beam of its own, wider where it is brighter, sharp from side to
// side, behind the fine upright wires of an aperture grille. No halo and no curve. Mixed as light, not as the numbers of it.
vec3 monitor(vec2 uv, vec2 pixel) {
    float y = uv.y * kLines, row = floor(y);
    vec2 px = 1.0 / uSize;
    vec3 sum = vec3(0.0);
    for (int i = -1; i <= 1; i++) {
        float centre = row + float(i) + 0.5;
        vec2 a = vec2(uv.x - px.x * 0.6, (centre - 0.2) / kLines), b = vec2(uv.x + px.x * 0.6, (centre + 0.2) / kLines);
        vec3 c = (at(a) + at(b) + at(vec2(a.x, b.y)) + at(vec2(b.x, a.y))) * 0.25;
        c = pow(c, vec3(2.2));
        vec3 d = (y - centre) / mix(vec3(0.27), vec3(0.45), sqrt(c));
        sum += c * exp(-0.5 * d * d);
    }
    return pow(stripes(sum, pixel.x, 0.30) * 1.38, vec3(1.0 / 2.2));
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
        c = monitor(uv, gl_FragCoord.xy);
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
    fragColor = vec4(adjust(c), 1.0);
}
)";

    struct Program { GLuint name = 0; GLint size = -1, kind = -1, adjust = -1; };
    Program g_programs[2];      // kPlain, kFilters
    GLuint g_target = 0, g_vertices = 0, g_picture = 0;
    int g_width = 0, g_height = 0;
    bool g_failed = false;
    bool g_waiting = false;     // the finished picture is in g_picture, not in the window

    // Five steps to each side: from about two thirds to one and a half times the brightness of the middle tones.
    float brightness_exponent() { return std::exp2(float(bar::nx::kPictureMiddle - bar::nx::brightness_now()) * 0.14f); }
    float contrast_curve() { return float(bar::nx::contrast_now() - bar::nx::kPictureMiddle) * 0.16f; }
    bool wanted() {
        return bar::nx::screen_filter_now() > 0 || bar::nx::brightness_now() != bar::nx::kPictureMiddle ||
               bar::nx::contrast_now() != bar::nx::kPictureMiddle;
    }
}

const char* bar::nx::screen_filter_name(int filter) {
    static const char* const kNames[kScreenFilters] = {"Off", "PVM Monitor", "CRT TV", "Curved CRT", "Composite Video", "HD Vivid"};
    static const char* const kNomes[kScreenFilters] = {"Desligado", "Monitor PVM", "TV de Tubo", "TV Curva", "Composto", "HD Vibrante"};
    static const char* const kNombres[kScreenFilters] = {"No", "Monitor PVM", "TV de Tubo", "TV Curva", "Compuesto", "HD Vibrante"};
    return in_language(kNames, kNomes, kNombres)[filter >= 0 && filter < kScreenFilters ? filter : 0];
}

// FrameBufferList::renderBuffer (GLideN64 patch) is about to draw the finished picture: where to, 0 = the window. With a
// filter it goes to a texture of the window's size, and the filter's draw is the only one into the window. Until 1.1.1 the
// window was drawn first and copied back with glBlitFramebuffer. Every picture was right in the host test, but on
// the console the menus had faults while they scroll: what is copied there may still be the picture before.
extern "C" uint32_t bar_nx_present_target() {
    g_waiting = false;
    const int width = static_cast<int>(dwnd().getScreenWidth()), height = static_cast<int>(dwnd().getScreenHeight());
    if (!wanted() || g_failed || width <= 0 || height <= 0) {
        return 0;
    }
    if (g_target == 0 || width != g_width || height != g_height) {
        GLint draw = 0, read = 0;
        const GLuint bound = bar::nx::gl_bound_texture();
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
        if (g_target == 0) {
            glGenFramebuffers(1, &g_target);
            glGenTextures(1, &g_picture);
        }
        g_width = width;
        g_height = height;
        glBindTexture(GL_TEXTURE_2D, g_picture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, bound);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_target);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_picture, 0);
        const bool complete = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(draw));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(read));
        if (!complete) {
            std::fprintf(stderr, "[bar-nx] screen filter: no framebuffer\n");
            g_failed = true;
            return 0;
        }
    }
    g_waiting = true;
    return g_target;
}

uint32_t bar::nx::finished_picture() {
    return g_waiting ? g_target : 0;
}

void bar::nx::draw_screen_filter(bool replaced) {
    if (!g_waiting) {
        return;
    }
    g_waiting = false;
    if (replaced) {
        return;
    }
    const int filter = screen_filter_now();
    const pass::State state;
    Program& program = g_programs[filter > 0 ? 1 : 0];
    if (program.name == 0) {
        program.name = pass::link((std::string(kHead) + (filter > 0 ? kFilters : kPlain)).c_str(), "screen filter");
        if (program.name == 0) {       // this one picture as it is, and from then on no filter
            g_failed = true;
            glDisable(GL_SCISSOR_TEST);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, g_target);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            glBlitFramebuffer(0, 0, g_width, g_height, 0, 0, g_width, g_height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            return;
        }
        if (g_vertices == 0) glGenVertexArrays(1, &g_vertices);
        glUseProgram(program.name);
        glUniform1i(glGetUniformLocation(program.name, "uPicture"), 0);
        program.size = glGetUniformLocation(program.name, "uSize");
        program.kind = glGetUniformLocation(program.name, "uKind");
        program.adjust = glGetUniformLocation(program.name, "uAdjust");
    }
    state.begin(Region{0, 0, g_width, g_height}, g_width, g_height);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_picture);
    glBindVertexArray(g_vertices);
    glUseProgram(program.name);
    glUniform2f(program.size, static_cast<float>(g_width), static_cast<float>(g_height));     // not there in kPlain: ignored
    glUniform1i(program.kind, filter);
    glUniform2f(program.adjust, brightness_exponent(), contrast_curve());
    glDrawArrays(GL_TRIANGLES, 0, 3);
}
