#include "pkgi/ui/renderer.hpp"

#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/logger.hpp"
#include "pkgi/core/ps4_notify.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(__PS4__)
#include <orbis/Sysmodule.h>
#endif

namespace pkgi {

namespace {

// Decode one UTF-8 codepoint; returns U+FFFD for malformed sequences while
// consuming at least one byte so rendering can never stall on bad input.
uint32_t next_codepoint(const std::string& s, std::size_t& pos) {
    unsigned char c = static_cast<unsigned char>(s[pos++]);
    if (c < 0x80) return c;
    std::size_t extra = 0;
    uint32_t cp = 0;
    if ((c & 0xE0) == 0xC0) { extra = 1; cp = c & 0x1FU; }
    else if ((c & 0xF0) == 0xE0) { extra = 2; cp = c & 0x0FU; }
    else if ((c & 0xF8) == 0xF0) { extra = 3; cp = c & 0x07U; }
    else return 0xFFFDU;
    if (pos + extra > s.size()) return 0xFFFDU;
    for (std::size_t i = 0; i < extra; ++i) {
        unsigned char cc = static_cast<unsigned char>(s[pos + i]);
        if ((cc & 0xC0) != 0x80) return 0xFFFD;
        cp = (cp << 6) | static_cast<uint32_t>(cc & 0x3FU);
    }
    pos += extra;
    if (cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU) ||
        (cp < 0x80U || (extra == 1 && cp < 0x80U) || (extra == 2 && cp < 0x800U) ||
         (extra == 3 && cp < 0x10000U))) {
        return 0xFFFD;
    }
    return cp;
}

} // namespace

UiRenderer::UiRenderer() = default;

UiRenderer::~UiRenderer() {
    shutdown();
}

bool UiRenderer::init(const std::string& asset_root, bool headless) {
#if defined(__PS4__)
    (void)headless;
    sceSysmoduleLoadModule(ORBIS_SYSMODULE_FREETYPE_OL);
#endif

    if (FT_Init_FreeType(&ft_lib_) != 0) {
        Logger::instance().error("UI", "FT_Init_FreeType failed");
        return false;
    }

    const std::string font_paths[3] = {
        fs::join_path(asset_root, "fonts/ui_regular.ttf"),
        fs::join_path(asset_root, "fonts/ui_bold.ttf"),
        fs::join_path(asset_root, "fonts/ui_mono.ttf")
    };
    for (int i = 0; i < 3; ++i) {
        if (FT_New_Face(ft_lib_, font_paths[i].c_str(), 0, &faces_[i]) != 0) {
            Logger::instance().error("UI", "Failed loading font: " + font_paths[i]);
            return false;
        }
    }

    uint32_t sdl_flags = SDL_INIT_VIDEO | SDL_INIT_JOYSTICK;
#if defined(__PS4__)
    // Force the OpenOrbis VideoOut backend; a stale SDL_VIDEODRIVER value can
    // otherwise select a no-display backend and leave the PIC1 splash visible.
    SDL_setenv("SDL_VIDEODRIVER", "PS4", 1);
#else
    sdl_flags |= SDL_INIT_GAMECONTROLLER;
#endif
    if (SDL_Init(sdl_flags) != 0) {
        Logger::instance().error("UI", std::string("SDL_Init failed: ") + SDL_GetError());
        return false;
    }

#if defined(__PS4__)
    const char* video_driver = SDL_GetCurrentVideoDriver();
    Logger::instance().info("UI", std::string("Active SDL video driver: ") +
                                      (video_driver ? video_driver : "<none>"));
    if (!video_driver || std::strcmp(video_driver, "PS4") != 0) {
        Logger::instance().error("UI", "OpenOrbis PS4 video driver was not selected");
        return false;
    }
#endif

#if defined(__PS4__)
    // Use a window-associated software renderer so SDL_RenderPresent flushes
    // its command queue and invokes the PS4 VideoOut framebuffer flip.
    window_ = SDL_CreateWindow("PKGi+ Ultimate",
                               SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                               kLogicalWidth, kLogicalHeight, 0);
    if (!window_) {
        Logger::instance().error("UI", std::string("SDL_CreateWindow failed: ") + SDL_GetError());
        return false;
    }
    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    using_software_surface_ = false;
#else
    if (headless) {
        window_surface_ = SDL_CreateRGBSurfaceWithFormat(
            0, kLogicalWidth, kLogicalHeight, 32, SDL_PIXELFORMAT_ARGB8888);
        if (!window_surface_) {
            Logger::instance().error("UI", std::string("SDL_CreateRGBSurface failed: ") + SDL_GetError());
            return false;
        }
        renderer_ = SDL_CreateSoftwareRenderer(window_surface_);
        using_software_surface_ = true;
    } else {
        window_ = SDL_CreateWindow("PKGi+ Ultimate (PS4 Simulator)",
                                   SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                   1280, 720, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
        if (!window_) {
            Logger::instance().error("UI", std::string("SDL_CreateWindow failed: ") + SDL_GetError());
            return false;
        }
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!renderer_) {
            renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
        }
        if (renderer_) {
            SDL_RenderSetLogicalSize(renderer_, kLogicalWidth, kLogicalHeight);
        }
    }
#endif

    if (!renderer_) {
        Logger::instance().error("UI", std::string("Failed creating SDL renderer: ") + SDL_GetError());
        return false;
    }
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    return true;
}

void UiRenderer::shutdown() {
    clear_glyph_cache();
    if (renderer_) {
        SDL_DestroyRenderer(renderer_);
        renderer_ = nullptr;
    }
    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
        window_surface_ = nullptr;
    } else if (window_surface_) {
        SDL_FreeSurface(window_surface_);
        window_surface_ = nullptr;
    }
    for (int i = 0; i < 3; ++i) {
        if (faces_[i]) {
            FT_Done_Face(faces_[i]);
            faces_[i] = nullptr;
        }
    }
    if (ft_lib_) {
        FT_Done_FreeType(ft_lib_);
        ft_lib_ = nullptr;
    }
    SDL_Quit();
}

void UiRenderer::clear_glyph_cache() {
    for (auto& kv : glyph_cache_) {
        if (kv.second.texture) SDL_DestroyTexture(kv.second.texture);
    }
    glyph_cache_.clear();
}

void UiRenderer::begin_frame(const ThemePalette& theme) {
    SDL_SetRenderDrawColor(renderer_, theme.bg_midnight.r, theme.bg_midnight.g, theme.bg_midnight.b, 255);
    SDL_RenderClear(renderer_);
}

void UiRenderer::end_frame() {
    if (using_software_surface_) {
        if (window_) {
            int rc = SDL_UpdateWindowSurface(window_);
            static bool update_failure_logged = false;
            if (rc != 0 && !update_failure_logged) {
                update_failure_logged = true;
                const std::string error = std::string("SDL_UpdateWindowSurface failed: ") + SDL_GetError();
                Logger::instance().error("UI", error);
#if defined(__PS4__)
                send_ps4_notification("PKGi+ Ultimate: display update failed");
#endif
            }
        }
    } else {
        SDL_RenderPresent(renderer_);
    }
}

bool UiRenderer::save_screenshot_bmp(const std::string& path) const {
    if (!renderer_) return false;
    if (using_software_surface_ && window_surface_) {
        return SDL_SaveBMP(window_surface_, path.c_str()) == 0;
    }
    SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(
        0, kLogicalWidth, kLogicalHeight, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!surf) return false;
    int rc = SDL_RenderReadPixels(renderer_, nullptr, SDL_PIXELFORMAT_ARGB8888, surf->pixels, surf->pitch);
    bool ok = (rc == 0) && (SDL_SaveBMP(surf, path.c_str()) == 0);
    SDL_FreeSurface(surf);
    return ok;
}

void UiRenderer::fill_rect(int x, int y, int w, int h, SDL_Color c) {
    if (w <= 0 || h <= 0) return;
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_Rect r{x, y, w, h};
    SDL_RenderFillRect(renderer_, &r);
}

void UiRenderer::draw_rect(int x, int y, int w, int h, SDL_Color c, int thickness) {
    if (w <= 0 || h <= 0 || thickness <= 0) return;
    fill_rect(x, y, w, thickness, c);
    fill_rect(x, y + h - thickness, w, thickness, c);
    fill_rect(x, y, thickness, h, c);
    fill_rect(x + w - thickness, y, thickness, h, c);
}

void UiRenderer::fill_rounded_rect(int x, int y, int w, int h, int radius, SDL_Color c) {
    if (w <= 0 || h <= 0) return;
    int r = std::min(radius, std::min(w / 2, h / 2));
    if (r <= 1) {
        fill_rect(x, y, w, h, c);
        return;
    }
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    // Center band
    SDL_Rect mid{x, y + r, w, h - 2 * r};
    SDL_RenderFillRect(renderer_, &mid);
    // Top & bottom rounded scanlines
    for (int dy = 0; dy < r; ++dy) {
        float dist = static_cast<float>(r - dy) - 0.5f;
        int dx = static_cast<int>(std::floor(r - std::sqrt(std::max(0.0f, static_cast<float>(r * r) - dist * dist))));
        SDL_Rect top_row{x + dx, y + dy, w - 2 * dx, 1};
        SDL_Rect bot_row{x + dx, y + h - 1 - dy, w - 2 * dx, 1};
        SDL_RenderFillRect(renderer_, &top_row);
        SDL_RenderFillRect(renderer_, &bot_row);
    }
}

void UiRenderer::draw_rounded_rect(int x, int y, int w, int h, int radius, SDL_Color c, int thickness) {
    if (w <= 0 || h <= 0 || thickness <= 0) return;
    int r = std::min(radius, std::min(w / 2, h / 2));
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    // Straight segments
    fill_rect(x + r, y, w - 2 * r, thickness, c);
    fill_rect(x + r, y + h - thickness, w - 2 * r, thickness, c);
    fill_rect(x, y + r, thickness, h - 2 * r, c);
    fill_rect(x + w - thickness, y + r, thickness, h - 2 * r, c);

    // Rounded corner arcs
    for (int dy = 0; dy < r; ++dy) {
        float dist = static_cast<float>(r - dy) - 0.5f;
        int outer_dx = static_cast<int>(std::floor(r - std::sqrt(std::max(0.0f, static_cast<float>(r * r) - dist * dist))));
        int ir = std::max(0, r - thickness);
        float idist = static_cast<float>(r - dy) - 0.5f;
        int inner_dx = (idist < static_cast<float>(ir))
                           ? static_cast<int>(std::floor(r - std::sqrt(std::max(0.0f, static_cast<float>(ir * ir) - idist * idist))))
                           : r;
        int span = std::max(thickness, inner_dx - outer_dx);
        SDL_Rect tl{x + outer_dx, y + dy, span, 1};
        SDL_Rect tr{x + w - outer_dx - span, y + dy, span, 1};
        SDL_Rect bl{x + outer_dx, y + h - 1 - dy, span, 1};
        SDL_Rect br{x + w - outer_dx - span, y + h - 1 - dy, span, 1};
        SDL_RenderFillRect(renderer_, &tl);
        SDL_RenderFillRect(renderer_, &tr);
        SDL_RenderFillRect(renderer_, &bl);
        SDL_RenderFillRect(renderer_, &br);
    }
}

void UiRenderer::fill_gradient_v(int x, int y, int w, int h, SDL_Color top, SDL_Color bottom) {
    if (w <= 0 || h <= 0) return;
    int steps = std::min(h, 48);
    int band = std::max(1, (h + steps - 1) / steps);
    for (int dy = 0; dy < h; dy += band) {
        float t = static_cast<float>(dy) / static_cast<float>(std::max(1, h - 1));
        SDL_Color c{
            static_cast<uint8_t>(top.r + (bottom.r - top.r) * t),
            static_cast<uint8_t>(top.g + (bottom.g - top.g) * t),
            static_cast<uint8_t>(top.b + (bottom.b - top.b) * t),
            static_cast<uint8_t>(top.a + (bottom.a - top.a) * t)
        };
        fill_rect(x, y + dy, w, std::min(band, h - dy), c);
    }
}

void UiRenderer::fill_circle(int cx, int cy, int r, SDL_Color c) {
    if (r <= 0) return;
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    for (int dy = -r; dy <= r; ++dy) {
        int dx = static_cast<int>(std::sqrt(static_cast<float>(r * r - dy * dy)));
        SDL_RenderDrawLine(renderer_, cx - dx, cy + dy, cx + dx, cy + dy);
    }
}

void UiRenderer::draw_progress_bar(int x, int y, int w, int h, float progress,
                                   SDL_Color track, SDL_Color fill_a, SDL_Color fill_b) {
    float p = std::max(0.0f, std::min(1.0f, progress));
    int r = h / 2;
    fill_rounded_rect(x, y, w, h, r, track);
    int fw = static_cast<int>(static_cast<float>(w) * p);
    if (fw > 2) {
        SDL_Color mid{
            static_cast<uint8_t>((fill_a.r + fill_b.r) / 2),
            static_cast<uint8_t>((fill_a.g + fill_b.g) / 2),
            static_cast<uint8_t>((fill_a.b + fill_b.b) / 2),
            255
        };
        fill_rounded_rect(x, y, fw, h, r, mid);
        fill_rounded_rect(x, y, std::min(fw, w / 2), h, r, fill_a);
    }
}

void UiRenderer::draw_pill(int x, int y, const std::string& text, int font_size,
                           SDL_Color bg, SDL_Color fg, int* out_w) {
    int tw = measure_text(text, FontStyle::Bold, font_size);
    int pad_x = 12;
    int h = font_size + 10;
    int w = tw + pad_x * 2;
    fill_rounded_rect(x, y, w, h, h / 2, bg);
    draw_text(x + pad_x, y + 4, text, FontStyle::Bold, font_size, fg);
    if (out_w) *out_w = w;
}

void UiRenderer::draw_button_hint(int x, int y, const std::string& btn, const std::string& label,
                                  const ThemePalette& theme, int* out_w) {
    int bw = measure_text(btn, FontStyle::Bold, 16) + 18;
    int h = 28;
    fill_rounded_rect(x, y, bw, h, 8, theme.card_hover);
    draw_rounded_rect(x, y, bw, h, 8, theme.accent_primary, 1);
    draw_text_centered(x + bw / 2, y + 5, btn, FontStyle::Bold, 16, theme.text_primary);
    int lw = measure_text(label, FontStyle::Regular, 18);
    draw_text(x + bw + 8, y + 4, label, FontStyle::Regular, 18, theme.text_secondary);
    if (out_w) *out_w = bw + 8 + lw;
}

void UiRenderer::draw_category_glyph(int x, int y, int size, CategoryId cat, SDL_Color color) {
    int cx = x + size / 2;
    int cy = y + size / 2;
    int m = std::max(2, size / 6);
    switch (cat) {
        case CategoryId::Favorites:
            // Diamond/Star emblem
            fill_circle(cx, cy, size / 3, color);
            draw_rounded_rect(x + m, y + m, size - 2 * m, size - 2 * m, 4, color, 2);
            break;
        case CategoryId::Downloads:
            // Download arrow into tray
            fill_rect(cx - 2, y + 2, 4, size / 2, color);
            fill_rect(x + m, y + size - 4, size - 2 * m, 3, color);
            fill_rect(cx - 5, y + size / 2, 10, 3, color);
            break;
        case CategoryId::RecentlyViewed:
            // Clock circle + hands
            draw_rounded_rect(x + 2, y + 2, size - 4, size - 4, (size - 4) / 2, color, 2);
            fill_rect(cx - 1, y + 5, 2, size / 2 - 4, color);
            fill_rect(cx, cy - 1, size / 4, 2, color);
            break;
        case CategoryId::Homebrew:
        case CategoryId::Emulators:
            // Modern cube/chip icon
            draw_rounded_rect(x + 3, y + 3, size - 6, size - 6, 4, color, 2);
            fill_rect(cx - 3, cy - 3, 6, 6, color);
            break;
        default:
            // Disc/Game badge
            draw_rounded_rect(x + 2, y + 3, size - 4, size - 6, 5, color, 2);
            fill_circle(cx, cy, std::max(2, size / 6), color);
            break;
    }
}

const UiRenderer::GlyphEntry* UiRenderer::get_glyph(FontStyle style, int size, uint32_t codepoint) {
    int si = static_cast<int>(style);
    if (si < 0 || si > 2 || !faces_[si]) return nullptr;
    size = std::max(10, std::min(72, size));

    uint64_t key = (static_cast<uint64_t>(si) << 40) |
                   (static_cast<uint64_t>(size) << 32) |
                   static_cast<uint64_t>(codepoint);
    auto it = glyph_cache_.find(key);
    if (it != glyph_cache_.end()) {
        return &it->second;
    }

    // Bound glyph cache size to keep RAM low on PS4
    if (glyph_cache_.size() > 2400) {
        clear_glyph_cache();
    }

    if (current_face_sizes_[si] != size) {
#if defined(__PS4__)
        FT_Set_Char_Size(faces_[si], 0, static_cast<FT_F26Dot6>(size) << 6, 72, 72);
#else
        FT_Set_Pixel_Sizes(faces_[si], 0, static_cast<FT_UInt>(size));
#endif
        current_face_sizes_[si] = size;
    }

    FT_UInt glyph_idx = FT_Get_Char_Index(faces_[si], codepoint);
    if (FT_Load_Glyph(faces_[si], glyph_idx, FT_LOAD_DEFAULT) != 0) return nullptr;
    if (FT_Render_Glyph(faces_[si]->glyph, FT_RENDER_MODE_NORMAL) != 0) return nullptr;

    FT_GlyphSlot slot = faces_[si]->glyph;
    GlyphEntry entry;
    entry.width = static_cast<int>(slot->bitmap.width);
    entry.height = static_cast<int>(slot->bitmap.rows);
    entry.bearing_x = slot->bitmap_left;
    entry.bearing_y = slot->bitmap_top;
    entry.advance = static_cast<int>(slot->advance.x >> 6);

    if (entry.width > 0 && entry.height > 0 && slot->bitmap.buffer) {
        std::vector<uint32_t> rgba(static_cast<std::size_t>(entry.width) * static_cast<std::size_t>(entry.height));
        const int abs_pitch = slot->bitmap.pitch >= 0 ? slot->bitmap.pitch : -slot->bitmap.pitch;
        for (int row = 0; row < entry.height; ++row) {
            const int src_row = (slot->bitmap.pitch >= 0) ? row : (entry.height - 1 - row);
            const uint8_t* row_ptr = slot->bitmap.buffer + static_cast<std::size_t>(src_row) * static_cast<std::size_t>(abs_pitch);
            for (int col = 0; col < entry.width; ++col) {
                uint8_t alpha = row_ptr[col];
                // White RGBA with glyph alpha so SDL_SetTextureColorMod tints cleanly
                rgba[static_cast<std::size_t>(row) * static_cast<std::size_t>(entry.width) + static_cast<std::size_t>(col)] =
                    (static_cast<uint32_t>(alpha) << 24) | 0x00FFFFFFU;
            }
        }
        SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormatFrom(
            rgba.data(), entry.width, entry.height, 32, entry.width * 4, SDL_PIXELFORMAT_RGBA32);
        if (surf) {
            entry.texture = SDL_CreateTextureFromSurface(renderer_, surf);
            if (entry.texture) {
                SDL_SetTextureBlendMode(entry.texture, SDL_BLENDMODE_BLEND);
            }
            SDL_FreeSurface(surf);
        }
    }

    auto res = glyph_cache_.emplace(key, entry);
    return &res.first->second;
}

int UiRenderer::measure_text(const std::string& text, FontStyle style, int size) {
    int width = 0;
    std::size_t pos = 0;
    while (pos < text.size()) {
        uint32_t cp = next_codepoint(text, pos);
        const GlyphEntry* g = get_glyph(style, size, cp);
        if (g) width += g->advance;
    }
    return width;
}

std::string UiRenderer::truncate_text(const std::string& text, FontStyle style, int size, int max_width) {
    if (max_width <= 0) return {};
    if (measure_text(text, style, size) <= max_width) return text;
    int ellipsis_w = measure_text("...", style, size);
    int cur = 0;
    std::string out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t start = pos;
        uint32_t cp = next_codepoint(text, pos);
        const GlyphEntry* g = get_glyph(style, size, cp);
        int adv = g ? g->advance : 0;
        if (cur + adv + ellipsis_w > max_width) break;
        out.append(text, start, pos - start);
        cur += adv;
    }
    return out + "...";
}

void UiRenderer::draw_text(int x, int y, const std::string& text, FontStyle style, int size, SDL_Color color) {
    int baseline = y + static_cast<int>(static_cast<float>(size) * 0.82f);
    int pen_x = x;
    std::size_t pos = 0;
    while (pos < text.size()) {
        uint32_t cp = next_codepoint(text, pos);
        const GlyphEntry* g = get_glyph(style, size, cp);
        if (!g) continue;
        if (g->texture) {
            SDL_SetTextureColorMod(g->texture, color.r, color.g, color.b);
            SDL_SetTextureAlphaMod(g->texture, color.a);
            SDL_Rect dst{pen_x + g->bearing_x, baseline - g->bearing_y, g->width, g->height};
            SDL_RenderCopy(renderer_, g->texture, nullptr, &dst);
        }
        pen_x += g->advance;
    }
}

void UiRenderer::draw_text_right(int right_x, int y, const std::string& text, FontStyle style, int size, SDL_Color color) {
    int w = measure_text(text, style, size);
    draw_text(right_x - w, y, text, style, size, color);
}

void UiRenderer::draw_text_centered(int cx, int y, const std::string& text, FontStyle style, int size, SDL_Color color) {
    int w = measure_text(text, style, size);
    draw_text(cx - w / 2, y, text, style, size, color);
}

int UiRenderer::draw_text_wrapped(int x, int y, int max_w, int max_lines, int line_height,
                                  const std::string& text, FontStyle style, int size, SDL_Color color) {
    if (text.empty() || max_lines <= 0) return 0;
    int lines = 0;
    std::size_t pos = 0;
    while (pos < text.size() && lines < max_lines) {
        // Skip leading spaces
        while (pos < text.size() && text[pos] == ' ') ++pos;
        if (pos >= text.size()) break;

        std::string line;
        std::size_t line_start = pos;
        std::size_t last_space_pos = std::string::npos;
        int line_w = 0;

        while (pos < text.size()) {
            std::size_t cp_start = pos;
            uint32_t cp = next_codepoint(text, pos);
            if (cp == '\n') {
                ++pos;
                break;
            }
            const GlyphEntry* g = get_glyph(style, size, cp);
            int adv = g ? g->advance : 0;
            if (line_w + adv > max_w && !line.empty()) {
                if (last_space_pos != std::string::npos && last_space_pos > line_start) {
                    line = text.substr(line_start, last_space_pos - line_start);
                    pos = last_space_pos + 1;
                } else {
                    // No whitespace to break on: rewind so the rejected glyph
                    // starts the next line instead of being dropped.
                    pos = cp_start;
                }
                break;
            }
            if (cp == ' ') last_space_pos = cp_start;
            line.append(text, cp_start, pos - cp_start);
            line_w += adv;
        }

        if (lines == max_lines - 1 && pos < text.size()) {
            line = truncate_text(line, style, size, max_w);
        }
        draw_text(x, y + lines * line_height, line, style, size, color);
        ++lines;
    }
    return lines;
}

void UiRenderer::set_clip(int x, int y, int w, int h) {
    SDL_Rect r{x, y, w, h};
    SDL_RenderSetClipRect(renderer_, &r);
}

void UiRenderer::clear_clip() {
    SDL_RenderSetClipRect(renderer_, nullptr);
}

} // namespace pkgi
