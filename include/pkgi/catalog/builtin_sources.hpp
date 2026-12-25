#pragma once

#include "pkgi/core/types.hpp"

#include <vector>

namespace pkgi {

// Returns the 11 preconfigured built-in JSON catalog sources (no manual setup needed).
std::vector<CatalogSource> get_builtin_catalog_sources();

// Returns the exact JSON representation of CONTENT_URLS for export/inspection.
std::string get_builtin_sources_json();

} // namespace pkgi
