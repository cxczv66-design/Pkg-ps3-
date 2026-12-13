#pragma once

#include "core/ThreadPool.hpp"
#include "store/CatalogTypes.hpp"

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::network {

enum class DownloadState : std::uint8_t {
    QUEUED      = 0,
    DOWNLOADING = 1,
    PAUSED      = 2,
    VERIFYING   = 3,
    SPLITTING   = 4,
    COMPLETED   = 5,
    FAILED      = 6
};

struct DownloadRequest {
    std::string item_id;
    std::string title;
    std::string title_id;
    std::string version;
    std::string download_url;
    std::vector<std::string> mirror_urls;
    std::string destination_path;
    std::string expected_sha256;
    std::uint64_t expected_size_bytes{0};
    bool verify_pkg_header{true};
    bool split_for_fat32{false};
};

struct DownloadTask {
    std::string task_id;
    std::string item_id;
    std::string title;
    std::string title_id;
    std::string version;

    std::string primary_url;
    std::vector<std::string> mirror_urls;
    std::size_t active_url_index{0};

    std::string destination_path;
    std::string part_file_path;
    std::string expected_sha256;

    DownloadState state{DownloadState::QUEUED};
    std::uint64_t bytes_downloaded{0};
    std::uint64_t total_bytes{0};
    double speed_bps{0.0};
    float progress_percent{0.0f};
    std::uint32_t eta_seconds{0};

    std::uint8_t retry_count{0};
    std::uint8_t max_retries{3};
    bool verify_pkg_header{true};
    bool split_for_fat32{false};
    std::string error_message;

    std::uint64_t created_at{0};
    std::uint64_t completed_at{0};
};

class DownloadManager final {
public:
    static constexpr std::uint32_t kProgressThrottleMs = 250;
    static constexpr std::uint8_t kMaxRetriesPerUrl    = 3;
    static constexpr std::size_t kIoBufferBytes        = 64ULL * 1024ULL; // 64 KB buffer

    explicit DownloadManager(omnilib::core::ThreadPool& threadPool);
    ~DownloadManager();

    DownloadManager(const DownloadManager&) = delete;
    DownloadManager& operator=(const DownloadManager&) = delete;
    DownloadManager(DownloadManager&&) = delete;
    DownloadManager& operator=(DownloadManager&&) = delete;

    void shutdown();

    std::string enqueue(const DownloadRequest& request);
    std::string enqueueCatalogItem(const omnilib::store::CatalogItem& item,
                                   const std::string& destinationDir = "");

    bool pauseTask(const std::string& taskId);
    bool resumeTask(const std::string& taskId);
    bool cancelTask(const std::string& taskId, bool removePartialFile = true);
    bool retryTask(const std::string& taskId);
    void clearFinished();

    std::vector<DownloadTask> getQueueSnapshot() const;
    bool getTaskSnapshot(const std::string& taskId, DownloadTask& outTask) const;
    std::size_t activeDownloadCount() const;
    std::size_t queuedCount() const;

    static const char* stateToString(DownloadState state) noexcept;

private:
    struct TaskControl {
        std::atomic<bool> pauseRequested{false};
        std::atomic<bool> cancelRequested{false};
    };

    struct ManagedEntry {
        DownloadTask task;
        std::shared_ptr<TaskControl> control;
    };

    void lockMutex() const;
    void unlockMutex() const;

    void pumpQueue();
    void executeTask(const std::string& taskId, std::shared_ptr<TaskControl> control);

    bool downloadWithFailover(const std::string& taskId,
                              const std::shared_ptr<TaskControl>& control,
                              DownloadTask& workingCopy);
    bool performCurlTransfer(const std::string& taskId,
                             const std::string& url,
                             const std::shared_ptr<TaskControl>& control,
                             DownloadTask& workingCopy,
                             bool& outPaused,
                             bool& outCancelled,
                             std::string& outError);

    bool verifyDownloadedFile(DownloadTask& workingCopy, std::string& outError);
    bool splitFileForFat32(DownloadTask& workingCopy,
                           const std::shared_ptr<TaskControl>& control,
                           std::string& outError);

    void updateTaskProgress(const std::string& taskId,
                            std::uint64_t bytesDone,
                            std::uint64_t totalBytes,
                            double speedBps,
                            float percent,
                            std::uint32_t etaSec,
                            bool forceEmitEvent);

    void setTaskState(const std::string& taskId,
                      DownloadState nextState,
                      const std::string& errorMsg = "");

    static std::string buildDestinationPath(const omnilib::store::CatalogItem& item,
                                            const std::string& dir);
    static std::string sanitizeFilename(const std::string& raw);
    static bool computeFileSha256Hex(const std::string& filePath, std::string& outHex);
    static bool getFileSize(const std::string& filePath, std::uint64_t& outSize);
    static bool renameFileAtomic(const std::string& fromPath, const std::string& toPath);
    static void removeFileIfExists(const std::string& filePath);
    static void ensureParentDirectory(const std::string& filePath);
    static std::uint64_t currentTimeMs() noexcept;
    static std::uint64_t currentEpochSeconds() noexcept;

    omnilib::core::ThreadPool& m_threadPool;

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    std::deque<ManagedEntry> m_queue;
    std::size_t m_activeWorkers{0};
    std::uint64_t m_nextTaskSeq{1};
    bool m_shuttingDown{false};
};

} // namespace omnilib::network
