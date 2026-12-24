// installer/title.h - the title behind the icon on the HOME menu.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace setup {

using Bytes = std::vector<uint8_t>;
constexpr uint64_t kTitleId = 0x0541525F4E580000;       // also in launcher/launcher.json and CMakeLists.txt

struct Content {
    Bytes file;
    std::array<uint8_t, 32> hash;       // its first half is the content's id
    uint8_t type;                       // NcmContentType
};

// title_files.cpp. `key`: the 32 bytes that NCA headers are encrypted with.
Content seal(Bytes plain, uint8_t type, const uint8_t* key);
Content make_meta(const std::vector<Content>& contents, const uint8_t* key);

// title_install.cpp. Empty when the icon is there, else what went wrong.
std::string install_title(Bytes program, Bytes control);

// AES and SHA of libnx, or the host test's.
void sha256(uint8_t* out, const void* data, size_t size);
void encrypt_header(uint8_t* header, size_t size, const uint8_t* key);      // XTS, sectors of 0x200 from 0 on, Nintendo's order

}
