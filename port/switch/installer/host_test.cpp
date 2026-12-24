// installer/host_test.cpp - the installer without a console: its work on files, its pages, and the title's files, in a
// scratch folder. check_host_test.py builds and runs it and looks at what it wrote.
//   host_test <rom> <game.nro> <program.nca> <control.nca> <font.ttf>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "setup.h"
#include "title.h"

// Plain SHA-256 and AES-128-XTS in place of libnx's; check_host_test.py opens the result with another implementation.
namespace {
    uint32_t ror(uint32_t v, int n) { return v >> n | v << (32 - n); }
    uint8_t g_box[256];
    uint8_t twice(uint8_t v) { return (uint8_t)(v << 1 ^ (v >> 7) * 0x1B); }
    void make_box() {
        uint8_t p = 1, q = 1;
        do {
            p = (uint8_t)(p ^ twice(p));
            q ^= (uint8_t)(q << 1); q ^= (uint8_t)(q << 2); q ^= (uint8_t)(q << 4);
            if (q & 0x80) q ^= 0x09;
            const auto r = [&](int n) { return (uint8_t)(q << n | q >> (8 - n)); };
            g_box[p] = (uint8_t)(q ^ r(1) ^ r(2) ^ r(3) ^ r(4) ^ 0x63);
        } while (p != 1);
        g_box[0] = 0x63;
    }
    void aes(const uint8_t* key, uint8_t* s) {
        uint8_t k[176], rc = 1;
        std::memcpy(k, key, 16);
        for (int i = 16; i < 176; i += 4) {
            uint8_t t[4] = {k[i - 4], k[i - 3], k[i - 2], k[i - 1]};
            if (i % 16 == 0) {
                const uint8_t f = t[0];
                t[0] = (uint8_t)(g_box[t[1]] ^ rc); t[1] = g_box[t[2]]; t[2] = g_box[t[3]]; t[3] = g_box[f];
                rc = twice(rc);
            }
            for (int j = 0; j < 4; j++) k[i + j] = k[i - 16 + j] ^ t[j];
        }
        for (int i = 0; i < 16; i++) s[i] ^= k[i];
        for (int round = 1; round <= 10; round++) {
            uint8_t t[16];
            for (int i = 0; i < 16; i++) t[i] = g_box[s[(i + 4 * (i % 4)) % 16]];
            for (int c = 0; c < 16; c += 4) {
                const uint8_t all = t[c] ^ t[c + 1] ^ t[c + 2] ^ t[c + 3], first = t[c];
                for (int r = 0; r < 4 && round < 10; r++) t[c + r] ^= all ^ twice(t[c + r] ^ (r < 3 ? t[c + r + 1] : first));
            }
            for (int i = 0; i < 16; i++) s[i] = t[i] ^ k[round * 16 + i];
        }
    }
    void write(const char* path, const void* data, size_t size) {
        std::FILE* const f = std::fopen(path, "wb");
        std::fwrite(data, 1, size, f);
        std::fclose(f);
    }
}

void setup::sha256(uint8_t* out, const void* data, size_t size) {
    static uint32_t k[64], start[8];
    if (k[0] == 0) {        // fractions of the roots of the first primes
        int n = 0;
        for (int p = 2; n < 64; p++) {
            bool prime = true;
            for (int d = 2; d * d <= p; d++) prime = prime && p % d != 0;
            if (!prime) continue;
            const auto root = [&](int e) {
                __extension__ typedef unsigned __int128 Wide;
                uint64_t v = 0;     // floor(p^(1/e) * 2^32)
                for (int b = 35; b >= 0; b--) {
                    const uint64_t t = v | 1ull << b;
                    // t^e <= p * 2^(32e), with t below 2^36: the cube needs 108 bits
                    Wide power = 1;
                    for (int i = 0; i < e; i++) power *= t;
                    if (power <= (Wide)p << (32 * e)) v = t;
                }
                return (uint32_t)v;
            };
            if (n < 8) start[n] = root(2);
            k[n++] = root(3);
        }
    }
    Bytes m(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    for (int i = 7; i >= 0; i--) m.push_back((uint8_t)((uint64_t)size * 8 >> (8 * i)));
    uint32_t h[8];
    std::memcpy(h, start, 32);
    for (size_t at = 0; at < m.size(); at += 64) {
        uint32_t w[64], v[8];
        for (int i = 0; i < 16; i++) w[i] = (uint32_t)m[at + i * 4] << 24 | m[at + i * 4 + 1] << 16 | m[at + i * 4 + 2] << 8 | m[at + i * 4 + 3];
        for (int i = 16; i < 64; i++) {
            w[i] = w[i - 16] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] + (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
        }
        std::memcpy(v, h, 32);
        for (int i = 0; i < 64; i++) {
            const uint32_t a = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
            const uint32_t b = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            for (int j = 7; j > 0; j--) v[j] = v[j - 1];
            v[4] += a;
            v[0] = a + b;
        }
        for (int i = 0; i < 8; i++) h[i] += v[i];
    }
    for (int i = 0; i < 32; i++) out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
}

void setup::encrypt_header(uint8_t* header, size_t size, const uint8_t* key) {
    make_box();
    for (size_t at = 0; at < size; at += 0x200) {
        uint8_t tweak[16] = {};
        tweak[15] = (uint8_t)(at / 0x200);
        aes(key + 16, tweak);
        for (size_t b = at; b < at + 0x200; b += 16) {
            for (int i = 0; i < 16; i++) header[b + i] ^= tweak[i];
            aes(key, header + b);
            for (int i = 0; i < 16; i++) header[b + i] ^= tweak[i];
            uint8_t carry = 0;
            for (uint8_t& t : tweak) {
                const uint8_t next = t >> 7;
                t = (uint8_t)(t << 1 | carry);
                carry = next;
            }
            if (carry) tweak[0] ^= 0x87;
        }
    }
}

int main(int, char** argv) {
    using namespace setup;
    const Progress quiet = [](int) {};
    Bytes rom;
    std::printf("rom %d\n", (int)read_rom(argv[1], rom));
    Bytes other;
    std::printf("nro as rom %d, missing %d\n", (int)read_rom(argv[2], other), (int)read_rom("nothing.z64", other));
    adopt_old_folder();
    std::printf("space %d\n", enough_space());
    for (int i = 0; i < 2; i++) {
        int count = 0;
        const int game = (int)copy_game(argv[2], quiet), copy = (int)copy_rom(rom, quiet), shaders = make_shaders(rom, count);
        std::printf("game %d, rom %d, shaders %d (%d)\n", game, copy, shaders, count);
    }
    uint8_t key[32];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i * 7 + 1);
    std::vector<Content> c;
    c.push_back(seal(read_file(argv[3]), 1, key));
    c.push_back(seal(read_file(argv[4]), 2, key));
    c.push_back(make_meta(c, key));
    for (size_t i = 0; i < 3; i++) write(("sealed" + std::to_string(i) + ".nca").c_str(), c[i].file.data(), c[i].file.size());

    const Bytes art = read_file("art.rgba");
    std::vector<uint32_t> picture(art.size() / 4);
    std::memcpy(picture.data(), art.data(), picture.size() * 4);
    std::printf("font %d\n", screens_begin(read_file(argv[5]), {}, picture));
    std::vector<uint32_t> pixels((size_t)kWidth * kHeight);
    for (int language = 0; language < kLanguages; language++) {
        View v;
        v.language = (Language)language;
        const auto page = [&](const char* name) {
            draw(v, pixels.data(), kWidth);
            write(("page_" + std::to_string(language) + "_" + name + ".rgba").c_str(), pixels.data(), pixels.size() * 4);
        };
        page("1");
        v.page = Page::Browse;
        v.folder = "sdmc:/a folder/with a long name/that goes on and on/until it is much too long for the line it is on/n64/";
        v.entries = list_folder("browse");
        v.chosen = 9, v.top = 1;
        v.refused = Rom::OtherGame;
        page("2");
        v.page = Page::Confirm;
        v.rom = "sdmc:/roms/n64/Beetle Adventure Racing! (USA) (En,Fr,De).n64";
        page("3");
        v.page = Page::Working;
        v.steps[0] = State::Good, v.steps[1] = State::Now, v.percent = 40;
        page("4");
        v.page = Page::Done;
        v.steps[1] = State::Kept, v.steps[2] = v.steps[3] = State::Good;
        page("5");
        v.steps[3] = State::Failed, v.problem = "ncm content: 2005-0002";
        page("6");
        v.steps[0] = State::Failed, v.steps[1] = v.steps[2] = v.steps[3] = State::Waiting;
        page("7");
    }
}
