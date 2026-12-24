// installer/title_files.cpp - the files of the icon's title (NCAs) as a console wants them. make-title-files.py has made
// two of them but for their header's encryption; the third, the list with their hashes, is made here.
// Format: https://switchbrew.org/wiki/NCA and /wiki/CNMT. The sections themselves are not encrypted.
#include "title.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {
    using setup::Bytes;
    constexpr size_t kHeader = 0xC00, kUnit = 0x200;

    template <typename T> void put(Bytes& b, size_t at, T v) {
        if (b.size() < at + sizeof(T)) b.resize(at + sizeof(T));
        std::memcpy(&b[at], &v, sizeof(T));
    }
    void put(Bytes& b, size_t at, const void* data, size_t size) {
        if (b.size() < at + size) b.resize(at + size);
        std::memcpy(&b[at], data, size);
    }
    size_t round_up(size_t v, size_t to) { return (v + to - 1) / to * to; }

    // The packaged content meta: what the title consists of.
    Bytes package(const std::vector<setup::Content>& contents) {
        Bytes m(0x30);
        put<uint64_t>(m, 0x00, setup::kTitleId);
        put<uint8_t>(m, 0x0C, 0x80);                                // Application, version 0
        put<uint16_t>(m, 0x0E, 0x10);                               // bytes of the application's own header
        put<uint16_t>(m, 0x10, static_cast<uint16_t>(contents.size()));
        put<uint64_t>(m, 0x20, setup::kTitleId + 0x1000);           // the id an update would have; no system version required
        for (const setup::Content& c : contents) {
            const size_t at = m.size();
            put(m, at, c.hash.data(), 32);
            put(m, at + 0x20, c.hash.data(), 16);
            put<uint32_t>(m, at + 0x30, static_cast<uint32_t>(c.file.size()));
            put<uint8_t>(m, at + 0x36, c.type);
            put<uint8_t>(m, at + 0x37, 0);
        }
        m.resize(m.size() + 0x20);                                  // a digest nobody checks
        return m;
    }

    // A PFS0 of one file.
    Bytes one_file(const char* name, const Bytes& file) {
        const size_t names = round_up(0x28 + std::strlen(name) + 1, 0x20) - 0x28;
        Bytes p(0x28 + names);
        put(p, 0x00, "PFS0", 4);
        put<uint32_t>(p, 0x04, 1);
        put<uint32_t>(p, 0x08, static_cast<uint32_t>(names));
        put<uint64_t>(p, 0x18, file.size());
        put(p, 0x28, name, std::strlen(name));
        put(p, 0x28 + names, file.data(), file.size());
        return p;
    }
}

setup::Content setup::seal(Bytes plain, uint8_t type, const uint8_t* key) {
    Content c{std::move(plain), {}, type};
    encrypt_header(c.file.data(), kHeader, key);
    sha256(c.hash.data(), c.file.data(), c.file.size());
    return c;
}

setup::Content setup::make_meta(const std::vector<Content>& contents, const uint8_t* key) {
    char name[48];
    std::snprintf(name, sizeof(name), "Application_%016llx.cnmt", (unsigned long long)kTitleId);
    const Bytes files = one_file(name, package(contents));

    constexpr uint32_t kBlock = 0x1000;     // one hash for each, before the files
    Bytes table;
    for (size_t at = 0; at < files.size(); at += kBlock) {
        uint8_t hash[32];
        sha256(hash, &files[at], std::min<size_t>(kBlock, files.size() - at));
        put(table, table.size(), hash, 32);
    }
    const size_t start = round_up(table.size(), kUnit);

    Bytes b(kHeader);
    put(b, kHeader, table.data(), table.size());
    put(b, kHeader + start, files.data(), files.size());
    b.resize(round_up(b.size(), kUnit));

    put(b, 0x200, "NCA3", 4);
    put<uint8_t>(b, 0x205, 1);              // Meta
    put<uint64_t>(b, 0x208, b.size());
    put<uint64_t>(b, 0x210, kTitleId);
    put<uint32_t>(b, 0x21C, 0x000C1100);    // SDK version
    put<uint32_t>(b, 0x240, kHeader / kUnit);
    put<uint32_t>(b, 0x244, static_cast<uint32_t>(b.size() / kUnit));
    put<uint32_t>(b, 0x248, 1);
    put<uint16_t>(b, 0x400, 2);
    put<uint8_t>(b, 0x402, 1);              // PFS0
    put<uint8_t>(b, 0x403, 2);              // hashed with SHA-256
    put<uint8_t>(b, 0x404, 1);              // not encrypted
    sha256(&b[0x408], table.data(), table.size());
    put<uint32_t>(b, 0x428, kBlock);
    put<uint32_t>(b, 0x42C, 2);
    put<uint64_t>(b, 0x438, table.size());
    put<uint64_t>(b, 0x440, start);
    put<uint64_t>(b, 0x448, files.size());
    sha256(&b[0x280], &b[0x400], 0x200);
    return seal(std::move(b), 0, key);
}
