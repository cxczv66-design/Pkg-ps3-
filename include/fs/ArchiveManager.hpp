#pragma once

#include "core/ThreadPool.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace omnilib::fs {

enum class ArchiveFormat : std::uint8_t {
    Unknown = 0,
    Zip     = 1,
    TarGz   = 2
};

struct ArchiveEntryInfo {
    std::string path;
    bool is_dir{false};
    std::uint64_t uncompressed_size{0};
    std::uint64_t compressed_size{0};
    std::uint32_t crc32{0};
    std::uint16_t method{0};
};

struct ArchiveResult {
    bool success{false};
    bool cancelled{false};
    std::size_t files_processed{0};
    std::size_t total_files{0};
    std::uint64_t bytes_processed{0};
    std::string archive_path;
    std::string target_dir;
    std::string error_message;
};

class ArchiveManager final {
public:
    static constexpr std::size_t kIoBufferBytes = 64ULL * 1024ULL; // 64 KB chunk cap for 256MB PS3 RAM

    ArchiveManager() = default;
    ~ArchiveManager() = default;

    ArchiveManager(const ArchiveManager&) = delete;
    ArchiveManager& operator=(const ArchiveManager&) = delete;
    ArchiveManager(ArchiveManager&&) = delete;
    ArchiveManager& operator=(ArchiveManager&&) = delete;

    static ArchiveFormat detectFormat(const std::string& archivePath) noexcept;
    static bool isSafeRelativePath(const std::string& entryPath) noexcept;

    // Inspect ZIP entries from Central Directory without extracting
    bool listZipEntries(const std::string& zipPath, std::vector<ArchiveEntryInfo>& outEntries) const;

    // Synchronous extraction / compression
    ArchiveResult extractZip(const std::string& zipPath, const std::string& destDir);
    ArchiveResult extractTarGz(const std::string& tarGzPath, const std::string& destDir);
    ArchiveResult extractAuto(const std::string& archivePath, const std::string& destDir);
    ArchiveResult createZip(const std::string& sourcePath,
                            const std::string& destZipPath,
                            int compressionLevel = 6);

    // Asynchronous wrappers via ThreadPool + EventBus progress
    omnilib::core::TaskFuture<ArchiveResult> extractZipAsync(omnilib::core::ThreadPool& pool,
                                                             const std::string& zipPath,
                                                             const std::string& destDir);
    omnilib::core::TaskFuture<ArchiveResult> extractTarGzAsync(omnilib::core::ThreadPool& pool,
                                                               const std::string& tarGzPath,
                                                               const std::string& destDir);
    omnilib::core::TaskFuture<ArchiveResult> extractAutoAsync(omnilib::core::ThreadPool& pool,
                                                              const std::string& archivePath,
                                                              const std::string& destDir);
    omnilib::core::TaskFuture<ArchiveResult> createZipAsync(omnilib::core::ThreadPool& pool,
                                                            const std::string& sourcePath,
                                                            const std::string& destZipPath,
                                                            int compressionLevel = 6);

    void requestCancel() noexcept;
    bool isActive() const noexcept;

private:
    bool ensureDirectoryTree(const std::string& dirPath) const;
    void emitProgress(const std::string& op,
                      const std::string& currentItem,
                      std::size_t filesDone,
                      std::size_t filesTotal,
                      std::uint64_t bytesDone,
                      std::uint64_t bytesTotal,
                      bool completed) const;

    std::atomic<bool> m_active{false};
    std::atomic<bool> m_cancelRequested{false};
};

} // namespace omnilib::fs
