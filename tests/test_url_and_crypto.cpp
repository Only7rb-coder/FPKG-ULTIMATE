#include "test_harness.hpp"

#include "pkgi/core/crypto.hpp"
#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/url_validator.hpp"

using namespace pkgi;

PKGI_TEST(sha256_nist_vectors) {
    // Empty string
    PKGI_EXPECT_EQ(Sha256::hash_string(""),
                   std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    // "abc"
    PKGI_EXPECT_EQ(Sha256::hash_string("abc"),
                   std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    // Multi-block input
    std::string long_s(100000, 'a');
    Sha256 stream;
    for (std::size_t i = 0; i < long_s.size(); i += 777) {
        std::size_t n = std::min<std::size_t>(777, long_s.size() - i);
        stream.update(long_s.data() + i, n);
    }
    PKGI_EXPECT_EQ(stream.finalize_hex(), Sha256::hash_string(long_s));
    PKGI_EXPECT(Sha256::is_valid_sha256_hex(stream.finalize_hex()));
    PKGI_EXPECT(!Sha256::is_valid_sha256_hex("not-a-hash"));
    PKGI_EXPECT(Sha256::constant_time_equals("AABBCC", "aabbcc"));
    PKGI_EXPECT(!Sha256::constant_time_equals("aabbcc", "aabbcd"));
}

PKGI_TEST(url_validator_security) {
    ParsedUrl parsed;
    std::string err;

    // Valid HTTPS & HTTP URLs
    PKGI_EXPECT(UrlValidator::validate(
        "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/homebrew.json",
        &parsed, &err));
    PKGI_EXPECT_EQ(parsed.scheme, std::string("https"));
    PKGI_EXPECT_EQ(parsed.host, std::string("raw.githubusercontent.com"));
    PKGI_EXPECT_EQ(parsed.port, static_cast<uint16_t>(443));

    // Valid RFC 3986 sub-delim apostrophe in real-world upstream URLs (e.g. Assassin's Creed)
    PKGI_EXPECT(UrlValidator::validate(
        "https://archive.org/download/ps4/Assassin's_Creed_Mirage.pkg", &parsed, &err));
    // Double quotes and angle brackets must still be strictly rejected
    PKGI_EXPECT(!UrlValidator::validate("https://example.com/\"evil\".pkg"));
    PKGI_EXPECT(!UrlValidator::validate("https://example.com/<script>.pkg"));

    // Reject dangerous / untrusted schemes
    PKGI_EXPECT(!UrlValidator::validate("file:///etc/passwd", nullptr, &err));
    PKGI_EXPECT(!UrlValidator::validate("javascript:alert(1)", nullptr, &err));
    PKGI_EXPECT(!UrlValidator::validate("ftp://example.com/a.pkg", nullptr, &err));
    PKGI_EXPECT(!UrlValidator::validate("data:text/plain;base64,SGVsbG8=", nullptr, &err));

    // Reject embedded credentials, control chars, whitespace, traversal, loopback (by default)
    PKGI_EXPECT(!UrlValidator::validate("https://user:pass@example.com/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("https://example.com/a.pkg\nX-Injected: 1"));
    PKGI_EXPECT(!UrlValidator::validate("https://example.com/a b.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("https://example.com/../../etc/shadow"));
    PKGI_EXPECT(!UrlValidator::validate("https://example.com/.."));
    PKGI_EXPECT(!UrlValidator::validate("https://example.com/%2e%2E/secret"));
    PKGI_EXPECT(!UrlValidator::validate("https://example.com:80:90/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("https://example.com:+80/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("https://user@example.com/"));
    PKGI_EXPECT(!UrlValidator::validate("http://0.0.0.0/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("http://[::]/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("https://exämple.com/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("http://127.0.0.1:8080/test.json"));

    // Allow loopback explicitly when opted-in for local test servers
    UrlValidationOptions local_opts;
    local_opts.allow_localhost = true;
    PKGI_EXPECT(UrlValidator::validate("http://127.0.0.1:18080/test.json", &parsed, &err, local_opts));
    PKGI_EXPECT_EQ(parsed.port, static_cast<uint16_t>(18080));
    PKGI_EXPECT(UrlValidator::validate("https://[2606:4700:4700::1111]/a.pkg", &parsed, &err));
    PKGI_EXPECT_EQ(parsed.host, std::string("[2606:4700:4700::1111]"));

    // Reject SSRF targets: private, link-local, CGNAT, metadata, local suffixes, shorthand IPs
    PKGI_EXPECT(!UrlValidator::validate("http://10.0.0.1/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("http://172.16.0.1/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("http://192.168.1.10/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("http://169.254.169.254/latest/meta-data"));
    PKGI_EXPECT(!UrlValidator::validate("http://100.64.0.1/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("http://127.1/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("http://2130706433/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("http://0177.0.0.1/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("https://router.local/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("https://intranet.internal/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("http://[fe80::1]/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("http://[fd00::1]/a.pkg"));
    PKGI_EXPECT(!UrlValidator::validate("http://[::ffff:7f00:1]/a.pkg"));

    // Safe filename extraction & sanitization
    PKGI_EXPECT_EQ(UrlValidator::extract_filename_from_url("https://example.com/HB%20Store.pkg?token=123"),
                   std::string("HB_Store.pkg"));
    std::string safe = fs::sanitize_filename("../../../evil/../../file.pkg");
    PKGI_EXPECT_EQ(safe, std::string("evil__file.pkg"));
    PKGI_EXPECT(safe.find('/') == std::string::npos);
    PKGI_EXPECT(safe.find("..") == std::string::npos);
}
