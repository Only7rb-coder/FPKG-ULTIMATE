#include "pkgi/download/download_manager.hpp"

#include "pkgi/core/crypto.hpp"
#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/logger.hpp"
#include "pkgi/core/ps4_notify.hpp"
#include "pkgi/core/url_validator.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <limits>

#if defined(_WIN32)
#include "pkgi/core/win32_compat.hpp"
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pkgi {

namespace {

constexpr uint64_t kMaxUnboundedDownloadBytes = 8ULL * 1024ULL * 1024ULL * 1024ULL; // 8 GiB
constexpr uint64_t kResumeSafetySlackBytes = 4ULL * 1024ULL * 1024ULL;              // 4 MiB

uint64_t saturating_mul_mb(uint64_t mb) {
    constexpr uint64_t kMB = 1024ULL * 1024ULL;
    if (mb > std::numeric_limits<uint64_t>::max() / kMB) return std::numeric_limits<uint64_t>::max();
    return mb * kMB;
}

uint64_t saturating_add(uint64_t a, uint64_t b) {
    if (a > std::numeric_limits<uint64_t>::max() - b) return std::numeric_limits<uint64_t>::max();
    return a + b;
}

bool write_all(int fd, const uint8_t* data, std::size_t len) {
    std::size_t off = 0;
    while (off < len) {
        ssize_t w = ::write(fd, data + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (w == 0) return false;
        off += static_cast<std::size_t>(w);
    }
    return true;
}

std::string trim_trailing_slashes(std::string p) {
    while (p.size() > 1 && (p.back() == '/' || p.back() == '\\')) p.pop_back();
    return p;
}

bool safe_leaf_name(const std::string& name) {
    return !name.empty() && name != "." && name != ".." &&
           name.find('/') == std::string::npos &&
           name.find('\\') == std::string::npos &&
           name.find('\0') == std::string::npos;
}

bool valid_persisted_task(const DownloadTask& t, const AppSettings& cfg, bool allow_localhost) {
    UrlValidationOptions uopts;
    uopts.allow_localhost = allow_localhost;
    if (!UrlValidator::validate(t.source_url, nullptr, nullptr, uopts)) return false;
    const std::string dir = trim_trailing_slashes(cfg.download_dir);
    if (dir.empty() || t.dest_path.empty()) return false;
    if (fs::parent_dir(t.dest_path) != dir) return false;
    const std::size_t slash = t.dest_path.find_last_of("/\\");
    const std::string leaf = (slash == std::string::npos) ? t.dest_path : t.dest_path.substr(slash + 1);
    if (!safe_leaf_name(leaf)) return false;
    if (t.temp_path != t.dest_path + ".part") return false;
    return true;
}

} // namespace

DownloadManager::DownloadManager(LocalDatabase& db, SettingsManager& settings, HttpClient& http)
    : db_(db), settings_(settings), http_(http) {}

DownloadManager::~DownloadManager() {
    stop();
}

void DownloadManager::start(bool allow_localhost_urls) {
    if (running_.exchange(true)) return;
    allow_localhost_ = allow_localhost_urls;

    {
        std::lock_guard<std::mutex> lock(mu_);
        db_.load_downloads(tasks_);
        bool recovered = false;
        // Reject persisted tasks whose paths escaped the configured download
        // directory or whose URLs are no longer valid (tampered/corrupt state).
        {
            const AppSettings cfg = settings_.get();
            std::vector<DownloadTask> valid;
            valid.reserve(tasks_.size());
            for (auto& t : tasks_) {
                if (valid_persisted_task(t, cfg, allow_localhost_)) {
                    valid.push_back(std::move(t));
                } else {
                    recovered = true;
                }
            }
            if (valid.size() != tasks_.size()) {
                tasks_.swap(valid);
            }
        }
        for (auto& t : tasks_) {
            // Any task left in Downloading/Verifying from a prior reboot/crash transitions to Paused
            // so the user can cleanly resume from the persisted .part byte offset.
            if (t.state == DownloadState::Downloading || t.state == DownloadState::Verifying) {
                t.state = DownloadState::Paused;
                t.speed_bps = 0.0;
                t.eta_seconds = -1.0;
                t.error_message = "Paused after previous session exit (press [] to resume)";
                recovered = true;
            }
            if (t.state == DownloadState::Paused && !t.temp_path.empty()) {
                uint64_t disk_bytes = fs::is_regular_file(t.temp_path) ? fs::file_size(t.temp_path) : 0;
                if (disk_bytes != t.downloaded_bytes) {
                    t.downloaded_bytes = disk_bytes;
                    recovered = true;
                }
            }
        }
        if (recovered) {
            persist_locked();
        }
        next_seq_ = tasks_.size() + 1;
    }

    int worker_count = std::max(1, std::min(4, settings_.get().max_concurrent_downloads));
    workers_.reserve(static_cast<std::size_t>(worker_count));
    for (int i = 0; i < worker_count; ++i) {
        workers_.emplace_back(&DownloadManager::scheduler_loop, this);
    }
    Logger::instance().info("Download", "DownloadManager started with " + std::to_string(worker_count) + " worker(s)");
}

void DownloadManager::stop() {
    if (!running_.exchange(false)) return;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (auto& kv : active_controls_) {
            // Shutdown behaves like pause: preserve .part data for resume, never
            // discard it as an explicit user cancellation.
            kv.second->pause_requested.store(true);
            kv.second->stop_requested.store(true);
        }
    }
    cv_.notify_all();
    for (auto& w : workers_) {
        if (w.joinable()) w.join();
    }
    workers_.clear();
    {
        std::lock_guard<std::mutex> lock(mu_);
        active_controls_.clear();
        persist_locked();
    }
}

void DownloadManager::persist_locked() {
    db_.save_downloads(tasks_);
}

std::string DownloadManager::enqueue(const CatalogEntry& entry, std::string& out_error) {
    out_error.clear();
    UrlValidationOptions uopts;
    uopts.allow_localhost = allow_localhost_;
    if (!UrlValidator::validate(entry.source_url, nullptr, &out_error, uopts)) {
        return {};
    }

    AppSettings cfg = settings_.get();
    if (!fs::mkdir_p(cfg.download_dir)) {
        out_error = "Unable to create download directory: " + cfg.download_dir;
        return {};
    }

    // Storage space pre-check before queuing (saturating arithmetic prevents reserve bypass).
    StorageInfo st = fs::query_storage_info(cfg.download_dir, "", cfg.download_dir);
    const uint64_t reserve_bytes = saturating_mul_mb(cfg.min_free_space_mb);
    const uint64_t need_bytes = saturating_add(entry.file_size, reserve_bytes);
    // If storage geometry was unavailable (some PS4 firmware/USB mounts), do
    // not reject every download as full; write errors are reported by the worker.
    if (st.valid && st.available_bytes > 0 && entry.file_size > 0) {
        if (st.available_bytes < need_bytes) {
            out_error = "Insufficient storage space: need " +
                        format_bytes(need_bytes) +
                        ", available " + format_bytes(st.available_bytes);
            Logger::instance().warn("Download", out_error);
            return {};
        }
    }

    std::string fallback_name = (!entry.content_id.empty() ? entry.content_id : entry.name) + ".pkg";
    std::string safe_name = UrlValidator::extract_filename_from_url(entry.source_url, fallback_name);
    std::string dest = fs::join_path(cfg.download_dir, safe_name);

    std::lock_guard<std::mutex> lock(mu_);

    // Prevent duplicate active queue entry for same URL
    for (const auto& t : tasks_) {
        if (t.source_url == entry.source_url &&
            (t.state == DownloadState::Queued ||
             t.state == DownloadState::Downloading ||
             t.state == DownloadState::Paused ||
             t.state == DownloadState::Verifying)) {
            out_error = "Item is already in the download queue";
            return t.task_id;
        }
    }

    // Different URLs can sanitize down to the same destination filename
    // (e.g. "/a.pkg" and "/%61.pkg" -> "a.pkg"). Two workers writing the
    // same dest/.part corrupt each other; disambiguate by content identity.
    {
        bool dest_collides = false;
        for (const auto& t : tasks_) {
            if (t.dest_path == dest &&
                (t.state == DownloadState::Queued ||
                 t.state == DownloadState::Downloading ||
                 t.state == DownloadState::Paused ||
                 t.state == DownloadState::Verifying)) {
                dest_collides = true;
                break;
            }
        }
        if (dest_collides) {
            std::string unique_part = (!entry.content_id.empty() ? entry.content_id
                                                                 : Sha256::hash_string(entry.source_url).substr(0, 8));
            dest = fs::join_path(cfg.download_dir, safe_name + "." + unique_part);
            // Extremely unlikely, but verify the disambiguated name is free too.
            for (const auto& t : tasks_) {
                if (t.dest_path == dest &&
                    (t.state == DownloadState::Queued ||
                     t.state == DownloadState::Downloading ||
                     t.state == DownloadState::Paused ||
                     t.state == DownloadState::Verifying)) {
                    out_error = "Another download already writes to this filename";
                    return {};
                }
            }
        }
    }

    DownloadTask task;
    task.task_id = "dl_" + std::to_string(std::time(nullptr)) + "_" + std::to_string(next_seq_++);
    task.entry_uid = entry.uid;
    task.name = entry.name;
    task.content_id = entry.content_id;
    task.source_url = entry.source_url;
    task.dest_path = dest;
    task.temp_path = dest + ".part";
    task.expected_sha256 = entry.integrity_hash;
    task.total_bytes = entry.file_size;
    task.state = DownloadState::Queued;
    task.created_at = std::time(nullptr);

    std::string id = task.task_id;
    tasks_.insert(tasks_.begin(), std::move(task));
    persist_locked();
    cv_.notify_one();

    Logger::instance().info("Download", "Queued '" + entry.name + "' -> " + dest);
    return id;
}

bool DownloadManager::pause(const std::string& task_id) {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& t : tasks_) {
        if (t.task_id != task_id) continue;
        if (t.state == DownloadState::Queued) {
            t.state = DownloadState::Paused;
            t.speed_bps = 0.0;
            t.eta_seconds = -1.0;
            persist_locked();
            return true;
        }
        if (t.state == DownloadState::Downloading || t.state == DownloadState::Verifying) {
            auto it = active_controls_.find(task_id);
            if (it != active_controls_.end()) {
                it->second->pause_requested.store(true);
                it->second->stop_requested.store(true);
            }
            return true;
        }
    }
    return false;
}

bool DownloadManager::resume(const std::string& task_id) {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& t : tasks_) {
        if (t.task_id != task_id) continue;
        if (t.state == DownloadState::Paused || t.state == DownloadState::Failed) {
            t.state = DownloadState::Queued;
            t.error_message.clear();
            persist_locked();
            cv_.notify_one();
            return true;
        }
    }
    return false;
}

bool DownloadManager::cancel(const std::string& task_id) {
    std::string temp_to_remove;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (auto& t : tasks_) {
            if (t.task_id != task_id) continue;
            if (t.state == DownloadState::Downloading || t.state == DownloadState::Verifying) {
                auto it = active_controls_.find(task_id);
                if (it != active_controls_.end()) {
                    it->second->pause_requested.store(false);
                    it->second->cancel_requested.store(true);
                    it->second->stop_requested.store(true);
                }
                return true;
            }
            if (t.state == DownloadState::Queued || t.state == DownloadState::Paused) {
                t.state = DownloadState::Cancelled;
                t.speed_bps = 0.0;
                t.eta_seconds = -1.0;
                temp_to_remove = t.temp_path;
                persist_locked();
                break;
            }
        }
    }
    if (!temp_to_remove.empty()) {
        fs::remove_file(temp_to_remove);
        return true;
    }
    return false;
}

bool DownloadManager::retry(const std::string& task_id) {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& t : tasks_) {
        if (t.task_id != task_id) continue;
        if (t.state == DownloadState::Failed || t.state == DownloadState::Cancelled) {
            t.state = DownloadState::Queued;
            t.error_message.clear();
            t.retry_count = 0;
            t.speed_bps = 0.0;
            t.eta_seconds = -1.0;
            persist_locked();
            cv_.notify_one();
            return true;
        }
    }
    return false;
}

bool DownloadManager::remove_history_entry(const std::string& task_id) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = std::find_if(tasks_.begin(), tasks_.end(),
                           [&](const DownloadTask& t) { return t.task_id == task_id; });
    if (it == tasks_.end()) return false;
    if (it->state == DownloadState::Downloading || it->state == DownloadState::Verifying) {
        return false;
    }
    if (!it->temp_path.empty()) fs::remove_file(it->temp_path);
    tasks_.erase(it);
    persist_locked();
    return true;
}

void DownloadManager::clear_completed_history() {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& t : tasks_) {
        if (t.state == DownloadState::Completed ||
            t.state == DownloadState::Cancelled ||
            t.state == DownloadState::Failed) {
            if (!t.temp_path.empty()) fs::remove_file(t.temp_path);
        }
    }
    tasks_.erase(std::remove_if(tasks_.begin(), tasks_.end(), [](const DownloadTask& t) {
        return t.state == DownloadState::Completed ||
               t.state == DownloadState::Cancelled ||
               t.state == DownloadState::Failed;
    }), tasks_.end());
    persist_locked();
}

std::vector<DownloadTask> DownloadManager::tasks() const {
    std::lock_guard<std::mutex> lock(mu_);
    return tasks_;
}

bool DownloadManager::get_task(const std::string& task_id, DownloadTask& out_task) const {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& t : tasks_) {
        if (t.task_id == task_id) {
            out_task = t;
            return true;
        }
    }
    return false;
}

std::size_t DownloadManager::active_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::size_t n = 0;
    for (const auto& t : tasks_) {
        if (t.state == DownloadState::Downloading || t.state == DownloadState::Verifying) ++n;
    }
    return n;
}

std::size_t DownloadManager::queued_count() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::size_t n = 0;
    for (const auto& t : tasks_) {
        if (t.state == DownloadState::Queued) ++n;
    }
    return n;
}

void DownloadManager::scheduler_loop() {
    while (running_.load()) {
        std::string next_id;
        std::shared_ptr<ActiveControl> ctrl;
        {
            std::unique_lock<std::mutex> lock(mu_);
            cv_.wait(lock, [&]() {
                if (!running_.load()) return true;
                for (const auto& t : tasks_) {
                    if (t.state == DownloadState::Queued) return true;
                }
                return false;
            });
            if (!running_.load()) break;

            // Pick oldest queued item (FIFO; newest tasks are inserted at begin()).
            for (auto it = tasks_.rbegin(); it != tasks_.rend(); ++it) {
                if (it->state == DownloadState::Queued) {
                    it->state = DownloadState::Downloading;
                    it->error_message.clear();
                    next_id = it->task_id;
                    ctrl = std::make_shared<ActiveControl>();
                    active_controls_[next_id] = ctrl;
                    persist_locked();
                    break;
                }
            }
        }
        if (!next_id.empty()) {
            run_task(next_id, ctrl);
            std::lock_guard<std::mutex> lock(mu_);
            // Erase only if the map still holds OUR control for this task.
            // run_task() may leave the task Paused/Failed; the user can then
            // resume/retry it and a new worker installs a *new* control under
            // the same id. Unconditional erase would delete that new control
            // and make pause/cancel/stop silently no-op (hang bug).
            auto it = active_controls_.find(next_id);
            if (it != active_controls_.end() && it->second == ctrl) {
                active_controls_.erase(it);
            }
            persist_locked();
        }
    }
}

void DownloadManager::run_task(const std::string& task_id, std::shared_ptr<ActiveControl> ctrl) {
    DownloadTask snapshot;
    if (!get_task(task_id, snapshot)) return;

    AppSettings cfg = settings_.get();
    fs::mkdir_p(fs::parent_dir(snapshot.dest_path));

    int attempt = 0;
    int clean_restarts = 0;
    bool done = false;

    while (!done && running_.load()) {
        uint64_t existing_offset = fs::file_size(snapshot.temp_path);

        // If the known total size is already reached, discard the stale .part and start clean.
        if (snapshot.total_bytes > 0 && existing_offset >= snapshot.total_bytes) {
            fs::remove_file(snapshot.temp_path);
            existing_offset = 0;
        }

        int fd = -1;
#if defined(_WIN32)
        // Best effort: drop stale symlink/reparse .part entries before opening.
        if (!fs::is_regular_file(snapshot.temp_path) && fs::file_size(snapshot.temp_path) > 0 &&
            existing_offset == 0) {
            fs::remove_file(snapshot.temp_path);
        }
        fd = ::open(snapshot.temp_path.c_str(), O_WRONLY | O_CREAT | _O_BINARY, 0644);
#else
        fd = ::open(snapshot.temp_path.c_str(), O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK, 0644);
        if (fd >= 0) {
            struct stat st{};
            if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
                ::close(fd);
                ::unlink(snapshot.temp_path.c_str());
                fd = -1;
            } else {
                int fl = ::fcntl(fd, F_GETFL, 0);
                if (fl >= 0) ::fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
            }
        }
#endif
        if (fd < 0) {
            std::lock_guard<std::mutex> lock(mu_);
            for (auto& t : tasks_) {
                if (t.task_id == task_id) {
                    t.state = DownloadState::Failed;
                    t.error_message = "Failed to open temporary file for writing";
                }
            }
            return;
        }
        if (existing_offset > 0) {
#if defined(_WIN32)
            const auto seek_result = ::_lseeki64(fd, static_cast<int64_t>(existing_offset), SEEK_SET);
#else
            const auto seek_result = ::lseek(fd, static_cast<off_t>(existing_offset), SEEK_SET);
#endif
            if (seek_result < 0) {
                ::close(fd);
                fs::remove_file(snapshot.temp_path);
                std::lock_guard<std::mutex> lock(mu_);
                for (auto& t : tasks_) {
                    if (t.task_id == task_id) {
                        t.state = DownloadState::Failed;
                        t.error_message = "Failed to seek temporary file";
                    }
                }
                return;
            }
        } else {
            const int trunc_rc = static_cast<int>(::ftruncate(fd, 0));
            if (trunc_rc != 0) {
                ::close(fd);
                std::lock_guard<std::mutex> lock(mu_);
                for (auto& t : tasks_) {
                    if (t.task_id == task_id) {
                        t.state = DownloadState::Failed;
                        t.error_message = "Failed to truncate temporary file";
                    }
                }
                return;
            }
        }

        // Bound the HTTP response to the remaining declared size (+ small tolerance),
        // or to a hard ceiling when the catalog did not provide a file size.
        uint64_t max_resp = kMaxUnboundedDownloadBytes;
        if (snapshot.total_bytes > 0 && snapshot.total_bytes > existing_offset) {
            max_resp = saturating_add(snapshot.total_bytes - existing_offset, kResumeSafetySlackBytes);
        }

        HttpRequestConfig req;
        req.connect_timeout_sec = cfg.connect_timeout_sec;
        req.transfer_timeout_sec = cfg.transfer_timeout_sec;
        req.verify_tls = cfg.verify_tls;
        req.allow_localhost = allow_localhost_;
        req.proxy_url = cfg.proxy_url;
        req.resume_from_byte = existing_offset;
        req.max_response_bytes = max_resp;

        auto start_tp = std::chrono::steady_clock::now();
        auto last_ui_tp = start_tp;
        uint64_t bytes_at_last_sample = 0;
        double smoothed_speed = 0.0;
        bool write_error = false;
        uint64_t base_offset = existing_offset;

        HttpResponse resp = http_.get_stream(
            snapshot.source_url,
            req,
            [&](const uint8_t* data, std::size_t len) -> bool {
                if (ctrl->stop_requested.load()) return false;
                if (!write_all(fd, data, len)) {
                    write_error = true;
                    return false;
                }
                return true;
            },
            [&](uint64_t dl_req, uint64_t total_req) {
                auto now = std::chrono::steady_clock::now();
                double dt = std::chrono::duration<double>(now - last_ui_tp).count();
                if (dt < 0.15 && dl_req < total_req) return;

                // Clamp against counter resets across retries / redirect hops.
                uint64_t delta = (dl_req >= bytes_at_last_sample) ? (dl_req - bytes_at_last_sample) : 0;
                double inst_speed = (dt > 0.01) ? static_cast<double>(delta) / dt : 0.0;
                smoothed_speed = (smoothed_speed <= 0.1) ? inst_speed : (0.7 * smoothed_speed + 0.3 * inst_speed);
                bytes_at_last_sample = dl_req;
                last_ui_tp = now;

                uint64_t cur_total_dl = saturating_add(base_offset, dl_req);
                uint64_t expected_total = (total_req > 0) ? saturating_add(base_offset, total_req) : snapshot.total_bytes;
                double eta = (smoothed_speed > 1.0 && expected_total > cur_total_dl)
                                 ? static_cast<double>(expected_total - cur_total_dl) / smoothed_speed
                                 : -1.0;

                std::lock_guard<std::mutex> lock(mu_);
                for (auto& t : tasks_) {
                    if (t.task_id == task_id) {
                        t.downloaded_bytes = cur_total_dl;
                        if (expected_total > 0) t.total_bytes = expected_total;
                        t.speed_bps = smoothed_speed;
                        t.eta_seconds = eta;
                    }
                }
            },
            &ctrl->stop_requested);

        if (::fsync(fd) != 0) write_error = true;
        if (::close(fd) != 0) write_error = true;

        // Validate Range response consistency: a 206 must begin at the requested offset.
        // RFC 9110 requires Content-Range in every 206; if absent no mismatch is
        // detected, allowing an attacker to promote arbitrary bytes when total
        // size is unknown (snapshot.total_bytes == 0).
        bool range_mismatch = (resp.status_code == 206 &&
                      (!resp.has_content_range || resp.content_range_start != existing_offset));
        if (resp.ok && existing_offset > 0 &&
            (resp.status_code == 200 || range_mismatch) && clean_restarts < 2 &&
            !ctrl->stop_requested.load()) {
            Logger::instance().warn("Download", "Server ignored or mismatched Range header for " + task_id +
                                                     "; restarting clean download from byte 0");
            fs::remove_file(snapshot.temp_path);
            ++clean_restarts;
            continue;
        }

        uint64_t final_part_size = fs::file_size(snapshot.temp_path);

        if (ctrl->pause_requested.load()) {
            std::lock_guard<std::mutex> lock(mu_);
            for (auto& t : tasks_) {
                if (t.task_id == task_id) {
                    t.state = DownloadState::Paused;
                    t.downloaded_bytes = final_part_size;
                    t.supports_resume = resp.accepts_ranges;
                    t.speed_bps = 0.0;
                    t.eta_seconds = -1.0;
                }
            }
            Logger::instance().info("Download", "Paused " + task_id + " at " + format_bytes(final_part_size));
            return;
        }

        if (ctrl->cancel_requested.load()) {
            fs::remove_file(snapshot.temp_path);
            std::lock_guard<std::mutex> lock(mu_);
            for (auto& t : tasks_) {
                if (t.task_id == task_id) {
                    t.state = DownloadState::Cancelled;
                    t.speed_bps = 0.0;
                    t.eta_seconds = -1.0;
                    t.error_message = "Cancelled by user";
                }
            }
            Logger::instance().info("Download", "Cancelled " + task_id);
            return;
        }

        if (!resp.ok || write_error || range_mismatch) {
            if (!write_error && range_mismatch && clean_restarts < 2) {
                fs::remove_file(snapshot.temp_path);
                ++clean_restarts;
                continue;
            }
            const int max_retries = cfg.max_retries;
            if (++attempt <= max_retries && !write_error && running_.load()) {
                Logger::instance().warn("Download", "Transient error for " + task_id + " (" + resp.error +
                                                        "), retry " + std::to_string(attempt) + "/" +
                                                        std::to_string(max_retries));
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    for (auto& t : tasks_) {
                        if (t.task_id == task_id) {
                            t.retry_count = attempt;
                            t.downloaded_bytes = final_part_size;
                            t.error_message = "Retrying (" + std::to_string(attempt) + "): " + resp.error;
                        }
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(400 * attempt));
                continue;
            }

            std::lock_guard<std::mutex> lock(mu_);
            for (auto& t : tasks_) {
                if (t.task_id == task_id) {
                    t.state = DownloadState::Failed;
                    t.downloaded_bytes = final_part_size;
                    t.speed_bps = 0.0;
                    t.eta_seconds = -1.0;
                    t.error_message = write_error ? "Disk write failure (check free space)" :
                                      (resp.error.empty() ? "Invalid HTTP Range response" : resp.error);
                }
            }
            Logger::instance().error("Download", "Failed " + task_id + ": " + resp.error);
            return;
        }

        // Reject a truncated/incomplete file before hashing or promoting it.
        if (snapshot.total_bytes > 0 && final_part_size != snapshot.total_bytes) {
            std::lock_guard<std::mutex> lock(mu_);
            for (auto& t : tasks_) {
                if (t.task_id == task_id) {
                    t.state = DownloadState::Failed;
                    t.downloaded_bytes = final_part_size;
                    t.speed_bps = 0.0;
                    t.eta_seconds = -1.0;
                    t.error_message = "Downloaded size mismatch (expected " +
                                      format_bytes(snapshot.total_bytes) + ", got " +
                                      format_bytes(final_part_size) + ")";
                }
            }
            return;
        }

        {
            std::lock_guard<std::mutex> lock(mu_);
            for (auto& t : tasks_) {
                if (t.task_id == task_id) {
                    t.state = DownloadState::Verifying;
                    t.downloaded_bytes = final_part_size;
                    if (t.total_bytes == 0) t.total_bytes = final_part_size;
                    t.supports_resume = resp.accepts_ranges;
                    t.speed_bps = 0.0;
                    t.eta_seconds = 0.0;
                }
            }
        }

        // Cooperative cancellation during SHA-256 computation (large packages can take seconds).
        std::string computed_hash;
        std::string hash_err;
        if (cfg.verify_integrity_hash) {
            FILE* fp = std::fopen(snapshot.temp_path.c_str(), "rb");
            if (!fp) {
                hash_err = "Failed to open file for hashing";
            } else {
                Sha256 hasher;
                uint8_t hbuf[131072];
                bool hash_cancelled = false;
                for (;;) {
                    if (ctrl->stop_requested.load()) {
                        hash_cancelled = true;
                        break;
                    }
                    std::size_t n = std::fread(hbuf, 1, sizeof(hbuf), fp);
                    if (n > 0) hasher.update(hbuf, n);
                    if (n < sizeof(hbuf)) {
                        if (std::ferror(fp)) hash_err = "I/O error while hashing";
                        break;
                    }
                }
                std::fclose(fp);
                if (!hash_cancelled && hash_err.empty()) {
                    computed_hash = hasher.finalize_hex();
                }
                if (hash_cancelled) {
                    // The user cancelled or paused during verification: keep .part intact.
                    if (ctrl->cancel_requested.load()) {
                        fs::remove_file(snapshot.temp_path);
                        std::lock_guard<std::mutex> lock(mu_);
                        for (auto& t : tasks_) {
                            if (t.task_id == task_id) {
                                t.state = DownloadState::Cancelled;
                                t.speed_bps = 0.0;
                                t.eta_seconds = -1.0;
                                t.error_message = "Cancelled by user";
                            }
                        }
                    } else {
                        std::lock_guard<std::mutex> lock(mu_);
                        for (auto& t : tasks_) {
                            if (t.task_id == task_id) {
                                t.state = DownloadState::Paused;
                                t.downloaded_bytes = final_part_size;
                                t.speed_bps = 0.0;
                                t.eta_seconds = -1.0;
                            }
                        }
                    }
                    return;
                }
            }
            if (!hash_err.empty()) {
                std::lock_guard<std::mutex> lock(mu_);
                for (auto& t : tasks_) {
                    if (t.task_id == task_id) {
                        t.state = DownloadState::Failed;
                        t.error_message = "Integrity hash computation failed: " + hash_err;
                    }
                }
                return;
            }
            if (!snapshot.expected_sha256.empty() &&
                !Sha256::constant_time_equals(computed_hash, snapshot.expected_sha256)) {
                fs::remove_file(snapshot.temp_path);
                std::lock_guard<std::mutex> lock(mu_);
                for (auto& t : tasks_) {
                    if (t.task_id == task_id) {
                        t.state = DownloadState::Failed;
                        t.computed_sha256 = computed_hash;
                        t.error_message = "SHA-256 integrity mismatch (corrupt file discarded)";
                    }
                }
                Logger::instance().error("Download", "SHA-256 mismatch for " + task_id +
                                                         ": expected " + snapshot.expected_sha256 +
                                                         ", got " + computed_hash);
                send_ps4_notification("PKGi+ Ultimate: SHA-256 mismatch for " + snapshot.name);
                return;
            }
        }

        // Final cancellation check before promoting the file.
        if (ctrl->stop_requested.load()) {
            if (ctrl->cancel_requested.load()) fs::remove_file(snapshot.temp_path);
            std::lock_guard<std::mutex> lock(mu_);
            for (auto& t : tasks_) {
                if (t.task_id == task_id) {
                    t.state = ctrl->cancel_requested.load() ? DownloadState::Cancelled : DownloadState::Paused;
                    t.error_message = ctrl->cancel_requested.load() ? "Cancelled by user" : "";
                }
            }
            return;
        }

        // Atomic promotion from .part to final destination
        if (::rename(snapshot.temp_path.c_str(), snapshot.dest_path.c_str()) != 0) {
            std::lock_guard<std::mutex> lock(mu_);
            for (auto& t : tasks_) {
                if (t.task_id == task_id) {
                    t.state = DownloadState::Failed;
                    t.error_message = "Failed to move completed file into destination";
                }
            }
            return;
        }

        // Re-check cancellation flags after rename to avoid exposing a
        // cancelled/paused download in the small TOCTOU window between the
        // final check and the rename above.
        if (ctrl->cancel_requested.load()) {
            fs::remove_file(snapshot.dest_path);
            std::lock_guard<std::mutex> lock(mu_);
            for (auto& t : tasks_) {
                if (t.task_id == task_id) {
                    t.state = DownloadState::Cancelled;
                    t.speed_bps = 0.0;
                    t.eta_seconds = -1.0;
                    t.error_message = "Cancelled by user";
                }
            }
            return;
        }
        if (ctrl->stop_requested.load()) {
            // Pause after promotion: move the verified file back to .part so resume
            // keeps its progress; if that fails, treat the already-promoted file as done.
            if (::rename(snapshot.dest_path.c_str(), snapshot.temp_path.c_str()) == 0) {
                std::lock_guard<std::mutex> lock(mu_);
                for (auto& t : tasks_) {
                    if (t.task_id == task_id) {
                        t.state = DownloadState::Paused;
                        t.downloaded_bytes = final_part_size;
                        t.speed_bps = 0.0;
                        t.eta_seconds = -1.0;
                        t.error_message.clear();
                    }
                }
                return;
            }
        }

        {
            std::lock_guard<std::mutex> lock(mu_);
            for (auto& t : tasks_) {
                if (t.task_id == task_id) {
                    t.state = DownloadState::Completed;
                    t.downloaded_bytes = final_part_size;
                    t.total_bytes = final_part_size;
                    t.computed_sha256 = computed_hash;
                    t.completed_at = std::time(nullptr);
                    t.speed_bps = 0.0;
                    t.eta_seconds = 0.0;
                    t.error_message.clear();
                }
            }
        }
        Logger::instance().info("Download", "Completed '" + snapshot.name + "' (" +
                                                 format_bytes(final_part_size) + ")");
        send_ps4_notification("PKGi+ Ultimate: Downloaded " + snapshot.name + " (" +
                              format_bytes(final_part_size) + ")");
        done = true;
    }
}

} // namespace pkgi
