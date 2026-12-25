#pragma once

#include "pkgi/ui/theme.hpp"

#include <SDL.h>
#if defined(__PS4__)
#include <proto-include.h>
#else
#include <ft2build.h>
#include FT_FREETYPE_H
#endif

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace pkgi {

enum class FontStyle : uint8_t {
    Regular = 0,
    Bold,
    Mono
};

class UiRenderer {
public:
    static constexpr int kLogicalWidth = 1920;
    static constexpr int kLogicalHeight = 1080;

    UiRenderer();
    ~UiRenderer();

    bool init(const std::string& asset_root, bool headless = false);
    void shutdown();

    void begin_frame(const ThemePalette& theme);
    void end_frame();

    // Saves current framebuffer to BMP/PNG file (used for automated visual verification on host).
    bool save_screenshot_bmp(const std::string& path) const;

    SDL_Renderer* sdl_renderer() const { return renderer_; }

    // Primitives
    void fill_rect(int x, int y, int w, int h, SDL_Color color);
    void draw_rect(int x, int y, int w, int h, SDL_Color color, int thickness = 1);
    void fill_rounded_rect(int x, int y, int w, int h, int radius, SDL_Color color);
    void draw_rounded_rect(int x, int y, int w, int h, int radius, SDL_Color color, int thickness = 2);
    void fill_gradient_v(int x, int y, int w, int h, SDL_Color top, SDL_Color bottom);
    void fill_circle(int cx, int cy, int r, SDL_Color color);
    void draw_progress_bar(int x, int y, int w, int h, float progress, SDL_Color track, SDL_Color fill_a, SDL_Color fill_b);
    void draw_pill(int x, int y, const std::string& text, int font_size, SDL_Color bg, SDL_Color fg, int* out_w = nullptr);
    void draw_button_hint(int x, int y, const std::string& btn, const std::string& label,
                          const ThemePalette& theme, int* out_w = nullptr);
    void draw_category_glyph(int x, int y, int size, CategoryId cat, SDL_Color color);

    // Typography (FreeType2 glyph-cached)
    int measure_text(const std::string& text, FontStyle style, int size);
    std::string truncate_text(const std::string& text, FontStyle style, int size, int max_width);
    void draw_text(int x, int y, const std::string& text, FontStyle style, int size, SDL_Color color);
    void draw_text_right(int right_x, int y, const std::string& text, FontStyle style, int size, SDL_Color color);
    void draw_text_centered(int cx, int y, const std::string& text, FontStyle style, int size, SDL_Color color);
    int draw_text_wrapped(int x, int y, int max_w, int max_lines, int line_height,
                          const std::string& text, FontStyle style, int size, SDL_Color color);

    void set_clip(int x, int y, int w, int h);
    void clear_clip();

private:
    struct GlyphEntry {
        SDL_Texture* texture = nullptr;
        int width = 0;
        int height = 0;
        int bearing_x = 0;
        int bearing_y = 0;
        int advance = 0;
    };

    const GlyphEntry* get_glyph(FontStyle style, int size, uint32_t codepoint);
    void clear_glyph_cache();

    SDL_Window* window_ = nullptr;
    SDL_Surface* window_surface_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    bool using_software_surface_ = false;

    FT_Library ft_lib_ = nullptr;
    FT_Face faces_[3] = {nullptr, nullptr, nullptr};
    int current_face_sizes_[3] = {0, 0, 0};

    std::unordered_map<uint64_t, GlyphEntry> glyph_cache_;
};

} // namespace pkgi
