#include "fs/FileManager.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <stdio.h>
#include <sys/stat.h>

#ifdef __lv2ppu__
#include <lv2/sysfs.h>
#include <sys/file.h>
#include <sys/systime.h>
#else
#include <dirent.h>
#include <sys/statvfs.h>
#include <unistd.h>
#endif

namespace omnilib::fs {

namespace {

constexpr const char* kFsTag = "FileManager";

bool endsWithSplit00(const std::string& name) noexcept {
    if (name.size() < 7) {
        return false;
    }
    return name.compare(name.size() - 6, 6, ".66600") == 0;
}

bool isSameVolume(const std::string& a, const std::string& b) {
    auto topMount = [](const std::string& p) -> std::string {
        if (p.size() < 2 || p[0] != '/') {
            return {};
        }
        const std::size_t secondSlash = p.find('/', 1);
        return (secondSlash == std::string::npos) ? p : p.substr(0, secondSlash);
    };
    const std::string ma = topMount(a);
    const std::string mb = topMount(b);
    return !ma.empty() && ma == mb;
}

} // namespace

FileManager::FileManager() {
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

FileManager::~FileManager() {
    requestCancelActiveOperation();
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void FileManager::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void FileManager::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

std::string FileManager::normalizePath(const std::string& path) {
    if (path.empty()) {
        return "/";
    }
    std::string out;
    out.reserve(path.size());
    bool prevSlash = false;
    for (char ch : path) {
        if (ch == '/') {
            if (!prevSlash) {
                out.push_back(ch);
            }
            prevSlash = true;
        } else {
            out.push_back(ch);
            prevSlash = false;
        }
    }
    if (out.size() > 1 && out.back() == '/') {
        out.pop_back();
    }
    return out;
}

std::string FileManager::joinPath(const std::string& base, const std::string& child) {
    if (base.empty() || base == "/") {
        return "/" + child;
    }
    if (base.back() == '/') {
        return base + child;
    }
    return base + "/" + child;
}

std::string FileManager::parentPath(const std::string& path) {
    const std::string clean = normalizePath(path);
    if (clean == "/") {
        return "/";
    }
    const std::size_t slash = clean.find_last_of('/');
    if (slash == std::string::npos || slash == 0) {
        return "/";
    }
    return clean.substr(0, slash);
}

std::string FileManager::baseName(const std::string& path) {
    const std::string clean = normalizePath(path);
    if (clean == "/") {
        return "/";
    }
    const std::size_t slash = clean.find_last_of('/');
    return (slash == std::string::npos) ? clean : clean.substr(slash + 1);
}

bool FileManager::isProtectedSystemPath(const std::string& path) noexcept {
    const std::string clean = normalizePath(path);
    if (clean == "/" ||
        clean == "/dev_hdd0" ||
        clean == "/dev_bdvd" ||
        clean == "/dev_usb000" ||
        clean == "/dev_usb001" ||
        clean == "/dev_usb002") {
        return true;
    }

    auto startsWith = [&clean](const char* prefix) noexcept -> bool {
        const std::size_t len = std::strlen(prefix);
        if (clean.size() < len) {
            return false;
        }
        return clean.compare(0, len, prefix) == 0 &&
               (clean.size() == len || clean[len] == '/');
    };

    return startsWith("/dev_flash") ||
           startsWith("/dev_flash2") ||
           startsWith("/dev_flash3") ||
           startsWith("/dev_blind") ||
           startsWith("/dev_bdvd");
}

bool FileManager::statPath(const std::string& path, FileEntry& outEntry) {
    const std::string clean = normalizePath(path);
    outEntry = FileEntry{};
    outEntry.full_path = clean;
    outEntry.name = baseName(clean);

#ifdef __lv2ppu__
    sysFSStat st{};
    if (sysFsStat(clean.c_str(), &st) != 0) {
        return false;
    }
    outEntry.is_dir = S_ISDIR(st.st_mode);
    outEntry.size_bytes = outEntry.is_dir ? 0ULL : static_cast<std::uint64_t>(st.st_size);
    outEntry.modified_time = static_cast<std::uint64_t>(st.st_mtime);
    outEntry.permissions = static_cast<std::uint32_t>(st.st_mode & 0777);
    return true;
#else
    struct stat st{};
    if (stat(clean.c_str(), &st) != 0) {
        return false;
    }
    outEntry.is_dir = S_ISDIR(st.st_mode);
    outEntry.size_bytes = outEntry.is_dir ? 0ULL : static_cast<std::uint64_t>(st.st_size);
    outEntry.modified_time = static_cast<std::uint64_t>(st.st_mtime);
    outEntry.permissions = static_cast<std::uint32_t>(st.st_mode & 0777);
    return true;
#endif
}

bool FileManager::listDirectory(const std::string& dirPath,
                                std::vector<FileEntry>& outEntries,
                                bool sortDirsFirst) {
    outEntries.clear();
    const std::string clean = normalizePath(dirPath);

#ifdef __lv2ppu__
    s32 dirFd = -1;
    if (sysFsOpendir(clean.c_str(), &dirFd) != 0) {
        return false;
    }

    sysFSDirent ent{};
    u64 readBytes = 0;
    while (sysFsReaddir(dirFd, &ent, &readBytes) == 0 && readBytes > 0) {
        if (std::strcmp(ent.d_name, ".") == 0 || std::strcmp(ent.d_name, "..") == 0) {
            continue;
        }
        FileEntry entry;
        entry.name = ent.d_name;
        entry.full_path = joinPath(clean, entry.name);
        if (!statPath(entry.full_path, entry)) {
            entry.is_dir = (ent.d_type == 1);
        }
        outEntries.push_back(std::move(entry));
    }
    sysFsClosedir(dirFd);
#else
    DIR* dir = opendir(clean.c_str());
    if (dir == nullptr) {
        return false;
    }
    while (struct dirent* ent = readdir(dir)) {
        if (std::strcmp(ent->d_name, ".") == 0 || std::strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        FileEntry entry;
        entry.name = ent->d_name;
        entry.full_path = joinPath(clean, entry.name);
        statPath(entry.full_path, entry);
        outEntries.push_back(std::move(entry));
    }
    closedir(dir);
#endif

    std::sort(outEntries.begin(), outEntries.end(), [sortDirsFirst](const FileEntry& a, const FileEntry& b) {
        if (sortDirsFirst && a.is_dir != b.is_dir) {
            return a.is_dir;
        }
        return a.name < b.name;
    });
    return true;
}

bool FileManager::queryDeviceSpace(const std::string& mountPath,
                                   std::uint64_t& outTotal,
                                   std::uint64_t& outFree) {
    outTotal = 0;
    outFree = 0;
#ifdef __lv2ppu__
    u32 blockSize = 0;
    u64 freeBlocks = 0;
    if (sysFsGetFreeSize(mountPath.c_str(), &blockSize, &freeBlocks) == 0) {
        outFree = static_cast<std::uint64_t>(blockSize) * static_cast<std::uint64_t>(freeBlocks);
        outTotal = outFree; // PSL1GHT sysFsGetFreeSize exposes free blocks directly
        return true;
    }
    return false;
#else
    struct statvfs vfs{};
    if (statvfs(mountPath.c_str(), &vfs) == 0) {
        outTotal = static_cast<std::uint64_t>(vfs.f_blocks) * static_cast<std::uint64_t>(vfs.f_frsize);
        outFree  = static_cast<std::uint64_t>(vfs.f_bavail) * static_cast<std::uint64_t>(vfs.f_frsize);
        return true;
    }
    return false;
#endif
}

std::vector<StorageDeviceInfo> FileManager::detectStorageDevices() const {
    struct Probe {
        const char* path;
        const char* label;
    };
    static constexpr Probe kProbes[] = {
        {"/dev_hdd0",   "Internal HDD (dev_hdd0)"},
        {"/dev_usb000", "USB Port 0 (dev_usb000)"},
        {"/dev_usb001", "USB Port 1 (dev_usb001)"},
        {"/dev_usb002", "USB Port 2 (dev_usb002)"},
        {"/dev_bdvd",   "Blu-ray Disc (dev_bdvd)"}
    };

    std::vector<StorageDeviceInfo> devices;
    devices.reserve(5);

    for (const auto& probe : kProbes) {
        StorageDeviceInfo dev;
        dev.mount_path = probe.path;
        dev.label = probe.label;

        FileEntry st;
        if (statPath(probe.path, st)) {
            dev.mounted = true;
            queryDeviceSpace(probe.path, dev.total_bytes, dev.free_bytes);
        } else {
            dev.mounted = false;
        }
        devices.push_back(std::move(dev));
    }

    return devices;
}

bool FileManager::initialize(std::string leftInitialPath, std::string rightInitialPath) {
    const bool leftOk = navigateTo(PaneSide::Left, leftInitialPath);
    const bool rightOk = navigateTo(PaneSide::Right, rightInitialPath);
    if (!rightOk && leftOk) {
        navigateTo(PaneSide::Right, leftInitialPath);
    }
    OMNI_LOG_INFO(kFsTag, "Dual-pane FileManager initialized (L=%s, R=%s)",
                  leftInitialPath.c_str(), rightInitialPath.c_str());
    return leftOk || rightOk;
}

bool FileManager::navigateTo(PaneSide side, const std::string& path) {
    const std::string clean = normalizePath(path);
    std::vector<FileEntry> listed;
    const bool sortDirs = getPaneSnapshot(side).sort_dirs_first;
    const bool ok = listDirectory(clean, listed, sortDirs);

    lockMutex();
    PaneState& pane = (side == PaneSide::Left) ? m_leftPane : m_rightPane;
    if (ok) {
        pane.current_path = clean;
        pane.entries = std::move(listed);
        pane.selected_index = 0;
        pane.scroll_offset = 0;
        pane.last_error.clear();
    } else {
        pane.last_error = "Cannot open directory: " + clean;
    }
    unlockMutex();
    return ok;
}

bool FileManager::navigateUp(PaneSide side) {
    const std::string cur = getPaneSnapshot(side).current_path;
    const std::string parent = parentPath(cur);
    if (parent == cur) {
        return false;
    }
    return navigateTo(side, parent);
}

bool FileManager::refreshPane(PaneSide side) {
    const PaneState snap = getPaneSnapshot(side);
    const bool ok = navigateTo(side, snap.current_path);
    if (ok) {
        lockMutex();
        PaneState& pane = (side == PaneSide::Left) ? m_leftPane : m_rightPane;
        if (!pane.entries.empty()) {
            pane.selected_index = std::min(snap.selected_index, pane.entries.size() - 1);
        }
        unlockMutex();
    }
    return ok;
}

void FileManager::refreshAllPanes() {
    refreshPane(PaneSide::Left);
    refreshPane(PaneSide::Right);
}

void FileManager::setSelection(PaneSide side, std::size_t index) {
    lockMutex();
    PaneState& pane = (side == PaneSide::Left) ? m_leftPane : m_rightPane;
    if (!pane.entries.empty()) {
        pane.selected_index = std::min(index, pane.entries.size() - 1);
    } else {
        pane.selected_index = 0;
    }
    unlockMutex();
}

PaneState FileManager::getPaneSnapshot(PaneSide side) const {
    lockMutex();
    const PaneState copy = (side == PaneSide::Left) ? m_leftPane : m_rightPane;
    unlockMutex();
    return copy;
}

bool FileManager::createDirectory(const std::string& path) {
    const std::string clean = normalizePath(path);
#ifdef __lv2ppu__
    const s32 ret = sysFsMkdir(clean.c_str(), 0777);
    return ret == 0;
#else
    return mkdir(clean.c_str(), 0777) == 0;
#endif
}

bool FileManager::renameEntry(const std::string& oldPath, const std::string& newPath) {
    const std::string src = normalizePath(oldPath);
    const std::string dst = normalizePath(newPath);
    if (isProtectedSystemPath(src)) {
        OMNI_LOG_WARN(kFsTag, "Blocked rename on protected path: %s", src.c_str());
        return false;
    }
#ifdef __lv2ppu__
    return sysLv2FsRename(src.c_str(), dst.c_str()) == 0;
#else
    return std::rename(src.c_str(), dst.c_str()) == 0;
#endif
}

bool FileManager::setPermissions(const std::string& path, std::uint32_t mode) {
    const std::string clean = normalizePath(path);
#ifdef __lv2ppu__
    return sysFsChmod(clean.c_str(), static_cast<s32>(mode)) == 0;
#else
    return chmod(clean.c_str(), static_cast<mode_t>(mode)) == 0;
#endif
}

bool FileManager::deleteRecursiveInternal(const std::string& path) {
    if (m_cancelRequested.load(std::memory_order_acquire)) {
        return false;
    }
    const std::string clean = normalizePath(path);
    if (isProtectedSystemPath(clean)) {
        OMNI_LOG_ERROR(kFsTag, "Refused deletion of protected path: %s", clean.c_str());
        return false;
    }

    FileEntry st;
    if (!statPath(clean, st)) {
        return false;
    }

    if (!st.is_dir) {
#ifdef __lv2ppu__
        return sysFsUnlink(clean.c_str()) == 0;
#else
        return std::remove(clean.c_str()) == 0;
#endif
    }

    std::vector<FileEntry> children;
    if (!listDirectory(clean, children, false)) {
        return false;
    }
    for (const auto& child : children) {
        if (!deleteRecursiveInternal(child.full_path)) {
            return false;
        }
    }

#ifdef __lv2ppu__
    return sysFsRmdir(clean.c_str()) == 0;
#else
    return rmdir(clean.c_str()) == 0;
#endif
}

bool FileManager::deleteEntryRecursive(const std::string& path) {
    m_cancelRequested.store(false, std::memory_order_release);
    return deleteRecursiveInternal(path);
}

bool FileManager::calculateTreeStats(const std::string& path,
                                     std::uint64_t& outBytes,
                                     std::size_t& outItems) {
    FileEntry st;
    if (!statPath(path, st)) {
        return false;
    }
    if (!st.is_dir) {
        outBytes += st.size_bytes;
        ++outItems;
        return true;
    }

    ++outItems;
    std::vector<FileEntry> children;
    if (!listDirectory(path, children, false)) {
        return false;
    }
    for (const auto& child : children) {
        calculateTreeStats(child.full_path, outBytes, outItems);
    }
    return true;
}

void FileManager::emitProgressEvent(const std::string& op,
                                    const std::string& currentFile,
                                    std::uint64_t bytesDone,
                                    std::uint64_t bytesTotal,
                                    bool completed) {
    auto payload = std::make_shared<omnilib::core::ProgressEventPayload>();
    payload->taskId = op;
    payload->title = currentFile;
    payload->stateLabel = completed ? "COMPLETED" : "RUNNING";
    payload->bytesDone = bytesDone;
    payload->bytesTotal = bytesTotal;
    payload->progressPercent = (bytesTotal > 0)
        ? static_cast<float>(std::min(100.0, (static_cast<double>(bytesDone) * 100.0) / static_cast<double>(bytesTotal)))
        : (completed ? 100.0f : 0.0f);

    omnilib::core::EventBus::instance().enqueue(
        completed ? omnilib::core::EventType::FileOperationCompleted
                  : omnilib::core::EventType::FileOperationProgress,
        payload
    );
}

bool FileManager::isFat32SplitFirstPart(const std::string& filename) noexcept {
    return endsWithSplit00(filename);
}

std::string FileManager::stripFat32SplitSuffix(const std::string& filename) {
    if (endsWithSplit00(filename)) {
        return filename.substr(0, filename.size() - 6);
    }
    return filename;
}

bool FileManager::reassembleFat32SplitFile(const std::string& firstPartPath,
                                           const std::string& destDir,
                                           const std::atomic<bool>* cancelFlag) {
    const std::string cleanFirst = normalizePath(firstPartPath);
    if (!endsWithSplit00(cleanFirst)) {
        return false;
    }

    const std::string baseSplitPrefix = cleanFirst.substr(0, cleanFirst.size() - 6);
    const std::string targetName = baseName(baseSplitPrefix);
    const std::string destFile = joinPath(normalizePath(destDir), targetName);

    createDirectory(destDir);

    std::vector<std::string> parts;
    for (std::uint32_t idx = 0; idx < 100; ++idx) {
        char suffix[16]{};
        snprintf(suffix, sizeof(suffix), ".666%02u", static_cast<unsigned int>(idx));
        const std::string partPath = baseSplitPrefix + suffix;
        FileEntry st;
        if (!statPath(partPath, st) || st.is_dir) {
            break;
        }
        parts.push_back(partPath);
    }

    if (parts.empty()) {
        return false;
    }

    std::uint64_t totalBytes = 0;
    for (const auto& p : parts) {
        FileEntry st;
        if (statPath(p, st)) {
            totalBytes += st.size_bytes;
        }
    }

    std::vector<std::uint8_t> buffer(kIoBufferBytes);
    std::uint64_t bytesDone = 0;

#ifdef __lv2ppu__
    s32 outFd = -1;
    if (sysFsOpen(destFile.c_str(), SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &outFd, nullptr, 0) != 0) {
        return false;
    }
#else
    FILE* outFp = std::fopen(destFile.c_str(), "wb");
    if (outFp == nullptr) {
        return false;
    }
#endif

    bool ok = true;
    for (const auto& partPath : parts) {
        if (cancelFlag != nullptr && cancelFlag->load(std::memory_order_acquire)) {
            ok = false;
            break;
        }

#ifdef __lv2ppu__
        s32 inFd = -1;
        if (sysFsOpen(partPath.c_str(), SYS_O_RDONLY, &inFd, nullptr, 0) != 0) {
            ok = false;
            break;
        }
        while (true) {
            if (cancelFlag != nullptr && cancelFlag->load(std::memory_order_acquire)) {
                ok = false;
                break;
            }
            u64 got = 0;
            if (sysFsRead(inFd, buffer.data(), static_cast<u64>(buffer.size()), &got) != 0) {
                ok = false;
                break;
            }
            if (got == 0) {
                break;
            }
            u64 written = 0;
            while (written < got) {
                u64 chunk = 0;
                if (sysFsWrite(outFd, buffer.data() + written, got - written, &chunk) != 0 || chunk == 0) {
                    ok = false;
                    break;
                }
                written += chunk;
            }
            if (!ok) break;
            bytesDone += got;
            emitProgressEvent("reassemble", destFile, bytesDone, totalBytes, false);
        }
        sysFsClose(inFd);
#else
        FILE* inFp = std::fopen(partPath.c_str(), "rb");
        if (inFp == nullptr) {
            ok = false;
            break;
        }
        while (true) {
            if (cancelFlag != nullptr && cancelFlag->load(std::memory_order_acquire)) {
                ok = false;
                break;
            }
            const std::size_t got = std::fread(buffer.data(), 1, buffer.size(), inFp);
            if (got > 0) {
                if (std::fwrite(buffer.data(), 1, got, outFp) != got) {
                    ok = false;
                    break;
                }
                bytesDone += got;
                emitProgressEvent("reassemble", destFile, bytesDone, totalBytes, false);
            }
            if (got < buffer.size()) {
                if (std::ferror(inFp) != 0) {
                    ok = false;
                }
                break;
            }
        }
        std::fclose(inFp);
#endif
        if (!ok) {
            break;
        }
    }

#ifdef __lv2ppu__
    sysFsClose(outFd);
    if (ok) {
        sysFsChmod(destFile.c_str(), 0666);
    } else {
        sysFsUnlink(destFile.c_str());
    }
#else
    std::fclose(outFp);
    if (!ok) {
        std::remove(destFile.c_str());
    }
#endif

    if (ok) {
        OMNI_LOG_INFO(kFsTag, "Reassembled %u FAT32 parts -> %s",
                      static_cast<unsigned int>(parts.size()), destFile.c_str());
        emitProgressEvent("reassemble", destFile, totalBytes, totalBytes, true);
    }
    return ok;
}

bool FileManager::copySingleFile(const std::string& srcFile,
                                 const std::string& dstFile,
                                 std::uint64_t& bytesDone,
                                 std::uint64_t bytesTotal) {
    std::vector<std::uint8_t> buffer(kIoBufferBytes);

#ifdef __lv2ppu__
    s32 inFd = -1;
    if (sysFsOpen(srcFile.c_str(), SYS_O_RDONLY, &inFd, nullptr, 0) != 0) {
        return false;
    }
    s32 outFd = -1;
    if (sysFsOpen(dstFile.c_str(), SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &outFd, nullptr, 0) != 0) {
        sysFsClose(inFd);
        return false;
    }

    bool ok = true;
    while (true) {
        if (m_cancelRequested.load(std::memory_order_acquire)) {
            ok = false;
            break;
        }
        u64 got = 0;
        if (sysFsRead(inFd, buffer.data(), static_cast<u64>(buffer.size()), &got) != 0) {
            ok = false;
            break;
        }
        if (got == 0) {
            break;
        }
        u64 written = 0;
        while (written < got) {
            u64 chunk = 0;
            if (sysFsWrite(outFd, buffer.data() + written, got - written, &chunk) != 0 || chunk == 0) {
                ok = false;
                break;
            }
            written += chunk;
        }
        if (!ok) break;
        bytesDone += got;
        emitProgressEvent("copy", srcFile, bytesDone, bytesTotal, false);
    }

    sysFsClose(inFd);
    sysFsClose(outFd);
    if (ok) {
        sysFsChmod(dstFile.c_str(), 0666);
    } else {
        sysFsUnlink(dstFile.c_str());
    }
    return ok;
#else
    FILE* inFp = std::fopen(srcFile.c_str(), "rb");
    if (inFp == nullptr) {
        return false;
    }
    FILE* outFp = std::fopen(dstFile.c_str(), "wb");
    if (outFp == nullptr) {
        std::fclose(inFp);
        return false;
    }

    bool ok = true;
    while (true) {
        if (m_cancelRequested.load(std::memory_order_acquire)) {
            ok = false;
            break;
        }
        const std::size_t got = std::fread(buffer.data(), 1, buffer.size(), inFp);
        if (got > 0) {
            if (std::fwrite(buffer.data(), 1, got, outFp) != got) {
                ok = false;
                break;
            }
            bytesDone += got;
            emitProgressEvent("copy", srcFile, bytesDone, bytesTotal, false);
        }
        if (got < buffer.size()) {
            if (std::ferror(inFp) != 0) {
                ok = false;
            }
            break;
        }
    }

    std::fclose(inFp);
    std::fclose(outFp);
    if (!ok) {
        std::remove(dstFile.c_str());
    }
    return ok;
#endif
}

bool FileManager::copyRecursiveInternal(const std::string& sourcePath,
                                        const std::string& destPath,
                                        bool reassembleSplits,
                                        std::uint64_t& bytesDone,
                                        std::uint64_t bytesTotal,
                                        std::size_t& itemsDone,
                                        std::size_t itemsTotal) {
    (void)itemsTotal;
    if (m_cancelRequested.load(std::memory_order_acquire)) {
        return false;
    }

    FileEntry srcStat;
    if (!statPath(sourcePath, srcStat)) {
        return false;
    }

    if (!srcStat.is_dir) {
        if (reassembleSplits && isFat32SplitFirstPart(srcStat.name) &&
            destPath.rfind("/dev_hdd0", 0) == 0) {
            const std::string destDir = parentPath(destPath);
            if (reassembleFat32SplitFile(sourcePath, destDir, &m_cancelRequested)) {
                ++itemsDone;
                return true;
            }
            return false;
        }
        if (copySingleFile(sourcePath, destPath, bytesDone, bytesTotal)) {
            ++itemsDone;
            return true;
        }
        return false;
    }

    createDirectory(destPath);
    ++itemsDone;

    std::vector<FileEntry> children;
    if (!listDirectory(sourcePath, children, false)) {
        return false;
    }

    for (const auto& child : children) {
        // Skip secondary .66601+ parts when auto-reassembling to /dev_hdd0
        if (reassembleSplits && destPath.rfind("/dev_hdd0", 0) == 0 &&
            child.name.size() >= 7 &&
            child.name.compare(child.name.size() - 6, 4, ".666") == 0 &&
            !isFat32SplitFirstPart(child.name)) {
            continue;
        }

        const std::string childDst = joinPath(destPath, child.name);
        if (!copyRecursiveInternal(child.full_path, childDst, reassembleSplits,
                                   bytesDone, bytesTotal, itemsDone, itemsTotal)) {
            return false;
        }
    }
    return true;
}

omnilib::core::TaskFuture<bool> FileManager::copyAsync(omnilib::core::ThreadPool& pool,
                                                       const std::string& sourcePath,
                                                       const std::string& destDir,
                                                       bool reassembleFat32Splits) {
    const std::string cleanSrc = normalizePath(sourcePath);
    const std::string cleanDstDir = normalizePath(destDir);

    return pool.submit([this, cleanSrc, cleanDstDir, reassembleFat32Splits]() -> bool {
        if (m_opActive.exchange(true, std::memory_order_acq_rel)) {
            OMNI_LOG_WARN(kFsTag, "Another file operation is already running");
            return false;
        }
        m_cancelRequested.store(false, std::memory_order_release);

        auto startPayload = std::make_shared<omnilib::core::StringEventPayload>("copy", cleanSrc);
        omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::FileOperationStarted, startPayload);

        std::uint64_t totalBytes = 0;
        std::size_t totalItems = 0;
        calculateTreeStats(cleanSrc, totalBytes, totalItems);

        std::uint64_t bytesDone = 0;
        std::size_t itemsDone = 0;
        const std::string targetPath = joinPath(cleanDstDir, baseName(cleanSrc));
        const bool ok = copyRecursiveInternal(
            cleanSrc, targetPath, reassembleFat32Splits,
            bytesDone, totalBytes, itemsDone, totalItems
        );

        emitProgressEvent("copy", targetPath, ok ? totalBytes : bytesDone, totalBytes, true);
        m_opActive.store(false, std::memory_order_release);
        refreshAllPanes();
        return ok;
    });
}

omnilib::core::TaskFuture<bool> FileManager::moveAsync(omnilib::core::ThreadPool& pool,
                                                       const std::string& sourcePath,
                                                       const std::string& destDir,
                                                       bool reassembleFat32Splits) {
    const std::string cleanSrc = normalizePath(sourcePath);
    const std::string cleanDstDir = normalizePath(destDir);

    return pool.submit([this, cleanSrc, cleanDstDir, reassembleFat32Splits]() -> bool {
        if (isProtectedSystemPath(cleanSrc)) {
            OMNI_LOG_ERROR(kFsTag, "Refused move of protected path: %s", cleanSrc.c_str());
            return false;
        }
        if (m_opActive.exchange(true, std::memory_order_acq_rel)) {
            return false;
        }
        m_cancelRequested.store(false, std::memory_order_release);

        const std::string targetPath = joinPath(cleanDstDir, baseName(cleanSrc));
        bool ok = false;

        if (isSameVolume(cleanSrc, targetPath) && !isFat32SplitFirstPart(baseName(cleanSrc))) {
            ok = renameEntry(cleanSrc, targetPath);
            emitProgressEvent("move", targetPath, 1, 1, true);
        } else {
            std::uint64_t totalBytes = 0;
            std::size_t totalItems = 0;
            calculateTreeStats(cleanSrc, totalBytes, totalItems);

            std::uint64_t bytesDone = 0;
            std::size_t itemsDone = 0;
            ok = copyRecursiveInternal(
                cleanSrc, targetPath, reassembleFat32Splits,
                bytesDone, totalBytes, itemsDone, totalItems
            );
            if (ok) {
                ok = deleteRecursiveInternal(cleanSrc);
            }
            emitProgressEvent("move", targetPath, ok ? totalBytes : bytesDone, totalBytes, true);
        }

        m_opActive.store(false, std::memory_order_release);
        refreshAllPanes();
        return ok;
    });
}

omnilib::core::TaskFuture<bool> FileManager::deleteAsync(omnilib::core::ThreadPool& pool,
                                                         const std::string& targetPath) {
    const std::string cleanTarget = normalizePath(targetPath);

    return pool.submit([this, cleanTarget]() -> bool {
        if (isProtectedSystemPath(cleanTarget)) {
            OMNI_LOG_ERROR(kFsTag, "Blocked async delete on protected path: %s", cleanTarget.c_str());
            return false;
        }
        if (m_opActive.exchange(true, std::memory_order_acq_rel)) {
            return false;
        }
        m_cancelRequested.store(false, std::memory_order_release);

        auto startPayload = std::make_shared<omnilib::core::StringEventPayload>("delete", cleanTarget);
        omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::FileOperationStarted, startPayload);

        const bool ok = deleteRecursiveInternal(cleanTarget);
        emitProgressEvent("delete", cleanTarget, ok ? 1 : 0, 1, true);

        m_opActive.store(false, std::memory_order_release);
        refreshAllPanes();
        return ok;
    });
}

void FileManager::requestCancelActiveOperation() {
    m_cancelRequested.store(true, std::memory_order_release);
}

bool FileManager::isOperationActive() const {
    return m_opActive.load(std::memory_order_acquire);
}

} // namespace omnilib::fs
