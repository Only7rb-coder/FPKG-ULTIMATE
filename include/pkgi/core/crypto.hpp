#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace pkgi {

class Sha256 {
public:
    Sha256();
    void reset();
    void update(const void* data, std::size_t len);
    std::array<uint8_t, 32> finalize();
    std::string finalize_hex();

    static std::string hash_bytes(const void* data, std::size_t len);
    static std::string hash_string(const std::string& s);
    static bool hash_file(const std::string& path, std::string& out_hex, std::string& out_error);
    static bool is_valid_sha256_hex(const std::string& hex);
    static bool constant_time_equals(const std::string& a, const std::string& b);

private:
    void transform(const uint8_t block[64]);

    uint32_t state_[8];
    uint64_t bit_len_;
    uint8_t buffer_[64];
    std::size_t buf_len_;
    bool finalized_;
};

} // namespace pkgi
