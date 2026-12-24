// platform/scene_pass.h - what the port's two full-picture passes over a frame's 3D scene share
// (crack_fill.cpp, anti_alias.cpp). Raw OpenGL inside the GLideN64 library: GLideN64 caches the GL
// state, so everything a pass changes has to be put back.
#pragma once

#include <cstdio>

#include "FrameBuffer.h"
#include "Graphics/OpenGLContext/GLFunctions.h"

namespace bar::nx {

uint32_t gl_bound_texture();        // gl_batch.cpp

// Pixels of the framebuffer's texture; row 0 is the top of the picture.
struct Region {
    int left = 0, top = 0, right = 0, bottom = 0;
    bool empty() const { return right <= left || bottom <= top; }
};

// A frame's scene is complete in `region` and its 2D layer not yet drawn; on the gfx thread.
void fill_cracks(const FrameBuffer& buffer, const Region& region);
// `over_2d`: something 2D is behind the scene (a menu). Only what has depth, and its edges, changes. `level`: 1 low, 2 medium, 3 high.
void anti_alias(const FrameBuffer& buffer, const Region& region, bool over_2d, int level);

namespace pass {
    // One triangle over the whole viewport.
    inline const char* const kVertex = R"(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID & 1) * 4 - 1, (gl_VertexID & 2) * 2 - 1);
    gl_Position = vec4(p, 0.0, 1.0);
}
)";

    inline GLuint compile(GLenum type, const char* source, const char* what) {
        const GLuint shader = glCreateShader(type);
        glShaderSource(shader, 1, &source, nullptr);
        glCompileShader(shader);
        GLint ok = 0;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (ok == 0) {
            char log[512] = {};
            glGetShaderInfoLog(shader, sizeof(log) - 1, nullptr, log);
            std::fprintf(stderr, "[bar-nx] %s: shader not compiled: %s\n", what, log);
            glDeleteShader(shader);
            return 0;
        }
        return shader;
    }

    inline GLuint link(const char* fragment_source, const char* what) {
        const GLuint vertex = compile(GL_VERTEX_SHADER, kVertex, what);
        const GLuint fragment = compile(GL_FRAGMENT_SHADER, fragment_source, what);
        GLuint program = 0;
        if (vertex != 0 && fragment != 0) {
            program = glCreateProgram();
            glAttachShader(program, vertex);
            glAttachShader(program, fragment);
            glLinkProgram(program);
            GLint ok = 0;
            glGetProgramiv(program, GL_LINK_STATUS, &ok);
            if (ok == 0) {
                std::fprintf(stderr, "[bar-nx] %s: program not linked\n", what);
                glDeleteProgram(program);
                program = 0;
            }
        }
        if (vertex != 0) glDeleteShader(vertex);
        if (fragment != 0) glDeleteShader(fragment);
        return program;
    }

    // Saves the state both passes change, sets what they need, and restores it.
    class State {
    public:
        State() {
            glGetIntegerv(GL_CURRENT_PROGRAM, &program);
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vertices);
            glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
            glGetIntegerv(GL_VIEWPORT, viewport);
            glGetIntegerv(GL_SCISSOR_BOX, box);
            glGetIntegerv(GL_BLEND, &blend);
            glGetIntegerv(GL_DEPTH_TEST, &depth_test);
            glGetIntegerv(GL_SCISSOR_TEST, &scissor);
            glGetIntegerv(GL_CULL_FACE, &cull);
            for (int i = 0; i < 2; i++) {
                glActiveTexture(GLenum(GL_TEXTURE0 + i));
                texture[i] = gl_bound_texture();    // not what OpenGL says: that is the driver's name, and binding it binds another texture
            }
        }
        void begin(const Region& region, int width, int height) const {
            glDisable(GL_BLEND);
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_CULL_FACE);
            glEnable(GL_SCISSOR_TEST);
            glScissor(region.left, region.top, region.right - region.left, region.bottom - region.top);
            glViewport(0, 0, width, height);
        }
        ~State() {
            for (int i = 0; i < 2; i++) {
                glActiveTexture(GLenum(GL_TEXTURE0 + i));
                glBindTexture(GL_TEXTURE_2D, texture[i]);
            }
            glActiveTexture(GLenum(unit));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(draw));
            glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(read));
            glBindVertexArray(GLuint(vertices));
            glUseProgram(GLuint(program));
            glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
            glScissor(box[0], box[1], box[2], box[3]);
            if (blend != 0) glEnable(GL_BLEND);
            if (depth_test != 0) glEnable(GL_DEPTH_TEST);
            if (cull != 0) glEnable(GL_CULL_FACE);
            if (scissor == 0) glDisable(GL_SCISSOR_TEST);
        }

    private:
        GLint program = 0, draw = 0, read = 0, vertices = 0, unit = 0, viewport[4] = {}, box[4] = {};
        GLint blend = 0, depth_test = 0, scissor = 0, cull = 0;
        GLuint texture[2] = {};
    };
}

}
