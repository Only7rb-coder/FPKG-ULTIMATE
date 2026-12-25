#include "pkgi/catalog/builtin_sources.hpp"

namespace pkgi {

std::vector<CatalogSource> get_builtin_catalog_sources() {
    struct Spec {
        const char* id;
        const char* display_name;
        const char* category_key;
        CategoryId category;
        const char* url;
    };

    static constexpr Spec kBuiltins[] = {
        {"PS1",       "PS1 Catalog",          "PS1",       CategoryId::PS1,
         "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/ps1.json"},
        {"PS2",       "PS2 Catalog",          "PS2",       CategoryId::PS2,
         "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/ps2.json"},
        {"PSP",       "PSP Catalog",          "PSP",       CategoryId::PSP,
         "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/psp.json"},
        {"games",     "Games Catalog",        "games",     CategoryId::Games,
         "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/games.json"},
        {"apps",      "Applications Catalog", "apps",      CategoryId::Applications,
         "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/apps.json"},
        {"updates",   "Updates Catalog",      "updates",   CategoryId::Updates,
         "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/updates.json"},
        {"DLC",       "DLC Catalog",          "DLC",       CategoryId::DLC,
         "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/dlc.json"},
        {"demos",     "Demos Catalog",        "demos",     CategoryId::Demos,
         "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/demos.json"},
        {"homebrew",  "Homebrew Catalog",     "homebrew",  CategoryId::Homebrew,
         "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/homebrew.json"},
        {"emulators", "Emulators Catalog",    "emulators", CategoryId::Emulators,
         "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/emulators.json"},
        {"themes",    "Themes Catalog",       "themes",    CategoryId::Themes,
         "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/themes.json"},
    };

    std::vector<CatalogSource> out;
    out.reserve(sizeof(kBuiltins) / sizeof(kBuiltins[0]));
    for (const auto& spec : kBuiltins) {
        CatalogSource src;
        src.id = spec.id;
        src.display_name = spec.display_name;
        src.category_key = spec.category_key;
        src.category = spec.category;
        src.url = spec.url;
        src.builtin = true;
        src.enabled = true;
        src.status = SyncStatus::NeverSynced;
        out.push_back(std::move(src));
    }
    return out;
}

std::string get_builtin_sources_json() {
    return R"({
  "CONTENT_URLS": {
    "PS1": "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/ps1.json",
    "PS2": "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/ps2.json",
    "PSP": "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/psp.json",
    "games": "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/games.json",
    "apps": "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/apps.json",
    "updates": "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/updates.json",
    "DLC": "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/dlc.json",
    "demos": "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/demos.json",
    "homebrew": "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/homebrew.json",
    "emulators": "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/emulators.json",
    "themes": "https://raw.githubusercontent.com/Dinos17/FPKGi-Catalog-Hub/refs/heads/main/ps4/themes.json"
  }
})";
}

} // namespace pkgi
