#pragma once
// Include after the update implementation to reuse the console SHA-256 code.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>

namespace nfs4_disc {
namespace hash = nfs4_update::digest;
constexpr unsigned Bytes = 733165440;
constexpr unsigned PartBytes = 1024 * 2352;
constexpr char Expected[] = "f0436c8dc7cf13d73974d75c2cc20bc35543726a5ca5bf51f88f961f6a28fe5d";

inline std::string part_name(const char* path, unsigned index) {
    char suffix[16];
    std::snprintf(suffix, sizeof(suffix), ".%03u", index);
    return path + std::string(suffix);
}

// A cache miss must always fall back to a complete read. Some memory cards
// have no usable timestamps, so never cache a result for those cards.
inline const char* inspect(const char* path, bool& split, unsigned char* stamp, bool& cacheable) {
    struct stat info{};
    split = ::stat(path, &info) != 0;
    hash::SHA256_CTX meta;
    hash::sha256_init(&meta);
    hash::sha256_update(&meta, reinterpret_cast<const unsigned char*>(Expected), sizeof(Expected));
    cacheable = true;
    const unsigned step = split ? PartBytes : Bytes;
    for (unsigned offset = 0; offset < Bytes; offset += step) {
        if (split && ::stat(part_name(path, offset / step).c_str(), &info) != 0)
            return offset ? "Missing BIN part." : "Disc image not found.";
        if (info.st_size != std::min(step, Bytes - offset)) return "Incorrect BIN size or incomplete copy.";
        if (info.st_mtime <= 0) cacheable = false;
        const uint64_t fields[] = {uint64_t(info.st_size), uint64_t(info.st_mtime), uint64_t(info.st_ctime)};
        hash::sha256_update(&meta, reinterpret_cast<const unsigned char*>(fields), sizeof(fields));
    }
    if (split && ::stat(part_name(path, (Bytes + step - 1) / step).c_str(), &info) == 0)
        return "Unexpected extra BIN part.";
    hash::sha256_final(&meta, stamp);
    return nullptr;
}

template<class Progress>
const char* check(const char* path, Progress progress) {
    bool split, cacheable;
    unsigned char stamp[32], digest[32];
    if (auto error = inspect(path, split, stamp, cacheable)) return error;
    const std::string cache = std::string(path) + ".verified";
    if (cacheable) {
        if (auto* f = std::fopen(cache.c_str(), "rb")) {
            bool hit = std::fread(digest, 1, sizeof(digest), f) == sizeof(digest) &&
                       !std::memcmp(stamp, digest, sizeof(stamp));
            std::fclose(f);
            if (hit) return nullptr;
        }
    }

    hash::SHA256_CTX ctx;
    hash::sha256_init(&ctx);
    static unsigned char buffer[64 * 1024];
    const unsigned step = split ? PartBytes : Bytes;
    unsigned percent = 0;
    for (unsigned offset = 0; offset < Bytes; ) {
        auto* f = std::fopen(split ? part_name(path, offset / step).c_str() : path, "rb");
        if (!f) return "Cannot open the BIN file.";
        const unsigned end = std::min(Bytes, offset + step);
        while (offset < end) {
            if (uint64_t(offset) * 100 >= uint64_t(percent) * Bytes) {
                if (!progress(percent++)) {
                    std::fclose(f);
                    return "Disc check cancelled.";
                }
            }
            unsigned n = std::min(unsigned(sizeof(buffer)), end - offset);
            if (std::fread(buffer, 1, n, f) != n) {
                std::fclose(f);
                return "Cannot read the complete disc.";
            }
            hash::sha256_update(&ctx, buffer, n);
            offset += n;
        }
        std::fclose(f);
    }
    hash::sha256_final(&ctx, digest);
    unsigned char expected[32];
    if (!nfs4_update::unhex(Expected, expected, sizeof(expected)) ||
        std::memcmp(expected, digest, sizeof(digest))) return "Disc checksum mismatch.";
    if (cacheable) {
        if (auto* f = std::fopen(cache.c_str(), "wb")) {
            std::fwrite(stamp, 1, sizeof(stamp), f);
            std::fclose(f);
        }
    }
    return nullptr;
}
}
