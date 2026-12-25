#pragma once

#include "pkgi/input/input_manager.hpp"
#include "pkgi/ui/renderer.hpp"
#include "pkgi/ui/theme.hpp"

#include <functional>
#include <string>
#include <vector>

namespace pkgi {

class VirtualKeyboard {
public:
    using OnSubmit = std::function<void(const std::string&)>;

    void open(const std::string& title,
              const std::string& initial_value,
              const std::string& placeholder,
              std::size_t max_len,
              OnSubmit on_submit);

    void close();
    bool is_open() const { return open_; }

    // Handles DualShock 4 navigation without requiring any physical keyboard.
    void handle_action(NavAction action);
    void render(UiRenderer& ui, const ThemePalette& theme) const;

private:
    const std::vector<std::vector<std::string>>& active_rows() const;
    void activate_current_key();

    bool open_ = false;
    bool uppercase_ = false;
    std::string title_;
    std::string value_;
    std::string placeholder_;
    std::size_t max_len_ = 256;
    OnSubmit on_submit_;

    int row_ = 0;
    int col_ = 0;
};

} // namespace pkgi
