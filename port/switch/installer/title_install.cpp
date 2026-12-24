// installer/title_install.cpp - puts the icon on the HOME menu: a title of its own whose program starts the game's .nro
// (launcher/). Its three files go through the system's content manager (ncm), then the menu is told about it (ns).
//
// The key for the files' headers is not in here: the console's security chip derives it from two public constants (spl). Before
// anything is written it is tried on a file the console has already.
#include "title.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include <switch.h>

namespace {
    using setup::Content;

    std::string failed(const char* what, Result rc) {
        char text[96];
        std::snprintf(text, sizeof(text), "%s: %04u-%04u", what, 2000 + R_MODULE(rc), R_DESCRIPTION(rc));
        return text;
    }

    Result header_key(uint8_t* key) {
        static const uint8_t kKek[0x10] = {0x1F, 0x12, 0x91, 0x3A, 0x4A, 0xCB, 0xF0, 0x0D, 0x4C, 0xDE, 0x3A, 0xF6, 0xD5, 0x23, 0x88, 0x2A};
        static const uint8_t kKey[0x20] = {0x5A, 0x3E, 0xD8, 0x4F, 0xDE, 0xC0, 0xD8, 0x26, 0x31, 0xF7, 0xE2, 0x5D, 0x19, 0x7B, 0xF5, 0xD0,
                                           0x1C, 0x9B, 0x7B, 0xFA, 0xF6, 0x28, 0x18, 0x3D, 0x71, 0xF6, 0x4D, 0x73, 0xF1, 0x50, 0xB9, 0xD2};
        Result rc = splCryptoInitialize();
        if (R_FAILED(rc)) return rc;
        uint8_t kek[0x10];
        rc = splCryptoGenerateAesKek(kKek, 0, 0, kek);
        if (R_SUCCEEDED(rc)) rc = splCryptoGenerateAesKey(kek, kKey, key);
        if (R_SUCCEEDED(rc)) rc = splCryptoGenerateAesKey(kek, kKey + 0x10, key + 0x10);
        splCryptoExit();
        return rc;
    }

    // Whether the key opens the header of one of the system's own files.
    bool key_fits(const uint8_t* key) {
        NcmContentStorage system;
        if (R_FAILED(ncmOpenContentStorage(&system, NcmStorageId_BuiltInSystem))) return false;
        NcmContentId ids[8];
        s32 count = 0;
        bool fits = false;
        ncmContentStorageListContentId(&system, ids, 8, &count, 0);
        for (s32 i = 0; i < count && !fits; i++) {
            uint8_t header[0x400];
            if (R_FAILED(ncmContentStorageReadContentIdFile(&system, header, sizeof(header), &ids[i], 0))) continue;
            Aes128XtsContext xts;
            aes128XtsContextCreate(&xts, key, key + 0x10, false);
            aes128XtsContextResetSector(&xts, 1, true);
            aes128XtsDecrypt(&xts, header + 0x200, header + 0x200, 0x200);
            fits = std::memcmp(header + 0x200, "NCA", 3) == 0;
        }
        ncmContentStorageClose(&system);
        return fits;
    }

    NcmContentId id_of(const Content& c) {
        NcmContentId id;
        std::memcpy(id.c, c.hash.data(), sizeof(id.c));
        return id;
    }

    Result store(NcmContentStorage* storage, const Content& c) {
        const NcmContentId id = id_of(c);
        bool there = false;
        if (R_SUCCEEDED(ncmContentStorageHas(storage, &there, &id)) && there) return 0;
        NcmPlaceHolderId place;
        Result rc = ncmContentStorageGeneratePlaceHolderId(storage, &place);
        if (R_SUCCEEDED(rc)) rc = ncmContentStorageCreatePlaceHolder(storage, &id, &place, static_cast<s64>(c.file.size()));
        if (R_FAILED(rc)) return rc;
        constexpr size_t kPiece = 0x100000;
        for (size_t at = 0; at < c.file.size() && R_SUCCEEDED(rc); at += kPiece) {
            rc = ncmContentStorageWritePlaceHolder(storage, &place, at, c.file.data() + at, std::min(kPiece, c.file.size() - at));
        }
        if (R_SUCCEEDED(rc)) rc = ncmContentStorageRegister(storage, &id, &place);
        if (R_FAILED(rc)) ncmContentStorageDeletePlaceHolder(storage, &place);
        return rc;
    }

    constexpr NcmContentMetaKey kMetaKey = {setup::kTitleId, 0, NcmContentMetaType_Application, NcmContentInstallType_Full, {0, 0}};

    // The files of an icon that was there before, except those that the new one has too.
    void remove_old(NcmContentStorage* storage, const std::vector<NcmContentInfo>& old, const std::vector<Content>& now) {
        for (const NcmContentInfo& info : old) {
            const bool used = std::any_of(now.begin(), now.end(), [&](const Content& c) {
                return std::memcmp(c.hash.data(), info.content_id.c, sizeof(info.content_id.c)) == 0;
            });
            if (!used) ncmContentStorageDelete(storage, &info.content_id);
        }
    }

    // IApplicationManagerInterface has these, and libnx does not.
    Result tell_menu(NcmStorageId where) {
        Result rc = nsInitialize();
        if (R_FAILED(rc)) return rc;
        Service opened{}, *manager = &opened;
        const bool own = hosversionAtLeast(3, 0, 0);
        if (own) rc = nsGetApplicationManagerInterface(&opened);
        else manager = nsGetServiceSession_ApplicationManagerInterface();
        if (R_SUCCEEDED(rc)) {
            const u64 title = setup::kTitleId;
            serviceDispatchIn(manager, 27, title);          // DeleteApplicationRecord: one of an earlier installation
            const struct { u8 event; u8 pad[7]; u64 title; } in = {3, {}, title};       // 3: installed
            const struct { NcmContentMetaKey key; u8 storage; u8 pad[7]; } record = {kMetaKey, static_cast<u8>(where), {}};
            static_assert(sizeof(in) == 0x10 && sizeof(record) == 0x18);
            rc = serviceDispatchIn(manager, 16, in,         // PushApplicationRecord
                .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_In},
                .buffers = {{&record, sizeof(record)}});
            serviceDispatchIn(manager, 404, title);         // InvalidateApplicationControlCache: a new picture or name
            if (own) serviceClose(&opened);
        }
        nsExit();
        return rc;
    }

    std::string install_to(NcmStorageId where, const std::vector<Content>& contents) {
        NcmContentStorage storage;
        NcmContentMetaDatabase db;
        Result rc = ncmOpenContentStorage(&storage, where);
        if (R_FAILED(rc)) return failed("ncm storage", rc);
        rc = ncmOpenContentMetaDatabase(&db, where);
        if (R_FAILED(rc)) {
            ncmContentStorageClose(&storage);
            return failed("ncm database", rc);
        }
        std::vector<NcmContentInfo> old(16);
        s32 count = 0;
        if (R_FAILED(ncmContentMetaDatabaseListContentInfo(&db, &count, old.data(), 16, &kMetaKey, 0))) count = 0;
        old.resize(static_cast<size_t>(count));

        std::string problem;
        for (const Content& c : contents) {
            rc = store(&storage, c);
            if (R_FAILED(rc)) {
                problem = failed("ncm content", rc);
                break;
            }
        }
        if (problem.empty()) {
            struct {
                NcmContentMetaHeader header;
                NcmApplicationMetaExtendedHeader application;
                NcmContentInfo info[3];
            } meta{};
            static_assert(sizeof(meta) == 8 + 16 + 3 * 24);
            meta.header.extended_header_size = sizeof(meta.application);
            meta.header.content_count = 3;
            meta.application.patch_id = setup::kTitleId + 0x1000;
            for (size_t i = 0; i < 3; i++) {
                meta.info[i].content_id = id_of(contents[i]);
                ncmU64ToContentInfoSize(contents[i].file.size(), &meta.info[i]);
                meta.info[i].content_type = contents[i].type;
            }
            rc = ncmContentMetaDatabaseSet(&db, &kMetaKey, &meta, sizeof(meta));
            if (R_SUCCEEDED(rc)) rc = ncmContentMetaDatabaseCommit(&db);
            if (R_FAILED(rc)) problem = failed("ncm database", rc);
        }
        if (problem.empty()) {
            remove_old(&storage, old, contents);
            rc = tell_menu(where);
            if (R_FAILED(rc)) problem = failed("ns", rc);
        }
        if (!problem.empty() && problem.rfind("ns", 0) != 0) {      // nothing refers to what was written
            for (const Content& c : contents) {
                const NcmContentId id = id_of(c);
                const bool before = std::any_of(old.begin(), old.end(), [&](const NcmContentInfo& info) {
                    return std::memcmp(info.content_id.c, id.c, sizeof(id.c)) == 0;
                });
                if (!before) ncmContentStorageDelete(&storage, &id);
            }
        }
        ncmContentMetaDatabaseClose(&db);
        ncmContentStorageClose(&storage);
        return problem;
    }
}

void setup::sha256(uint8_t* out, const void* data, size_t size) { sha256CalculateHash(out, data, size); }

void setup::encrypt_header(uint8_t* header, size_t size, const uint8_t* key) {
    Aes128XtsContext xts;
    aes128XtsContextCreate(&xts, key, key + 0x10, true);
    for (size_t at = 0; at < size; at += 0x200) {
        aes128XtsContextResetSector(&xts, at / 0x200, true);
        aes128XtsEncrypt(&xts, header + at, header + at, 0x200);
    }
}

std::string setup::install_title(Bytes program, Bytes control) {
    if (program.size() < 0xC00 || control.size() < 0xC00) return "files";
    uint8_t key[0x20];
    Result rc = header_key(key);
    if (R_FAILED(rc)) return failed("spl", rc);
    rc = ncmInitialize();
    if (R_FAILED(rc)) return failed("ncm", rc);
    std::string problem;
    if (!key_fits(key)) {
        problem = "header key";
    } else {
        std::vector<Content> contents;
        contents.push_back(seal(std::move(program), NcmContentType_Program, key));
        contents.push_back(seal(std::move(control), NcmContentType_Control, key));
        contents.push_back(make_meta(contents, key));
        // The SD card, where the game is too; the console's memory when the card has no place for titles.
        problem = install_to(NcmStorageId_SdCard, contents);
        if (problem.rfind("ncm storage", 0) == 0) problem = install_to(NcmStorageId_BuiltInUser, contents);
    }
    ncmExit();
    return problem;
}
