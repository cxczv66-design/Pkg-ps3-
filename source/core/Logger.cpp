#include "core/Logger.hpp"

#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <stdarg.h>
#include <stdio.h>

#ifdef __lv2ppu__
#include <lv2/sysfs.h>
#include <sys/file.h>
#include <sys/systime.h>
#else
#include <chrono>
#include <sys/stat.h>
#endif

namespace omnilib::core {

Logger& Logger::instance() {
    static Logger singleton;
    return singleton;
}

Logger::Logger() {
#ifdef __lv2ppu__
    sys_mutex_attr_t attr;
    sysMutexAttrInitialize(attr);
    attr.attr_protocol = SYS_MUTEX_PROTOCOL_FIFO;
    attr.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
    if (sysMutexCreate(&m_mutex, &attr) == 0) {
        m_mutexCreated = true;
    }
#endif
}

Logger::~Logger() {
    shutdown();
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void Logger::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void Logger::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

void Logger::currentTimestamp(std::uint64_t& outSec, std::uint32_t& outMs) {
#ifdef __lv2ppu__
    u64 sec = 0;
    u64 nsec = 0;
    sysGetCurrentTime(&sec, &nsec);
    outSec = static_cast<std::uint64_t>(sec);
    outMs = static_cast<std::uint32_t>(nsec / 1000000ULL);
#else
    const auto now = std::chrono::system_clock::now();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch());
    outSec = static_cast<std::uint64_t>(ms.count() / 1000);
    outMs = static_cast<std::uint32_t>(ms.count() % 1000);
#endif
}

void Logger::ensureParentDirectory(const std::string& filePath) {
    const std::size_t slashPos = filePath.find_last_of('/');
    if (slashPos == std::string::npos || slashPos == 0) {
        return;
    }

    const std::string dirPath = filePath.substr(0, slashPos);
    std::string accumulator;
    accumulator.reserve(dirPath.size());

    for (std::size_t i = 0; i < dirPath.size(); ++i) {
        accumulator.push_back(dirPath[i]);
        if (dirPath[i] == '/' && accumulator.size() > 1) {
#ifdef __lv2ppu__
            sysFsMkdir(accumulator.c_str(), 0777);
#else
            mkdir(accumulator.c_str(), 0777);
#endif
        }
    }

#ifdef __lv2ppu__
    sysFsMkdir(dirPath.c_str(), 0777);
#else
    mkdir(dirPath.c_str(), 0777);
#endif
}

void Logger::openLogFileLocked() {
    closeLogFileLocked();
    if (m_logPath.empty()) {
        return;
    }

    ensureParentDirectory(m_logPath);

#ifdef __lv2ppu__
    sysFSStat st{};
    if (sysFsStat(m_logPath.c_str(), &st) == 0) {
        m_currentFileSize = static_cast<std::uint64_t>(st.st_size);
    } else {
        m_currentFileSize = 0;
    }

    s32 fd = -1;
    const s32 ret = sysFsOpen(
        m_logPath.c_str(),
        SYS_O_WRONLY | SYS_O_CREAT | SYS_O_APPEND,
        &fd,
        nullptr,
        0
    );
    if (ret == 0) {
        m_fd = static_cast<std::int32_t>(fd);
        sysFsChmod(m_logPath.c_str(), 0666);
    } else {
        m_fd = -1;
    }
#else
    struct stat st{};
    if (stat(m_logPath.c_str(), &st) == 0) {
        m_currentFileSize = static_cast<std::uint64_t>(st.st_size);
    } else {
        m_currentFileSize = 0;
    }
    m_file = std::fopen(m_logPath.c_str(), "ab");
#endif
}

void Logger::closeLogFileLocked() {
#ifdef __lv2ppu__
    if (m_fd >= 0) {
        sysFsClose(static_cast<s32>(m_fd));
        m_fd = -1;
    }
#else
    if (m_file != nullptr) {
        std::fclose(m_file);
        m_file = nullptr;
    }
#endif
}

void Logger::rotateIfNeededLocked() {
    if (m_currentFileSize < kMaxLogBytes || m_logPath.empty()) {
        return;
    }

    closeLogFileLocked();

#ifdef __lv2ppu__
    sysFsUnlink(m_backupPath.c_str());
    sysLv2FsRename(m_logPath.c_str(), m_backupPath.c_str());
#else
    std::remove(m_backupPath.c_str());
    std::rename(m_logPath.c_str(), m_backupPath.c_str());
#endif

    m_currentFileSize = 0;
    openLogFileLocked();
}

bool Logger::initialize(const std::string& logFilePath, LogLevel minLevel) {
    lockMutex();
    m_logPath = logFilePath.empty() ? std::string(kDefaultLogPath) : logFilePath;
    m_backupPath = m_logPath + ".1";
    m_minLevel = minLevel;
    openLogFileLocked();
    m_initialized = true;
    unlockMutex();

    log(LogLevel::Info, "Logger", "OmniLib XMB Pro logger initialized");
    return true;
}

void Logger::shutdown() {
    lockMutex();
    if (!m_initialized) {
        unlockMutex();
        return;
    }
    closeLogFileLocked();
    m_initialized = false;
    unlockMutex();
}

void Logger::setMinLevel(LogLevel level) {
    lockMutex();
    m_minLevel = level;
    unlockMutex();
}

LogLevel Logger::getMinLevel() const {
    lockMutex();
    const LogLevel lvl = m_minLevel;
    unlockMutex();
    return lvl;
}

void Logger::log(LogLevel level, std::string_view tag, std::string_view message) {
    std::uint64_t sec = 0;
    std::uint32_t ms = 0;
    currentTimestamp(sec, ms);

    std::array<char, 32> timeBuf{};
    const std::time_t rawTime = static_cast<std::time_t>(sec);
    std::tm tmInfo{};
#ifdef __lv2ppu__
    std::tm* tmp = std::gmtime(&rawTime);
    if (tmp != nullptr) {
        tmInfo = *tmp;
    }
#else
    gmtime_r(&rawTime, &tmInfo);
#endif
    snprintf(
        timeBuf.data(),
        timeBuf.size(),
        "%04d-%02d-%02d %02d:%02d:%02d.%03u",
        tmInfo.tm_year + 1900,
        tmInfo.tm_mon + 1,
        tmInfo.tm_mday,
        tmInfo.tm_hour,
        tmInfo.tm_min,
        tmInfo.tm_sec,
        static_cast<unsigned int>(ms)
    );

    lockMutex();

    if (static_cast<std::uint8_t>(level) < static_cast<std::uint8_t>(m_minLevel)) {
        unlockMutex();
        return;
    }

    if (m_recentRing.size() >= kRingCapacity) {
        m_recentRing.pop_front();
    }
    m_recentRing.push_back(LogEntry{
        sec,
        ms,
        level,
        std::string(tag),
        std::string(message)
    });

    std::string line;
    line.reserve(64 + tag.size() + message.size());
    line.push_back('[');
    line.append(timeBuf.data());
    line.append("] [");
    line.append(levelToString(level));
    line.append("] [");
    line.append(tag);
    line.append("] ");
    line.append(message);
    line.push_back('\n');

#ifdef __lv2ppu__
    if (m_fd >= 0) {
        rotateIfNeededLocked();
        u64 written = 0;
        const s32 ret = sysFsWrite(
            static_cast<s32>(m_fd),
            line.data(),
            static_cast<u64>(line.size()),
            &written
        );
        if (ret == 0) {
            m_currentFileSize += static_cast<std::uint64_t>(written);
        }
    }
#else
    if (m_file != nullptr) {
        rotateIfNeededLocked();
        const std::size_t written = std::fwrite(line.data(), 1, line.size(), m_file);
        m_currentFileSize += static_cast<std::uint64_t>(written);
        if (level >= LogLevel::Warn) {
            std::fflush(m_file);
        }
    }
#endif

    unlockMutex();
}

void Logger::logFormatted(LogLevel level, const char* tag, const char* fmt, ...) {
    if (fmt == nullptr) {
        return;
    }

    std::array<char, 1024> stackBuf{};
    va_list args;
    va_start(args, fmt);
    const int needed = vsnprintf(stackBuf.data(), stackBuf.size(), fmt, args);
    va_end(args);

    if (needed < 0) {
        return;
    }

    if (static_cast<std::size_t>(needed) < stackBuf.size()) {
        log(level, tag != nullptr ? tag : "Core", std::string_view(stackBuf.data(), static_cast<std::size_t>(needed)));
        return;
    }

    std::string dynamicBuf(static_cast<std::size_t>(needed) + 1, '\0');
    va_list args2;
    va_start(args2, fmt);
    vsnprintf(dynamicBuf.data(), dynamicBuf.size(), fmt, args2);
    va_end(args2);
    dynamicBuf.resize(static_cast<std::size_t>(needed));
    log(level, tag != nullptr ? tag : "Core", dynamicBuf);
}

void Logger::flush() {
    lockMutex();
#ifdef __lv2ppu__
    if (m_fd >= 0) {
        sysFsClose(static_cast<s32>(m_fd));
        m_fd = -1;
        openLogFileLocked();
    }
#else
    if (m_file != nullptr) {
        std::fflush(m_file);
    }
#endif
    unlockMutex();
}

std::vector<LogEntry> Logger::getRecentEntries() const {
    lockMutex();
    std::vector<LogEntry> copy(m_recentRing.begin(), m_recentRing.end());
    unlockMutex();
    return copy;
}

std::string Logger::getLogFilePath() const {
    lockMutex();
    const std::string path = m_logPath;
    unlockMutex();
    return path;
}

bool Logger::isInitialized() const {
    lockMutex();
    const bool ready = m_initialized;
    unlockMutex();
    return ready;
}

const char* Logger::levelToString(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::Trace: return "TRACE";
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info:  return "INFO";
        case LogLevel::Warn:  return "WARN";
        case LogLevel::Error: return "ERROR";
        case LogLevel::Fatal: return "FATAL";
    }
    return "INFO";
}

} // namespace omnilib::core
