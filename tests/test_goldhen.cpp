#include "test_harness.hpp"

#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/zip_extractor.hpp"
#include "pkgi/goldhen/goldhen_manager.hpp"
#include "pkgi/net/http_client.hpp"
#include "pkgi/storage/settings_manager.hpp"
#include "pkgi/ui/app.hpp"

#include "test_platform.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace pkgi;

namespace {

void append_u16(std::string& b, uint16_t v) {
    b.push_back(static_cast<char>(v & 0xFF));
    b.push_back(static_cast<char>((v >> 8) & 0xFF));
}

void append_u32(std::string& b, uint32_t v) {
    b.push_back(static_cast<char>(v & 0xFF));
    b.push_back(static_cast<char>((v >> 8) & 0xFF));
    b.push_back(static_cast<char>((v >> 16) & 0xFF));
    b.push_back(static_cast<char>((v >> 24) & 0xFF));
}

uint32_t crc32_of(const std::string& data) {
    uint32_t crc = 0xFFFFFFFFU;
    for (unsigned char c : data) {
        crc ^= c;
        for (int k = 0; k < 8; ++k) {
            crc = (crc & 1U) ? (0xEDB88320U ^ (crc >> 1)) : (crc >> 1);
        }
    }
    return ~crc;
}

struct MockZipItem {
    std::string name;
    uint16_t method; // 0 = STORE, 8 = DEFLATE
    std::string comp_data;
    uint32_t uncomp_size;
    uint32_t crc = 0; // CRC-32 of uncompressed content (0 = compute from comp_data for STORE)
};

std::string build_test_zip(const std::vector<MockZipItem>& items) {
    std::string out;
    std::string cd;
    std::vector<uint32_t> offsets;

    for (const auto& it : items) {
        uint32_t off = static_cast<uint32_t>(out.size());
        offsets.push_back(off);
        // Local file header
        append_u32(out, 0x04034b50u);
        append_u16(out, 20);
        append_u16(out, 0);
        append_u16(out, it.method);
        append_u16(out, 0);
        append_u16(out, 0);
        append_u32(out, it.crc ? it.crc : crc32_of(it.comp_data));
        append_u32(out, static_cast<uint32_t>(it.comp_data.size()));
        append_u32(out, it.uncomp_size);
        append_u16(out, static_cast<uint16_t>(it.name.size()));
        append_u16(out, 0);
        out += it.name;
        out += it.comp_data;

        // Central directory header
        append_u32(cd, 0x02014b50u);
        append_u16(cd, 20);
        append_u16(cd, 20);
        append_u16(cd, 0);
        append_u16(cd, it.method);
        append_u16(cd, 0);
        append_u16(cd, 0);
        append_u32(cd, it.crc ? it.crc : crc32_of(it.comp_data));
        append_u32(cd, static_cast<uint32_t>(it.comp_data.size()));
        append_u32(cd, it.uncomp_size);
        append_u16(cd, static_cast<uint16_t>(it.name.size()));
        append_u16(cd, 0);
        append_u16(cd, 0);
        append_u16(cd, 0);
        append_u16(cd, 0);
        append_u32(cd, 0);
        append_u32(cd, off);
        cd += it.name;
    }

    uint32_t cd_off = static_cast<uint32_t>(out.size());
    out += cd;
    // EOCD
    append_u32(out, 0x06054b50u);
    append_u16(out, 0);
    append_u16(out, 0);
    append_u16(out, static_cast<uint16_t>(items.size()));
    append_u16(out, static_cast<uint16_t>(items.size()));
    append_u32(out, static_cast<uint32_t>(cd.size()));
    append_u32(out, cd_off);
    append_u16(out, 0);
    return out;
}

} // namespace

PKGI_TEST(goldhen_zip_extractor_store_deflate_and_traversal) {
    std::string tmp_root = pkgi_test_platform::unique_temp_dir("pkgi_test_zip");
    fs::mkdir_p(tmp_root);

    // Valid raw RFC 1951 non-compressed DEFLATE block (BFINAL=1, BTYPE=00) for "GoldHEN 60FPS"
    const std::string deflate_plain = "GoldHEN 60FPS";
    std::string deflate_raw;
    deflate_raw.push_back(static_cast<char>(0x01)); // BFINAL=1, BTYPE=00 (stored block inside deflate)
    uint16_t len = static_cast<uint16_t>(deflate_plain.size());
    uint16_t nlen = static_cast<uint16_t>(~len);
    append_u16(deflate_raw, len);
    append_u16(deflate_raw, nlen);
    deflate_raw += deflate_plain;

    std::string zip_bytes = build_test_zip({
        {"GoldPlugins-1.210/plugins/game_patch.prx", 0, "PRX_STORE_DATA", 14},
        {"GoldPlugins-1.210/plugins/fliprate_remover.prx", 8, deflate_raw,
         static_cast<uint32_t>(deflate_plain.size()), crc32_of(deflate_plain)},
        {"../../etc/evil.prx", 0, "BAD", 3},
        {"/abs/evil.prx", 0, "BAD", 3}
    });

    std::string zip_path = fs::join_path(tmp_root, "test.zip");
    std::string out_dir = fs::join_path(tmp_root, "out");
    std::string err;
    PKGI_EXPECT(fs::atomic_write_string(zip_path, zip_bytes, err));

    ZipExtractOptions zopts;
    zopts.strip_prefix = "GoldPlugins-1.210/plugins/";
    zopts.filter = [](const std::string& rel) {
        return rel.size() > 4 && rel.substr(rel.size() - 4) == ".prx";
    };
    ZipExtractResult rep = ZipExtractor::extract_file(zip_path, out_dir, zopts);

    PKGI_EXPECT(rep.ok);
    PKGI_EXPECT_EQ(rep.files_extracted, static_cast<std::size_t>(2));
    PKGI_EXPECT(rep.files_skipped >= static_cast<std::size_t>(2)); // evil traversal entries rejected

    std::string c1, c2;
    PKGI_EXPECT(fs::read_file_bytes(fs::join_path(out_dir, "game_patch.prx"), c1));
    PKGI_EXPECT(fs::read_file_bytes(fs::join_path(out_dir, "fliprate_remover.prx"), c2));
    PKGI_EXPECT_EQ(c1, std::string("PRX_STORE_DATA"));
    PKGI_EXPECT_EQ(c2, deflate_plain);

    pkgi_test_platform::remove_temp_dir(tmp_root);
}

PKGI_TEST(goldhen_plugins_ini_preservation_and_toggle) {
    std::string tmp_root = pkgi_test_platform::unique_temp_dir("pkgi_test_gh_ini");
    std::string gh_root = fs::join_path(tmp_root, "GoldHEN");
    fs::mkdir_p(fs::join_path(gh_root, "plugins"));

    // Write pre-existing plugins.ini with comments and per-game section
    std::string init_ini =
        "; User custom comment\n"
        "[default]\n"
        "/data/GoldHEN/plugins/afr.prx\n"
        "\n"
        "[CUSA00900]\n"
        "/data/GoldHEN/plugins/custom_bloodborne.prx\n";
    std::string err;
    PKGI_EXPECT(fs::atomic_write_string(fs::join_path(gh_root, "plugins.ini"), init_ini, err));
    PKGI_EXPECT(fs::atomic_write_string(fs::join_path(gh_root, "plugins/game_patch.prx"), "MOCK_PRX_1", err));
    PKGI_EXPECT(fs::atomic_write_string(fs::join_path(gh_root, "plugins/afr.prx"), "MOCK_PRX_2", err));

    SettingsManager sm(tmp_root);
    HttpClient http;
    GoldHenManager gh(gh_root, sm, http);
    gh.init();

    PKGI_EXPECT_EQ(gh.installed_plugin_count(), static_cast<std::size_t>(2));
    PKGI_EXPECT_EQ(gh.active_plugin_count(), static_cast<std::size_t>(1)); // afr.prx enabled

    // Enable game_patch.prx
    std::string msg;
    PKGI_EXPECT(gh.toggle_plugin_enabled("game_patch", msg));
    PKGI_EXPECT_EQ(gh.active_plugin_count(), static_cast<std::size_t>(2));

    // Verify plugins.ini kept user comment + [CUSA00900] section and added game_patch.prx under [default]
    std::string saved_ini;
    PKGI_EXPECT(fs::read_file_bytes(fs::join_path(gh_root, "plugins.ini"), saved_ini));
    PKGI_EXPECT(saved_ini.find("; User custom comment") != std::string::npos);
    PKGI_EXPECT(saved_ini.find("[CUSA00900]") != std::string::npos);
    PKGI_EXPECT(saved_ini.find("/data/GoldHEN/plugins/custom_bloodborne.prx") != std::string::npos);
    PKGI_EXPECT(saved_ini.find("/data/GoldHEN/plugins/game_patch.prx") != std::string::npos);

    // Disable game_patch.prx again
    PKGI_EXPECT(gh.toggle_plugin_enabled("game_patch", msg));
    PKGI_EXPECT_EQ(gh.active_plugin_count(), static_cast<std::size_t>(1));

    // Unsafe/traversal plugin filenames must be rejected before touching plugins.ini
    PKGI_EXPECT(!gh.set_plugin_enabled_in_ini("../../evil.prx", true));
    PKGI_EXPECT(!gh.set_plugin_enabled_in_ini("bad/name.prx", true));
    PKGI_EXPECT(!gh.set_plugin_enabled_in_ini("bad\\name.prx", true));

    gh.shutdown();
    pkgi_test_platform::remove_temp_dir(tmp_root);
}

PKGI_TEST(goldhen_60fps_patch_hash_xml_and_cheats_viewer) {
    std::string tmp_root = pkgi_test_platform::unique_temp_dir("pkgi_test_gh_patches");
    std::string gh_root = fs::join_path(tmp_root, "GoldHEN");
    fs::mkdir_p(fs::join_path(gh_root, "patches/xml"));
    fs::mkdir_p(fs::join_path(gh_root, "patches/settings"));
    fs::mkdir_p(fs::join_path(gh_root, "cheats/json"));
    fs::mkdir_p(fs::join_path(gh_root, "cheats/shn"));

    // Verify deterministic djb2 hash (non-zero & reproducible)
    uint64_t h1 = GoldHenManager::compute_patch_hash(
        "Bloodborne", "60 FPS Patch", "01.09",
        "/data/GoldHEN/patches/xml/CUSA00900.xml", "eboot.bin");
    uint64_t h2 = GoldHenManager::compute_patch_hash(
        "Bloodborne", "60 FPS Patch", "01.09",
        "/data/GoldHEN/patches/xml/CUSA00900.xml", "eboot.bin");
    PKGI_EXPECT(h1 != 0 && h1 == h2);

    // Seed a real PS-Game-Patch format XML file
    std::string sample_xml = R"(<?xml version="1.0" encoding="utf-8"?>
<Patch>
  <TitleID><ID>CUSA00900</ID></TitleID>
  <Metadata Title="Bloodborne" Name="60 FPS Patch" Author="illusion" PatchVer="1.0" AppVer="01.09" AppElf="eboot.bin">
    <PatchList><Line Type="bytes" Address="0x0123456" Value="9090"/></PatchList>
  </Metadata>
  <Metadata Title="Bloodborne" Name="Disable Chromatic Aberration" Author="illusion" PatchVer="1.0" AppVer="01.09" AppElf="eboot.bin">
    <PatchList><Line Type="bytes" Address="0x0223456" Value="9090"/></PatchList>
  </Metadata>
</Patch>
)";
    std::string err;
    PKGI_EXPECT(fs::atomic_write_string(fs::join_path(gh_root, "patches/xml/CUSA00900.xml"), sample_xml, err));

    // Seed a real GoldHEN JSON cheat file + SHN cheat file
    std::string sample_json = R"({
      "name": "Bloodborne",
      "id": "CUSA00900",
      "version": "01.09",
      "process": "eboot.bin",
      "mods": [
        {"name": "Infinite HP", "type": "checkbox", "memory": []},
        {"name": "Infinite Stamina", "type": "checkbox", "memory": []}
      ],
      "credits": ["GoldHEN Team", "illusion"]
    })";
    PKGI_EXPECT(fs::atomic_write_string(fs::join_path(gh_root, "cheats/json/CUSA00900_01.09.json"), sample_json, err));
    PKGI_EXPECT(fs::atomic_write_string(fs::join_path(gh_root, "cheats/shn/CUSA02557_01.36.shn"),
                                      "<Trainer Game=\"Fallout 4\" Cusa=\"CUSA02557\" Version=\"01.36\" Process=\"eboot.bin\"><Cheat Text=\"God Mode\"/></Trainer>",
                                      err));

    SettingsManager sm(tmp_root);
    HttpClient http;
    GoldHenManager gh(gh_root, sm, http);
    gh.init();

    PKGI_EXPECT_EQ(gh.total_patch_count(), static_cast<std::size_t>(2));
    auto only60 = gh.query_patches("", true);
    PKGI_EXPECT_EQ(only60.size(), static_cast<std::size_t>(1));
    PKGI_EXPECT_EQ(only60[0].title_id, std::string("CUSA00900"));
    PKGI_EXPECT(!only60[0].enabled);

    // Toggle 60 FPS patch ON and verify settings file created
    bool now_en = false;
    std::string msg;
    PKGI_EXPECT(gh.toggle_game_patch(only60[0].hash, now_en, msg));
    PKGI_EXPECT(now_en);
    PKGI_EXPECT_EQ(gh.enabled_patch_count(), static_cast<std::size_t>(1));

    char hfile[64];
    std::snprintf(hfile, sizeof(hfile), "patches/settings/0x%016llx.txt",
                  static_cast<unsigned long long>(only60[0].hash));
    std::string setting_val;
    PKGI_EXPECT(fs::read_file_bytes(fs::join_path(gh_root, hfile), setting_val));
    PKGI_EXPECT(setting_val.find('1') != std::string::npos);

    // Verify Cheats index & JSON/SHN detail viewer
    PKGI_EXPECT_EQ(gh.total_cheat_count(), static_cast<std::size_t>(2));
    auto bb_cheats = gh.query_cheats("Bloodborne");
    PKGI_EXPECT_EQ(bb_cheats.size(), static_cast<std::size_t>(1));
    std::vector<CheatModLine> mods;
    std::string credits, proc;
    PKGI_EXPECT(gh.load_cheat_details(bb_cheats[0], mods, credits, proc));
    PKGI_EXPECT_EQ(mods.size(), static_cast<std::size_t>(2));
    PKGI_EXPECT_EQ(mods[0].name, std::string("Infinite HP"));
    PKGI_EXPECT_EQ(proc, std::string("eboot.bin"));

    // Verify Headless UI can navigate to Plugins & Cheat Manager screens and render frames cleanly
    Application app(tmp_root, pkgi_test_platform::asset_dir());
    PKGI_EXPECT(app.init(true, false));
    while (app.current_screen() != PrimaryScreen::Plugins) {
        app.dispatch_action(NavAction::Down);
    }
    app.dispatch_action(NavAction::Confirm);
    app.render_frame();

    app.dispatch_action(NavAction::Back);
    app.dispatch_action(NavAction::Down);
    PKGI_EXPECT(app.current_screen() == PrimaryScreen::Cheats);
    app.dispatch_action(NavAction::Confirm);
    app.render_frame();
    app.dispatch_action(NavAction::R1); // Switch to Cheat Manager sub-tab
    app.render_frame();
    app.dispatch_action(NavAction::Confirm); // Open Cheat Details modal
    app.render_frame();
    app.dispatch_action(NavAction::Back); // Close modal
    app.shutdown();

    gh.shutdown();
    pkgi_test_platform::remove_temp_dir(tmp_root);
}

PKGI_TEST(zip_extractor_rejects_forged_size_and_corrupt_crc) {
    std::string tmp_root = pkgi_test_platform::unique_temp_dir("pkgi_test_zip_security");
    fs::mkdir_p(tmp_root);
    std::string err;

    const std::string plain = "GoldHEN 60FPS";
    std::string deflate_raw;
    deflate_raw.push_back(static_cast<char>(0x01)); // stored deflate block
    append_u16(deflate_raw, static_cast<uint16_t>(plain.size()));
    append_u16(deflate_raw, static_cast<uint16_t>(~static_cast<uint16_t>(plain.size())));
    deflate_raw += plain;

    // Claim only 4 uncompressed bytes while the deflate stream actually produces 13.
    std::string zip_forged = build_test_zip({
        {"forged.prx", 8, deflate_raw, 4, crc32_of(plain)}
    });
    std::string zip_path = fs::join_path(tmp_root, "forged.zip");
    PKGI_EXPECT(fs::atomic_write_string(zip_path, zip_forged, err));
    ZipExtractResult r1 = ZipExtractor::extract_file(zip_path, fs::join_path(tmp_root, "out1"));
    PKGI_EXPECT(!r1.ok);
    PKGI_EXPECT(!r1.error.empty());

    // Valid sizes but corrupted CRC-32 must also be rejected.
    std::string zip_badcrc = build_test_zip({
        {"badcrc.prx", 8, deflate_raw, static_cast<uint32_t>(plain.size()), 0xDEADBEEFU}
    });
    PKGI_EXPECT(fs::atomic_write_string(zip_path, zip_badcrc, err));
    ZipExtractResult r2 = ZipExtractor::extract_file(zip_path, fs::join_path(tmp_root, "out2"));
    PKGI_EXPECT(!r2.ok);
    PKGI_EXPECT(r2.error.find("CRC") != std::string::npos);

    pkgi_test_platform::remove_temp_dir(tmp_root);
}

PKGI_TEST(zip_extractor_blocks_symlink_escape_and_rejects_symlink_target) {
#if !defined(_WIN32)
    std::string tmp_root = pkgi_test_platform::unique_temp_dir("pkgi_test_zip_symlink");
    std::string out_dir = fs::join_path(tmp_root, "out");
    std::string outside_dir = fs::join_path(tmp_root, "outside");
    fs::mkdir_p(out_dir);
    fs::mkdir_p(outside_dir);

    // Create a symlink inside the extraction root pointing outside.
    std::string link_path = fs::join_path(out_dir, "escape");
    PKGI_EXPECT(::symlink(outside_dir.c_str(), link_path.c_str()) == 0);

    std::string zip_bytes = build_test_zip({
        {"escape/evil.txt", 0, "EVIL", 4},
        {"plain.txt", 0, "OK", 2}
    });
    ZipExtractResult r = ZipExtractor::extract_memory(
        reinterpret_cast<const uint8_t*>(zip_bytes.data()), zip_bytes.size(), out_dir);
    PKGI_EXPECT(!r.ok);
    PKGI_EXPECT(!fs::exists(fs::join_path(outside_dir, "evil.txt")));
    PKGI_EXPECT(!fs::exists(fs::join_path(out_dir, "plain.txt")));

    // A symlink at the final destination path must be rejected too.
    std::string target_outside = fs::join_path(outside_dir, "victim.txt");
    std::string err;
    PKGI_EXPECT(fs::atomic_write_string(target_outside, "ORIGINAL", err));
    std::string final_link = fs::join_path(out_dir, "plain.txt");
    PKGI_EXPECT(::symlink(target_outside.c_str(), final_link.c_str()) == 0);
    std::string zip2 = build_test_zip({{"plain.txt", 0, "NEW", 3}});
    ZipExtractResult r2 = ZipExtractor::extract_memory(
        reinterpret_cast<const uint8_t*>(zip2.data()), zip2.size(), out_dir);
    PKGI_EXPECT(!r2.ok);
    std::string victim;
    PKGI_EXPECT(fs::read_file_bytes(target_outside, victim));
    PKGI_EXPECT_EQ(victim, std::string("ORIGINAL"));

    pkgi_test_platform::remove_temp_dir(tmp_root);
#endif
}

PKGI_TEST(zip_extractor_crc_table_thread_safe_concurrent_extract) {
    std::string tmp_root = pkgi_test_platform::unique_temp_dir("pkgi_test_zip_threads");
    fs::mkdir_p(tmp_root);
    std::string payload = "CONCURRENT_CRC_DATA_0123456789";
    std::string zip_bytes = build_test_zip({{"data.txt", 0, payload,
                                             static_cast<uint32_t>(payload.size())}});

    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&, t]() {
            for (int i = 0; i < 12; ++i) {
                std::string dir = fs::join_path(tmp_root, "out_" + std::to_string(t) + "_" + std::to_string(i));
                ZipExtractResult r = ZipExtractor::extract_memory(
                    reinterpret_cast<const uint8_t*>(zip_bytes.data()), zip_bytes.size(), dir);
                if (!r.ok || r.files_extracted != 1) {
                    failures.fetch_add(1);
                    continue;
                }
                std::string got;
                if (!fs::read_file_bytes(fs::join_path(dir, "data.txt"), got) || got != payload) {
                    failures.fetch_add(1);
                }
            }
        });
    }
    for (auto& th : threads) th.join();
    PKGI_EXPECT_EQ(failures.load(), 0);

    pkgi_test_platform::remove_temp_dir(tmp_root);
}
