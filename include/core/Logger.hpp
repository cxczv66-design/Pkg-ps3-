#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::core {

enum class LogLevel : std::uint8_t {
    Trace = 0,
    Debug = 1,
    Info  = 2,
    Warn  = 3,
    Error = 4,
    Fatal = 5
};

struct LogEntry {
    std::uint64_t timestampSec{0};
    std::uint32_t timestampMs{0};
    LogLevel level{LogLevel::Info};
    std::string tag;
    std::string message;
};

class Logger final {
public:
    static constexpr const char* kDefaultLogPath = "/dev_hdd0/game/OMNI00001/USRDIR/omnilib.log";
    static constexpr const char* kBackupLogPath  = "/dev_hdd0/game/OMNI00001/USRDIR/omnilib.log.1";
    static constexpr std::uint64_t kMaxLogBytes  = 512ULL * 1024ULL; // 512 KB cap for PS3 HDD/RAM hygiene
    static constexpr std::size_t kRingCapacity   = 128;

    static Logger& instance();

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;
    Logger(Logger&&) = delete;
    Logger& operator=(Logger&&) = delete;

    bool initialize(const std::string& logFilePath = kDefaultLogPath,
                    LogLevel minLevel = LogLevel::Debug);
    void shutdown();

    void setMinLevel(LogLevel level);
    LogLevel getMinLevel() const;

    void log(LogLevel level, std::string_view tag, std::string_view message);
    void logFormatted(LogLevel level, const char* tag, const char* fmt, ...);

    void flush();
    std::vector<LogEntry> getRecentEntries() const;
    std::string getLogFilePath() const;
    bool isInitialized() const;

    static const char* levelToString(LogLevel level) noexcept;

private:
    Logger();
    ~Logger();

    void lockMutex() const;
    void unlockMutex() const;
    void openLogFileLocked();
    void closeLogFileLocked();
    void rotateIfNeededLocked();
    void ensureParentDirectory(const std::string& filePath);
    static void currentTimestamp(std::uint64_t& outSec, std::uint32_t& outMs);

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
    std::int32_t m_fd{-1};
#else
    mutable std::mutex m_mutex;
    FILE* m_file{nullptr};
#endif

    std::string m_logPath;
    std::string m_backupPath;
    LogLevel m_minLevel{LogLevel::Debug};
    std::uint64_t m_currentFileSize{0};
    bool m_initialized{false};
    std::deque<LogEntry> m_recentRing;
};

} // namespace omnilib::core

#define OMNI_LOG_TRACE(tag, fmt, ...) \
    ::omnilib::core::Logger::instance().logFormatted(::omnilib::core::LogLevel::Trace, (tag), (fmt), ##__VA_ARGS__)

#define OMNI_LOG_DEBUG(tag, fmt, ...) \
    ::omnilib::core::Logger::instance().logFormatted(::omnilib::core::LogLevel::Debug, (tag), (fmt), ##__VA_ARGS__)

#define OMNI_LOG_INFO(tag, fmt, ...) \
    ::omnilib::core::Logger::instance().logFormatted(::omnilib::core::LogLevel::Info, (tag), (fmt), ##__VA_ARGS__)

#define OMNI_LOG_WARN(tag, fmt, ...) \
    ::omnilib::core::Logger::instance().logFormatted(::omnilib::core::LogLevel::Warn, (tag), (fmt), ##__VA_ARGS__)

#define OMNI_LOG_ERROR(tag, fmt, ...) \
    ::omnilib::core::Logger::instance().logFormatted(::omnilib::core::LogLevel::Error, (tag), (fmt), ##__VA_ARGS__)

#define OMNI_LOG_FATAL(tag, fmt, ...) \
    ::omnilib::core::Logger::instance().logFormatted(::omnilib::core::LogLevel::Fatal, (tag), (fmt), ##__VA_ARGS__)
