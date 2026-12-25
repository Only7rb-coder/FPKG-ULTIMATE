#include "pkgi/core/logger.hpp"

#include "pkgi/core/fs_utils.hpp"
#include "pkgi/core/types.hpp"

#include <cstdio>
#include <ctime>

namespace pkgi {

Logger& Logger::instance() {
    static Logger inst;
    return inst;
}

void Logger::init(const std::string& log_file_path, bool verbose) {
    std::lock_guard<std::mutex> lock(mu_);
    verbose_ = verbose;
    if (file_handle_) {
        std::fclose(static_cast<FILE*>(file_handle_));
        file_handle_ = nullptr;
    }
    file_path_ = log_file_path;
    pending_flush_ = 0;
    if (!file_path_.empty()) {
        std::string dir = fs::parent_dir(file_path_);
        if (!dir.empty()) fs::mkdir_p(dir);
        file_handle_ = std::fopen(file_path_.c_str(), "a");
    }
}

void Logger::set_verbose(bool verbose) {
    std::lock_guard<std::mutex> lock(mu_);
    verbose_ = verbose;
}

bool Logger::is_verbose() const {
    std::lock_guard<std::mutex> lock(mu_);
    return verbose_;
}

void Logger::shutdown() {
    std::lock_guard<std::mutex> lock(mu_);
    if (file_handle_) {
        std::fflush(static_cast<FILE*>(file_handle_));
        std::fclose(static_cast<FILE*>(file_handle_));
        file_handle_ = nullptr;
    }
}

const char* Logger::level_str(LogLevel level) {
    switch (level) {
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info:  return "INFO";
        case LogLevel::Warn:  return "WARN";
        case LogLevel::Error: return "ERROR";
        default:              return "INFO";
    }
}

void Logger::log(LogLevel level, const std::string& tag, const std::string& msg) {
    std::lock_guard<std::mutex> lock(mu_);
    if (level == LogLevel::Debug && !verbose_) {
        return;
    }
    std::time_t now = std::time(nullptr);
    LogRecord rec{now, level, tag, msg};
    ring_.push_back(rec);
    while (ring_.size() > max_ring_) {
        ring_.pop_front();
    }

    std::string ts = format_timestamp(now);
    if (file_handle_) {
        std::fprintf(static_cast<FILE*>(file_handle_), "[%s] [%s] [%s] %s\n",
                     ts.c_str(), level_str(level), tag.c_str(), msg.c_str());
        // Flush on important messages or every 16 lines; flushing on every line
        // causes severe I/O stalls on PS4 during catalog sync and downloads.
        if (level == LogLevel::Error || level == LogLevel::Warn || ++pending_flush_ >= 16) {
            std::fflush(static_cast<FILE*>(file_handle_));
            pending_flush_ = 0;
        }
    }
#if defined(PKGI_DEBUG) || !defined(__PS4__)
    std::fprintf(stderr, "[%s] [%s] [%s] %s\n",
                 ts.c_str(), level_str(level), tag.c_str(), msg.c_str());
#endif
}

void Logger::debug(const std::string& tag, const std::string& msg) { log(LogLevel::Debug, tag, msg); }
void Logger::info(const std::string& tag, const std::string& msg)  { log(LogLevel::Info, tag, msg); }
void Logger::warn(const std::string& tag, const std::string& msg)  { log(LogLevel::Warn, tag, msg); }
void Logger::error(const std::string& tag, const std::string& msg) { log(LogLevel::Error, tag, msg); }

std::vector<LogRecord> Logger::recent(std::size_t max_items) const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<LogRecord> out;
    if (ring_.empty()) return out;
    std::size_t count = (max_items < ring_.size()) ? max_items : ring_.size();
    out.reserve(count);
    auto it = ring_.end() - static_cast<std::ptrdiff_t>(count);
    for (; it != ring_.end(); ++it) {
        out.push_back(*it);
    }
    return out;
}

void Logger::clear_memory() {
    std::lock_guard<std::mutex> lock(mu_);
    ring_.clear();
}

std::string Logger::log_path() const {
    std::lock_guard<std::mutex> lock(mu_);
    return file_path_;
}

} // namespace pkgi
