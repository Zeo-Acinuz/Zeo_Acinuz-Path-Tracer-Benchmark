#pragma once
// Self-contained RFC 6234 SHA-256 implementation (zero OS / external library dependencies).
// Produces identical digests across Windows, Android, Linux, and macOS.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace zapt {
namespace detail {

inline uint32_t sha256_rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

class Sha256State {
public:
    Sha256State() { reset(); }

    void reset() {
        h_[0] = 0x6a09e667u;
        h_[1] = 0xbb67ae85u;
        h_[2] = 0x3c6ef372u;
        h_[3] = 0xa54ff53au;
        h_[4] = 0x510e527fu;
        h_[5] = 0x9b05688cu;
        h_[6] = 0x1f83d9abu;
        h_[7] = 0x5be0cd19u;
        total_bytes_ = 0ull;
        buf_len_ = 0u;
    }

    void update(const uint8_t* data, size_t len) {
        if (data == nullptr || len == 0u) return;
        total_bytes_ += static_cast<uint64_t>(len);
        size_t offset = 0u;
        if (buf_len_ > 0u) {
            const size_t take = (len < (64u - buf_len_)) ? len : (64u - buf_len_);
            std::memcpy(buf_ + buf_len_, data, take);
            buf_len_ += take;
            offset += take;
            if (buf_len_ == 64u) {
                compress_block(buf_);
                buf_len_ = 0u;
            }
        }
        while (offset + 64u <= len) {
            compress_block(data + offset);
            offset += 64u;
        }
        if (offset < len) {
            buf_len_ = len - offset;
            std::memcpy(buf_, data + offset, buf_len_);
        }
    }

    std::array<uint8_t, 32> finalize() {
        const uint64_t total_bits = total_bytes_ * 8ull;
        const uint8_t pad_one = 0x80u;
        const uint8_t pad_zero = 0x00u;
        update(&pad_one, 1u);
        while (buf_len_ != 56u) {
            update(&pad_zero, 1u);
        }
        uint8_t len_be[8]{};
        for (int i = 0; i < 8; ++i) {
            len_be[i] = static_cast<uint8_t>((total_bits >> ((7 - i) * 8)) & 0xFFull);
        }
        // Directly append final 8-byte length without altering total_bytes_
        std::memcpy(buf_ + 56u, len_be, 8u);
        compress_block(buf_);
        buf_len_ = 0u;

        std::array<uint8_t, 32> digest{};
        for (size_t i = 0u; i < 8u; ++i) {
            digest[i * 4u + 0u] = static_cast<uint8_t>((h_[i] >> 24u) & 0xFFu);
            digest[i * 4u + 1u] = static_cast<uint8_t>((h_[i] >> 16u) & 0xFFu);
            digest[i * 4u + 2u] = static_cast<uint8_t>((h_[i] >>  8u) & 0xFFu);
            digest[i * 4u + 3u] = static_cast<uint8_t>((h_[i] >>  0u) & 0xFFu);
        }
        return digest;
    }

private:
    void compress_block(const uint8_t block[64]) {
        static constexpr uint32_t kRound[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
        };
        uint32_t w[64]{};
        for (size_t i = 0u; i < 16u; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4u + 0u]) << 24u) |
                   (static_cast<uint32_t>(block[i * 4u + 1u]) << 16u) |
                   (static_cast<uint32_t>(block[i * 4u + 2u]) <<  8u) |
                   (static_cast<uint32_t>(block[i * 4u + 3u]) <<  0u);
        }
        for (size_t i = 16u; i < 64u; ++i) {
            const uint32_t s0 = sha256_rotr(w[i - 15u], 7u) ^ sha256_rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
            const uint32_t s1 = sha256_rotr(w[i - 2u], 17u) ^ sha256_rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
            w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }
        uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3];
        uint32_t e = h_[4], f = h_[5], g = h_[6], h = h_[7];
        for (size_t i = 0u; i < 64u; ++i) {
            const uint32_t S1 = sha256_rotr(e, 6u) ^ sha256_rotr(e, 11u) ^ sha256_rotr(e, 25u);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = h + S1 + ch + kRound[i] + w[i];
            const uint32_t S0 = sha256_rotr(a, 2u) ^ sha256_rotr(a, 13u) ^ sha256_rotr(a, 22u);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = S0 + maj;

            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        h_[0] += a; h_[1] += b; h_[2] += c; h_[3] += d;
        h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += h;
    }

    uint32_t h_[8]{};
    uint64_t total_bytes_ = 0ull;
    uint8_t buf_[64]{};
    size_t buf_len_ = 0u;
};

} // namespace detail

inline std::string sha256_hex(const uint8_t* data, size_t len) {
    detail::Sha256State ctx;
    if (data != nullptr && len > 0u) {
        ctx.update(data, len);
    }
    const std::array<uint8_t, 32> digest = ctx.finalize();
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(64u, '0');
    for (size_t i = 0u; i < 32u; ++i) {
        out[i * 2u + 0u] = kHex[(digest[i] >> 4u) & 0x0Fu];
        out[i * 2u + 1u] = kHex[digest[i] & 0x0Fu];
    }
    return out;
}

inline std::string sha256_hex(const std::vector<uint8_t>& buf) {
    return sha256_hex(buf.empty() ? nullptr : buf.data(), buf.size());
}

} // namespace zapt
