#pragma once

#include <string>
#include <cstdint>

namespace pkgi {

struct ZipExtractResult {
    bool ok = false;
    std::string error;
    std::string extracted_path;
};

class ZipExtractor {
public:
    static ZipExtractResult extract_file(const std::string& zip_path, 
                                        const std::string& output_path);
    static bool is_valid_zip(const std::string& zip_path);
};

} // namespace pkgi