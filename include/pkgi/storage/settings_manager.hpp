#pragma once

#include "pkgi/core/types.hpp"

#include <mutex>
#include <string>

namespace pkgi {

class SettingsManager {
public:
    explicit SettingsManager(const std::string& data_root);

    bool load();
    bool save() const;
    void reset_defaults();

    AppSettings get() const;
    void update(const AppSettings& settings);
    std::string config_path() const;

private:
    std::string data_root_;
    std::string config_path_;
    mutable std::mutex mu_;
    AppSettings settings_;
};

} // namespace pkgi
