#pragma once

#include "core/ThreadPool.hpp"

#include <cstdint>
#include <future>
#include <string>
#include <vector>

namespace omnilib::backup {

enum class BackupCategory : std::uint8_t {
    Savedata = 0,
    Trophy   = 1
};

struct UserProfileInfo {
    std::string user_id;
    std::string local_username;
    std::string home_path;
};

struct BackupEntryItem {
    std::string user_id;
    std::string folder_name;
    std::string full_path;
    std::string title;
    std::string title_id;
    std::string sub_title;
    BackupCategory category{BackupCategory::Savedata};
    std::uint64_t size_bytes{0};
};

struct BackupOperationResult {
    bool success{false};
    bool compressed_zip{false};
    std::string source_path;
    std::string dest_path;
    std::size_t items_processed{0};
    std::uint64_t bytes_processed{0};
    std::string error_message;
};

class BackupManager final {
public:
    static constexpr const char* kDefaultHomeRoot   = "/dev_hdd0/home";
    static constexpr const char* kDefaultBackupRoot = "/dev_usb000/OMNI_BACKUP";

    BackupManager() = default;
    ~BackupManager() = default;

    void initialize(std::string homeRoot = kDefaultHomeRoot,
                    std::string backupRoot = kDefaultBackupRoot);

    std::vector<UserProfileInfo> scanUsers() const;
    std::vector<BackupEntryItem> scanSavedata(const std::string& userId) const;
    std::vector<BackupEntryItem> scanTrophies(const std::string& userId) const;

    BackupOperationResult backupEntry(const BackupEntryItem& entry, bool compressZip = true) const;
    BackupOperationResult backupAllForUser(const std::string& userId,
                                           BackupCategory category,
                                           bool compressZip = true) const;
    BackupOperationResult restoreBackup(const std::string& backupPath,
                                        const std::string& userId,
                                        BackupCategory category) const;

    std::future<BackupOperationResult> backupEntryAsync(omnilib::core::ThreadPool& pool,
                                                        BackupEntryItem entry,
                                                        bool compressZip = true) const;
    std::future<BackupOperationResult> restoreBackupAsync(omnilib::core::ThreadPool& pool,
                                                          std::string backupPath,
                                                          std::string userId,
                                                          BackupCategory category) const;

    const std::string& homeRoot() const noexcept { return m_homeRoot; }
    const std::string& backupRoot() const noexcept { return m_backupRoot; }

private:
    std::vector<BackupEntryItem> scanUserSubdir(const std::string& userId,
                                                const char* subdirName,
                                                BackupCategory category) const;
    static bool copyDirectoryRecursive(const std::string& srcDir,
                                       const std::string& dstDir,
                                       std::uint64_t& outBytes);
    static std::uint64_t computeTreeBytes(const std::string& path);
    static void ensureDirectory(const std::string& dirPath);
    static std::string sanitizeFilename(const std::string& raw);

    std::string m_homeRoot{kDefaultHomeRoot};
    std::string m_backupRoot{kDefaultBackupRoot};
};

} // namespace omnilib::backup
