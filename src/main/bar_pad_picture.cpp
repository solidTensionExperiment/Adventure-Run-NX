// bar_pad_picture.cpp - a Switch controller in the Controller options' background picture.
//
// The game's Controller screen shows its N64 controller as part of one 240x178 background picture
// (file UVBT 0x1D; UVBT 0x57 is the paler copy behind the Custom list). The Switch build repaints the
// picture as it is loaded: the N64 controller's area is filled in from the pixels around it, and a
// Switch controller goes on top - bar_pad_image.inc, made by scripts/switch-pad-image.py from the
// picture the port's owner chose, with the button letters drawn again here because they are too small
// to survive the scaling. The labels that point at its buttons are in bar_controller.cpp, which shares
// the positions in bar_pad_picture.h.
//
// The two pictures are recognised by a checksum of their pixels, so no other picture is ever touched.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <vector>

#include "bar_pad_picture.h"

extern "C" void bar_breathe();       // bar_preempt.cpp: lets the sound have its turn in long work

namespace {
    using namespace bar::pad_picture;

#include "bar_pad_image.inc"

    struct Colour { float r, g, b; };
    struct Layer { Colour c; float a; };

    float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

    // ---- Shapes: signed distance to the edge, negative inside ------------------------------------
    float circle(float x, float y, float cx, float cy, float r) {
        return std::hypot(x - cx, y - cy) - r;
    }
    // A thick line whose radius goes from ra at a to rb at b.
    float capsule(float x, float y, float ax, float ay, float bx, float by, float ra, float rb) {
        const float dx = bx - ax, dy = by - ay;
        const float t = clamp01(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy));
        return std::hypot(x - ax - t * dx, y - ay - t * dy) - (ra + (rb - ra) * t);
    }
    float box(float x, float y, float cx, float cy, float hw, float hh, float r) {
        const float qx = std::fabs(x - cx) - hw + r, qy = std::fabs(y - cy) - hh + r;
        return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
    }
    // 5x5 letters for the four face buttons, one row per string.
    const char* const kLetterX[5] = {"#...#", ".#.#.", "..#..", ".#.#.", "#...#"};
    const char* const kLetterY[5] = {"#...#", ".#.#.", "..#..", "..#..", "..#.."};
    const char* const kLetterA[5] = {".###.", "#...#", "#####", "#...#", "#...#"};
    const char* const kLetterB[5] = {"####.", "#...#", "####.", "#...#", "####."};
    bool in_letter(const char* const rows[5], float x, float y, float cx, float cy) {
        const int col = (int)std::floor(x - cx + 2.5f), row = (int)std::floor(y - cy + 2.5f);
        return col >= 0 && col < 5 && row >= 0 && row < 5 && rows[row][col] == '#';
    }

    constexpr Colour kFace{0.21f, 0.23f, 0.25f};
    constexpr Colour kLetter{0.84f, 0.86f, 0.88f};

    // The controller's own pixel at (x, y) of the game's picture.
    Layer controller(int x, int y) {
        const int ix = x - kImageLeft, iy = y - kImageTop;
        if (ix < 0 || ix >= kImageWidth || iy < 0 || iy >= kImageHeight) {
            return {{0, 0, 0}, 0.0f};
        }
        const uint16_t v = kImageColour[iy * kImageWidth + ix];
        Layer out{{((v >> 10) & 31) / 31.0f, ((v >> 5) & 31) / 31.0f, (v & 31) / 31.0f},
                  (float)(kImageAlpha[iy][ix] - 'a') / 16.0f};
        const float cx = (float)x + 0.5f, cy = (float)y + 0.5f;
        const struct { float x, y; const char* const* letter; } face[4] = {
            {kFaceX, kFaceY - kFaceStepY, kLetterX}, {kFaceX + kFaceStep, kFaceY, kLetterA},
            {kFaceX, kFaceY + kFaceStepY, kLetterB}, {kFaceX - kFaceStep, kFaceY, kLetterY}};
        for (const auto& b : face) {
            // The scaled letter is a grey smudge: the button's face goes over it, then the letter.
            if (circle(cx, cy, b.x, b.y, 3.4f) < 0.0f) out.c = kFace;
            if (in_letter(b.letter, cx, cy, b.x, b.y)) out.c = kLetter;
        }
        const float minus_x = kCentreX - kPlusStep, plus_x = kCentreX + kPlusStep;
        if (box(cx, cy, minus_x, kPlusY, 1.5f, 0.5f, 0.0f) <= 0.0f || box(cx, cy, plus_x, kPlusY, 1.5f, 0.5f, 0.0f) <= 0.0f ||
            box(cx, cy, plus_x, kPlusY, 0.5f, 1.5f, 0.0f) <= 0.0f) {
            out.c = kLetter;
        }
        return out;
    }

    // The area of the N64 controller in the game's picture, with its soft outline.
    bool in_old_controller(int x, int y) {
        const float mx = std::fabs((float)x - 123.0f);
        return box(mx, (float)y, 0.0f, 77.0f, 47.0f, 27.0f, 16.0f) < 0.0f ||          // body
               capsule(mx, (float)y, 34.0f, 84.0f, 33.0f, 108.0f, 12.0f, 11.0f) < 0.0f ||  // outer grips
               capsule(mx, (float)y, 0.0f, 90.0f, 0.0f, 122.0f, 17.0f, 13.0f) < 0.0f;      // middle grip
    }
}

void bar::pad_picture::draw(std::vector<uint16_t>& pixels, bool pale) {
    const int n = kWidth * kHeight;
    std::vector<Colour> img(n);
    for (int i = 0; i < n; i++) {
        const uint16_t v = pixels[i];
        img[i] = {((v >> 11) & 31) / 31.0f, ((v >> 6) & 31) / 31.0f, ((v >> 1) & 31) / 31.0f};
    }

    // Fill the N64 controller's area in: every pixel becomes the average of its neighbours until the
    // surroundings have spread across it. Starts from the row's two edges, so few passes are needed.
    std::vector<int> hole;
    for (int y = 1; y < kHeight - 1; y++) {
        int x0 = -1, x1 = -1;
        for (int x = 1; x < kWidth - 1; x++) {
            if (in_old_controller(x, y)) {
                if (x0 < 0) x0 = x;
                x1 = x;
                hole.push_back(y * kWidth + x);
            }
        }
        if (x0 < 0) continue;
        const Colour a = img[y * kWidth + x0 - 1], b = img[y * kWidth + x1 + 1];
        for (int x = x0; x <= x1; x++) {
            if (in_old_controller(x, y)) {
                const float t = (float)(x - x0 + 1) / (float)(x1 - x0 + 2);
                img[y * kWidth + x] = {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
            }
        }
    }
    for (int pass = 0; pass < 60; pass++) {
        bar_breathe();
        for (const int i : hole) {
            const Colour &l = img[i - 1], &r = img[i + 1], &u = img[i - kWidth], &d = img[i + kWidth];
            img[i] = {(l.r + r.r + u.r + d.r) * 0.25f, (l.g + r.g + u.g + d.g) * 0.25f, (l.b + r.b + u.b + d.b) * 0.25f};
        }
    }

    std::vector<uint8_t> touched(n, 0);
    for (const int i : hole) touched[i] = 1;
    for (int y = kImageTop; y < kImageTop + kImageHeight; y++) {
        bar_breathe();
        for (int x = kImageLeft; x < kImageLeft + kImageWidth; x++) {
            const Layer l = controller(x, y);
            if (l.a == 0.0f) continue;
            Colour c = l.c;
            if (pale) {   // the Custom list's picture is one blue ramp from navy to white
                const float lum = 0.25f + 0.65f * (0.30f * c.r + 0.59f * c.g + 0.11f * c.b);
                c = {0.06f + 0.80f * lum, 0.05f + 0.80f * lum, 0.40f + 0.58f * lum};
            }
            Colour& p = img[y * kWidth + x];
            p = {p.r + (c.r - p.r) * l.a, p.g + (c.g - p.g) * l.a, p.b + (c.b - p.b) * l.a};
            touched[y * kWidth + x] = 1;
        }
    }

    // Back to 5 bits per channel.
    const auto channel = [](float v) { return (uint16_t)std::clamp((int)(v * 31.0f + 0.5f), 0, 31); };
    for (int i = 0; i < n; i++) {
        if (touched[i]) {
            pixels[i] = (uint16_t)((channel(img[i].r) << 11) | (channel(img[i].g) << 6) | (channel(img[i].b) << 1) | 1);
        }
    }
}

// The help page before a Beetle Battle, with what battle_buttons() in input_switch.cpp makes of the Switch's buttons:
// ZR gas, ZL brake, Y reverse, B weapon. The four words are the picture's own, moved: what is lighter than the
// background without them, on a new shadow; "brake" stays where it is.
void bar::pad_picture::draw_battle(std::vector<uint16_t>& pixels, BattleParts* parts,
                                   void (*write)(std::vector<float>& white, const BattleParts::Word* words)) {
    constexpr int w = kBattleWidth, h = kBattleHeight;
    std::vector<Colour> before(w * h);
    for (int i = 0; i < w * h; i++) {
        const uint16_t v = pixels[i];
        before[i] = {((v >> 11) & 31) / 31.0f, ((v >> 6) & 31) / 31.0f, ((v >> 1) & 31) / 31.0f};
    }
    // Everything to take away: the controller, the words and their lines.
    const auto in_hole = [](int x, int y) {
        const float fx = (float)x, fy = (float)y;
        const float mx = std::fabs(fx - 168.0f);
        return box(fx, fy, 215.0f, 76.0f, 24.0f, 6.5f, 2.0f) < 0.0f || box(mx, fy, 0.0f, 95.0f, 45.0f, 24.0f, 14.0f) < 0.0f || capsule(mx, fy, 34.0f, 100.0f, 33.0f, 127.0f, 13.0f, 12.0f) < 0.0f ||
               capsule(mx, fy, 0.0f, 100.0f, 0.0f, 142.0f, 18.0f, 13.0f) < 0.0f ||
               box(fx, fy, 121.5f, 80.0f, 16.5f, 8.0f, 2.0f) < 0.0f || capsule(fx, fy, 198.0f, 84.0f, 214.0f, 81.0f, 3.0f, 2.4f) < 0.0f ||
               box(fx, fy, 226.0f, 104.0f, 13.0f, 8.0f, 2.0f) < 0.0f || box(fx, fy, 136.0f, 148.0f, 20.0f, 7.5f, 2.0f) < 0.0f ||
               capsule(fx, fy, 124.0f, 85.0f, 136.0f, 90.0f, 4.0f, 4.0f) < 0.0f || capsule(fx, fy, 136.0f, 142.0f, 158.0f, 122.0f, 6.0f, 5.0f) < 0.0f;
    };
    std::vector<Colour> img = before;
    std::vector<int> hole;
    for (int y = 1; y < h - 1; y++) {
        for (int x = 1; x < w - 1; x++) {
            if (in_hole(x, y)) hole.push_back(y * w + x);
        }
    }
    for (const int i : hole) {      // from the row's own edges first, so that it settles sooner
        int l = i, r = i;
        while (l % w > 0 && in_hole(l % w, l / w)) l--;
        while (r % w < w - 1 && in_hole(r % w, r / w)) r++;
        const float t = (float)(i - l) / (float)std::max(r - l, 1);
        const Colour a = before[l], b = r % w < w - 1 ? before[r] : before[l];
        img[i] = {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
    }
    for (int pass = 0; pass < 200; pass++) {
        bar_breathe();
        for (const int i : hole) {
            const Colour &l = img[i - 1], &r = img[i + 1], &u = img[i - w], &d = img[i + w];
            img[i] = {(l.r + r.r + u.r + d.r) * 0.25f, (l.g + r.g + u.g + d.g) * 0.25f, (l.b + r.b + u.b + d.b) * 0.25f};
        }
    }
    const std::vector<Colour> background = img;
    const auto packed = [](const std::vector<Colour>& from) {
        const auto five = [](float v) { return (uint16_t)std::clamp((int)(v * 31.0f + 0.5f), 0, 31); };
        std::vector<uint16_t> to(from.size());
        for (size_t i = 0; i < to.size(); i++) to[i] = (uint16_t)((five(from[i].r) << 11) | (five(from[i].g) << 6) | (five(from[i].b) << 1) | 1);
        return to;
    };

    // The controller at 4/5 of its size, each pixel the average of the ones under it.
    constexpr float kScale = 0.8f, kLeft = 111.0f, kTop = 85.0f;
    for (int y = 0; y < h; y++) {
        bar_breathe();
        for (int x = 0; x < w; x++) {
            Colour sum{0, 0, 0};
            float alpha = 0.0f;
            constexpr int n = 4;
            for (int s = 0; s < n * n; s++) {
                const float sx = ((float)x + ((float)(s % n) + 0.5f) / n - kLeft) / kScale, sy = ((float)y + ((float)(s / n) + 0.5f) / n - kTop) / kScale;
                if (sx < 0.0f || sy < 0.0f) continue;
                const Layer l = controller(kImageLeft + (int)sx, kImageTop + (int)sy);
                sum = {sum.r + l.c.r * l.a, sum.g + l.c.g * l.a, sum.b + l.c.b * l.a};
                alpha += l.a;
            }
            alpha /= n * n;
            Colour& p = img[y * w + x];
            p = {p.r * (1.0f - alpha) + sum.r / (n * n), p.g * (1.0f - alpha) + sum.g / (n * n), p.b * (1.0f - alpha) + sum.b / (n * n)};
        }
    }

    // The big picture's places here; the letters again, which do not survive another scaling.
    const auto at_x = [](float x) { return kLeft + (x - kImageLeft) * kScale; };
    const auto at_y = [](float y) { return kTop + (y - kImageTop) * kScale; };
    const struct { float x, y; const char* const* letter; char name; } face[4] = {
        {kFaceX, kFaceY - kFaceStepY, kLetterX, 'X'}, {kFaceX + kFaceStep, kFaceY, kLetterA, 'A'},
        {kFaceX, kFaceY + kFaceStepY, kLetterB, 'B'}, {kFaceX - kFaceStep, kFaceY, kLetterY, 'Y'}};
    for (const bool letters : {false, true}) {
        for (const auto& b : face) {
            const float cx = std::floor(at_x(b.x)) + 0.5f, cy = std::floor(at_y(b.y)) + 0.5f;
            for (int y = (int)cy - 4; y <= (int)cy + 4; y++) {
                for (int x = (int)cx - 4; x <= (int)cx + 4; x++) {
                    const float px = (float)x + 0.5f, py = (float)y + 0.5f;
                    if (!letters && circle(px, py, cx, cy, 3.2f) < 0.0f) img[y * w + x] = kFace;
                    if (letters && in_letter(b.letter, px, py, cx, cy)) img[y * w + x] = kLetter;
                }
            }
            if (letters && parts != nullptr) parts->letters.push_back({cx, cy, b.name});
        }
        if (!letters && parts != nullptr) {
            parts->base = packed(img);
            parts->background = packed(background);
        }
    }

    // Lines from the words to the buttons.
    const float y_x = std::floor(at_x(kFaceX - kFaceStep)) + 0.5f, b_x = std::floor(at_x(kFaceX)) + 0.5f;
    const BattleParts::Line lines[4] = {
        {127.0f, 84.0f, at_x(kCentreX - kShoulderX) - 1.0f, at_y(kShoulderY) + 0.5f},           // brake, ZL
        {209.0f, 79.0f, at_x(kCentreX + kShoulderX) + 1.0f, at_y(kShoulderY) + 0.5f},           // gas, ZR
        {y_x, 81.0f, y_x, std::floor(at_y(kFaceY)) + 0.5f - 4.0f},                              // reverse, Y
        {174.0f, 138.0f, b_x - 1.0f, std::floor(at_y(kFaceY + kFaceStepY)) + 0.5f + 4.0f}};     // weapon, B
    for (int y = 0; y < h; y++) {
        bar_breathe();
        for (int x = 0; x < w; x++) {
            Colour& p = img[y * w + x];
            const float cx = (float)x + 0.5f, cy = (float)y + 0.5f;
            for (int layer = 0; layer < 2; layer++) {
                for (const auto& l : lines) {
                    const float d = capsule(cx, cy, l.x0, l.y0, l.x1, l.y1, 0.45f, 0.45f);
                    const float a = layer == 0 ? 0.6f * clamp01(1.2f - d) : clamp01(0.5f - d);
                    const float to = layer == 0 ? 0.05f : 0.95f;
                    p = {p.r + (to - p.r) * a, p.g + (to - p.g) * a, p.b + (to - p.b) * a};
                }
            }
        }
    }

    // The words, by their top left corners.
    const BattleParts::Word words[4] = {
        {118, 147, 35, 8, (int)y_x - 17, 71},   // reverse
        {217, 97, 20, 12, 211, 72},             // gas
        {107, 74, 29, 10, 107, 74},             // brake
        {194, 71, 44, 9, 135, 138}};            // weapon
    if (parts != nullptr) {
        parts->words.assign(std::begin(words), std::end(words));
        parts->lines.assign(std::begin(lines), std::end(lines));
    }
    std::vector<float> white(w * h, 0.0f);
    if (write != nullptr) write(white, words);
    for (const auto& word : words) {
        for (int y = 0; y < word.h && write == nullptr; y++) {
            for (int x = 0; x < word.w; x++) {
                const int from = (word.y + y) * w + word.x + x;
                const Colour &p = before[from], &b = background[from];
                const float light = p.r, base = word.y == 71 ? 0.8f : std::min(b.r, 0.72f);    // blue, but nearly white behind "weapon"
                white[(word.to_y + y) * w + word.to_x + x] = clamp01(((light - base) / std::max(1.0f - base, 0.1f) - 0.1f) / 0.6f);
            }
        }
    }
    for (int y = 2; y < h - 2; y++) {
        for (int x = 2; x < w - 2; x++) {
            float shade = 0.0f;
            for (int d = 0; d < 9; d++) shade += white[(y - d / 3) * w + x - d % 3] * (d == 4 ? 0.5f : 0.16f);
            const float a = std::min(shade, 0.85f), l = white[y * w + x];
            Colour& p = img[y * w + x];
            p = {p.r * (1.0f - a), p.g * (1.0f - a), p.b * (1.0f - a)};
            p = {p.r + (1.0f - p.r) * l, p.g + (1.0f - p.g) * l, p.b + (1.0f - p.b) * l};
        }
    }
    const auto channel = [](float v) { return (uint16_t)std::clamp((int)(v * 31.0f + 0.5f), 0, 31); };
    for (int i = 0; i < w * h; i++) {
        const uint16_t v = (uint16_t)((channel(img[i].r) << 11) | (channel(img[i].g) << 6) | (channel(img[i].b) << 1) | 1);
        if ((v ^ pixels[i]) & ~1) pixels[i] = v;
    }
}

uint32_t bar::pad_picture::checksum(const std::vector<uint16_t>& pixels) {
    uint32_t h = 2166136261u;
    for (const uint16_t v : pixels) {
        h = (h ^ (v >> 8)) * 16777619u;
        h = (h ^ (v & 0xFF)) * 16777619u;
    }
    return h;
}
