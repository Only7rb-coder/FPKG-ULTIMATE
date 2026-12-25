#pragma once

// Portable helpers for the test suite (Linux/macOS/Windows).

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using test_socket_t = SOCKET;
constexpr test_socket_t kInvalidTestSocket = INVALID_SOCKET;
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
inline void test_socket_init() {
    WSADATA wsa{};
    (void)WSAStartup(MAKEWORD(2, 2), &wsa);
}
inline void test_socket_shutdown() { WSACleanup(); }
inline int test_socket_close(test_socket_t s) { return ::closesocket(s); }
inline int test_socket_bind_listen(test_socket_t s, uint16_t port) {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    return ::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
}
inline int test_socket_get_port(test_socket_t s, uint16_t& port) {
    sockaddr_in addr{};
    int len = sizeof(addr);
    if (::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return -1;
    port = ntohs(addr.sin_port);
    return 0;
}
inline long test_socket_send(test_socket_t s, const char* data, std::size_t len, int flags) {
    return ::send(s, data, static_cast<int>(len), flags);
}
inline long test_socket_recv(test_socket_t s, char* data, std::size_t len, int flags) {
    return ::recv(s, data, static_cast<int>(len), flags);
}
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using test_socket_t = int;
constexpr test_socket_t kInvalidTestSocket = -1;
inline void test_socket_init() {}
inline void test_socket_shutdown() {}
inline int test_socket_close(test_socket_t s) { return ::close(s); }
inline int test_socket_bind_listen(test_socket_t s, uint16_t port) {
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    return ::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
}
inline int test_socket_get_port(test_socket_t s, uint16_t& port) {
    sockaddr_in addr{};
    socklen_t len = sizeof(addr);
    if (::getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return -1;
    port = ntohs(addr.sin_port);
    return 0;
}
inline long test_socket_send(test_socket_t s, const char* data, std::size_t len, int flags) {
    return static_cast<long>(::send(s, data, len, flags));
}
inline long test_socket_recv(test_socket_t s, char* data, std::size_t len, int flags) {
    return static_cast<long>(::recv(s, data, len, flags));
}
#endif

namespace pkgi_test_platform {

inline std::string unique_temp_dir(const char* prefix) {
    static std::uint64_t counter = 0;
    const auto id = ++counter;
    std::string name = std::string(prefix) + "_" +
                       std::to_string(static_cast<unsigned long long>(std::time(nullptr))) + "_" +
                       std::to_string(id);
    std::filesystem::path p = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::remove_all(p, ec);
    return p.string();
}

inline void remove_temp_dir(const std::string& path) {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
}

inline std::string asset_dir() {
#if defined(PKGI_TEST_ASSET_DIR)
    return PKGI_TEST_ASSET_DIR;
#else
    return "assets";
#endif
}

} // namespace pkgi_test_platform
