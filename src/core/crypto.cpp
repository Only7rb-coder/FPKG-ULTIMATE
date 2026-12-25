#include "pkgi/core/crypto.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace pkgi {

namespace {

constexpr uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

inline uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

} // namespace

Sha256::Sha256() { reset(); }

void Sha256::reset() {
    state_[0] = 0x6a09e667;
    state_[1] = 0xbb67ae85;
    state_[2] = 0x3c6ef372;
    state_[3] = 0xa54ff53a;
    state_[4] = 0x510e527f;
    state_[5] = 0x9b05688c;
    state_[6] = 0x1f83d9ab;
    state_[7] = 0x5be0cd19;
    bit_len_ = 0;
    buf_len_ = 0;
    finalized_ = false;
}

void Sha256::transform(const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
               (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
               (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
               (static_cast<uint32_t>(block[i * 4 + 3]));
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = state_[0];
    uint32_t b = state_[1];
    uint32_t c = state_[2];
    uint32_t d = state_[3];
    uint32_t e = state_[4];
    uint32_t f = state_[5];
    uint32_t g = state_[6];
    uint32_t h = state_[7];

    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + K[i] + w[i];
        uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
}

void Sha256::update(const void* data, std::size_t len) {
    if (finalized_ || !data || len == 0) return;
    const uint8_t* ptr = static_cast<const uint8_t*>(data);
    std::size_t offset = 0;
    while (offset < len) {
        std::size_t to_copy = 64 - buf_len_;
        if (to_copy > (len - offset)) {
            to_copy = len - offset;
        }
        std::memcpy(buffer_ + buf_len_, ptr + offset, to_copy);
        buf_len_ += to_copy;
        offset += to_copy;
        if (buf_len_ == 64) {
            transform(buffer_);
            bit_len_ += 512;
            buf_len_ = 0;
        }
    }
}

std::array<uint8_t, 32> Sha256::finalize() {
    if (!finalized_) {
        uint64_t total_bits = bit_len_ + static_cast<uint64_t>(buf_len_) * 8ULL;
        buffer_[buf_len_++] = 0x80;
        if (buf_len_ > 56) {
            while (buf_len_ < 64) buffer_[buf_len_++] = 0x00;
            transform(buffer_);
            buf_len_ = 0;
        }
        while (buf_len_ < 56) buffer_[buf_len_++] = 0x00;
        for (int i = 7; i >= 0; --i) {
            buffer_[56 + (7 - i)] = static_cast<uint8_t>((total_bits >> (i * 8)) & 0xFF);
        }
        transform(buffer_);
        finalized_ = true;
    }

    std::array<uint8_t, 32> digest{};
    for (int i = 0; i < 8; ++i) {
        digest[i * 4 + 0] = static_cast<uint8_t>((state_[i] >> 24) & 0xFF);
        digest[i * 4 + 1] = static_cast<uint8_t>((state_[i] >> 16) & 0xFF);
        digest[i * 4 + 2] = static_cast<uint8_t>((state_[i] >> 8) & 0xFF);
        digest[i * 4 + 3] = static_cast<uint8_t>(state_[i] & 0xFF);
    }
    return digest;
}

std::string Sha256::finalize_hex() {
    auto d = finalize();
    static constexpr char HEX[] = "0123456789abcdef";
    std::string out(64, '0');
    for (std::size_t i = 0; i < 32; ++i) {
        out[i * 2]     = HEX[(d[i] >> 4) & 0xF];
        out[i * 2 + 1] = HEX[d[i] & 0xF];
    }
    return out;
}

std::string Sha256::hash_bytes(const void* data, std::size_t len) {
    Sha256 h;
    h.update(data, len);
    return h.finalize_hex();
}

std::string Sha256::hash_string(const std::string& s) {
    return hash_bytes(s.data(), s.size());
}

bool Sha256::hash_file(const std::string& path, std::string& out_hex, std::string& out_error) {
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) {
        out_error = "Failed to open file for hashing: " + path;
        return false;
    }
    Sha256 hasher;
    uint8_t buf[65536];
    for (;;) {
        std::size_t n = std::fread(buf, 1, sizeof(buf), fp);
        if (n > 0) {
            hasher.update(buf, n);
        }
        if (n < sizeof(buf)) {
            if (std::ferror(fp)) {
                std::fclose(fp);
                out_error = "I/O read error while hashing: " + path;
                return false;
            }
            break;
        }
    }
    std::fclose(fp);
    out_hex = hasher.finalize_hex();
    return true;
}

bool Sha256::is_valid_sha256_hex(const std::string& hex) {
    if (hex.size() != 64) return false;
    for (unsigned char c : hex) {
        if (!std::isxdigit(c)) return false;
    }
    return true;
}

bool Sha256::constant_time_equals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    uint8_t diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        diff |= static_cast<uint8_t>(std::tolower(static_cast<unsigned char>(a[i])) ^
                                     std::tolower(static_cast<unsigned char>(b[i])));
    }
    return diff == 0;
}

} // namespace pkgi
