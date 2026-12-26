#include "test_harness.hpp"

#include "pkgi/goldhen/goldhen_manager.hpp"
using namespace pkgi;

PKGI_TEST(plugin_filename_accepts_spaces) {
    PKGI_EXPECT(GoldHenManager::is_safe_plugin_filename("HighResFix (2019).prx"));
    PKGI_EXPECT(GoldHenManager::is_safe_plugin_filename("SimpleLoader_v2+1.prx"));
    PKGI_EXPECT(GoldHenManager::is_safe_plugin_filename("Plugin with spaces-1.00.prx"));
    PKGI_EXPECT(!GoldHenManager::is_safe_plugin_filename("../evil_prx"));
}

PKGI_TEST(plugin_filename_rejects_path_traversal) {
    PKGI_EXPECT(!GoldHenManager::is_safe_plugin_filename(".."));
    PKGI_EXPECT(!GoldHenManager::is_safe_plugin_filename("."));
}

PKGI_TEST(plugin_filename_rejects_control_chars) {
    // String literal truncates at \x00, so build explicitly
    std::string with_null = "bad";
    with_null.push_back('\0');
    with_null += "plugin.prx";
    PKGI_EXPECT(!GoldHenManager::is_safe_plugin_filename(with_null));
    PKGI_EXPECT(!GoldHenManager::is_safe_plugin_filename("malicious" "\n" "name.prx"));
    PKGI_EXPECT(!GoldHenManager::is_safe_plugin_filename("tab\there.prx"));
}

PKGI_TEST(plugin_filename_extends_to_unicode) {
    PKGI_EXPECT(GoldHenManager::is_safe_plugin_filename("SkinnedUI_español.prx"));
    PKGI_EXPECT(GoldHenManager::is_safe_plugin_filename("Plugin_fr.prf"));
    PKGI_EXPECT(GoldHenManager::is_safe_plugin_filename("SimplifiedChinese样本.prx"));
}

PKGI_TEST(plugin_filename_allows_common_punctuation) {
    PKGI_EXPECT(GoldHenManager::is_safe_plugin_filename("Plugin_v2-beta+rc1.prx"));
    PKGI_EXPECT(GoldHenManager::is_safe_plugin_filename("My Plugin (2020).prx"));
}
