#pragma once

#include "pkgi/core/types.hpp"

#include <SDL.h>

namespace pkgi {

struct ThemePalette {
    SDL_Color bg_midnight;
    SDL_Color panel_sidebar;
    SDL_Color panel_surface;
    SDL_Color card_bg;
    SDL_Color card_hover;
    SDL_Color border_subtle;
    SDL_Color accent_primary;
    SDL_Color accent_secondary;
    SDL_Color text_primary;
    SDL_Color text_secondary;
    SDL_Color text_muted;
    SDL_Color status_ok;
    SDL_Color status_warn;
    SDL_Color status_err;
    SDL_Color modal_backdrop;
};

inline ThemePalette get_theme_palette(ThemePreset preset) {
    ThemePalette p{};
    // Core midnight black & dark charcoal surfaces
    p.bg_midnight    = {7,   8,  13, 255};
    p.panel_sidebar  = {14, 17,  26, 255};
    p.panel_surface  = {19, 23,  35, 255};
    p.card_bg        = {23, 28,  42, 255};
    p.card_hover     = {32, 39,  60, 255};
    p.border_subtle  = {44, 52,  76, 255};
    p.text_primary   = {243, 246, 255, 255};
    p.text_secondary = {158, 170, 202, 255};
    p.text_muted     = {102, 114, 146, 255};
    p.status_ok      = {34, 197,  94, 255};
    p.status_warn    = {245, 158, 11, 255};
    p.status_err     = {239,  68, 68, 255};
    p.modal_backdrop = {4,    5,   9, 215};

    switch (preset) {
        case ThemePreset::ObsidianViolet:
            p.accent_primary   = {147, 102, 255, 255};
            p.accent_secondary = {56,  189, 248, 255};
            break;
        case ThemePreset::AbyssCyan:
            p.accent_primary   = {34,  211, 238, 255};
            p.accent_secondary = {99,  102, 241, 255};
            break;
        case ThemePreset::MidnightIndigo:
        default:
            p.accent_primary   = {91,  124, 250, 255};
            p.accent_secondary = {139,  92, 246, 255};
            break;
    }
    return p;
}

} // namespace pkgi
