#pragma once

#include "pkgi/net/http_client.hpp"
#include "pkgi/storage/settings_manager.hpp"

#include <SDL.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <list>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <thread>
#include <vector>

namespace pkgi {

class ImageCache {
public:
    ImageCache(const std::string& disk_cache_dir, SettingsManager& settings, HttpClient& http);
    ~ImageCache();

    void start();
    void stop();

    // Non-blocking lookup for the UI render thread.
    // Returns cached SDL_Texture* if ready; otherwise queues lazy background fetch and returns nullptr.
    SDL_Texture* request_texture(SDL_Renderer* renderer, const std::string& url);

    // Must be called from the UI render thread each frame to upload decoded RGBA thumbnails to SDL_Texture*.
    void pump_uploads(SDL_Renderer* renderer, std::size_t max_per_frame = 3);

    void clear_memory_cache();
    std::size_t clear_disk_cache();
    std::size_t memory_texture_count() const;
    uint64_t disk_cache_bytes() const;

private:
    struct DecodedImage {
        std::string url;
        int width = 0;
        int height = 0;
        std::vector<uint8_t> rgba;
    };

    struct LruEntry {
        std::string url;
        SDL_Texture* texture = nullptr;
        int width = 0;
        int height = 0;
    };

    void worker_loop();
    std::string disk_path_for_url(const std::string& url) const;
    bool decode_and_downscale(const std::string& raw_bytes, DecodedImage& out, int max_dim = 220);

    std::string disk_dir_;
    SettingsManager& settings_;
    HttpClient& http_;

    // LRU texture map and cross-thread request/upload queues. Guarded by mu_.
    std::list<LruEntry> lru_list_;
    std::unordered_map<std::string, std::list<LruEntry>::iterator> lru_map_;

    mutable std::mutex mu_;
    std::mutex disk_mu_;
    std::condition_variable cv_;
    std::deque<std::string> pending_urls_;
    std::unordered_set<std::string> in_flight_or_failed_;
    std::deque<DecodedImage> ready_uploads_;

    std::atomic<bool> running_{false};
    std::atomic<bool> cancel_requested_{false};
    std::atomic<uint64_t> disk_bytes_{0};
    std::thread worker_;
};

} // namespace pkgi
