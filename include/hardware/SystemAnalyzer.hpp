#pragma once

#include "core/ThreadPool.hpp"

#include <atomic>
#include <cstdint>
#include <future>
#include <string>
#include <vector>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::hardware {

enum class ExploitType : std::uint8_t {
    Unknown = 0,
    CFW     = 1,
    HEN     = 2
};

struct MemorySnapshot {
    std::uint64_t total_ram_bytes{256ULL * 1024ULL * 1024ULL};
    std::uint64_t user_total_bytes{0};
    std::uint64_t user_available_bytes{0};
    std::uint64_t user_used_bytes{0};
    std::uint64_t heap_allocated_bytes{0};
    std::uint64_t heap_free_bytes{0};
    float used_percent{0.0f};
};

struct FolderUsageEntry {
    std::string path;
    std::string label;
    std::uint64_t bytes{0};
    std::size_t file_count{0};
    bool exists{false};
};

struct StorageMapSnapshot {
    std::uint64_t hdd_total_bytes{0};
    std::uint64_t hdd_free_bytes{0};
    std::uint64_t hdd_used_bytes{0};
    std::vector<FolderUsageEntry> main_folders;
    bool complete{false};
};

struct SystemInfoSnapshot {
    std::string firmware_version{"Unknown"};
    ExploitType exploit_type{ExploitType::Unknown};
    std::string exploit_label{"Unknown"};
    std::uint64_t uptime_seconds{0};
    std::string masked_idps{"****-****-****-****"};
    std::string masked_psid{"****-****-****-****"};
};

class SystemAnalyzer final {
public:
    SystemAnalyzer();
    ~SystemAnalyzer();

    SystemAnalyzer(const SystemAnalyzer&) = delete;
    SystemAnalyzer& operator=(const SystemAnalyzer&) = delete;
    SystemAnalyzer(SystemAnalyzer&&) = delete;
    SystemAnalyzer& operator=(SystemAnalyzer&&) = delete;

    MemorySnapshot sampleMemory() const;
    SystemInfoSnapshot inspectSystemInfo() const;

    StorageMapSnapshot scanStorageMap();
    std::future<StorageMapSnapshot> scanStorageMapAsync(omnilib::core::ThreadPool& pool);
    StorageMapSnapshot getCachedStorageMap() const;

    void requestCancelStorageScan() noexcept;

    // Pure testable helpers
    static std::string maskIdentifier(const std::string& rawHex);
    static std::string parseVersionTxt(const std::string& content);
    static const char* exploitTypeToString(ExploitType type) noexcept;

private:
    void lockMutex() const;
    void unlockMutex() const;

    ExploitType detectExploitType() const noexcept;
    static void calculateFolderSizeRecursive(const std::string& dirPath,
                                             std::uint64_t& outBytes,
                                             std::size_t& outFiles,
                                             const std::atomic<bool>& cancelFlag);

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    std::uint64_t m_bootTimestampSec{0};
    StorageMapSnapshot m_cachedStorageMap;
    std::atomic<bool> m_cancelScan{false};
};

} // namespace omnilib::hardware
