#pragma once

#include "core/ThreadPool.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::fs {

enum class PaneSide : std::uint8_t {
    Left  = 0,
    Right = 1
};

struct FileEntry {
    std::string name;
    std::string full_path;
    bool is_dir{false};
    std::uint64_t size_bytes{0};
    std::uint64_t modified_time{0};
    std::uint32_t permissions{0};
};

struct StorageDeviceInfo {
    std::string mount_path;
    std::string label;
    bool mounted{false};
    std::uint64_t total_bytes{0};
    std::uint64_t free_bytes{0};
};

struct PaneState {
    std::string current_path{"/dev_hdd0"};
    std::vector<FileEntry> entries;
    std::size_t selected_index{0};
    std::size_t scroll_offset{0};
    bool sort_dirs_first{true};
    std::string last_error;
};

struct FileOpProgress {
    std::string operation;
    std::string current_file;
    std::uint64_t bytes_done{0};
    std::uint64_t bytes_total{0};
    std::size_t items_done{0};
    std::size_t items_total{0};
    float percent{0.0f};
};

class FileManager final {
public:
    static constexpr std::size_t kIoBufferBytes = 64ULL * 1024ULL; // 64 KB buffer for PS3 RAM safety

    FileManager();
    ~FileManager();

    FileManager(const FileManager&) = delete;
    FileManager& operator=(const FileManager&) = delete;
    FileManager(FileManager&&) = delete;
    FileManager& operator=(FileManager&&) = delete;

    bool initialize(std::string leftInitialPath = "/dev_hdd0",
                    std::string rightInitialPath = "/dev_usb000");

    // Storage device discovery (/dev_hdd0, /dev_usb000..002, /dev_bdvd)
    std::vector<StorageDeviceInfo> detectStorageDevices() const;

    // Dual-Pane navigation
    bool navigateTo(PaneSide side, const std::string& path);
    bool navigateUp(PaneSide side);
    bool refreshPane(PaneSide side);
    void refreshAllPanes();
    void setSelection(PaneSide side, std::size_t index);
    PaneState getPaneSnapshot(PaneSide side) const;

    // Basic synchronous sysFs operations
    bool createDirectory(const std::string& path);
    bool renameEntry(const std::string& oldPath, const std::string& newPath);
    bool setPermissions(const std::string& path, std::uint32_t mode);
    bool deleteEntryRecursive(const std::string& path);

    // Background recursive copy / move / delete via ThreadPool with EventBus progress & cancellation
    omnilib::core::TaskFuture<bool> copyAsync(omnilib::core::ThreadPool& pool,
                                              const std::string& sourcePath,
                                              const std::string& destDir,
                                              bool reassembleFat32Splits = true);

    omnilib::core::TaskFuture<bool> moveAsync(omnilib::core::ThreadPool& pool,
                                              const std::string& sourcePath,
                                              const std::string& destDir,
                                              bool reassembleFat32Splits = true);

    omnilib::core::TaskFuture<bool> deleteAsync(omnilib::core::ThreadPool& pool,
                                                const std::string& targetPath);

    void requestCancelActiveOperation();
    bool isOperationActive() const;

    // FAT32 split (.66600, .66601...) detection and reassembly
    static bool isFat32SplitFirstPart(const std::string& filename) noexcept;
    static std::string stripFat32SplitSuffix(const std::string& filename);
    bool reassembleFat32SplitFile(const std::string& firstPartPath,
                                  const std::string& destDir,
                                  const std::atomic<bool>* cancelFlag = nullptr);

    // Protected path safety check (blocks deleting /dev_flash, /dev_blind, /dev_bdvd, /dev_hdd0 root)
    static bool isProtectedSystemPath(const std::string& path) noexcept;
    static bool listDirectory(const std::string& dirPath, std::vector<FileEntry>& outEntries, bool sortDirsFirst = true);
    static bool statPath(const std::string& path, FileEntry& outEntry);
    static std::string joinPath(const std::string& base, const std::string& child);
    static std::string parentPath(const std::string& path);
    static std::string baseName(const std::string& path);

private:
    void lockMutex() const;
    void unlockMutex() const;

    bool copyRecursiveInternal(const std::string& sourcePath,
                               const std::string& destPath,
                               bool reassembleSplits,
                               std::uint64_t& bytesDone,
                               std::uint64_t bytesTotal,
                               std::size_t& itemsDone,
                               std::size_t itemsTotal);

    bool copySingleFile(const std::string& srcFile,
                        const std::string& dstFile,
                        std::uint64_t& bytesDone,
                        std::uint64_t bytesTotal);

    bool deleteRecursiveInternal(const std::string& path);

    static bool calculateTreeStats(const std::string& path,
                                   std::uint64_t& outBytes,
                                   std::size_t& outItems);
    static void emitProgressEvent(const std::string& op,
                                  const std::string& currentFile,
                                  std::uint64_t bytesDone,
                                  std::uint64_t bytesTotal,
                                  bool completed = false);
    static std::string normalizePath(const std::string& path);
    static bool queryDeviceSpace(const std::string& mountPath,
                                 std::uint64_t& outTotal,
                                 std::uint64_t& outFree);

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    PaneState m_leftPane;
    PaneState m_rightPane;
    std::atomic<bool> m_opActive{false};
    std::atomic<bool> m_cancelRequested{false};
};

} // namespace omnilib::fs
