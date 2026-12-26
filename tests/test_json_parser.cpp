#include "test_harness.hpp"

#include "pkgi/catalog/json_parser.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>

using namespace pkgi;

PKGI_TEST(json_parser_fpkgi_schema_and_duplicates) {
    const std::string json = R"JSON({
      "DATA": {
        "https://pkg-zone.com/download/ps4/AZIF00001/latest": {
          "title_id": "AZIF00001",
          "region": "EUR",
          "name": "PS4Vibe",
          "size": 7000000,
          "version": "1.02",
          "release": "08-01-2025",
          "min_fw": "5.05+",
          "cover_url": "https://i.postimg.cc/YjKdMnBG/ps4vibe.png"
        },
        "https://mirror.example.com/ps4vibe_dupe.pkg": {
          "title_id": "AZIF00001",
          "region": "EUR",
          "name": "PS4Vibe",
          "size": 7000000,
          "version": "1.02",
          "release": "08-01-2025",
          "min_fw": "5.05+"
        },
        "javascript:evil()": {
          "title_id": "BAD000001",
          "name": "Bad Scheme Entry"
        },
        "https://example.com/malformed_value.pkg": "not_an_object",
        "https://example.com/minimal.pkg": {
          "title_id": "MIN000001"
        }
      }
    })JSON";

    CatalogParseOptions opts;
    opts.default_category = CategoryId::Homebrew;
    opts.source_id = "homebrew";

    ParseReport rep = JsonCatalogParser::parse(json, opts);
    PKGI_EXPECT(rep.ok);
    PKGI_EXPECT_EQ(rep.total_raw_items, static_cast<std::size_t>(5));
    PKGI_EXPECT_EQ(rep.accepted_items, static_cast<std::size_t>(2)); // PS4Vibe + minimal
    PKGI_EXPECT_EQ(rep.duplicates_skipped, static_cast<std::size_t>(1));
    PKGI_EXPECT_EQ(rep.invalid_url_skipped, static_cast<std::size_t>(1));
    PKGI_EXPECT_EQ(rep.malformed_skipped, static_cast<std::size_t>(1));

    // Verify graceful missing-metadata defaults on minimal entry
    bool found_minimal = false;
    for (const auto& e : rep.entries) {
        if (e.content_id == "MIN000001") {
            found_minimal = true;
            PKGI_EXPECT_EQ(e.name, std::string("MIN000001"));
            PKGI_EXPECT_EQ(e.version, std::string("1.00"));
            PKGI_EXPECT_EQ(e.region, std::string("N/A"));
            PKGI_EXPECT_EQ(e.file_size, static_cast<uint64_t>(0));
        }
    }
    PKGI_EXPECT(found_minimal);
}

PKGI_TEST(json_parser_skips_dark_archive_collection_links) {
    const std::string json = R"JSON({
      "DATA": {
        "https://archive.org/download/ps4-fpkg-collection-english-a/Bad%20Link.pkg": {
          "title_id": "BAD000001",
          "name": "Dark Archive Item"
        },
        "https://akirabox.to/rk9zK0aeqG0l/file": {
          "title_id": "GOOD00001",
          "name": "Working Mirror"
        }
      }
    })JSON";

    CatalogParseOptions opts;
    opts.default_category = CategoryId::Games;
    opts.source_id = "games";

    ParseReport rep = JsonCatalogParser::parse(json, opts);
    PKGI_EXPECT(rep.ok);
    PKGI_EXPECT_EQ(rep.total_raw_items, static_cast<std::size_t>(2));
    PKGI_EXPECT_EQ(rep.accepted_items, static_cast<std::size_t>(1));
    PKGI_EXPECT_EQ(rep.invalid_url_skipped, static_cast<std::size_t>(1));
    PKGI_EXPECT_EQ(rep.entries[0].content_id, std::string("GOOD00001"));
}

PKGI_TEST(json_parser_extended_16_metadata_fields) {
    const std::string json = R"({
      "items": [
        {
          "name": "OpenPS4 Media Player",
          "content_id": "OPMP00001",
          "category": "apps",
          "version": "2.4.1",
          "region": "ALL",
          "description": "Hardware-accelerated open-source media player for PS4.",
          "developer": "OpenPS4 Team",
          "release_date": "2026-03-15",
          "file_size": "48234496",
          "cover_url": "https://example.org/cover.png",
          "icon_url": "https://example.org/icon.png",
          "source_url": "https://example.org/openps4_media_241.pkg",
          "compatibility": "9.00+",
          "dependencies": ["GoldHEN 2.4+", "libSceVideoOut"],
          "install_instructions": "Install PKG via Package Installer.",
          "integrity_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
        }
      ]
    })";

    CatalogParseOptions opts;
    opts.default_category = CategoryId::Homebrew;
    opts.source_id = "custom_ext";

    ParseReport rep = JsonCatalogParser::parse(json, opts);
    PKGI_EXPECT(rep.ok);
    PKGI_EXPECT_EQ(rep.entries.size(), static_cast<std::size_t>(1));
    const auto& e = rep.entries[0];
    PKGI_EXPECT_EQ(e.name, std::string("OpenPS4 Media Player"));
    PKGI_EXPECT_EQ(e.content_id, std::string("OPMP00001"));
    PKGI_EXPECT(e.category == CategoryId::Applications);
    PKGI_EXPECT_EQ(e.developer, std::string("OpenPS4 Team"));
    PKGI_EXPECT_EQ(e.file_size, static_cast<uint64_t>(48234496));
    PKGI_EXPECT_EQ(e.dependencies.size(), static_cast<std::size_t>(2));
    PKGI_EXPECT_EQ(e.integrity_hash,
                   std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
}

PKGI_TEST(json_parser_negative_and_overflow_sizes) {
    const std::string json = R"({
      "items": [
        {"source_url": "https://example.org/neg.pkg", "size": "-1"},
        {"source_url": "https://example.org/strneg.pkg", "size": "-99999999999999999999"},
        {"source_url": "https://example.org/huge.pkg", "size": 18446744073709551615},
        {"source_url": "https://example.org/valid.pkg", "size": "123456"}
      ]
    })";
    CatalogParseOptions opts;
    ParseReport rep = JsonCatalogParser::parse(json, opts);
    PKGI_EXPECT(rep.ok);
    PKGI_EXPECT_EQ(rep.entries.size(), static_cast<std::size_t>(4));
    PKGI_EXPECT_EQ(rep.entries[0].file_size, static_cast<uint64_t>(0));
    PKGI_EXPECT_EQ(rep.entries[1].file_size, static_cast<uint64_t>(0));
    PKGI_EXPECT_EQ(rep.entries[2].file_size, UINT64_MAX);
    PKGI_EXPECT_EQ(rep.entries[3].file_size, static_cast<uint64_t>(123456));
}

PKGI_TEST(json_parser_invalid_json_recovery) {
    CatalogParseOptions opts;
    PKGI_EXPECT(!JsonCatalogParser::parse("", opts).ok);
    PKGI_EXPECT(!JsonCatalogParser::parse("{ truncated", opts).ok);
    PKGI_EXPECT(!JsonCatalogParser::parse("<html>Not JSON</html>", opts).ok);
    PKGI_EXPECT(!JsonCatalogParser::parse("{\"unknown_key\": 123}", opts).ok);
    PKGI_EXPECT(!JsonCatalogParser::validate_json_structure("not json", 1024));
    PKGI_EXPECT(JsonCatalogParser::validate_json_structure("{\"DATA\": {}}", 1024));
}

PKGI_TEST(json_parser_large_catalog_10000_entries) {
    std::string big;
    big.reserve(3 * 1024 * 1024);
    big += "{\"DATA\":{";
    for (int i = 0; i < 10000; ++i) {
        if (i > 0) big += ",";
        char buf[320];
        std::snprintf(buf, sizeof(buf),
                      "\"https://cdn.example.org/pkg_%05d.pkg\":{"
                      "\"title_id\":\"TEST%05d\",\"region\":\"USA\",\"name\":\"Homebrew Title %05d\","
                      "\"size\":%d,\"version\":\"1.00\",\"release\":\"2026-01-01\",\"min_fw\":\"5.05+\"}",
                      i, i, i, 1048576 + i * 1024);
        big += buf;
    }
    big += "}}";

    CatalogParseOptions opts;
    opts.default_category = CategoryId::Games;
    opts.source_id = "stress_10k";

    auto t0 = std::chrono::steady_clock::now();
    ParseReport rep = JsonCatalogParser::parse(big, opts);
    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    PKGI_EXPECT(rep.ok);
    PKGI_EXPECT_EQ(rep.accepted_items, static_cast<std::size_t>(10000));
    PKGI_EXPECT(ms < 1500.0); // yyjson parses 10k entries in ~20-80ms
    std::printf("    (10,000-entry catalog parsed in %.1f ms)\n", ms);
}
