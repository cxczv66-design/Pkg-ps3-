#pragma once

#include "core/ThreadPool.hpp"

#include <atomic>
#include <cstdint>
#include <future>
#include <string>
#include <vector>

namespace omnilib::fs {

enum class CleanCategory : std::uint8_t {
    TempFile         = 0,
    CacheFile        = 1,
    PartialDownload  = 2,
    CorruptPackage   = 3,
    DuplicateFile    = 4
};

struct CleanerEntry {
    std::string path;
    CleanCategory category{CleanCategory::TempFile};
    std::uint64_t size_bytes{0};
    std::string reason;
    std::string duplicate_of;
    bool selected{true};
};

struct CleanerOptions {
    std::string tempDir{"/dev_hdd0/tmp"};
    std::string cacheDir{"/dev_hdd0/game/OMNI00001/USRDIR/cache"};
    std::string downloadDir{"/dev_hdd0/packages"};
    std::string duplicateScanDir{"/dev_hdd0/packages"};
    bool scanTemp{true};
    bool scanCache{true};
    bool scanPartialAndCorruptPkg{true};
    bool scanDuplicates{true};
};

struct CleanerScanReport {
    std::vector<CleanerEntry> entries;
    std::uint64_t total_reclaimable_bytes{0};
    std::size_t temp_count{0};
    std::size_t cache_count{0};
    std::size_t partial_pkg_count{0};
    std::size_t duplicate_count{0};
    bool cancelled{false};
};

struct CleanerCleanResult {
    bool success{false};
    bool cancelled{false};
    std::size_t deleted_count{0};
    std::size_t skipped_count{0};
    std::uint64_t reclaimed_bytes{0};
};

class StorageCleaner final {
public:
    static constexpr std::size_t kHashWindowBytes = 64ULL * 1024ULL;

    StorageCleaner() = default;
    ~StorageCleaner() = default;

    StorageCleaner(const StorageCleaner&) = delete;
    StorageCleaner& operator=(const StorageCleaner&) = delete;
    StorageCleaner(StorageCleaner&&) = delete;
    StorageCleaner& operator=(StorageCleaner&&) = delete;

    CleanerScanReport scan(const CleanerOptions& options);
    std::future<CleanerScanReport> scanAsync(omnilib::core::ThreadPool& pool,
                                             const CleanerOptions& options);

    CleanerCleanResult cleanEntries(const std::vector<CleanerEntry>& entries);
    std::future<CleanerCleanResult> cleanSelectedAsync(omnilib::core::ThreadPool& pool,
                                                       std::vector<CleanerEntry> entries);

    void requestCancel() noexcept;
    bool isActive() const noexcept;

private:
    void scanDirectoryFlatOrRecursive(const std::string& dirPath,
                                      CleanCategory category,
                                      const std::string& reason,
                                      CleanerScanReport& report,
                                      std::size_t& categoryCounter) const;
    void scanDownloadArtifacts(const std::string& dirPath, CleanerScanReport& report) const;
    void scanDuplicatesRecursive(const std::string& dirPath, CleanerScanReport& report) const;

    static std::uint64_t computeFastSignature64(const std::string& filePath, std::uint64_t sizeBytes);
    static bool filesByteEqual(const std::string& pathA, const std::string& pathB, std::uint64_t sizeBytes);

    std::atomic<bool> m_active{false};
    std::atomic<bool> m_cancelRequested{false};
};

} // namespace omnilib::fs
