#include "backup/BackupManager.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"
#include "fs/ArchiveManager.hpp"
#include "fs/FileManager.hpp"
#include "fs/SfoParser.hpp"

#include <cctype>
#include <cstdio>
#include <sys/stat.h>
#include <vector>

#ifdef __lv2ppu__
#include <sys/file.h>
#endif

namespace omnilib::backup {
namespace {

constexpr const char* kBackupTag = "BackupManager";
constexpr std::size_t kCopyBufBytes = 64ULL * 1024ULL;

bool isNumericUserFolder(const std::string& name) noexcept {
    if (name.size() != 8U) {
        return false;
    }
    for (unsigned char ch : name) {
        if (!std::isdigit(ch)) {
            return false;
        }
    }
    return true;
}

bool endsWithZip(const std::string& path) noexcept {
    if (path.size() < 4U) {
        return false;
    }
    const std::string ext = path.substr(path.size() - 4U);
    return (ext == ".zip" || ext == ".ZIP");
}

std::string readUsernameFile(const std::string& path) {
    std::FILE* fp = std::fopen(path.c_str(), "rb");
    if (fp == nullptr) {
        return {};
    }
    char buf[128]{};
    const std::size_t n = std::fread(buf, 1, sizeof(buf) - 1, fp);
    std::fclose(fp);
    std::string out(buf, n);
    while (!out.empty() && (out.back() == '\0' || out.back() == '\n' || out.back() == '\r')) {
        out.pop_back();
    }
    return out;
}

} // namespace

void BackupManager::initialize(std::string homeRoot, std::string backupRoot) {
    m_homeRoot = homeRoot.empty() ? std::string(kDefaultHomeRoot) : std::move(homeRoot);
    m_backupRoot = backupRoot.empty() ? std::string(kDefaultBackupRoot) : std::move(backupRoot);
}

void BackupManager::ensureDirectory(const std::string& dirPath) {
    if (dirPath.empty()) {
        return;
    }
    std::string cur;
    for (std::size_t i = 0; i < dirPath.size(); ++i) {
        cur.push_back(dirPath[i]);
        if (dirPath[i] == '/' && cur.size() > 1) {
#ifdef __lv2ppu__
            sysFsMkdir(cur.c_str(), 0777);
#else
            ::mkdir(cur.c_str(), 0755);
#endif
        }
    }
#ifdef __lv2ppu__
    sysFsMkdir(dirPath.c_str(), 0777);
#else
    ::mkdir(dirPath.c_str(), 0755);
#endif
}

std::string BackupManager::sanitizeFilename(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char ch : raw) {
        if (std::isalnum(ch) || ch == '_' || ch == '-' || ch == '.') {
            out.push_back(static_cast<char>(ch));
        } else if (ch == ' ') {
            out.push_back('_');
        }
    }
    return out.empty() ? std::string("backup_item") : out;
}

std::uint64_t BackupManager::computeTreeBytes(const std::string& path) {
    std::vector<omnilib::fs::FileEntry> entries;
    if (!omnilib::fs::FileManager::listDirectory(path, entries, false)) {
        omnilib::fs::FileEntry self;
        return omnilib::fs::FileManager::statPath(path, self) ? self.size_bytes : 0ULL;
    }
    std::uint64_t total = 0;
    for (const auto& entry : entries) {
        if (entry.is_dir) {
            total += computeTreeBytes(entry.full_path);
        } else {
            total += entry.size_bytes;
        }
    }
    return total;
}

bool BackupManager::copyDirectoryRecursive(const std::string& srcDir,
                                           const std::string& dstDir,
                                           std::uint64_t& outBytes) {
    ensureDirectory(dstDir);
    std::vector<omnilib::fs::FileEntry> entries;
    if (!omnilib::fs::FileManager::listDirectory(srcDir, entries, false)) {
        return false;
    }

    std::vector<char> buf(kCopyBufBytes);
    for (const auto& entry : entries) {
        const std::string dstPath = omnilib::fs::FileManager::joinPath(dstDir, entry.name);
        if (entry.is_dir) {
            if (!copyDirectoryRecursive(entry.full_path, dstPath, outBytes)) {
                return false;
            }
        } else {
            std::FILE* in = std::fopen(entry.full_path.c_str(), "rb");
            if (in == nullptr) {
                return false;
            }
            std::FILE* out = std::fopen(dstPath.c_str(), "wb");
            if (out == nullptr) {
                std::fclose(in);
                return false;
            }
            while (true) {
                const std::size_t n = std::fread(buf.data(), 1, buf.size(), in);
                if (n == 0) {
                    break;
                }
                if (std::fwrite(buf.data(), 1, n, out) != n) {
                    std::fclose(in);
                    std::fclose(out);
                    return false;
                }
                outBytes += n;
            }
            std::fclose(in);
            std::fclose(out);
        }
    }
    return true;
}

std::vector<UserProfileInfo> BackupManager::scanUsers() const {
    std::vector<UserProfileInfo> users;
    std::vector<omnilib::fs::FileEntry> entries;
    if (!omnilib::fs::FileManager::listDirectory(m_homeRoot, entries, true)) {
        return users;
    }

    for (const auto& entry : entries) {
        if (!entry.is_dir || !isNumericUserFolder(entry.name)) {
            continue;
        }
        UserProfileInfo info;
        info.user_id = entry.name;
        info.home_path = entry.full_path;
        info.local_username = readUsernameFile(entry.full_path + "/localusername");
        if (info.local_username.empty()) {
            info.local_username = "User " + entry.name;
        }
        users.push_back(std::move(info));
    }
    return users;
}

std::vector<BackupEntryItem> BackupManager::scanUserSubdir(const std::string& userId,
                                                           const char* subdirName,
                                                           BackupCategory category) const {
    std::vector<BackupEntryItem> items;
    const std::string dir = m_homeRoot + "/" + userId + "/" + subdirName;
    std::vector<omnilib::fs::FileEntry> entries;
    if (!omnilib::fs::FileManager::listDirectory(dir, entries, true)) {
        return items;
    }

    for (const auto& entry : entries) {
        if (!entry.is_dir) {
            continue;
        }
        BackupEntryItem item;
        item.user_id = userId;
        item.folder_name = entry.name;
        item.full_path = entry.full_path;
        item.category = category;
        item.size_bytes = computeTreeBytes(entry.full_path);

        omnilib::fs::SfoParser sfo;
        if (sfo.load(entry.full_path + "/PARAM.SFO")) {
            const auto summary = sfo.getSummary();
            item.title = summary.title.empty() ? entry.name : summary.title;
            item.title_id = summary.title_id.empty() ? entry.name : summary.title_id;
            item.sub_title = sfo.getString("SUB_TITLE");
        } else {
            item.title = entry.name;
            item.title_id = entry.name;
        }
        items.push_back(std::move(item));
    }
    return items;
}

std::vector<BackupEntryItem> BackupManager::scanSavedata(const std::string& userId) const {
    return scanUserSubdir(userId, "savedata", BackupCategory::Savedata);
}

std::vector<BackupEntryItem> BackupManager::scanTrophies(const std::string& userId) const {
    return scanUserSubdir(userId, "trophy", BackupCategory::Trophy);
}

BackupOperationResult BackupManager::backupEntry(const BackupEntryItem& entry, bool compressZip) const {
    BackupOperationResult res;
    res.source_path = entry.full_path;
    res.compressed_zip = compressZip;

    omnilib::core::EventBus::instance().enqueue(
        omnilib::core::EventType::BackupStarted,
        std::make_shared<omnilib::core::StringEventPayload>(entry.title, entry.full_path)
    );

    const char* catFolder = (entry.category == BackupCategory::Trophy) ? "trophy" : "savedata";
    const std::string destDir = m_backupRoot + "/" + entry.user_id + "/" + catFolder;
    ensureDirectory(destDir);

    if (compressZip) {
        const std::string zipPath = destDir + "/" + sanitizeFilename(entry.folder_name) + ".zip";
        res.dest_path = zipPath;
        omnilib::fs::ArchiveManager arc;
        const auto arcRes = arc.createZip(entry.full_path, zipPath);
        res.success = arcRes.success;
        res.items_processed = arcRes.files_processed;
        res.bytes_processed = arcRes.bytes_processed;
        res.error_message = arcRes.error_message;
    } else {
        const std::string rawDst = destDir + "/" + sanitizeFilename(entry.folder_name);
        res.dest_path = rawDst;
        std::uint64_t copied = 0;
        res.success = copyDirectoryRecursive(entry.full_path, rawDst, copied);
        res.items_processed = res.success ? 1U : 0U;
        res.bytes_processed = copied;
        if (!res.success) {
            res.error_message = "Failed copying backup directory to " + rawDst;
        }
    }

    omnilib::core::EventBus::instance().enqueue(
        res.success ? omnilib::core::EventType::BackupCompleted : omnilib::core::EventType::BackupFailed,
        std::make_shared<omnilib::core::StringEventPayload>(res.dest_path, res.error_message)
    );
    return res;
}

BackupOperationResult BackupManager::backupAllForUser(const std::string& userId,
                                                      BackupCategory category,
                                                      bool compressZip) const {
    BackupOperationResult summary;
    summary.compressed_zip = compressZip;
    const auto list = (category == BackupCategory::Trophy) ? scanTrophies(userId) : scanSavedata(userId);
    if (list.empty()) {
        summary.error_message = "No entries found to backup for user " + userId;
        return summary;
    }

    summary.success = true;
    for (const auto& entry : list) {
        const auto single = backupEntry(entry, compressZip);
        if (!single.success) {
            summary.success = false;
            summary.error_message = single.error_message;
        } else {
            ++summary.items_processed;
            summary.bytes_processed += single.bytes_processed;
            summary.dest_path = single.dest_path;
        }
    }
    return summary;
}

BackupOperationResult BackupManager::restoreBackup(const std::string& backupPath,
                                                   const std::string& userId,
                                                   BackupCategory category) const {
    BackupOperationResult res;
    res.source_path = backupPath;
    const char* catFolder = (category == BackupCategory::Trophy) ? "trophy" : "savedata";
    const std::string targetRoot = m_homeRoot + "/" + userId + "/" + catFolder;
    ensureDirectory(targetRoot);

    omnilib::core::EventBus::instance().enqueue(
        omnilib::core::EventType::BackupStarted,
        std::make_shared<omnilib::core::StringEventPayload>("Restore", backupPath)
    );

    if (endsWithZip(backupPath)) {
        res.compressed_zip = true;
        res.dest_path = targetRoot;
        omnilib::fs::ArchiveManager arc;
        const auto arcRes = arc.extractZip(backupPath, targetRoot);
        res.success = arcRes.success;
        res.items_processed = arcRes.files_processed;
        res.bytes_processed = arcRes.bytes_processed;
        res.error_message = arcRes.error_message;
    } else {
        const std::string folderName = omnilib::fs::FileManager::baseName(backupPath);
        const std::string dstDir = targetRoot + "/" + folderName;
        res.dest_path = dstDir;
        std::uint64_t copied = 0;
        res.success = copyDirectoryRecursive(backupPath, dstDir, copied);
        res.items_processed = res.success ? 1U : 0U;
        res.bytes_processed = copied;
        if (!res.success) {
            res.error_message = "Failed restoring directory from " + backupPath;
        }
    }

    omnilib::core::EventBus::instance().enqueue(
        res.success ? omnilib::core::EventType::BackupCompleted : omnilib::core::EventType::BackupFailed,
        std::make_shared<omnilib::core::StringEventPayload>(res.dest_path, res.error_message)
    );
    OMNI_LOG_INFO(kBackupTag, "Restore %s -> %s (%s)",
                  backupPath.c_str(), res.dest_path.c_str(), res.success ? "OK" : "FAIL");
    return res;
}

std::future<BackupOperationResult> BackupManager::backupEntryAsync(omnilib::core::ThreadPool& pool,
                                                                   BackupEntryItem entry,
                                                                   bool compressZip) const {
    return pool.submit([this, e = std::move(entry), compressZip]() {
        return backupEntry(e, compressZip);
    });
}

std::future<BackupOperationResult> BackupManager::restoreBackupAsync(omnilib::core::ThreadPool& pool,
                                                                     std::string backupPath,
                                                                     std::string userId,
                                                                     BackupCategory category) const {
    return pool.submit([this, p = std::move(backupPath), u = std::move(userId), category]() {
        return restoreBackup(p, u, category);
    });
}

} // namespace omnilib::backup
