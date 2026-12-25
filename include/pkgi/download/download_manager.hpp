#pragma once

#include "pkgi/core/types.hpp"
#include "pkgi/net/http_client.hpp"
#include "pkgi/storage/local_database.hpp"
#include "pkgi/storage/settings_manager.hpp"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace pkgi {

class DownloadManager {
public:
    DownloadManager(LocalDatabase& db, SettingsManager& settings, HttpClient& http);
    ~DownloadManager();

    void start(bool allow_localhost_urls = false);
    void stop();

    // Enqueues an authorized catalog entry for download. Returns task_id or empty on error.
    std::string enqueue(const CatalogEntry& entry, std::string& out_error);

    bool pause(const std::string& task_id);
    bool resume(const std::string& task_id);
    bool cancel(const std::string& task_id);
    bool retry(const std::string& task_id);
    bool remove_history_entry(const std::string& task_id);
    void clear_completed_history();

    std::vector<DownloadTask> tasks() const;
    bool get_task(const std::string& task_id, DownloadTask& out_task) const;
    std::size_t active_count() const;
    std::size_t queued_count() const;

private:
    struct ActiveControl {
        std::atomic<bool> cancel_requested{false};
        std::atomic<bool> pause_requested{false};
        std::atomic<bool> stop_requested{false}; // Set when either cancel or pause stops the HTTP sink
    };

    void scheduler_loop();
    void run_task(const std::string& task_id, std::shared_ptr<ActiveControl> ctrl);
    void persist_locked();

    LocalDatabase& db_;
    SettingsManager& settings_;
    HttpClient& http_;

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::vector<DownloadTask> tasks_;
    std::unordered_map<std::string, std::shared_ptr<ActiveControl>> active_controls_;
    std::vector<std::thread> workers_;

    std::atomic<bool> running_{false};
    bool allow_localhost_ = false;
    uint64_t next_seq_ = 1;
};

} // namespace pkgi
