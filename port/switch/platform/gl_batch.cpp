// platform/gl_batch.cpp - one layer between GLideN64 and the OpenGL driver: draws that follow each other
// without a change of state become one, calls that change nothing are dropped, and every call is counted
// and timed for bar.log.
//
// On the console a race's frame spends 20 to 37 ms in ProcessDList() whatever the resolution (bar.log of
// 2026-12-22, 1x, 2x and 3x alike): the time goes to the CPU side of the draws, GLideN64's and Mesa's, not to
// pixels. Mesa checks and sends its whole state at a draw, so fewer draws is what helps.
//
// GLideN64 calls OpenGL through a table of pointers (GLFunctions.cpp). barHookGLFunctions(), at the end of
// initGLFunctions() (patch), puts a function of this file in front of each. A draw is kept back; the next
// one joins it if nothing in between reached the driver. Any other call sends what is kept first, so the
// order OpenGL sees is the order GLideN64 asked for, and no rule about GLideN64's state is needed here.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <tuple>
#include <vector>

#include "Graphics/OpenGLContext/GLFunctions.h"
#include "hd_pack.h"
#ifndef __SWITCH__
#include "../hosttest/bc7_host.h"
#endif

namespace bar::nx {
void gl_batch_flush();
void gl_batch_end_list();
void gl_batch_measure_uploads();
void gl_batch_report(uint32_t frames);
uint32_t gl_bound_texture();
double gl_batch_ms();
}

namespace {
    // Every function GLideN64 loads for desktop OpenGL and calls while it runs. K: what the call means for
    // the draws kept back. Q = asks or creates, touches no draw. S = changes state: they go first.
#define BAR_GL_FUNCTIONS(F) \
    F(BlendFunc, S) F(PixelStorei, S) F(ClearColor, S) F(CullFace, S) F(DepthFunc, S) F(DepthMask, S) \
    F(Disable, S) F(Enable, S) F(PolygonOffset, S) F(Scissor, S) F(Viewport, S) \
    F(TexParameteri, S) F(GetIntegerv, S) F(ReadPixels, S) \
    F(LineWidth, S) F(Clear, S) F(TexParameterf, S) \
    F(ActiveTexture, S) F(BlendColor, S) F(ReadBuffer, S) F(Finish, S) F(Flush, S) \
    F(CreateShader, Q) F(CompileShader, Q) F(ShaderSource, Q) F(CreateProgram, Q) F(AttachShader, Q) \
    F(LinkProgram, S) F(UseProgram, S) F(GetUniformLocation, Q) \
    F(Uniform1i, S) F(Uniform1f, S) F(Uniform2f, S) F(Uniform2i, S) F(Uniform4i, S) F(Uniform4f, S) \
    F(Uniform3fv, S) F(Uniform4fv, S) F(DeleteProgram, S) \
    F(EnableVertexAttribArray, S) F(DisableVertexAttribArray, S) F(VertexAttribPointer, S) \
    F(VertexAttrib1f, S) F(VertexAttrib4f, S) F(VertexAttrib4fv, S) F(DrawBuffers, S) F(BindFramebuffer, S) \
    F(DeleteFramebuffers, S) F(FramebufferRenderbuffer, S) \
    F(CheckFramebufferStatus, S) F(BlitFramebuffer, S) F(BindVertexArray, S) F(BindBuffer, S) \
    F(BufferData, S) F(BufferSubData, S) F(MapBuffer, S) F(MapBufferRange, S) F(UnmapBuffer, S) \
    F(DeleteBuffers, S) F(MemoryBarrier, S) F(InvalidateFramebuffer, S) \
    F(FenceSync, S) F(ClientWaitSync, S) F(DeleteSync, S) F(BindBufferBase, S) \
    F(TextureBarrier, S) F(TextureBarrierNV, S) F(ClearBufferfv, S) F(Enablei, S) F(Disablei, S) \
    F(CopyTexImage2D, S) F(BlendFuncSeparate, S) F(DrawElements, S)

    enum Fn {
#define F(name, kind) k##name,
        BAR_GL_FUNCTIONS(F)
#undef F
        kDraws,
        kBindTexture,
        kTextureUploads,
        kTextureStorage,
        kFramebufferTexture2D,
        kFnCount
    };
    const char* const kNames[] = {
#define F(name, kind) #name,
        BAR_GL_FUNCTIONS(F)
#undef F
        "draws", "BindTexture", "texture uploads", "new textures", "FramebufferTexture2D",
    };

    struct Stat {
        uint64_t ticks = 0;
        uint32_t calls = 0;
    } g_stats[kFnCount];
    uint32_t g_draws_asked = 0, g_dropped = 0;
    uint32_t g_broken_by[kFnCount];     // which call ended a run of draws (BAR_DBG_GL)

#if defined(__SWITCH__)
    // The system counter, 19.2 MHz. Not libnx's armGetSystemTick(): its header and GLideN64's Types.h clash (u64).
    inline uint64_t now() {
        uint64_t t;
        __asm__ __volatile__("mrs %0, cntpct_el0" : "=r"(t));
        return t;
    }
    double to_ms(uint64_t t) { return t / 19200.0; }
#else
    inline uint64_t now() { return std::chrono::steady_clock::now().time_since_epoch().count(); }
    double to_ms(uint64_t t) { return t / 1e6; }
#endif

    struct Timed {
        Stat& stat;
        uint64_t start = now();
        explicit Timed(Fn fn) : stat(g_stats[fn]) {}
        ~Timed() { stat.ticks += now() - start; stat.calls++; }
    };

    // BAR_NO_GL_BATCH=1: every draw on its own and every call passed on, to compare pictures and times.
    bool batching() {
        static const bool on = std::getenv("BAR_NO_GL_BATCH") == nullptr;
        return on;
    }

    // ---- The draws kept back: runs of one kind, sent together as one multi-draw, so the driver checks its
    // state once. Lists of triangles that continue each other become one longer run.
    typedef void (APIENTRYP DrawArraysFn)(GLenum, GLint, GLsizei);
    typedef void (APIENTRYP MultiDrawArraysFn)(GLenum, const GLint*, const GLsizei*, GLsizei);
    typedef void (APIENTRYP MultiDrawElementsFn)(GLenum, const GLsizei*, GLenum, const void* const*, GLsizei, const GLint*);
    typedef PFNGLDRAWRANGEELEMENTSBASEVERTEXPROC DrawElementsFn;
    DrawArraysFn g_draw_arrays = nullptr;
    MultiDrawArraysFn g_multi_draw_arrays = nullptr;
    DrawElementsFn g_draw_elements = nullptr;
    MultiDrawElementsFn g_multi_draw_elements = nullptr;
    constexpr int kMaxRuns = 256;
    GLenum g_mode = 0;
    GLenum g_index_type = 0;        // 0 = without indices
    int g_runs = 0;
    GLint g_first[kMaxRuns];        // the first vertex; with indices what is added to them
    GLsizei g_count[kMaxRuns];
    const void* g_indices[kMaxRuns];
    GLuint g_end = 0;               // the highest index, for a single run

    void send() {
        Timed timed(kDraws);
        if (g_index_type != 0) {
            if (g_runs == 1) {
                g_draw_elements(g_mode, 0, g_end, g_count[0], g_index_type, g_indices[0], g_first[0]);
            } else {
                g_multi_draw_elements(g_mode, g_count, g_index_type, g_indices, g_runs, g_first);
            }
        } else if (g_runs == 1) {
            g_draw_arrays(g_mode, g_first[0], g_count[0]);
        } else {
            g_multi_draw_arrays(g_mode, g_first, g_count, g_runs);
        }
        g_runs = 0;
    }

    inline void flush(Fn because) {
        if (g_runs != 0) {
            g_broken_by[because]++;
            send();
        }
    }

    void keep(GLenum mode, GLenum index_type, GLint first, GLsizei count, const void* indices, GLuint end) {
        g_draws_asked++;
        if (g_runs != 0 && (mode != g_mode || index_type != g_index_type || g_runs == kMaxRuns ||
                            g_multi_draw_arrays == nullptr || g_multi_draw_elements == nullptr)) {
            flush(kDraws);
        }
        if (g_runs != 0 && mode == GL_TRIANGLES && index_type == 0 && first == g_first[g_runs - 1] + g_count[g_runs - 1]) {
            g_count[g_runs - 1] += count;
            return;
        }
        g_mode = mode;
        g_index_type = index_type;
        g_first[g_runs] = first;
        g_count[g_runs] = count;
        g_indices[g_runs] = indices;
        g_end = end;
        g_runs++;
        if (!batching()) {
            send();
        }
    }

    void APIENTRY draw_arrays(GLenum mode, GLint first, GLsizei count) {
        keep(mode, 0, first, count, nullptr, 0);
    }

    void APIENTRY draw_elements(GLenum mode, GLuint, GLuint end, GLsizei count, GLenum type, const void* indices, GLint base) {
        keep(mode, type, base, count, indices, end);
    }

    // ---- Calls that set what is already set. GLideN64 caches most state itself; these are the ones it
    // sends again and again. True = nothing to do.
    template <Fn fn, typename... A>
    inline bool redundant(A... args) {
        if constexpr (fn == kVertexAttrib1f || fn == kPolygonOffset || fn == kBindVertexArray || fn == kActiveTexture ||
                      fn == kLineWidth) {
            static bool known = false;
            static std::tuple<A...> last;
            const std::tuple<A...> value(args...);
            if (known && value == last) {
                return true;
            }
            known = true;
            last = value;
        }
        return false;
    }

    // ---- Textures. On the console every new texture, and every upload into one, makes Mesa allocate GPU
    // memory: a page-aligned block, cleared, then registered with the driver and mapped by system calls
    // (nouveau_bo_new in libdrm_nouveau.a: memalign, nvMapCreate, nvAddressSpaceMap, memset), and freeing one waits for
    // the GPU (nouveau_bo_ref: nvFenceWait). BAR's textures come in a handful of sizes and the minimap is a new one
    // every frame, so storage that GLideN64 lets go is kept and given to the next texture of the same kind.
    //
    // The names GLideN64 holds are this file's: g_textures[name] is the driver's texture behind it, which changes
    // when storage is reused. All functions that take a texture name are therefore here.
    struct Storage {
        GLuint name = 0;
        GLenum format = 0;          // 0 = made by TexImage2D or not made yet: never reused
        GLsizei width = 0, height = 0, levels = 0;
    };
    std::vector<Storage> g_textures(1);
    std::vector<GLuint> g_free_names;
    std::vector<Storage> g_spare;
    constexpr size_t kMaxSpare = 256;
    GLuint g_bound[32] = {};        // GLideN64's name on each unit
    int g_unit = 0;
    uint32_t g_reused = 0;

    // Sizes the game asks for often get some storage in advance, one piece per display list, so that a new part
    // of the track finds its textures' memory ready instead of allocating it all in one frame.
    struct Size {
        GLenum format;
        GLsizei width, height, levels;
        uint32_t asked;
    };
    std::vector<Size> g_sizes;
    constexpr uint32_t kStock = 12;

    void note_size(GLenum format, GLsizei width, GLsizei height, GLsizei levels) {
        for (Size& size : g_sizes) {
            if (size.format == format && size.width == width && size.height == height && size.levels == levels) {
                size.asked++;
                return;
            }
        }
        g_sizes.push_back({format, width, height, levels, 1});
    }

    // Uploads through a buffer that stays mapped need no memory from the driver; whether they are faster than the
    // plain way depends on the driver, so gl_batch_measure_uploads() tries both at the start.
    bool g_upload_buffer = false;
    GLuint g_ring = 0;
    uint8_t* g_ring_data = nullptr;
    constexpr size_t kRingSize = 8 * 1024 * 1024;
    constexpr size_t kRingPerList = kRingSize / 4;     // the GPU is at most three frames behind
    constexpr size_t kRingLargest = 256 * 1024;
    size_t g_ring_at = 0, g_ring_used = 0;

    PFNGLBINDTEXTUREPROC g_bind_texture = nullptr;
    PFNGLGENTEXTURESPROC g_gen_textures = nullptr;
    PFNGLDELETETEXTURESPROC g_delete_textures = nullptr;
    PFNGLTEXIMAGE2DPROC g_tex_image = nullptr;
    PFNGLTEXSUBIMAGE2DPROC g_tex_sub_image = nullptr;
    PFNGLTEXSTORAGE2DPROC g_tex_storage = nullptr;
    PFNGLFRAMEBUFFERTEXTURE2DPROC g_framebuffer_texture = nullptr;
    PFNGLBINDIMAGETEXTUREPROC g_bind_image_texture = nullptr;

    GLuint driver_name(GLuint name) {
        if (name == 0 || name >= g_textures.size()) {
            return 0;
        }
        Storage& t = g_textures[name];
        if (t.name == 0) {
            g_gen_textures(1, &t.name);
        }
        return t.name;
    }

    void APIENTRY gen_textures(GLsizei n, GLuint* names) {
        for (GLsizei i = 0; i < n; i++) {
            if (g_free_names.empty()) {
                names[i] = static_cast<GLuint>(g_textures.size());
                g_textures.emplace_back();
            } else {
                names[i] = g_free_names.back();
                g_free_names.pop_back();
            }
        }
    }

    // Storage nobody uses any more: kept for the next texture like it, the oldest one goes when there are too many.
    void release(Storage& t) {
        if (t.name != 0 && t.format != 0 && batching()) {
            if (g_spare.size() >= kMaxSpare) {
                g_delete_textures(1, &g_spare.front().name);
                g_spare.erase(g_spare.begin());
            }
            g_spare.push_back(t);
        } else if (t.name != 0) {
            g_delete_textures(1, &t.name);
        }
        t = Storage{};
    }

    void APIENTRY delete_textures(GLsizei n, const GLuint* names) {
        flush(kTextureStorage);
        for (GLsizei i = 0; i < n; i++) {
            const GLuint name = names[i];
            if (name == 0 || name >= g_textures.size()) {
                continue;
            }
            for (int unit = 0; unit < 32; unit++) {     // as OpenGL does for a deleted texture
                if (g_bound[unit] == name) {
                    g_bound[unit] = 0;
                    ptrActiveTexture(GL_TEXTURE0 + unit);
                    g_bind_texture(GL_TEXTURE_2D, 0);
                }
            }
            release(g_textures[name]);
            g_free_names.push_back(name);
        }
    }

    void APIENTRY bind_texture(GLenum target, GLuint name) {
        flush(kBindTexture);
        Timed timed(kBindTexture);
        g_bound[g_unit] = name;
        g_bind_texture(target, driver_name(name));
    }

    void APIENTRY tex_storage(GLenum target, GLsizei levels, GLenum format, GLsizei width, GLsizei height) {
        flush(kTextureStorage);
        Timed timed(kTextureStorage);
        const GLuint name = g_bound[g_unit];
        if (name == 0) {
            return;
        }
        note_size(format, width, height, levels);
        Storage& t = g_textures[name];
        if (t.format == format && t.width == width && t.height == height && t.levels == levels) {
            return;
        }
        for (size_t i = g_spare.size(); i-- > 0;) {
            const Storage& s = g_spare[i];
            if (s.format == format && s.width == width && s.height == height && s.levels == levels) {
                const Storage found = s;
                g_spare.erase(g_spare.begin() + i);
                release(t);
                t = found;
                g_bind_texture(target, t.name);
                g_reused++;
                return;
            }
        }
        if (t.format != 0) {        // storage of another size cannot be changed
            release(t);
            g_bind_texture(target, driver_name(name));
        }
        static const bool trace = std::getenv("BAR_DBG_TEX") != nullptr;     // for kReady, below
        if (trace) {
            std::printf("[bar-nx] tex: %dx%d %X\n", width, height, format);
        }
        t.format = format;
        t.width = width;
        t.height = height;
        t.levels = levels;
        g_tex_storage(target, levels, format, width, height);
    }

    // At the end of a display list, with nothing kept back.
    void stock_up() {
        for (const Size& size : g_sizes) {
            if (size.asked < 8 || size.width * size.height > 256 * 256) {
                continue;
            }
            uint32_t have = 0;
            for (const Storage& s : g_spare) {
                have += s.format == size.format && s.width == size.width && s.height == size.height && s.levels == size.levels;
            }
            if (have >= kStock || g_spare.size() >= kMaxSpare) {
                continue;
            }
            Timed timed(kTextureStorage);
            Storage s{0, size.format, size.width, size.height, size.levels};
            g_gen_textures(1, &s.name);
            g_bind_texture(GL_TEXTURE_2D, s.name);
            g_tex_storage(GL_TEXTURE_2D, s.levels, s.format, s.width, s.height);
            g_bind_texture(GL_TEXTURE_2D, driver_name(g_bound[g_unit]));
            g_spare.push_back(s);
            return;
        }
    }

    bool upload_through_ring(GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format,
                             GLenum type, const void* pixels) {
        const size_t bytes = static_cast<size_t>(width) * height * 4;
        if (g_ring_data == nullptr || format != GL_RGBA || type != GL_UNSIGNED_BYTE || bytes > kRingLargest ||
            g_ring_used + bytes > kRingPerList) {
            return false;
        }
        if (g_ring_at + bytes > kRingSize) {
            g_ring_at = 0;
        }
        std::memcpy(g_ring_data + g_ring_at, pixels, bytes);
        ptrBindBuffer(GL_PIXEL_UNPACK_BUFFER, g_ring);
        g_tex_sub_image(target, level, x, y, width, height, format, type, reinterpret_cast<const void*>(g_ring_at));
        ptrBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        g_ring_at += (bytes + 255) & ~size_t(255);
        g_ring_used += bytes;
        return true;
    }

    void APIENTRY tex_sub_image(GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height,
                                GLenum format, GLenum type, const void* pixels) {
        flush(kTextureUploads);
        Timed timed(kTextureUploads);
        if (g_upload_buffer && pixels != nullptr &&
            upload_through_ring(target, level, x, y, width, height, format, type, pixels)) {
            return;
        }
        g_tex_sub_image(target, level, x, y, width, height, format, type, pixels);
    }

    void APIENTRY tex_image(GLenum target, GLint level, GLint internal, GLsizei width, GLsizei height, GLint border,
                            GLenum format, GLenum type, const void* pixels) {
        flush(kTextureStorage);
        Timed timed(kTextureStorage);
        g_tex_image(target, level, internal, width, height, border, format, type, pixels);
    }

    void APIENTRY framebuffer_texture(GLenum target, GLenum attachment, GLenum textarget, GLuint name, GLint level) {
        flush(kFramebufferTexture2D);
        Timed timed(kFramebufferTexture2D);
        g_framebuffer_texture(target, attachment, textarget, driver_name(name), level);
    }

    void APIENTRY bind_image_texture(GLuint unit, GLuint name, GLint level, GLboolean layered, GLint layer, GLenum access,
                                     GLenum format) {
        flush(kBindTexture);
        g_bind_image_texture(unit, driver_name(name), level, layered, layer, access, format);
    }

    PFNGLCOMPRESSEDTEXSUBIMAGE2DPROC g_compressed_sub_image = nullptr;

    enum Kind { Q, S };

    template <Fn fn, Kind kind, typename P>
    struct Hook;
    template <Fn fn, Kind kind, typename R, typename... A>
    struct Hook<fn, kind, R(APIENTRYP)(A...)> {
        static inline R(APIENTRYP real)(A...) = nullptr;
        static R APIENTRY call(A... args) {
            if (redundant<fn>(args...) && batching()) {
                g_dropped++;
                return R();
            }
            if constexpr (fn == kActiveTexture) {
                const GLenum units[] = {args...};
                g_unit = static_cast<int>(units[0] - GL_TEXTURE0) & 31;
            }
            if constexpr (kind == S) {
                flush(fn);
            }
            Timed timed(fn);
            return real(args...);
        }
    };

    template <Fn fn, Kind kind, typename P>
    void install(P& slot) {
        if (slot != nullptr && slot != &Hook<fn, kind, P>::call) {
            Hook<fn, kind, P>::real = slot;
            slot = &Hook<fn, kind, P>::call;
        }
    }
}

// The end of initGLFunctions(), GLFunctions.cpp (patch).
void barHookGLFunctions() {
    if (ptrDrawArrays != &draw_arrays) {
        g_draw_arrays = ptrDrawArrays;
        ptrDrawArrays = &draw_arrays;
        g_draw_elements = ptrDrawRangeElementsBaseVertex;
        ptrDrawRangeElementsBaseVertex = &draw_elements;
        g_multi_draw_arrays = reinterpret_cast<MultiDrawArraysFn>(eglGetProcAddress("glMultiDrawArrays"));
        g_multi_draw_elements =
            reinterpret_cast<MultiDrawElementsFn>(eglGetProcAddress("glMultiDrawElementsBaseVertex"));
        g_compressed_sub_image =
            reinterpret_cast<PFNGLCOMPRESSEDTEXSUBIMAGE2DPROC>(eglGetProcAddress("glCompressedTexSubImage2D"));
        const auto take = [](auto& real, auto& slot, auto ours) {
            real = slot;
            slot = ours;
        };
        take(g_bind_texture, ptrBindTexture, &bind_texture);
        take(g_gen_textures, ptrGenTextures, &gen_textures);
        take(g_delete_textures, ptrDeleteTextures, &delete_textures);
        take(g_tex_image, ptrTexImage2D, &tex_image);
        take(g_tex_sub_image, ptrTexSubImage2D, &tex_sub_image);
        take(g_tex_storage, ptrTexStorage2D, &tex_storage);
        take(g_framebuffer_texture, ptrFramebufferTexture2D, &framebuffer_texture);
        take(g_bind_image_texture, ptrBindImageTexture, &bind_image_texture);
#ifndef __SWITCH__
        // Host test: the driver's names must differ from GLideN64's, as they do on the console after a while. Mixing
        // them up is a bug that does not show as long as they are the same.
        if (const char* skip = std::getenv("BAR_DBG_TEXTURE_NAMES")) {
            std::vector<GLuint> names(std::max(1, std::atoi(skip)));
            g_gen_textures(static_cast<GLsizei>(names.size()), names.data());
        }
#endif
    }
#define F(name, kind) install<k##name, kind>(ptr##name);
    BAR_GL_FUNCTIONS(F)
#undef F
}

// Blocks as they are, all levels. The sampler is set here every time, past GLideN64's own record of it: storage of
// textures that are gone is used again, with the edges of the one before.
uint32_t barHdTextureMake(const BarHdTexture& texture, uint32_t wrap_s, uint32_t wrap_t) {
    flush(kTextureUploads);
    Timed timed(kTextureUploads);
    GLuint name = 0;
    gen_textures(1, &name);
    Storage& storage = g_textures[name];
    g_gen_textures(1, &storage.name);
    g_bind_texture(GL_TEXTURE_2D, storage.name);
    if (g_tex_storage != nullptr) {
        g_tex_storage(GL_TEXTURE_2D, static_cast<GLsizei>(texture.levels), texture.internal_format, static_cast<GLsizei>(texture.width),
                      static_cast<GLsizei>(texture.height));
    }
    static const GLint kWraps[] = {GL_REPEAT, GL_CLAMP_TO_EDGE, GL_MIRRORED_REPEAT};
    const auto parameter = Hook<kTexParameteri, S, decltype(ptrTexParameteri)>::real;
    parameter(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, kWraps[wrap_s]);
    parameter(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, kWraps[wrap_t]);
    parameter(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    parameter(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    parameter(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(texture.levels) - 1);
#ifndef __SWITCH__
    if (!bc7_host_decode_wanted())
#endif
    parameter(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 4);
    const uint8_t* data = texture.data;
    for (uint32_t level = 0; level < texture.levels; level++) {
        const GLsizei width = std::max(1u, texture.width >> level), height = std::max(1u, texture.height >> level);
        const GLsizei bytes = ((width + 3) / 4) * ((height + 3) / 4) * 16;
#ifndef __SWITCH__
        if (bc7_host_decode_wanted()) {
            ptrTexSubImage2D(GL_TEXTURE_2D, static_cast<GLint>(level), 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE,
                             bc7_host_decode(data, width, height).data());
            data += bytes;
            continue;
        }
#endif
        g_compressed_sub_image(GL_TEXTURE_2D, static_cast<GLint>(level), 0, 0, width, height, texture.internal_format, bytes,
                               data);
        data += bytes;
    }
    g_bind_texture(GL_TEXTURE_2D, driver_name(g_bound[g_unit]));
    return name;
}

// The texture bound now, by the name that glBindTexture takes in the code compiled with GLideN64. Asking OpenGL
// (GL_TEXTURE_BINDING_2D) gives the driver's name, and binding that one binds some other texture.
uint32_t bar::nx::gl_bound_texture() {
    return g_bound[g_unit];
}

// Before anything that does not go through the table: a buffer swap, the end of a display list.
void bar::nx::gl_batch_flush() {
    if (g_runs != 0) {
        send();
    }
}

// After each display list.
void bar::nx::gl_batch_end_list() {
    gl_batch_flush();
    g_ring_used = 0;
    if (batching()) {
        stock_up();
    }
}

// Once, when GLideN64 has started: what a new texture and an upload cost here, and the faster way for uploads.
void bar::nx::gl_batch_measure_uploads() {
    if (!batching() || g_tex_storage == nullptr || ptrBufferStorage == nullptr || ptrMapBufferRange == nullptr) {
        return;
    }
    gl_batch_flush();
    const GLbitfield bits = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    ptrGenBuffers(1, &g_ring);
    ptrBindBuffer(GL_PIXEL_UNPACK_BUFFER, g_ring);
    ptrBufferStorage(GL_PIXEL_UNPACK_BUFFER, kRingSize, nullptr, bits);
    g_ring_data = static_cast<uint8_t*>(ptrMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, kRingSize, bits));
    ptrBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    constexpr int kTextures = 24, kSide = 56;
    static uint8_t pixels[kSide * kSide * 4];
    GLuint names[kTextures];
    g_gen_textures(kTextures, names);
    uint64_t start = now();
    for (GLuint name : names) {
        g_bind_texture(GL_TEXTURE_2D, name);
        g_tex_storage(GL_TEXTURE_2D, 1, GL_RGBA8, kSide, kSide);
    }
    const double create = to_ms(now() - start) * 1000.0 / kTextures;
    double cost[2] = {1e9, 1e9};
    for (int round = 0; round < 6; round++) {       // the best of three each, in turns
        const bool ring = (round & 1) != 0;
        ptrFinish();
        g_ring_used = 0;
        start = now();
        bool done = true;
        for (GLuint name : names) {
            g_bind_texture(GL_TEXTURE_2D, name);
            if (ring) {
                done = done && upload_through_ring(GL_TEXTURE_2D, 0, 0, 0, kSide, kSide, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            } else {
                g_tex_sub_image(GL_TEXTURE_2D, 0, 0, 0, kSide, kSide, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            }
        }
        ptrFlush();
        if (done) {
            cost[ring] = std::min(cost[ring], to_ms(now() - start) * 1000.0 / kTextures);
        }
    }
    ptrFinish();
    g_delete_textures(kTextures, names);
    g_bind_texture(GL_TEXTURE_2D, driver_name(g_bound[g_unit]));
    g_upload_buffer = cost[1] < cost[0] * 0.9;
    std::printf("[bar-nx] textures: a new one %.0f us, an upload %.0f us, through a buffer %.0f us: %s\n", create, cost[0],
                cost[1], g_upload_buffer ? "through the buffer" : "directly");
}

// The driver's share of all time so far, to tell GLideN64's own work from it (render_gliden64.cpp).
double bar::nx::gl_batch_ms() {
    uint64_t ticks = 0;
    for (const Stat& s : g_stats) {
        ticks += s.ticks;
    }
    return to_ms(ticks);
}

// One line in bar.log per perf: line: what the driver was asked for, per frame, and where its time went.
void bar::nx::gl_batch_report(uint32_t frames) {
    uint64_t ticks = 0;
    uint64_t calls = 0;
    int order[kFnCount];
    for (int i = 0; i < kFnCount; i++) {
        ticks += g_stats[i].ticks;
        calls += g_stats[i].calls;
        order[i] = i;
    }
    uint32_t hd_found = 0, hd_asked = 0;
    hd_pack_counts(&hd_found, &hd_asked);
    if (frames != 0) {
        const double f = frames;
        std::sort(order, order + kFnCount, [](int a, int b) { return g_stats[a].ticks > g_stats[b].ticks; });
        char top[320];
        size_t used = 0;
        top[0] = 0;
        for (int i = 0; i < 7 && used + 48 < sizeof(top); i++) {
            const Stat& s = g_stats[order[i]];
            used += std::snprintf(top + used, sizeof(top) - used, "%s%s %.1f x %.1f us", i ? ", " : "", kNames[order[i]],
                                  s.calls / f, s.calls ? to_ms(s.ticks) * 1000.0 / s.calls : 0.0);
        }
        std::fprintf(stderr, "[bar-nx] gl: per frame %.0f draws sent for %.0f, %.0f calls, %.0f dropped, %.1f ms; %s;"
                     " textures: %zu in use, %zu spare, %u reused; HD: %u of %u new ones\n",
                     g_stats[kDraws].calls / f, g_draws_asked / f, calls / f, g_dropped / f, to_ms(ticks) / f, top,
                     g_textures.size() - 1 - g_free_names.size(), g_spare.size(), g_reused, hd_found, hd_asked);
        static const bool detail = std::getenv("BAR_DBG_GL") != nullptr;
        if (detail) {
            std::sort(order, order + kFnCount, [](int a, int b) { return g_stats[a].calls > g_stats[b].calls; });
            for (int i = 0; i < 26; i++) {
                std::fprintf(stderr, "[bar-nx] gl:   %-26s %7.1f calls %7.3f ms, ended %6.1f runs\n", kNames[order[i]],
                             g_stats[order[i]].calls / f, to_ms(g_stats[order[i]].ticks) / f, g_broken_by[order[i]] / f);
            }
        }
    }
    std::memset(g_stats, 0, sizeof(g_stats));
    std::memset(g_broken_by, 0, sizeof(g_broken_by));
    g_draws_asked = g_dropped = g_reused = 0;
}
