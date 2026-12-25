#pragma once

#include <cstdint>
#include <ctime>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace pkgi {

enum class LogLevel : uint8_t {
    Debug = 0,
    Info,
    Warn,
    Error
};

struct LogRecord {
    std::time_t timestamp = 0;
    LogLevel level = LogLevel::Info;
    std::string tag;
    std::string message;
};

class Logger {
public:
    static Logger& instance();

    void init(const std::string& log_file_path, bool verbose = false);
    void set_verbose(bool verbose);
    bool is_verbose() const;
    void shutdown();

    void log(LogLevel level, const std::string& tag, const std::string& msg);
    void debug(const std::string& tag, const std::string& msg);
    void info(const std::string& tag, const std::string& msg);
    void warn(const std::string& tag, const std::string& msg);
    void error(const std::string& tag, const std::string& msg);

    std::vector<LogRecord> recent(std::size_t max_items = 200) const;
    void clear_memory();
    std::string log_path() const;

    static const char* level_str(LogLevel level);

private:
    Logger() = default;
    mutable std::mutex mu_;
    std::deque<LogRecord> ring_;
    std::size_t max_ring_ = 500;
    std::string file_path_;
    void* file_handle_ = nullptr; // FILE*
    bool verbose_ = false;
    std::size_t pending_flush_ = 0;
};

} // namespace pkgi
