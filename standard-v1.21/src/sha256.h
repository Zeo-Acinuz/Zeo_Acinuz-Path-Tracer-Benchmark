#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace zapt {

inline std::string sha256_hex(const uint8_t* data, size_t len) {
    BCRYPT_ALG_HANDLE h_alg = nullptr;
    BCRYPT_HASH_HANDLE h_hash = nullptr;
    uint8_t digest[32]{};
    bool ok = false;
    NTSTATUS status = BCryptOpenAlgorithmProvider(&h_alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (status >= 0 && h_alg != nullptr) {
        DWORD obj_size = 0;
        DWORD cb_res = 0;
        status = BCryptGetProperty(
            h_alg,
            BCRYPT_OBJECT_LENGTH,
            reinterpret_cast<PUCHAR>(&obj_size),
            sizeof(DWORD),
            &cb_res,
            0);
        if (status >= 0 && obj_size > 0u) {
            std::vector<uint8_t> hash_obj(obj_size, 0u);
            status = BCryptCreateHash(
                h_alg,
                &h_hash,
                hash_obj.data(),
                obj_size,
                nullptr,
                0,
                0);
            if (status >= 0 && h_hash != nullptr) {
                ok = true;
                size_t offset = 0;
                while (offset < len) {
                    const size_t remain = len - offset;
                    const ULONG chunk = (remain > 0x40000000u)
                        ? 0x40000000u
                        : static_cast<ULONG>(remain);
                    status = BCryptHashData(
                        h_hash,
                        const_cast<PUCHAR>(data + offset),
                        chunk,
                        0);
                    if (status < 0) {
                        ok = false;
                        break;
                    }
                    offset += static_cast<size_t>(chunk);
                }
                if (ok) {
                    status = BCryptFinishHash(h_hash, digest, 32u, 0);
                    ok = (status >= 0);
                }
            }
        }
    }
    if (h_hash != nullptr) {
        BCryptDestroyHash(h_hash);
    }
    if (h_alg != nullptr) {
        BCryptCloseAlgorithmProvider(h_alg, 0);
    }
    if (!ok) {
        return "ERROR";
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(64u, '0');
    for (size_t i = 0; i < 32u; ++i) {
        out[i * 2u + 0u] = kHex[(digest[i] >> 4u) & 0x0Fu];
        out[i * 2u + 1u] = kHex[digest[i] & 0x0Fu];
    }
    return out;
}

inline std::string sha256_hex(const std::vector<uint8_t>& buf) {
    return sha256_hex(buf.empty() ? nullptr : buf.data(), buf.size());
}

} // namespace zapt
