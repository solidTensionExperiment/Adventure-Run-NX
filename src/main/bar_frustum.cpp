// src/main/bar_frustum.cpp — draw distance, and the frustum BAR culls against.
//
// BAR builds every perspective projection in exactly one function, uvfmtx_rom's glFrustum:
//
//     func_uvfmtx_rom_00401F74(Mtx4F *dst, float left, float right, float top, float bottom,
//                              float near, float far)
//
// and its caller, uvchannel_rom's case 4, stores those same six values in the camera channel
// (unkDC..unkF0) and then calls func_uvchannel_rom_00401658, which derives the SIX CULLING PLANES
// from them. func_uvchannel_rom_004014E8 is the sphere-vs-frustum test the game asks before
// submitting anything. So one set of six numbers decides both what the projection draws and what the
// game bothers to submit — changing the matrix alone would move the far plane while the game went on
// culling everything past the old one, and nothing would appear.
//
// Measured in a race with BAR_DBG_FRUSTUM=1, two projections are built per frame:
//
//   dst=0x80099E1C  l/r = +-0.7673  t/b = +-0.5711  near = 1  far = 300     the racing camera
//   dst=0x80025920  same extents                    near = 1  far = 27000   a second, static matrix
//
// So the racing camera's draw distance is `far = 300`, and 0.7673/0.5711 = 1.343, i.e. the game's
// own frustum is 4:3 — which is the other half of this file's job, because in widescreen RT64 draws
// a wider view than that while the game keeps culling to it.
//
// Reaching the channel without a module data symbol. The channel struct is allocated on the heap by
// the relocatable uvchannel module, so its address cannot be baked in (this is the same constraint
// documented in patches/viewport_patch.c). It does not have to be: `dst` IS `&channel->unk4`, and
// unk4 is at offset 4, so the channel is `dst - 4`. Before writing anything there, all six stored
// fields are checked against the six arguments -- if the memory does not hold exactly what we were
// passed, this is not a channel and it is left alone. That guard is what keeps the second, non-channel
// projection at 0x80025920 safe.
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "recomp.h"

namespace {

// Offsets into the channel struct (uvchannel_rom.c). unk4 is the projection matrix the caller hands
// us as `dst`; unkDC..unkF0 are left, right, top, bottom, near, far.
constexpr int32_t kChanUnk4 = 0x04;
constexpr int32_t kChanLeft = 0xDC;
constexpr int32_t kChanRight = 0xE0;
constexpr int32_t kChanTop = 0xE4;
constexpr int32_t kChanBottom = 0xE8;
constexpr int32_t kChanNear = 0xEC;
constexpr int32_t kChanFar = 0xF0;

// A projection this deep is not the racing camera -- the measured second matrix is at far = 27000 --
// and multiplying it would only cost depth precision. Anything at or beyond this is left alone.
constexpr float kSkyFarMin = 5000.0f;

float asFloat(unsigned bits) {
    float v;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

unsigned asBits(float v) {
    unsigned bits;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}

float envScale(const char *name, float fallback, float maxValue) {
    const char *e = std::getenv(name);
    float parsed = 0.0f;
    if ((e != nullptr) && (std::sscanf(e, "%f", &parsed) == 1) && (parsed > 0.0f) && (parsed <= maxValue)) {
        return parsed;
    }
    return fallback;
}

// Set from the frontend's Graphics tab (bar_set_draw_distance). Zero means nothing has been pushed
// yet -- during boot, or in the no-frontend build, which has no settings menu at all.
std::atomic<float> gDrawDistanceSetting{ 0.0f };

// How far to push the far plane, as a multiple of the game's own.
//
// BAR_DRAW_DIST wins when it is set, because it is the debugging override and needs to be able to
// pin a value while the menu is being changed; otherwise the menu's Draw Distance setting decides,
// and 4x is the fallback until one arrives.
// Hard ceiling on the far-plane multiplier, applied to the MENU value only.
//
// Extending the far plane is what makes the game submit objects past its design range, and past some
// fixed capacity it drops them -- including the player's car (docs/KNOWN_ISSUES.md). Until that is
// fixed at its source, the safe multiplier is the game's own.
//
// This is capped HERE, in code, rather than only defaulted in the frontend, because a default cannot
// reach an install that already has a graphics.json -- and that file is rewritten by the frontend from
// its own state, so editing it by hand does not stick either. Both of those were tried and both failed
// to take effect. Code is the only place a saved value cannot get past.
//
// A PER-COURSE ceiling, rather than one global cap.
//
// Wicked Woods drops dynamic objects -- the player's own car, and the trees near it -- on its big jump
// once the far plane is extended too far. Bisected with Daniel on that exact jump:
//
//     1.05x   clean
//     1.5x    clean, and the extra scenery is visible
//     1.75x   the car vanishes on the approach to landing, but survives the rest of the jump
//     2x, 4x  the car is gone for most of the time it is airborne
//
// The failure is **progressive**, not a cliff: raising the far plane makes the car vanish earlier in
// the jump rather than suddenly. 1.5x is therefore a full step below the first observed failure rather
// than a value balanced on the edge of one.
//
// The root cause is NOT known. docs/KNOWN_ISSUES.md lists nine refuted hypotheses, including every
// per-frame pool -- all of which were measured WITH HEADROOM at the moment of failure (vertices
// 232/1000, matrices 103/200, display list 1586/7500). The leading untested lead is uvsort_rom's depth
// buckets (4 x 50): a full bucket is a silent no-op that drops the object BEFORE it emits any geometry,
// which is precisely why no demand counter could ever see it -- a refused object stops consuming.
//
// Only Wicked Woods is capped, because only Wicked Woods has been shown to fail. The other courses keep
// the full range the menu offers; they have NOT been tested at 2x or 4x, and if one of them turns out
// to drop objects too, it gets added here.
// MEASURED on the course with BAR_DBG_FRUSTUM=1, not inferred: `currentTrack` reads **6** during a
// Wicked Woods race. Not the order of the course list: Coventry Cove is 5, Mount Mayhem 7, Sunset Sands 8, Inferno Isle 9,
// Metro Madness 10 (save states made in a race on each, 2026-12-23).
//
// The first version of this cap used 5, taken from the zero-based order of the course list in
// lib/bar-decomp/tools/checkModuleHash.py -- a hashing helper, not a runtime source. The cap compiled,
// the logic was right and it silently never fired. **Read an index off the running game before keying
// behaviour on it**; a list in a tools script is not evidence of what the game stores.
constexpr int32_t kTrackWickedWoods = 6;
constexpr float kWickedWoodsMaxFarScale = 1.5f;

// gGameSettings + 0x44 -- `/* 0x0044 */ s32 currentTrack;` (lib/bar-decomp/include/structs.h:87).
// Same sign-extended addressing os_unimpl_stubs.cpp uses for this struct.
constexpr uint32_t kCurrentTrackAddr = 0x80025D34u;

float courseCappedScale(uint8_t *rdram, float scale) {
    if (scale <= kWickedWoodsMaxFarScale) {
        return scale;
    }
    if (MEM_W(0, (int64_t)(int32_t)kCurrentTrackAddr) == kTrackWickedWoods) {
        return kWickedWoodsMaxFarScale;
    }
    return scale;
}

float drawDistanceScale(uint8_t *rdram) {
    // BAR_DRAW_DIST is the debugging override and deliberately bypasses the per-course cap -- pinning a
    // value above it is exactly how the ceiling was bisected, and how it gets re-tested if the root
    // cause is ever found.
    static const char *const envSet = std::getenv("BAR_DRAW_DIST");
    if (envSet != nullptr) {
        static const float scale = envScale("BAR_DRAW_DIST", 4.0f, 64.0f);
        return scale;
    }

    // 1x until a setting arrives. This used to be 4x, which meant the no-frontend build and every
    // frame before the menu loads extended the far plane -- and extending it is what drops objects.
    const float fromMenu = gDrawDistanceSetting.load(std::memory_order_relaxed);
    const float wanted = (fromMenu > 0.0f) ? fromMenu : 1.0f;
    return courseCappedScale(rdram, wanted);
}

// How much wider than its own 4:3 frustum the game should be willing to CULL against.
//
// This is the widescreen half. RT64's Expand draws a wider view than the game's frustum describes,
// but the game goes on testing objects against its own 4:3 planes, so anything that is only visible
// in the widened margins is never submitted -- it pops in as the camera turns towards it. Widening
// the planes fixes that at the source, in the game's own culling.
//
// It is deliberately NOT applied to the projection matrix, only to the planes: RT64 already widens
// the drawn view, and widening it here as well would stack and double-widen it. So the game draws
// the same 4:3 projection it always did (which RT64 then expands) while agreeing to submit what
// falls in the wider view.
//
// The default covers 21:9 (2.333 / 1.333 = 1.75) rather than just 16:9, because the error is not
// symmetric: culling slightly too wide costs a few extra draws that are then clipped away, whereas
// culling too narrow is the visible defect this exists to remove. BAR_CULL_WIDEN=1 disables it.
float cullWidenScale() {
    static const float scale = envScale("BAR_CULL_WIDEN", 1.75f, 4.0f);
    return scale;
}

bool traceEnabled() {
    static const bool dbg = std::getenv("BAR_DBG_FRUSTUM") != nullptr;
    return dbg;
}

// BAR_FAR_CHANNEL=0 -- diagnostic only, NOT a shipping option.
//
// The scaled far plane is written to two places, and they do two different jobs. The one in the
// projection MATRIX only widens the depth range that gets drawn. The one in the CHANNEL is what moves
// the game's far culling plane, and so what makes the game submit objects it would otherwise have
// skipped -- out to 4x its design range at the default setting.
//
// Setting this to 0 keeps the matrix write and drops the channel write, which separates "the extra
// depth range" from "the extra submitted objects" in a single run. Draw distance stops working while
// it is off (the game culls at its own 300 while the matrix draws to 1200), which is precisely why
// this is a probe and not a setting.
bool farReachesChannel() {
    static const bool on = [] {
        const char *e = std::getenv("BAR_FAR_CHANNEL");
        return (e == nullptr) || (std::strcmp(e, "0") != 0);
    }();
    return on;
}

// Widening the channel's stored left/right is not confined to the culling planes: the game builds a
// SECOND projection from the same fields on a later frame (measured at dst=0x80025920, near=1,
// far=27000 -- the distant/sky matrix), and it picked up the widened sides, rendering that layer at
// aspect 2.35 against the main view's 1.34.
//
// So remember the exact bit patterns written, and whenever a projection is built from them, hand the
// originals back for the matrix. Matching on the bits is exact -- a value we did not write cannot
// collide with one we did -- so no projection is narrowed by accident. The culling planes still see
// the widened values, which is the whole point.
struct WidenedPair {
    unsigned widenedLeft, widenedRight, origLeft, origRight;
};
constexpr int kWidenedSlots = 8;
WidenedPair gWidened[kWidenedSlots] = {};
int gWidenedNext = 0;

void rememberWidened(unsigned wl, unsigned wr, unsigned ol, unsigned orr) {
    for (int i = 0; i < kWidenedSlots; i++) {
        if ((gWidened[i].widenedLeft == wl) && (gWidened[i].widenedRight == wr)) {
            return;
        }
    }
    gWidened[gWidenedNext] = { wl, wr, ol, orr };
    gWidenedNext = (gWidenedNext + 1) % kWidenedSlots;
}

bool restoreWidened(unsigned *l, unsigned *r) {
    for (int i = 0; i < kWidenedSlots; i++) {
        if ((gWidened[i].widenedLeft == *l) && (gWidened[i].widenedRight == *r) &&
            (gWidened[i].widenedLeft != gWidened[i].origLeft)) {
            *l = gWidened[i].origLeft;
            *r = gWidened[i].origRight;
            return true;
        }
    }
    return false;
}

} // namespace

// Pushed by the frontend once the settings menu has loaded, and again whenever it changes. Values
// outside the sane range are ignored rather than clamped, so a bad push cannot quietly halve the
// draw distance -- the last good value simply stays.
extern "C" void bar_set_draw_distance(float scale) {
    if ((scale > 0.0f) && (scale <= 64.0f)) {
        const float previous = gDrawDistanceSetting.exchange(scale, std::memory_order_relaxed);
        if (traceEnabled() && (previous != scale)) {
            std::fprintf(stderr, "[frustum] Draw Distance setting -> x%.2f\n", scale);
            std::fflush(stderr);
        }
    }
}

// Called from the top of the recompiled func_uvfmtx_rom_00401F74, before it reads its arguments.
// The six values are passed by pointer so they can be rewritten in place; the caller writes them
// back into the registers and stack slots the function is about to load them from.
extern "C" void bar_frustum_adjust(uint8_t *rdram, unsigned dst, unsigned *l, unsigned *r,
                                   unsigned *t, unsigned *b, unsigned *n, unsigned *f) {
    // If this projection is being built from sides we widened for culling, build it from the
    // originals instead -- see the note on WidenedPair.
    restoreWidened(l, r);

    // Which course the game thinks it is on, reported whenever it changes. The per-course cap keys on
    // this, and the index it compares against was originally TAKEN FROM A TOOLS SCRIPT'S COURSE LIST
    // rather than measured -- which is exactly why the cap failed to engage on Wicked Woods. Read the
    // number here, on the course, instead of inferring it.
    if (traceEnabled()) {
        static int32_t lastTrack = -0x7FFFFFFF;
        const int32_t track = MEM_W(0, (int64_t)(int32_t)kCurrentTrackAddr);
        if (track != lastTrack) {
            lastTrack = track;
            std::fprintf(stderr, "[frustum] currentTrack -> %d\n", track);
            std::fflush(stderr);
        }
    }

    const float left = asFloat(*l);
    const float right = asFloat(*r);
    const float nearZ = asFloat(*n);
    const float farZ = asFloat(*f);

    if (traceEnabled()) {
        static unsigned last[7] = { 1, 1, 1, 1, 1, 1, 1 };
        const unsigned cur[7] = { dst, *l, *r, *t, *b, *n, *f };
        if (std::memcmp(last, cur, sizeof(cur)) != 0) {
            std::memcpy(last, cur, sizeof(cur));
            std::fprintf(stderr,
                         "[frustum] dst=%08X l=%.4f r=%.4f t=%.4f b=%.4f near=%.4f far=%.4f (aspect=%.3f)\n",
                         dst, left, right, asFloat(*t), asFloat(*b), nearZ, farZ,
                         (asFloat(*b) != asFloat(*t)) ? ((right - left) / (asFloat(*b) - asFloat(*t))) : 0.0f);
            std::fflush(stderr);
        }
    }

    const float distScale = drawDistanceScale(rdram);
    const float widenScale = cullWidenScale();
    const bool wantDistance = (distScale != 1.0f) && (farZ > 0.0f) && (farZ < kSkyFarMin) && (nearZ > 0.0f);
    const bool wantWiden = (widenScale != 1.0f) && (right > left);
    if (!wantDistance && !wantWiden) {
        return;
    }

    const float newFar = wantDistance ? (farZ * distScale) : farZ;

    // The far plane goes into the projection matrix this call is about to build, so the extra
    // distance is actually drawn. The widened sides deliberately do not -- see cullWidenScale().
    if (wantDistance) {
        *f = asBits(newFar);
    }

    // Both go into the channel, which is what func_uvchannel_rom_00401658 derives the culling planes
    // from a moment later. Only when the memory really is a channel holding exactly these six values.
    const int64_t chan = (int64_t)(int32_t)(dst - kChanUnk4);
    const bool isChannel =
        ((unsigned)MEM_W(kChanLeft, chan) == *l) && ((unsigned)MEM_W(kChanRight, chan) == *r) &&
        ((unsigned)MEM_W(kChanTop, chan) == *t) && ((unsigned)MEM_W(kChanBottom, chan) == *b) &&
        ((unsigned)MEM_W(kChanNear, chan) == *n) && ((unsigned)MEM_W(kChanFar, chan) == asBits(farZ));
    if (isChannel) {
        if (wantDistance && farReachesChannel()) {
            MEM_W(kChanFar, chan) = (int32_t)asBits(newFar);
        }
        if (wantWiden) {
            const float centre = (left + right) * 0.5f;
            const float halfWidth = (right - left) * 0.5f * widenScale;
            const unsigned widenedLeft = asBits(centre - halfWidth);
            const unsigned widenedRight = asBits(centre + halfWidth);
            MEM_W(kChanLeft, chan) = (int32_t)widenedLeft;
            MEM_W(kChanRight, chan) = (int32_t)widenedRight;
            rememberWidened(widenedLeft, widenedRight, *l, *r);
        }
    }

    if (traceEnabled()) {
        // Re-announce whenever the APPLIED scale changes, not just once: the per-course cap means the
        // same menu setting yields different scales on different courses, and a one-shot line cannot
        // show that. This is what verifies the cap engaging on Wicked Woods and lifting elsewhere.
        static float lastAnnounced = -1.0f;
        if (lastAnnounced != distScale) {
            lastAnnounced = distScale;
            std::fprintf(stderr,
                         "[frustum] draw distance x%.2f (far %.1f -> %.1f), cull widen x%.2f; channel %s\n",
                         distScale, farZ, newFar, widenScale,
                         isChannel ? "found, planes follow" : "NOT found, planes unchanged");
            std::fflush(stderr);
        }
    }
}

// ---------------------------------------------------------------------------------------------------
// The CRT-safe inset, for builds without the patches layer.
//
// patches/viewport_patch.c replaces uvGfxClipRect to snap BAR's overscan inset (a race is drawn into
// x 22..297, y 16..223 bottom-up, of 320x240) to the screen's edges; its comment has the measurements.
// That replacement only wins where RECOMP_FUNC is a weak symbol (clang). The Switch build is GCC, where
// RECOMP_FUNC is a strong definition, and it does not compile RecompiledPatches at all; there a race
// keeps a black margin on all four sides, and in GLideN64's 16:9 mode nothing is drawn outside it.
//
// Two hooks, both from scripts/fix-recompiled.sh (rule H2), both ON in the Switch build (__SWITCH__,
// which the host test defines too) and off elsewhere. BAR_KEEP_OVERSCAN_INSET=1 turns them off on the
// Switch, BAR_SNAP_OVERSCAN_INSET=1 turns them on elsewhere.
//
// 1. bar_clip_rect_adjust, at the top of the recompiled uvGfxClipRect, before it stores its arguments
//    (a1..a3 are x0, x1, y0; y1 is at 0x10 of the caller's stack): the patch's snap. Alone it is NOT
//    enough (host test 2026-12-19, runs clip and n6): the race's scissor became the whole screen
//    (BAR_DBG_RDP in the GLideN64 patch logs "sciss 0 0 320 240") and the margin stayed.
//
// 2. bar_skip_margin_fill, at the top of func_uvgeom_rom_00401270(x0, y0, x1, y1), which fills a
//    screen rectangle (inclusive, y bottom-up) with the current fill colour. The margin is not left
//    undrawn: the game paints it black every frame, one strip per call. Measured with a gdb dprintf
//    on that function (run geom, 120 s): 4121 calls each with
//        (0,16,21,222) (296,16,319,222) (0,0,319,15) (0,222,319,239)      -- a race
//    and 49 each with
//        (0,0,21,239)  (296,0,319,239)  (0,0,319,45) (0,192,319,239)      -- the intro's letterbox
//    and nothing else. BAR_DBG_RDP (the GLideN64 patch) shows them as the black fills at x 0..21,
//    296..319 and y 0..17, 224..239. Snapping the race's channel rectangle
//    (func_uvchannel_rom_00400B70, called with exactly the inset) changed none of them (run chan2),
//    and neither does hook 1, so they are not derived from either. The hook skips the two side strips
//    at any height and the top and bottom strips only at the inset's height, so the letterbox bars
//    are still drawn.
extern "C" void uvGetScreenWidth(uint8_t *rdram, recomp_context *ctx);
extern "C" void uvGetScreenHeight(uint8_t *rdram, recomp_context *ctx);

namespace {
bool overscanSnapEnabled() {
#if defined(__SWITCH__)
    static const bool on = std::getenv("BAR_KEEP_OVERSCAN_INSET") == nullptr;
#else
    static const bool on = std::getenv("BAR_SNAP_OVERSCAN_INSET") != nullptr;
#endif
    return on;
}

// The getters only load v0; both callers overwrite v0 before reading it, but keep it anyway.
void screenSize(uint8_t *rdram, recomp_context *ctx, int32_t &width, int32_t &height) {
    const gpr savedV0 = ctx->r2;
    uvGetScreenWidth(rdram, ctx);
    width = static_cast<int32_t>(ctx->r2);
    uvGetScreenHeight(rdram, ctx);
    height = static_cast<int32_t>(ctx->r2);
    ctx->r2 = savedV0;
}
} // namespace

extern "C" void bar_clip_rect_adjust(uint8_t *rdram, recomp_context *ctx) {
    static const bool dbg = std::getenv("BAR_DBG_CLIPRECT") != nullptr;
    const bool snap = overscanSnapEnabled();
    if (!snap && !dbg) {
        return;
    }
    int32_t width = 0, height = 0;
    screenSize(rdram, ctx, width, height);
    static int dbgLines = 0;
    if (dbg && (dbgLines < 40)) {
        ++dbgLines;
        std::fprintf(stderr, "[cliprect] screen %dx%d, x %d..%d, y %d..%d\n", width, height,
                     static_cast<int32_t>(ctx->r5), static_cast<int32_t>(ctx->r6),
                     static_cast<int32_t>(ctx->r7), MEM_W(0x10, ctx->r29));
    }
    if (!snap || (width != 320) || (height != 240)) {
        return;
    }
    if (static_cast<int32_t>(ctx->r5) == 22) ctx->r5 = 0;
    if (static_cast<int32_t>(ctx->r6) == 297) ctx->r6 = width;
    if (static_cast<int32_t>(ctx->r7) == 16) ctx->r7 = 0;
    if (MEM_W(0x10, ctx->r29) == 223) MEM_W(0x10, ctx->r29) = height;
}

// a0..a3 are the fill's x0, y0, x1, y1 (inclusive, y bottom-up). Returns nonzero to skip the fill.
extern "C" int bar_skip_margin_fill(uint8_t *rdram, recomp_context *ctx) {
    if (!overscanSnapEnabled()) {
        return 0;
    }
    int32_t width = 0, height = 0;
    screenSize(rdram, ctx, width, height);
    if ((width != 320) || (height != 240)) {
        return 0;
    }
    const int32_t x0 = static_cast<int32_t>(ctx->r4), y0 = static_cast<int32_t>(ctx->r5);
    const int32_t x1 = static_cast<int32_t>(ctx->r6), y1 = static_cast<int32_t>(ctx->r7);
    const bool side = ((x0 == 0) && (x1 == 21)) || ((x0 == 296) && (x1 == 319));
    const bool band = (x0 == 0) && (x1 == 319) &&
                      (((y0 == 0) && (y1 == 15)) || ((y0 == 222) && (y1 == 239)));
    static const bool dbg = std::getenv("BAR_DBG_CLIPRECT") != nullptr;
    static int dbgLines = 0;
    if (dbg && (dbgLines < 40)) {
        ++dbgLines;
        std::fprintf(stderr, "[marginfill] x %d..%d, y %d..%d: %s\n", x0, x1, y0, y1,
                     (side || band) ? "skipped" : "drawn");
    }
    return (side || band) ? 1 : 0;
}

// The sun's glare. Rule T of scripts/fix-recompiled.sh; the Switch build only.
//
// func_glare_00400518 finds the sun's place on the screen, for the race's inset (x 22..297, y 16..223, y from the bottom).
// The race fills the screen here (above), so the place is moved with it. func_glare_00400BA4 then counts how many of 25
// pixels around it are sky in the depth buffer in RDRAM, where GLideN64 never writes it: every pixel looked like sky and
// the sun shone through hills and in caves. The renderer counts them on the GPU instead (port/switch/platform/sun_query.cpp).
#if defined(__SWITCH__)
namespace bar::nx { float sun_visibility(bool on_screen, float x, float y); }
extern "C" int32_t* section_addresses;

namespace {
constexpr int kGlareSection = 71, kSun = 0xDF0;     // +0x14 share seen, +0x18 x, +0x1C y, +0x20 s16: in front of the camera
float floatAt(uint8_t *rdram, gpr at) {
    const int32_t bits = MEM_W(0, at);
    float f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}
void setFloat(uint8_t *rdram, gpr at, float f) {
    int32_t bits;
    std::memcpy(&bits, &f, sizeof(bits));
    MEM_W(0, at) = bits;
}
gpr sunAt(int offset) { return (gpr)(int32_t)(section_addresses[kGlareSection] + kSun + offset); }
} // namespace

extern "C" void bar_glare_position(uint8_t *rdram) {
    if (!overscanSnapEnabled() || MEM_H(0, sunAt(0x20)) == 0) return;
    setFloat(rdram, sunAt(0x18), (floatAt(rdram, sunAt(0x18)) - 22.5f) * (320.0f / 276.0f) + 0.5f);
    setFloat(rdram, sunAt(0x1C), (floatAt(rdram, sunAt(0x1C)) - 16.5f) * (240.0f / 208.0f) + 0.5f);
}

// Returns nonzero: the game's own count is left out.
extern "C" int bar_glare_visibility(uint8_t *rdram) {
    const bool wanted = MEM_W(0x5D98, (gpr)(int32_t)0x80020000) != 0 && MEM_H(0, sunAt(0x20)) != 0;
    const float x = floatAt(rdram, sunAt(0x18)), y = floatAt(rdram, sunAt(0x1C));
    const float share = bar::nx::sun_visibility(wanted && x >= 0 && x < 320 && y >= 0 && y < 240, x, 240.0f - y);
    if (wanted) setFloat(rdram, sunAt(0x14), share);
    static const bool dbg = std::getenv("BAR_DBG_SUN") != nullptr;
    static int calls = 0;
    if (dbg && wanted && calls++ % 15 == 0) {
        std::fprintf(stdout, "[sun] x %.0f y %.0f from the top, %.0f %% seen\n", x, 240.0f - y, share * 100.0f);
    }
    return 1;
}
#else
extern "C" void bar_glare_position(uint8_t *) {}
extern "C" int bar_glare_visibility(uint8_t *) { return 0; }
#endif

// How far away the cars keep their full model.
//
// Every moving object is drawn by func_uvdobj_rom_00401240, which asks the model for the level of detail at the
// object's distance (func_uvmodel_rom_00400608): the model's levels are 12 bytes each, the squared distance up to
// which a level is used at +4. A Beetle goes from its full model to a box without wheels or lamps while it is still
// large on a 720p screen, and in Mount Mayhem's haze that box is what the rivals look like. The Switch build keeps a
// more detailed level that many times as far (BAR_CAR_DETAIL, for comparing; 1 = the game's own). Where an object
// stops being drawn at all does not change. BAR_DBG_LOD=1 prints each model's levels once.
//
// The scenery (func_uvterra_rom_004076A8) asks the same way. There the simpler levels leave parts out: a curve's sign on
// two legs is a floating board until one is close. BAR_SCENERY_DETAIL, rule X.
//
// `lod` is what the model answered, 0xFF = not drawn; the result replaces it. Rule R of scripts/fix-recompiled.sh.
#if defined(__SWITCH__)
namespace {
void traceLevels(uint8_t *rdram, const char* what, unsigned model) {
    static const bool trace = std::getenv("BAR_DBG_LOD") != nullptr;
    static unsigned seen[256];
    static int seenCount = 0;
    if (!trace || seenCount == 256) return;
    for (int i = 0; i < seenCount; i++) {
        if (seen[i] == model) return;
    }
    seen[seenCount++] = model;
    const gpr m = (gpr)(int32_t)model, levels = (gpr)MEM_W(0, m);
    const int count = MEM_BU(4, m);
    std::fprintf(stderr, "[lod] %s %08X, %d levels up to:", what, model, count);
    for (int i = 0; i < count; i++) {
        std::fprintf(stderr, " %.0f (%d parts)", std::sqrt(asFloat((unsigned)MEM_W(i * 12 + 4, levels))), MEM_BU(i * 12 + 8, levels));
    }
    std::fprintf(stderr, "\n");
}

// The level for a distance that many times shorter.
int nearerLevel(uint8_t *rdram, unsigned model, float distance2, int lod, float times) {
    const gpr m = (gpr)(int32_t)model, levels = (gpr)MEM_W(0, m);
    if (lod <= 0 || lod >= MEM_BU(4, m) || times == 1.0f) return lod;
    distance2 /= times * times;
    for (int i = 0; i < lod; i++) {
        if (distance2 <= asFloat((unsigned)MEM_W(i * 12 + 4, levels))) return i;
    }
    return lod;
}
} // namespace

extern "C" int bar_object_detail(uint8_t *rdram, unsigned model, unsigned distance2Bits, int lod) {
    static const float kDetail = envScale("BAR_CAR_DETAIL", 4.0f, 64.0f);
    traceLevels(rdram, "object", model);
    return nearerLevel(rdram, model, asFloat(distance2Bits), lod, kDetail);
}

extern "C" int bar_scenery_detail(uint8_t *rdram, unsigned model, unsigned distance2Bits, int lod) {
    static const float kDetail = envScale("BAR_SCENERY_DETAIL", 4.0f, 64.0f);
    traceLevels(rdram, "scenery", model);
    return nearerLevel(rdram, model, asFloat(distance2Bits), lod, kDetail);
}
#else
extern "C" int bar_object_detail(uint8_t *, unsigned, unsigned, int lod) { return lod; }
extern "C" int bar_scenery_detail(uint8_t *, unsigned, unsigned, int lod) { return lod; }
#endif
