#include "fs/StorageCleaner.hpp"
#include "fs/FileManager.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#ifdef __lv2ppu__
#include <sys/file.h>
#else
#include <unistd.h>
#endif

namespace omnilib::fs {

namespace {

constexpr const char* kCleanTag = "StorageCleaner";
constexpr std::uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime       = 1099511628211ULL;

inline std::uint64_t fnv1aUpdate(std::uint64_t hash, const std::uint8_t* data, std::size_t len) noexcept {
    for (std::size_t i = 0; i < len; ++i) {
        hash ^= static_cast<std::uint64_t>(data[i]);
        hash *= kFnvPrime;
    }
    return hash;
}

std::string toLowerAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool endsWithIgnoreCase(const std::string& text, const std::string& suffix) noexcept {
    if (text.size() < suffix.size()) {
        return false;
    }
    const std::string tail = toLowerAscii(text.substr(text.size() - suffix.size()));
    return tail == toLowerAscii(suffix);
}

bool hasValidPkgMagicHeader(const std::string& filePath) {
    std::uint8_t hdr[4]{};
#ifdef __lv2ppu__
    s32 fd = -1;
    if (sysFsOpen(filePath.c_str(), SYS_O_RDONLY, &fd, nullptr, 0) != 0) {
        return false;
    }
    u64 got = 0;
    const s32 rd = sysFsRead(fd, hdr, 4, &got);
    sysFsClose(fd);
    if (rd != 0 || got < 4) {
        return false;
    }
#else
    FILE* fp = std::fopen(filePath.c_str(), "rb");
    if (fp == nullptr) {
        return false;
    }
    const std::size_t got = std::fread(hdr, 1, 4, fp);
    std::fclose(fp);
    if (got < 4) {
        return false;
    }
#endif
    return hdr[0] == 0x7FU && hdr[1] == 'P' && hdr[2] == 'K' && hdr[3] == 'G';
}

void collectAllFiles(const std::string& dirPath,
                     std::vector<FileEntry>& outFiles,
                     const std::atomic<bool>& cancelFlag) {
    if (cancelFlag.load(std::memory_order_acquire)) {
        return;
    }
    std::vector<FileEntry> entries;
    if (!FileManager::listDirectory(dirPath, entries, false)) {
        return;
    }
    for (const auto& entry : entries) {
        if (cancelFlag.load(std::memory_order_acquire)) {
            return;
        }
        if (entry.is_dir) {
            collectAllFiles(entry.full_path, outFiles, cancelFlag);
        } else {
            outFiles.push_back(entry);
        }
    }
}

} // namespace

std::uint64_t StorageCleaner::computeFastSignature64(const std::string& filePath, std::uint64_t sizeBytes) {
    std::uint64_t hash = kFnvOffsetBasis;
    hash = fnv1aUpdate(hash, reinterpret_cast<const std::uint8_t*>(&sizeBytes), sizeof(sizeBytes));

    if (sizeBytes == 0) {
        return hash;
    }

    std::vector<std::uint8_t> buf(kHashWindowBytes);
    const std::size_t headBytes = static_cast<std::size_t>(std::min<std::uint64_t>(sizeBytes, kHashWindowBytes));

#ifdef __lv2ppu__
    s32 fd = -1;
    if (sysFsOpen(filePath.c_str(), SYS_O_RDONLY, &fd, nullptr, 0) != 0) {
        return 0;
    }
    u64 got = 0;
    if (sysFsRead(fd, buf.data(), headBytes, &got) == 0 && got > 0) {
        hash = fnv1aUpdate(hash, buf.data(), static_cast<std::size_t>(got));
    }
    if (sizeBytes > kHashWindowBytes) {
        u64 pos = 0;
        if (sysFsLseek(fd, static_cast<s64>(sizeBytes - kHashWindowBytes), SEEK_SET, &pos) == 0) {
            u64 tailGot = 0;
            if (sysFsRead(fd, buf.data(), kHashWindowBytes, &tailGot) == 0 && tailGot > 0) {
                hash = fnv1aUpdate(hash, buf.data(), static_cast<std::size_t>(tailGot));
            }
        }
    }
    sysFsClose(fd);
#else
    FILE* fp = std::fopen(filePath.c_str(), "rb");
    if (fp == nullptr) {
        return 0;
    }
    const std::size_t got = std::fread(buf.data(), 1, headBytes, fp);
    if (got > 0) {
        hash = fnv1aUpdate(hash, buf.data(), got);
    }
    if (sizeBytes > kHashWindowBytes) {
        if (std::fseek(fp, static_cast<long>(sizeBytes - kHashWindowBytes), SEEK_SET) == 0) {
            const std::size_t tailGot = std::fread(buf.data(), 1, kHashWindowBytes, fp);
            if (tailGot > 0) {
                hash = fnv1aUpdate(hash, buf.data(), tailGot);
            }
        }
    }
    std::fclose(fp);
#endif
    return hash;
}

bool StorageCleaner::filesByteEqual(const std::string& pathA,
                                    const std::string& pathB,
                                    std::uint64_t sizeBytes) {
    std::vector<std::uint8_t> bufA(kHashWindowBytes);
    std::vector<std::uint8_t> bufB(kHashWindowBytes);
    std::uint64_t remaining = sizeBytes;

#ifdef __lv2ppu__
    s32 fdA = -1;
    s32 fdB = -1;
    if (sysFsOpen(pathA.c_str(), SYS_O_RDONLY, &fdA, nullptr, 0) != 0) {
        return false;
    }
    if (sysFsOpen(pathB.c_str(), SYS_O_RDONLY, &fdB, nullptr, 0) != 0) {
        sysFsClose(fdA);
        return false;
    }
    bool same = true;
    while (remaining > 0) {
        const std::size_t toRead = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, bufA.size()));
        u64 gotA = 0;
        u64 gotB = 0;
        if (sysFsRead(fdA, bufA.data(), toRead, &gotA) != 0 ||
            sysFsRead(fdB, bufB.data(), toRead, &gotB) != 0 ||
            gotA != gotB || gotA == 0) {
            same = false;
            break;
        }
        if (std::memcmp(bufA.data(), bufB.data(), static_cast<std::size_t>(gotA)) != 0) {
            same = false;
            break;
        }
        remaining -= gotA;
    }
    sysFsClose(fdA);
    sysFsClose(fdB);
    return same;
#else
    FILE* fpA = std::fopen(pathA.c_str(), "rb");
    FILE* fpB = std::fopen(pathB.c_str(), "rb");
    if (fpA == nullptr || fpB == nullptr) {
        if (fpA) std::fclose(fpA);
        if (fpB) std::fclose(fpB);
        return false;
    }
    bool same = true;
    while (remaining > 0) {
        const std::size_t toRead = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, bufA.size()));
        const std::size_t gotA = std::fread(bufA.data(), 1, toRead, fpA);
        const std::size_t gotB = std::fread(bufB.data(), 1, toRead, fpB);
        if (gotA != gotB || gotA == 0 || std::memcmp(bufA.data(), bufB.data(), gotA) != 0) {
            same = false;
            break;
        }
        remaining -= gotA;
    }
    std::fclose(fpA);
    std::fclose(fpB);
    return same;
#endif
}

void StorageCleaner::scanDirectoryFlatOrRecursive(const std::string& dirPath,
                                                  CleanCategory category,
                                                  const std::string& reason,
                                                  CleanerScanReport& report,
                                                  std::size_t& categoryCounter) const {
    if (dirPath.empty() || FileManager::isProtectedSystemPath(dirPath)) {
        return;
    }
    std::vector<FileEntry> files;
    collectAllFiles(dirPath, files, m_cancelRequested);
    for (const auto& f : files) {
        if (m_cancelRequested.load(std::memory_order_acquire)) {
            return;
        }
        CleanerEntry item;
        item.path = f.full_path;
        item.category = category;
        item.size_bytes = f.size_bytes;
        item.reason = reason;
        item.selected = true;
        report.total_reclaimable_bytes += item.size_bytes;
        ++categoryCounter;
        report.entries.push_back(std::move(item));
    }
}

void StorageCleaner::scanDownloadArtifacts(const std::string& dirPath, CleanerScanReport& report) const {
    if (dirPath.empty() || FileManager::isProtectedSystemPath(dirPath)) {
        return;
    }
    std::vector<FileEntry> files;
    collectAllFiles(dirPath, files, m_cancelRequested);
    for (const auto& f : files) {
        if (m_cancelRequested.load(std::memory_order_acquire)) {
            return;
        }
        if (endsWithIgnoreCase(f.name, ".part") || endsWithIgnoreCase(f.name, ".tmp")) {
            CleanerEntry item;
            item.path = f.full_path;
            item.category = CleanCategory::PartialDownload;
            item.size_bytes = f.size_bytes;
            item.reason = "Incomplete download fragment";
            item.selected = true;
            report.total_reclaimable_bytes += item.size_bytes;
            ++report.partial_pkg_count;
            report.entries.push_back(std::move(item));
        } else if (endsWithIgnoreCase(f.name, ".pkg")) {
            const bool corrupt = (f.size_bytes < 256ULL) || !hasValidPkgMagicHeader(f.full_path);
            if (corrupt) {
                CleanerEntry item;
                item.path = f.full_path;
                item.category = CleanCategory::CorruptPackage;
                item.size_bytes = f.size_bytes;
                item.reason = (f.size_bytes == 0) ? "0-byte PKG file" : "Corrupt PKG header";
                item.selected = true;
                report.total_reclaimable_bytes += item.size_bytes;
                ++report.partial_pkg_count;
                report.entries.push_back(std::move(item));
            }
        }
    }
}

void StorageCleaner::scanDuplicatesRecursive(const std::string& dirPath, CleanerScanReport& report) const {
    if (dirPath.empty() || FileManager::isProtectedSystemPath(dirPath)) {
        return;
    }

    std::vector<FileEntry> files;
    collectAllFiles(dirPath, files, m_cancelRequested);
    if (files.size() < 2) {
        return;
    }

    std::unordered_map<std::uint64_t, std::vector<FileEntry>> bySize;
    bySize.reserve(files.size());
    for (const auto& f : files) {
        if (f.size_bytes > 0) {
            bySize[f.size_bytes].push_back(f);
        }
    }

    for (auto& kv : bySize) {
        if (m_cancelRequested.load(std::memory_order_acquire)) {
            return;
        }
        auto& group = kv.second;
        if (group.size() < 2) {
            continue;
        }

        std::sort(group.begin(), group.end(), [](const FileEntry& a, const FileEntry& b) {
            return a.full_path < b.full_path;
        });

        std::unordered_map<std::uint64_t, std::vector<FileEntry>> bySig;
        for (const auto& candidate : group) {
            if (m_cancelRequested.load(std::memory_order_acquire)) {
                return;
            }
            const std::uint64_t sig = computeFastSignature64(candidate.full_path, candidate.size_bytes);
            auto& bucket = bySig[sig];
            bool matchedExisting = false;
            for (const auto& canonical : bucket) {
                if (filesByteEqual(canonical.full_path, candidate.full_path, candidate.size_bytes)) {
                    CleanerEntry dup;
                    dup.path = candidate.full_path;
                    dup.category = CleanCategory::DuplicateFile;
                    dup.size_bytes = candidate.size_bytes;
                    dup.reason = "Identical file content";
                    dup.duplicate_of = canonical.full_path;
                    dup.selected = false; // Require explicit user confirmation for duplicates
                    report.total_reclaimable_bytes += dup.size_bytes;
                    ++report.duplicate_count;
                    report.entries.push_back(std::move(dup));
                    matchedExisting = true;
                    break;
                }
            }
            if (!matchedExisting) {
                bucket.push_back(candidate);
            }
        }
    }
}

CleanerScanReport StorageCleaner::scan(const CleanerOptions& options) {
    CleanerScanReport report;
    if (m_active.exchange(true, std::memory_order_acq_rel)) {
        return report;
    }
    m_cancelRequested.store(false, std::memory_order_release);

    if (options.scanTemp) {
        scanDirectoryFlatOrRecursive(options.tempDir, CleanCategory::TempFile,
                                     "Temporary system artifact", report, report.temp_count);
    }
    if (options.scanCache) {
        scanDirectoryFlatOrRecursive(options.cacheDir, CleanCategory::CacheFile,
                                     "Offline catalog/image cache", report, report.cache_count);
    }
    if (options.scanPartialAndCorruptPkg) {
        scanDownloadArtifacts(options.downloadDir, report);
    }
    if (options.scanDuplicates) {
        scanDuplicatesRecursive(options.duplicateScanDir, report);
    }

    report.cancelled = m_cancelRequested.load(std::memory_order_acquire);
    OMNI_LOG_INFO(kCleanTag, "Scan finished: %zu candidates (%llu reclaimable bytes)",
                  report.entries.size(),
                  static_cast<unsigned long long>(report.total_reclaimable_bytes));
    m_active.store(false, std::memory_order_release);
    return report;
}

std::future<CleanerScanReport> StorageCleaner::scanAsync(omnilib::core::ThreadPool& pool,
                                                         const CleanerOptions& options) {
    return pool.submit([this, options]() {
        return scan(options);
    });
}

CleanerCleanResult StorageCleaner::cleanEntries(const std::vector<CleanerEntry>& entries) {
    CleanerCleanResult result;
    if (m_active.exchange(true, std::memory_order_acq_rel)) {
        return result;
    }
    m_cancelRequested.store(false, std::memory_order_release);

    auto startPayload = std::make_shared<omnilib::core::StringEventPayload>("storage_clean", "Cleanup");
    omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::FileOperationStarted, startPayload);

    std::uint64_t selectedBytes = 0;
    for (const auto& entry : entries) {
        if (entry.selected) {
            selectedBytes += entry.size_bytes;
        }
    }

    for (const auto& entry : entries) {
        if (m_cancelRequested.load(std::memory_order_acquire)) {
            result.cancelled = true;
            break;
        }
        if (!entry.selected) {
            ++result.skipped_count;
            continue;
        }
        if (FileManager::isProtectedSystemPath(entry.path)) {
            OMNI_LOG_WARN(kCleanTag, "Blocked cleanup of protected path: %s", entry.path.c_str());
            ++result.skipped_count;
            continue;
        }

#ifdef __lv2ppu__
        const bool removed = (sysFsUnlink(entry.path.c_str()) == 0);
#else
        const bool removed = (std::remove(entry.path.c_str()) == 0);
#endif
        if (removed) {
            ++result.deleted_count;
            result.reclaimed_bytes += entry.size_bytes;
        } else {
            ++result.skipped_count;
        }

        auto prog = std::make_shared<omnilib::core::ProgressEventPayload>();
        prog->taskId = "storage_clean";
        prog->title = entry.path;
        prog->stateLabel = "RUNNING";
        prog->bytesDone = result.reclaimed_bytes;
        prog->bytesTotal = selectedBytes;
        prog->progressPercent = (selectedBytes > 0)
            ? static_cast<float>(std::min(100.0, (static_cast<double>(result.reclaimed_bytes) * 100.0) / static_cast<double>(selectedBytes)))
            : 100.0f;
        omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::FileOperationProgress, prog);
    }

    result.success = !result.cancelled;
    auto donePayload = std::make_shared<omnilib::core::ProgressEventPayload>();
    donePayload->taskId = "storage_clean";
    donePayload->title = "Cleanup complete";
    donePayload->stateLabel = result.cancelled ? "CANCELLED" : "COMPLETED";
    donePayload->bytesDone = result.reclaimed_bytes;
    donePayload->bytesTotal = selectedBytes;
    donePayload->progressPercent = 100.0f;
    omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::FileOperationCompleted, donePayload);

    OMNI_LOG_INFO(kCleanTag, "Cleaned %zu files (%llu bytes reclaimed)",
                  result.deleted_count,
                  static_cast<unsigned long long>(result.reclaimed_bytes));
    m_active.store(false, std::memory_order_release);
    return result;
}

std::future<CleanerCleanResult> StorageCleaner::cleanSelectedAsync(omnilib::core::ThreadPool& pool,
                                                                   std::vector<CleanerEntry> entries) {
    return pool.submit([this, entries = std::move(entries)]() {
        return cleanEntries(entries);
    });
}

void StorageCleaner::requestCancel() noexcept {
    m_cancelRequested.store(true, std::memory_order_release);
}

bool StorageCleaner::isActive() const noexcept {
    return m_active.load(std::memory_order_acquire);
}

} // namespace omnilib::fs
