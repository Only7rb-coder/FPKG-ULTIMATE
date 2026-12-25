#include "pkgi/ui/virtual_keyboard.hpp"

#include <algorithm>

#if defined(__PS4__)
#include <orbis/CommonDialog.h>
#include <orbis/ImeDialog.h>
#include <orbis/UserService.h>
#include <cwchar>
#endif

namespace pkgi {

namespace {

const std::vector<std::vector<std::string>> kLowerRows = {
    {"1","2","3","4","5","6","7","8","9","0","-","_"},
    {"q","w","e","r","t","y","u","i","o","p","/","."},
    {"a","s","d","f","g","h","j","k","l",":","~","?"},
    {"SHIFT","z","x","c","v","b","n","m","https://",".json","DEL","CLEAR"},
    {"SPACE","CANCEL","DONE"}
};

const std::vector<std::vector<std::string>> kUpperRows = {
    {"1","2","3","4","5","6","7","8","9","0","-","_"},
    {"Q","W","E","R","T","Y","U","I","O","P","/","."},
    {"A","S","D","F","G","H","J","K","L",":","&","="},
    {"SHIFT","Z","X","C","V","B","N","M","http://",".com","DEL","CLEAR"},
    {"SPACE","CANCEL","DONE"}
};

} // namespace

void VirtualKeyboard::open(const std::string& title,
                           const std::string& initial_value,
                           const std::string& placeholder,
                           std::size_t max_len,
                           OnSubmit on_submit) {
    title_ = title;
    value_ = initial_value;
    placeholder_ = placeholder;
    max_len_ = std::max<std::size_t>(16, max_len);
    on_submit_ = std::move(on_submit);
    uppercase_ = false;
    row_ = 1;
    col_ = 0;
    open_ = true;
}

void VirtualKeyboard::close() {
    open_ = false;
}

const std::vector<std::vector<std::string>>& VirtualKeyboard::active_rows() const {
    return uppercase_ ? kUpperRows : kLowerRows;
}

void VirtualKeyboard::activate_current_key() {
    const auto& rows = active_rows();
    if (row_ < 0 || row_ >= static_cast<int>(rows.size())) return;
    const auto& r = rows[static_cast<std::size_t>(row_)];
    if (col_ < 0 || col_ >= static_cast<int>(r.size())) return;

    const std::string& key = r[static_cast<std::size_t>(col_)];
    if (key == "SHIFT") {
        uppercase_ = !uppercase_;
    } else if (key == "DEL") {
        if (!value_.empty()) value_.pop_back();
    } else if (key == "CLEAR") {
        value_.clear();
    } else if (key == "SPACE") {
        if (value_.size() < max_len_) value_.push_back(' ');
    } else if (key == "CANCEL") {
        close();
    } else if (key == "DONE") {
        std::string submitted = value_;
        OnSubmit cb = on_submit_;
        close();
        if (cb) cb(submitted);
    } else {
        if (value_.size() + key.size() <= max_len_) {
            value_ += key;
        }
    }
}

void VirtualKeyboard::handle_action(NavAction action) {
    if (!open_) return;
    const auto& rows = active_rows();
    int num_rows = static_cast<int>(rows.size());

    switch (action) {
        case NavAction::Up:
            row_ = (row_ - 1 + num_rows) % num_rows;
            col_ = std::min(col_, static_cast<int>(rows[static_cast<std::size_t>(row_)].size()) - 1);
            break;
        case NavAction::Down:
            row_ = (row_ + 1) % num_rows;
            col_ = std::min(col_, static_cast<int>(rows[static_cast<std::size_t>(row_)].size()) - 1);
            break;
        case NavAction::Left: {
            int n = static_cast<int>(rows[static_cast<std::size_t>(row_)].size());
            col_ = (col_ - 1 + n) % n;
            break;
        }
        case NavAction::Right: {
            int n = static_cast<int>(rows[static_cast<std::size_t>(row_)].size());
            col_ = (col_ + 1) % n;
            break;
        }
        case NavAction::Confirm:
            activate_current_key();
            break;
        case NavAction::Square:
            if (!value_.empty()) value_.pop_back();
            break;
        case NavAction::Triangle:
            if (value_.size() < max_len_) value_.push_back(' ');
            break;
        case NavAction::Options: {
            std::string submitted = value_;
            OnSubmit cb = on_submit_;
            close();
            if (cb) cb(submitted);
            break;
        }
        case NavAction::Back:
            close();
            break;
        default:
            break;
    }
}

void VirtualKeyboard::render(UiRenderer& ui, const ThemePalette& theme) const {
    if (!open_) return;

    ui.fill_rect(0, 0, UiRenderer::kLogicalWidth, UiRenderer::kLogicalHeight, theme.modal_backdrop);

    const int mw = 1220;
    const int mh = 560;
    const int mx = (UiRenderer::kLogicalWidth - mw) / 2;
    const int my = (UiRenderer::kLogicalHeight - mh) / 2;

    ui.fill_rounded_rect(mx, my, mw, mh, 20, theme.panel_surface);
    ui.draw_rounded_rect(mx, my, mw, mh, 20, theme.accent_primary, 2);

    ui.draw_text(mx + 36, my + 24, title_, FontStyle::Bold, 28, theme.text_primary);
    ui.draw_text_right(mx + mw - 36, my + 30, "[OPTIONS] Confirm   [[]] Backspace   [O] Cancel",
                       FontStyle::Regular, 18, theme.text_secondary);

    // Text input display box
    int bx = mx + 36;
    int by = my + 74;
    int bw = mw - 72;
    int bh = 58;
    ui.fill_rounded_rect(bx, by, bw, bh, 12, theme.bg_midnight);
    ui.draw_rounded_rect(bx, by, bw, bh, 12, theme.accent_secondary, 2);
    if (value_.empty()) {
        ui.draw_text(bx + 18, by + 16, placeholder_, FontStyle::Regular, 22, theme.text_muted);
    } else {
        std::string shown = ui.truncate_text(value_ + "_", FontStyle::Mono, 22, bw - 36);
        ui.draw_text(bx + 18, by + 16, shown, FontStyle::Mono, 22, theme.text_primary);
    }

    // Keys grid
    const auto& rows = active_rows();
    int ky = by + bh + 26;
    for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
        const auto& cols = rows[static_cast<std::size_t>(r)];
        int n = static_cast<int>(cols.size());
        int gap = 10;
        int kw = (bw - gap * (n - 1)) / n;
        int kh = 64;
        for (int c = 0; c < n; ++c) {
            int kx = bx + c * (kw + gap);
            bool focused = (r == row_ && c == col_);
            bool is_done = (cols[static_cast<std::size_t>(c)] == "DONE");
            SDL_Color bg = focused ? theme.accent_primary
                                   : (is_done ? theme.accent_secondary : theme.card_bg);
            ui.fill_rounded_rect(kx, ky, kw, kh, 10, bg);
            if (focused) {
                ui.draw_rounded_rect(kx - 2, ky - 2, kw + 4, kh + 4, 12, theme.text_primary, 2);
            } else {
                ui.draw_rounded_rect(kx, ky, kw, kh, 10, theme.border_subtle, 1);
            }
            ui.draw_text_centered(kx + kw / 2, ky + 19, cols[static_cast<std::size_t>(c)],
                                  FontStyle::Bold, 20, theme.text_primary);
        }
        ky += kh + 12;
    }
}

} // namespace pkgi
