#include "pkgi/storage/image_cache.hpp"

#include "pkgi/core/crypto.hpp"
#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/logger.hpp"
#include "pkgi/core/url_validator.hpp"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb_image.h"

#include <algorithm>
#include <climits>
#include <cstring>

namespace pkgi {

ImageCache::ImageCache(const std::string& disk_cache_dir, SettingsManager& settings, HttpClient& http)
    : disk_dir_(disk_cache_dir), settings_(settings), http_(http) {}

ImageCache::~ImageCache() {
    // stop() releases SDL textures while SDL is still initialized; the
    // destructor must never call SDL after UiRenderer has called SDL_Quit().
    stop();
}

void ImageCache::start() {
    if (running_.exchange(true)) return;
    cancel_requested_.store(false);
    fs::mkdir_p(disk_dir_);
    disk_bytes_.store(fs::directory_size_bytes(disk_dir_));
    worker_ = std::thread(&ImageCache::worker_loop, this);
}

void ImageCache::stop() {
    if (!running_.exchange(false)) return;
    cancel_requested_.store(true);
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    clear_memory_cache();
}

std::string ImageCache::disk_path_for_url(const std::string& url) const {
    return fs::join_path(disk_dir_, Sha256::hash_string(url).substr(0, 32) + ".img");
}

SDL_Texture* ImageCache::request_texture(SDL_Renderer* /*renderer*/, const std::string& url) {
    if (url.empty()) return nullptr;

    std::lock_guard<std::mutex> lock(mu_);
    auto it = lru_map_.find(url);
    if (it != lru_map_.end()) {
        // Move to front (most recently used)
        lru_list_.splice(lru_list_.begin(), lru_list_, it->second);
        return it->second->texture;
    }

    if (in_flight_or_failed_.count(url) == 0 && pending_urls_.size() < 40 &&
        in_flight_or_failed_.size() < 4096) {
        in_flight_or_failed_.insert(url);
        pending_urls_.push_back(url);
        cv_.notify_one();
    }
    return nullptr;
}

void ImageCache::pump_uploads(SDL_Renderer* renderer, std::size_t max_per_frame) {
    if (!renderer) return;
    std::size_t max_textures = static_cast<std::size_t>(std::max(12, settings_.get().max_memory_textures));

    std::lock_guard<std::mutex> lock(mu_);
    for (std::size_t i = 0; i < max_per_frame; ++i) {
        if (ready_uploads_.empty()) break;
        DecodedImage img = std::move(ready_uploads_.front());
        ready_uploads_.pop_front();

        if (img.width <= 0 || img.height <= 0 || img.rgba.empty()) continue;

        SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormatFrom(
            img.rgba.data(), img.width, img.height, 32, img.width * 4, SDL_PIXELFORMAT_RGBA32);
        if (!surf) continue;

        SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer, surf);
        SDL_FreeSurface(surf);
        if (!tex) continue;

        auto existing = lru_map_.find(img.url);
        if (existing != lru_map_.end()) {
            if (existing->second->texture) SDL_DestroyTexture(existing->second->texture);
            lru_list_.erase(existing->second);
            lru_map_.erase(existing);
        }

        lru_list_.push_front(LruEntry{img.url, tex, img.width, img.height});
        lru_map_[img.url] = lru_list_.begin();

        // Evict least-recently-used textures to enforce strict memory ceiling
        while (lru_list_.size() > max_textures) {
            auto& back = lru_list_.back();
            if (back.texture) SDL_DestroyTexture(back.texture);
            std::string evicted_url = back.url;
            lru_map_.erase(evicted_url);
            lru_list_.pop_back();
            in_flight_or_failed_.erase(evicted_url);
        }
    }
}

void ImageCache::clear_memory_cache() {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& e : lru_list_) {
        if (e.texture) SDL_DestroyTexture(e.texture);
    }
    lru_list_.clear();
    lru_map_.clear();
    ready_uploads_.clear();
    in_flight_or_failed_.clear();
    pending_urls_.clear();
}

std::size_t ImageCache::clear_disk_cache() {
    clear_memory_cache();
    std::lock_guard<std::mutex> dlock(disk_mu_);
    std::size_t removed = fs::clear_directory_files(disk_dir_);
    disk_bytes_.store(0);
    return removed;
}

std::size_t ImageCache::memory_texture_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    return lru_list_.size();
}

uint64_t ImageCache::disk_cache_bytes() const {
    return disk_bytes_.load();
}

bool ImageCache::decode_and_downscale(const std::string& raw_bytes, DecodedImage& out, int max_dim) {
    if (raw_bytes.empty() || raw_bytes.size() > static_cast<std::size_t>(INT_MAX)) return false;
    int w = 0, h = 0, comp = 0;
    // Inspect dimensions before decoding so a small decompression-bomb image
    // cannot trigger a huge stb_image allocation.
    if (!stbi_info_from_memory(reinterpret_cast<const unsigned char*>(raw_bytes.data()),
                               static_cast<int>(raw_bytes.size()), &w, &h, &comp)) {
        return false;
    }
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return false;
    unsigned char* pixels = stbi_load_from_memory(
        reinterpret_cast<const unsigned char*>(raw_bytes.data()),
        static_cast<int>(raw_bytes.size()), &w, &h, &comp, 4);
    if (!pixels || w <= 0 || h <= 0 || w > 4096 || h > 4096) {
        if (pixels) stbi_image_free(pixels);
        return false;
    }

    int target_w = w;
    int target_h = h;
    if (w > max_dim || h > max_dim) {
        if (w >= h) {
            target_w = max_dim;
            target_h = std::max(1, (h * max_dim) / w);
        } else {
            target_h = max_dim;
            target_w = std::max(1, (w * max_dim) / h);
        }
    }

    out.width = target_w;
    out.height = target_h;
    out.rgba.resize(static_cast<std::size_t>(target_w) * static_cast<std::size_t>(target_h) * 4);

    if (target_w == w && target_h == h) {
        std::memcpy(out.rgba.data(), pixels, out.rgba.size());
    } else {
        // Fast bilinear downscale for crisp thumbnails & low memory footprint
        for (int y = 0; y < target_h; ++y) {
            float sy = (static_cast<float>(y) + 0.5f) * static_cast<float>(h) / static_cast<float>(target_h) - 0.5f;
            int y0 = std::max(0, std::min(h - 1, static_cast<int>(sy)));
            int y1 = std::min(h - 1, y0 + 1);
            float fy = std::max(0.0f, sy - static_cast<float>(y0));
            for (int x = 0; x < target_w; ++x) {
                float sx = (static_cast<float>(x) + 0.5f) * static_cast<float>(w) / static_cast<float>(target_w) - 0.5f;
                int x0 = std::max(0, std::min(w - 1, static_cast<int>(sx)));
                int x1 = std::min(w - 1, x0 + 1);
                float fx = std::max(0.0f, sx - static_cast<float>(x0));

                const uint8_t* p00 = pixels + (y0 * w + x0) * 4;
                const uint8_t* p10 = pixels + (y0 * w + x1) * 4;
                const uint8_t* p01 = pixels + (y1 * w + x0) * 4;
                const uint8_t* p11 = pixels + (y1 * w + x1) * 4;
                uint8_t* dst = out.rgba.data() + (y * target_w + x) * 4;
                for (int c = 0; c < 4; ++c) {
                    float top = p00[c] * (1.0f - fx) + p10[c] * fx;
                    float bot = p01[c] * (1.0f - fx) + p11[c] * fx;
                    float val = top * (1.0f - fy) + bot * fy;
                    dst[c] = static_cast<uint8_t>(std::max(0.0f, std::min(255.0f, val + 0.5f)));
                }
            }
        }
    }

    stbi_image_free(pixels);
    return true;
}

void ImageCache::worker_loop() {
    while (running_.load()) {
        std::string url;
        {
            std::unique_lock<std::mutex> lock(mu_);
            cv_.wait(lock, [&]() { return !running_.load() || !pending_urls_.empty(); });
            if (!running_.load()) break;
            url = std::move(pending_urls_.front());
            pending_urls_.pop_front();
        }

        std::string disk_path = disk_path_for_url(url);
        std::string raw;
        bool loaded = fs::read_file_bytes(disk_path, raw, 4ULL * 1024ULL * 1024ULL);

        if (!loaded) {
            if (!UrlValidator::validate(url)) continue;
            AppSettings cfg = settings_.get();
            HttpRequestConfig req;
            req.connect_timeout_sec = std::min(10, cfg.connect_timeout_sec);
            req.transfer_timeout_sec = std::min(15, cfg.transfer_timeout_sec);
            req.verify_tls = cfg.verify_tls;
            req.proxy_url = cfg.proxy_url;
            req.max_response_bytes = 4ULL * 1024ULL * 1024ULL;

            HttpResponse resp = http_.get_memory(url, req, &cancel_requested_);
            if (!resp.ok || resp.body.empty()) {
                continue;
            }
            raw = std::move(resp.body);

            // Persist to disk cache if under disk cap (tracked incrementally, no full dir walk).
            // Serialize with clear_disk_cache() and adjust for any overwritten file so the
            // accounting stays exact under concurrent clears/retries.
            const uint64_t cap_bytes = cfg.max_image_cache_mb * 1024ULL * 1024ULL;
            std::lock_guard<std::mutex> dlock(disk_mu_);
            const uint64_t old_bytes = fs::is_regular_file(disk_path) ? fs::file_size(disk_path) : 0;
            const uint64_t cur_bytes = disk_bytes_.load();
            const uint64_t base_bytes = cur_bytes >= old_bytes ? cur_bytes - old_bytes : 0;
            if (base_bytes <= cap_bytes && raw.size() <= cap_bytes - base_bytes) {
                std::string err;
                if (fs::atomic_write_string(disk_path, raw, err)) {
                    disk_bytes_.store(base_bytes + raw.size());
                }
            }
        }

        DecodedImage decoded;
        decoded.url = url;
        if (decode_and_downscale(raw, decoded, 220)) {
            std::lock_guard<std::mutex> lock(mu_);
            if (ready_uploads_.size() < 24) {
                ready_uploads_.push_back(std::move(decoded));
            }
        }
    }
}

} // namespace pkgi
