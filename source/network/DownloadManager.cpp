#include "network/DownloadManager.hpp"
#include "core/ConfigManager.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"
#include "store/PkgInspector.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <stdio.h>

#include <curl/curl.h>
#include <mbedtls/sha256.h>

#ifdef __lv2ppu__
#include <lv2/sysfs.h>
#include <sys/file.h>
#include <sys/systime.h>
#include <unistd.h>
#else
#include <chrono>
#include <sys/stat.h>
#include <thread>
#endif

namespace omnilib::network {

namespace {

constexpr const char* kDlTag = "DownloadManager";

bool equalsIgnoreCase(const std::string& a, const std::string& b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool endsWithIgnoreCase(const std::string& str, const std::string& suffix) noexcept {
    if (str.size() < suffix.size()) {
        return false;
    }
    const std::size_t offset = str.size() - suffix.size();
    for (std::size_t i = 0; i < suffix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(str[offset + i])) !=
            std::tolower(static_cast<unsigned char>(suffix[i]))) {
            return false;
        }
    }
    return true;
}

void sleepMilliseconds(std::uint32_t ms) noexcept {
#ifdef __lv2ppu__
    usleep(static_cast<useconds_t>(ms) * 1000U);
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#endif
}

struct FileSink {
#ifdef __lv2ppu__
    s32 fd{-1};
#else
    FILE* fp{nullptr};
#endif
    bool openForAppend(const std::string& path, bool truncateExisting) {
        close();
#ifdef __lv2ppu__
        const s32 flags = truncateExisting
            ? (SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC)
            : (SYS_O_WRONLY | SYS_O_CREAT | SYS_O_APPEND);
        if (sysFsOpen(path.c_str(), flags, &fd, nullptr, 0) != 0) {
            fd = -1;
            return false;
        }
        sysFsChmod(path.c_str(), 0666);
        return true;
#else
        fp = std::fopen(path.c_str(), truncateExisting ? "wb" : "ab");
        return fp != nullptr;
#endif
    }

    bool write(const void* data, std::size_t bytes) {
#ifdef __lv2ppu__
        if (fd < 0) return false;
        const auto* ptr = static_cast<const std::uint8_t*>(data);
        std::size_t writtenTotal = 0;
        while (writtenTotal < bytes) {
            u64 chunk = 0;
            const s32 ret = sysFsWrite(fd, ptr + writtenTotal,
                                       static_cast<u64>(bytes - writtenTotal), &chunk);
            if (ret != 0 || chunk == 0) {
                return false;
            }
            writtenTotal += static_cast<std::size_t>(chunk);
        }
        return true;
#else
        if (fp == nullptr) return false;
        return std::fwrite(data, 1, bytes, fp) == bytes;
#endif
    }

    void close() {
#ifdef __lv2ppu__
        if (fd >= 0) {
            sysFsClose(fd);
            fd = -1;
        }
#else
        if (fp != nullptr) {
            std::fflush(fp);
            std::fclose(fp);
            fp = nullptr;
        }
#endif
    }

    ~FileSink() {
        close();
    }
};

struct TransferState {
    DownloadManager* manager{nullptr};
    std::string taskId;
    FileSink* sink{nullptr};
    std::function<bool()> isAborted;
    std::function<void(std::uint64_t, std::uint64_t, double, float, std::uint32_t, bool)> onProgress;

    std::uint64_t resumeOffset{0};
    std::uint64_t writtenThisSession{0};
    std::uint64_t totalExpected{0};
    std::uint64_t lastEmitTimeMs{0};
    std::uint64_t speedWindowStartMs{0};
    std::uint64_t speedWindowStartBytes{0};
    double smoothedSpeedBps{0.0};
    bool writeError{false};
    bool checkedHttpStatus{false};
    bool restartFromZero{false};
};

size_t curlWriteSinkCallback(void* ptr, size_t size, size_t nmemb, void* userdata) {
    const std::size_t bytes = size * nmemb;
    auto* st = static_cast<TransferState*>(userdata);
    if (st == nullptr || st->sink == nullptr) {
        return 0;
    }
    if (st->isAborted && st->isAborted()) {
        return 0;
    }
    if (!st->sink->write(ptr, bytes)) {
        st->writeError = true;
        return 0;
    }
    st->writtenThisSession += bytes;
    return bytes;
}

int curlProgressCallback(void* clientp,
                         curl_off_t dltotal,
                         curl_off_t dlnow,
                         curl_off_t ultotal,
                         curl_off_t ulnow) {
    (void)ultotal;
    (void)ulnow;

    auto* st = static_cast<TransferState*>(clientp);
    if (st == nullptr) {
        return 0;
    }
    if (st->isAborted && st->isAborted()) {
        return 1; // Abort transfer cleanly for pause/cancel
    }

    const std::uint64_t nowMs = []() noexcept -> std::uint64_t {
#ifdef __lv2ppu__
        u64 sec = 0;
        u64 nsec = 0;
        sysGetCurrentTime(&sec, &nsec);
        return static_cast<std::uint64_t>(sec) * 1000ULL + static_cast<std::uint64_t>(nsec / 1000000ULL);
#else
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(now).count()
        );
#endif
    }();

    const std::uint64_t currentDownloaded = st->resumeOffset + static_cast<std::uint64_t>(std::max<curl_off_t>(0, dlnow));
    std::uint64_t totalBytes = st->totalExpected;
    if (dltotal > 0) {
        totalBytes = st->resumeOffset + static_cast<std::uint64_t>(dltotal);
        st->totalExpected = totalBytes;
    }

    if (st->speedWindowStartMs == 0) {
        st->speedWindowStartMs = nowMs;
        st->speedWindowStartBytes = currentDownloaded;
    }

    const std::uint64_t elapsedMs = (nowMs > st->speedWindowStartMs) ? (nowMs - st->speedWindowStartMs) : 0;
    if (elapsedMs >= 500ULL) {
        const std::uint64_t deltaBytes = (currentDownloaded >= st->speedWindowStartBytes)
            ? (currentDownloaded - st->speedWindowStartBytes)
            : 0;
        const double instantBps = (static_cast<double>(deltaBytes) * 1000.0) / static_cast<double>(elapsedMs);
        st->smoothedSpeedBps = (st->smoothedSpeedBps <= 0.0)
            ? instantBps
            : (0.35 * instantBps + 0.65 * st->smoothedSpeedBps);
        st->speedWindowStartMs = nowMs;
        st->speedWindowStartBytes = currentDownloaded;
    }

    // Throttle EventBus emission every 250ms to avoid flooding the 60FPS UI
    if (nowMs - st->lastEmitTimeMs >= DownloadManager::kProgressThrottleMs) {
        st->lastEmitTimeMs = nowMs;

        float pct = 0.0f;
        std::uint32_t etaSec = 0;
        if (totalBytes > 0) {
            pct = static_cast<float>((static_cast<double>(currentDownloaded) * 100.0) / static_cast<double>(totalBytes));
            pct = std::clamp(pct, 0.0f, 100.0f);
            if (st->smoothedSpeedBps > 1.0 && totalBytes > currentDownloaded) {
                etaSec = static_cast<std::uint32_t>(
                    static_cast<double>(totalBytes - currentDownloaded) / st->smoothedSpeedBps
                );
            }
        }

        if (st->onProgress) {
            st->onProgress(currentDownloaded, totalBytes, st->smoothedSpeedBps, pct, etaSec, true);
        }
    }

    return 0;
}

} // namespace

DownloadManager::DownloadManager(omnilib::core::ThreadPool& threadPool)
    : m_threadPool(threadPool) {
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

DownloadManager::~DownloadManager() {
    shutdown();
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void DownloadManager::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void DownloadManager::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

const char* DownloadManager::stateToString(DownloadState state) noexcept {
    switch (state) {
        case DownloadState::QUEUED:      return "QUEUED";
        case DownloadState::DOWNLOADING: return "DOWNLOADING";
        case DownloadState::PAUSED:      return "PAUSED";
        case DownloadState::VERIFYING:   return "VERIFYING";
        case DownloadState::SPLITTING:   return "SPLITTING";
        case DownloadState::COMPLETED:   return "COMPLETED";
        case DownloadState::FAILED:      return "FAILED";
    }
    return "QUEUED";
}

std::uint64_t DownloadManager::currentTimeMs() noexcept {
#ifdef __lv2ppu__
    u64 sec = 0;
    u64 nsec = 0;
    sysGetCurrentTime(&sec, &nsec);
    return static_cast<std::uint64_t>(sec) * 1000ULL + static_cast<std::uint64_t>(nsec / 1000000ULL);
#else
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count()
    );
#endif
}

std::uint64_t DownloadManager::currentEpochSeconds() noexcept {
#ifdef __lv2ppu__
    u64 sec = 0;
    u64 nsec = 0;
    sysGetCurrentTime(&sec, &nsec);
    return static_cast<std::uint64_t>(sec);
#else
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(now).count()
    );
#endif
}

void DownloadManager::ensureParentDirectory(const std::string& filePath) {
    const std::size_t slash = filePath.find_last_of('/');
    if (slash == std::string::npos || slash == 0) {
        return;
    }
    const std::string dirPath = filePath.substr(0, slash);
    std::string acc;
    acc.reserve(dirPath.size());
    for (char ch : dirPath) {
        acc.push_back(ch);
        if (ch == '/' && acc.size() > 1) {
#ifdef __lv2ppu__
            sysFsMkdir(acc.c_str(), 0777);
#else
            mkdir(acc.c_str(), 0777);
#endif
        }
    }
#ifdef __lv2ppu__
    sysFsMkdir(dirPath.c_str(), 0777);
#else
    mkdir(dirPath.c_str(), 0777);
#endif
}

bool DownloadManager::getFileSize(const std::string& filePath, std::uint64_t& outSize) {
    outSize = 0;
#ifdef __lv2ppu__
    sysFSStat st{};
    if (sysFsStat(filePath.c_str(), &st) != 0) {
        return false;
    }
    outSize = static_cast<std::uint64_t>(st.st_size);
    return true;
#else
    struct stat st{};
    if (stat(filePath.c_str(), &st) != 0 || st.st_size < 0) {
        return false;
    }
    outSize = static_cast<std::uint64_t>(st.st_size);
    return true;
#endif
}

bool DownloadManager::renameFileAtomic(const std::string& fromPath, const std::string& toPath) {
    removeFileIfExists(toPath);
#ifdef __lv2ppu__
    return sysLv2FsRename(fromPath.c_str(), toPath.c_str()) == 0;
#else
    return std::rename(fromPath.c_str(), toPath.c_str()) == 0;
#endif
}

void DownloadManager::removeFileIfExists(const std::string& filePath) {
    if (filePath.empty()) {
        return;
    }
#ifdef __lv2ppu__
    sysFsUnlink(filePath.c_str());
#else
    std::remove(filePath.c_str());
#endif
}

std::string DownloadManager::sanitizeFilename(const std::string& raw) {
    std::string clean;
    clean.reserve(raw.size());
    for (unsigned char ch : raw) {
        if (std::isalnum(ch) != 0 || ch == '-' || ch == '_' || ch == '.') {
            clean.push_back(static_cast<char>(ch));
        } else if (ch == ' ') {
            clean.push_back('_');
        }
    }
    if (clean.empty()) {
        clean = "package.pkg";
    }
    return clean;
}

std::string DownloadManager::buildDestinationPath(const omnilib::store::CatalogItem& item,
                                                  const std::string& dir) {
    std::string baseDir = dir;
    if (baseDir.empty()) {
        baseDir = omnilib::core::ConfigManager::instance().getSnapshot().downloadDir;
    }
    if (!baseDir.empty() && baseDir.back() == '/') {
        baseDir.pop_back();
    }

    std::string fileName = !item.title_id.empty()
        ? sanitizeFilename(item.title_id + "_" + item.title + "_" + item.version)
        : sanitizeFilename(item.title + "_" + item.version);

    if (!endsWithIgnoreCase(fileName, ".pkg") && !endsWithIgnoreCase(fileName, ".zip")) {
        fileName.append(".pkg");
    }
    return baseDir + "/" + fileName;
}

bool DownloadManager::computeFileSha256Hex(const std::string& filePath, std::string& outHex) {
    outHex.clear();
    std::vector<std::uint8_t> buffer(kIoBufferBytes);

    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
#if defined(MBEDTLS_VERSION_MAJOR) && MBEDTLS_VERSION_MAJOR >= 3
    if (mbedtls_sha256_starts(&ctx, 0) != 0) {
        mbedtls_sha256_free(&ctx);
        return false;
    }
#else
    mbedtls_sha256_starts(&ctx, 0);
#endif

#ifdef __lv2ppu__
    s32 fd = -1;
    if (sysFsOpen(filePath.c_str(), SYS_O_RDONLY, &fd, nullptr, 0) != 0) {
        mbedtls_sha256_free(&ctx);
        return false;
    }
    while (true) {
        u64 bytesRead = 0;
        const s32 ret = sysFsRead(fd, buffer.data(), static_cast<u64>(buffer.size()), &bytesRead);
        if (ret != 0) {
            sysFsClose(fd);
            mbedtls_sha256_free(&ctx);
            return false;
        }
        if (bytesRead == 0) {
            break;
        }
        mbedtls_sha256_update(&ctx, buffer.data(), static_cast<std::size_t>(bytesRead));
    }
    sysFsClose(fd);
#else
    FILE* fp = std::fopen(filePath.c_str(), "rb");
    if (fp == nullptr) {
        mbedtls_sha256_free(&ctx);
        return false;
    }
    while (true) {
        const std::size_t bytesRead = std::fread(buffer.data(), 1, buffer.size(), fp);
        if (bytesRead > 0) {
            mbedtls_sha256_update(&ctx, buffer.data(), bytesRead);
        }
        if (bytesRead < buffer.size()) {
            if (std::ferror(fp) != 0) {
                std::fclose(fp);
                mbedtls_sha256_free(&ctx);
                return false;
            }
            break;
        }
    }
    std::fclose(fp);
#endif

    std::array<std::uint8_t, 32> digest{};
    mbedtls_sha256_finish(&ctx, digest.data());
    mbedtls_sha256_free(&ctx);

    static constexpr char kHexDigits[] = "0123456789abcdef";
    outHex.reserve(64);
    for (std::uint8_t byte : digest) {
        outHex.push_back(kHexDigits[(byte >> 4U) & 0x0FU]);
        outHex.push_back(kHexDigits[byte & 0x0FU]);
    }
    return true;
}

void DownloadManager::shutdown() {
    lockMutex();
    m_shuttingDown = true;
    for (auto& entry : m_queue) {
        if (entry.control) {
            entry.control->pauseRequested.store(true, std::memory_order_release);
        }
    }
    unlockMutex();

    // Wait briefly for active download workers to exit cleanly before ThreadPool teardown
    for (int i = 0; i < 100; ++i) {
        if (activeDownloadCount() == 0) {
            break;
        }
        sleepMilliseconds(25);
    }
}

std::string DownloadManager::enqueue(const DownloadRequest& request) {
    if (request.download_url.empty() || request.destination_path.empty()) {
        return {};
    }

    ManagedEntry entry;
    entry.control = std::make_shared<TaskControl>();

    lockMutex();
    if (m_shuttingDown) {
        unlockMutex();
        return {};
    }

    char idBuf[32]{};
    snprintf(idBuf, sizeof(idBuf), "dl_%06llu", static_cast<unsigned long long>(m_nextTaskSeq++));

    DownloadTask& task = entry.task;
    task.task_id            = idBuf;
    task.item_id            = request.item_id;
    task.title              = request.title.empty() ? request.destination_path : request.title;
    task.title_id           = request.title_id;
    task.version            = request.version;
    task.primary_url        = request.download_url;
    task.mirror_urls        = request.mirror_urls;
    task.destination_path   = request.destination_path;
    task.part_file_path     = request.destination_path + ".part";
    task.expected_sha256    = request.expected_sha256;
    task.total_bytes        = request.expected_size_bytes;
    task.state              = DownloadState::QUEUED;
    task.max_retries        = kMaxRetriesPerUrl;
    task.verify_pkg_header  = request.verify_pkg_header;
    task.split_for_fat32    = request.split_for_fat32 ||
                              (request.destination_path.rfind("/dev_usb", 0) == 0);
    task.created_at         = currentEpochSeconds();

    const std::string createdId = task.task_id;
    const std::string titleCopy = task.title;
    m_queue.push_back(std::move(entry));
    unlockMutex();

    auto payload = std::make_shared<omnilib::core::ProgressEventPayload>();
    payload->taskId = createdId;
    payload->title = titleCopy;
    payload->stateLabel = stateToString(DownloadState::QUEUED);
    payload->bytesTotal = request.expected_size_bytes;
    omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::DownloadQueued, payload);

    OMNI_LOG_INFO(kDlTag, "Queued [%s] %s -> %s",
                  createdId.c_str(), titleCopy.c_str(), request.destination_path.c_str());

    pumpQueue();
    return createdId;
}

std::string DownloadManager::enqueueCatalogItem(const omnilib::store::CatalogItem& item,
                                                const std::string& destinationDir) {
    DownloadRequest req;
    req.item_id             = item.id;
    req.title               = item.title;
    req.title_id            = item.title_id;
    req.version             = item.version;
    req.download_url        = item.download_url;
    req.mirror_urls         = item.mirror_urls;
    req.destination_path    = buildDestinationPath(item, destinationDir);
    req.expected_sha256     = item.sha256;
    req.expected_size_bytes = item.size_bytes;
    req.verify_pkg_header   = endsWithIgnoreCase(req.destination_path, ".pkg");
    req.split_for_fat32     = (req.destination_path.rfind("/dev_usb", 0) == 0);
    return enqueue(req);
}

bool DownloadManager::pauseTask(const std::string& taskId) {
    bool found = false;
    lockMutex();
    for (auto& entry : m_queue) {
        if (entry.task.task_id == taskId) {
            if (entry.task.state == DownloadState::QUEUED) {
                entry.task.state = DownloadState::PAUSED;
                entry.task.speed_bps = 0.0;
                entry.task.eta_seconds = 0;
                found = true;
            } else if (entry.task.state == DownloadState::DOWNLOADING) {
                entry.control->pauseRequested.store(true, std::memory_order_release);
                found = true;
            }
            break;
        }
    }
    unlockMutex();

    if (found) {
        auto payload = std::make_shared<omnilib::core::ProgressEventPayload>();
        payload->taskId = taskId;
        payload->stateLabel = stateToString(DownloadState::PAUSED);
        omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::DownloadPaused, payload);
        OMNI_LOG_INFO(kDlTag, "Pause requested for %s", taskId.c_str());
    }
    return found;
}

bool DownloadManager::resumeTask(const std::string& taskId) {
    bool resumed = false;
    lockMutex();
    for (auto& entry : m_queue) {
        if (entry.task.task_id == taskId && entry.task.state == DownloadState::PAUSED) {
            entry.control->pauseRequested.store(false, std::memory_order_release);
            entry.control->cancelRequested.store(false, std::memory_order_release);
            entry.task.state = DownloadState::QUEUED;
            entry.task.error_message.clear();
            resumed = true;
            break;
        }
    }
    unlockMutex();

    if (resumed) {
        OMNI_LOG_INFO(kDlTag, "Resumed %s", taskId.c_str());
        pumpQueue();
    }
    return resumed;
}

bool DownloadManager::retryTask(const std::string& taskId) {
    bool retried = false;
    lockMutex();
    for (auto& entry : m_queue) {
        if (entry.task.task_id == taskId && entry.task.state == DownloadState::FAILED) {
            entry.control->pauseRequested.store(false, std::memory_order_release);
            entry.control->cancelRequested.store(false, std::memory_order_release);
            entry.task.state = DownloadState::QUEUED;
            entry.task.retry_count = 0;
            entry.task.active_url_index = 0;
            entry.task.error_message.clear();
            retried = true;
            break;
        }
    }
    unlockMutex();

    if (retried) {
        OMNI_LOG_INFO(kDlTag, "Retrying %s", taskId.c_str());
        pumpQueue();
    }
    return retried;
}

bool DownloadManager::cancelTask(const std::string& taskId, bool removePartialFile) {
    std::string partPath;
    bool removedImmediately = false;
    bool markedActive = false;

    lockMutex();
    for (auto it = m_queue.begin(); it != m_queue.end(); ++it) {
        if (it->task.task_id == taskId) {
            partPath = it->task.part_file_path;
            if (it->task.state == DownloadState::DOWNLOADING ||
                it->task.state == DownloadState::VERIFYING ||
                it->task.state == DownloadState::SPLITTING) {
                it->control->cancelRequested.store(true, std::memory_order_release);
                markedActive = true;
            } else {
                m_queue.erase(it);
                removedImmediately = true;
            }
            break;
        }
    }
    unlockMutex();

    if (removedImmediately && removePartialFile) {
        removeFileIfExists(partPath);
    }
    return removedImmediately || markedActive;
}

void DownloadManager::clearFinished() {
    lockMutex();
    m_queue.erase(
        std::remove_if(m_queue.begin(), m_queue.end(), [](const ManagedEntry& entry) {
            return entry.task.state == DownloadState::COMPLETED ||
                   entry.task.state == DownloadState::FAILED;
        }),
        m_queue.end()
    );
    unlockMutex();
}

std::vector<DownloadTask> DownloadManager::getQueueSnapshot() const {
    lockMutex();
    std::vector<DownloadTask> out;
    out.reserve(m_queue.size());
    for (const auto& entry : m_queue) {
        out.push_back(entry.task);
    }
    unlockMutex();
    return out;
}

bool DownloadManager::getTaskSnapshot(const std::string& taskId, DownloadTask& outTask) const {
    lockMutex();
    for (const auto& entry : m_queue) {
        if (entry.task.task_id == taskId) {
            outTask = entry.task;
            unlockMutex();
            return true;
        }
    }
    unlockMutex();
    return false;
}

std::size_t DownloadManager::activeDownloadCount() const {
    lockMutex();
    const std::size_t active = m_activeWorkers;
    unlockMutex();
    return active;
}

std::size_t DownloadManager::queuedCount() const {
    lockMutex();
    std::size_t count = 0;
    for (const auto& entry : m_queue) {
        if (entry.task.state == DownloadState::QUEUED) {
            ++count;
        }
    }
    unlockMutex();
    return count;
}

void DownloadManager::pumpQueue() {
    const std::uint8_t maxConcurrent = std::max<std::uint8_t>(
        1,
        omnilib::core::ConfigManager::instance().getSnapshot().maxConcurrentDownloads
    );

    std::vector<std::pair<std::string, std::shared_ptr<TaskControl>>> toStart;

    lockMutex();
    if (m_shuttingDown) {
        unlockMutex();
        return;
    }

    for (auto& entry : m_queue) {
        if (m_activeWorkers >= maxConcurrent) {
            break;
        }
        if (entry.task.state == DownloadState::QUEUED) {
            entry.control->pauseRequested.store(false, std::memory_order_release);
            entry.control->cancelRequested.store(false, std::memory_order_release);
            entry.task.state = DownloadState::DOWNLOADING;
            ++m_activeWorkers;
            toStart.emplace_back(entry.task.task_id, entry.control);
        }
    }
    unlockMutex();

    for (auto& pair : toStart) {
        const std::string taskId = std::move(pair.first);
        std::shared_ptr<TaskControl> ctrl = std::move(pair.second);
        const bool submitted = m_threadPool.enqueueDetached([this, taskId, ctrl]() {
            executeTask(taskId, ctrl);
        });
        if (!submitted) {
            lockMutex();
            if (m_activeWorkers > 0) {
                --m_activeWorkers;
            }
            for (auto& entry : m_queue) {
                if (entry.task.task_id == taskId) {
                    entry.task.state = DownloadState::QUEUED;
                    break;
                }
            }
            unlockMutex();
            break;
        }
    }
}

void DownloadManager::updateTaskProgress(const std::string& taskId,
                                         std::uint64_t bytesDone,
                                         std::uint64_t totalBytes,
                                         double speedBps,
                                         float percent,
                                         std::uint32_t etaSec,
                                         bool forceEmitEvent) {
    std::string titleCopy;
    DownloadState currentState = DownloadState::DOWNLOADING;

    lockMutex();
    for (auto& entry : m_queue) {
        if (entry.task.task_id == taskId) {
            entry.task.bytes_downloaded = bytesDone;
            if (totalBytes > 0) {
                entry.task.total_bytes = totalBytes;
            }
            entry.task.speed_bps = speedBps;
            entry.task.progress_percent = percent;
            entry.task.eta_seconds = etaSec;
            titleCopy = entry.task.title;
            currentState = entry.task.state;
            break;
        }
    }
    unlockMutex();

    if (forceEmitEvent) {
        auto payload = std::make_shared<omnilib::core::ProgressEventPayload>();
        payload->taskId = taskId;
        payload->title = std::move(titleCopy);
        payload->stateLabel = stateToString(currentState);
        payload->bytesDone = bytesDone;
        payload->bytesTotal = totalBytes;
        payload->speedBps = speedBps;
        payload->speedKbps = static_cast<float>(speedBps / 1024.0);
        payload->progressPercent = percent;
        payload->etaSeconds = etaSec;
        omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::DownloadProgress, payload);
    }
}

void DownloadManager::setTaskState(const std::string& taskId,
                                   DownloadState nextState,
                                   const std::string& errorMsg) {
    std::string titleCopy;
    std::uint64_t bytesDone = 0;
    std::uint64_t bytesTotal = 0;

    lockMutex();
    for (auto& entry : m_queue) {
        if (entry.task.task_id == taskId) {
            entry.task.state = nextState;
            entry.task.error_message = errorMsg;
            if (nextState == DownloadState::PAUSED ||
                nextState == DownloadState::COMPLETED ||
                nextState == DownloadState::FAILED) {
                entry.task.speed_bps = 0.0;
                entry.task.eta_seconds = 0;
            }
            if (nextState == DownloadState::COMPLETED) {
                entry.task.progress_percent = 100.0f;
                entry.task.completed_at = currentEpochSeconds();
            }
            titleCopy = entry.task.title;
            bytesDone = entry.task.bytes_downloaded;
            bytesTotal = entry.task.total_bytes;
            break;
        }
    }
    unlockMutex();

    auto payload = std::make_shared<omnilib::core::ProgressEventPayload>();
    payload->taskId = taskId;
    payload->title = std::move(titleCopy);
    payload->stateLabel = stateToString(nextState);
    payload->bytesDone = bytesDone;
    payload->bytesTotal = bytesTotal;
    payload->progressPercent = (nextState == DownloadState::COMPLETED) ? 100.0f : 0.0f;

    if (nextState == DownloadState::PAUSED) {
        omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::DownloadPaused, payload);
    } else if (nextState == DownloadState::COMPLETED) {
        omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::DownloadCompleted, payload);
    } else if (nextState == DownloadState::FAILED) {
        omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::DownloadFailed, payload);
    } else {
        omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::DownloadProgress, payload);
    }
}

bool DownloadManager::performCurlTransfer(const std::string& taskId,
                                          const std::string& url,
                                          const std::shared_ptr<TaskControl>& control,
                                          DownloadTask& workingCopy,
                                          bool& outPaused,
                                          bool& outCancelled,
                                          std::string& outError) {
    outPaused = false;
    outCancelled = false;
    outError.clear();

    ensureParentDirectory(workingCopy.part_file_path);

    std::uint64_t existingPartSize = 0;
    if (!getFileSize(workingCopy.part_file_path, existingPartSize)) {
        existingPartSize = 0;
    }

    FileSink sink;
    if (!sink.openForAppend(workingCopy.part_file_path, existingPartSize == 0)) {
        outError = "Cannot open partial output file: " + workingCopy.part_file_path;
        return false;
    }

    CURL* curl = curl_easy_init();
    if (curl == nullptr) {
        outError = "curl_easy_init failed";
        return false;
    }

    TransferState xferState;
    xferState.manager = this;
    xferState.taskId = taskId;
    xferState.sink = &sink;
    xferState.resumeOffset = existingPartSize;
    xferState.totalExpected = workingCopy.total_bytes;
    xferState.lastEmitTimeMs = currentTimeMs();
    xferState.isAborted = [&control]() -> bool {
        return control->pauseRequested.load(std::memory_order_acquire) ||
               control->cancelRequested.load(std::memory_order_acquire);
    };
    xferState.onProgress = [this, &taskId](std::uint64_t done,
                                           std::uint64_t total,
                                           double bps,
                                           float pct,
                                           std::uint32_t eta,
                                           bool emit) {
        updateTaskProgress(taskId, done, total, bps, pct, eta, emit);
    };

    const auto cfg = omnilib::core::ConfigManager::instance().getSnapshot();

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 6L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 25L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "OmniLibXMBPro/1.0 (PlayStation3; PSL1GHT)");
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &curlWriteSinkCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &xferState);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, &curlProgressCallback);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &xferState);

    if (existingPartSize > 0) {
        curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, static_cast<curl_off_t>(existingPartSize));
    }

    if (cfg.maxDownloadSpeedKbps > 0) {
        const curl_off_t maxBytesPerSec = static_cast<curl_off_t>(cfg.maxDownloadSpeedKbps) * 1024LL;
        curl_easy_setopt(curl, CURLOPT_MAX_RECV_SPEED_LARGE, maxBytesPerSec);
    }

    std::string proxyUserPwd;
    if (cfg.proxy.enabled && !cfg.proxy.host.empty()) {
        curl_easy_setopt(curl, CURLOPT_PROXY, cfg.proxy.host.c_str());
        curl_easy_setopt(curl, CURLOPT_PROXYPORT, static_cast<long>(cfg.proxy.port));
        if (!cfg.proxy.username.empty()) {
            proxyUserPwd = cfg.proxy.username + ":" + cfg.proxy.password;
            curl_easy_setopt(curl, CURLOPT_PROXYUSERPWD, proxyUserPwd.c_str());
        }
    }

    const CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    curl_easy_cleanup(curl);
    sink.close();

    std::uint64_t finalPartSize = 0;
    if (getFileSize(workingCopy.part_file_path, finalPartSize)) {
        workingCopy.bytes_downloaded = finalPartSize;
        if (xferState.totalExpected > 0) {
            workingCopy.total_bytes = xferState.totalExpected;
        }
    }

    if (control->cancelRequested.load(std::memory_order_acquire)) {
        outCancelled = true;
        return false;
    }
    if (control->pauseRequested.load(std::memory_order_acquire)) {
        outPaused = true;
        return false;
    }

    if (xferState.writeError) {
        outError = "Disk write error while saving " + workingCopy.part_file_path;
        return false;
    }

    // If server returned 200 OK instead of 206 Partial Content when resuming, reset partial file once
    if (existingPartSize > 0 && httpCode == 200 && res == CURLE_OK) {
        OMNI_LOG_WARN(kDlTag, "Server ignored Range header (HTTP 200) for %s; restarting cleanly", taskId.c_str());
        removeFileIfExists(workingCopy.part_file_path);
        workingCopy.bytes_downloaded = 0;
        outError = "Server does not support byte-range resume";
        return false;
    }

    // Handle 416 Range Not Satisfiable (often means .part already matches remote file size)
    if (httpCode == 416 && existingPartSize > 0 &&
        workingCopy.total_bytes > 0 && existingPartSize >= workingCopy.total_bytes) {
        return true;
    }

    if (res != CURLE_OK) {
        outError = curl_easy_strerror(res);
        return false;
    }
    if (httpCode >= 400 || httpCode == 0) {
        outError = "HTTP status " + std::to_string(httpCode);
        return false;
    }

    return true;
}

bool DownloadManager::downloadWithFailover(const std::string& taskId,
                                           const std::shared_ptr<TaskControl>& control,
                                           DownloadTask& workingCopy) {
    std::vector<std::string> candidateUrls;
    candidateUrls.reserve(1 + workingCopy.mirror_urls.size());
    candidateUrls.push_back(workingCopy.primary_url);
    for (const auto& mirror : workingCopy.mirror_urls) {
        if (!mirror.empty()) {
            candidateUrls.push_back(mirror);
        }
    }

    for (std::size_t urlIdx = workingCopy.active_url_index; urlIdx < candidateUrls.size(); ++urlIdx) {
        const std::string& url = candidateUrls[urlIdx];
        lockMutex();
        for (auto& entry : m_queue) {
            if (entry.task.task_id == taskId) {
                entry.task.active_url_index = urlIdx;
                break;
            }
        }
        unlockMutex();

        for (std::uint8_t attempt = 1; attempt <= workingCopy.max_retries; ++attempt) {
            lockMutex();
            for (auto& entry : m_queue) {
                if (entry.task.task_id == taskId) {
                    entry.task.retry_count = attempt;
                    break;
                }
            }
            unlockMutex();

            bool paused = false;
            bool cancelled = false;
            std::string err;

            if (performCurlTransfer(taskId, url, control, workingCopy, paused, cancelled, err)) {
                return true;
            }

            if (cancelled) {
                removeFileIfExists(workingCopy.part_file_path);
                lockMutex();
                m_queue.erase(
                    std::remove_if(m_queue.begin(), m_queue.end(),
                                   [&](const ManagedEntry& e) { return e.task.task_id == taskId; }),
                    m_queue.end()
                );
                unlockMutex();
                return false;
            }

            if (paused) {
                const float pct = (workingCopy.total_bytes > 0)
                    ? static_cast<float>((static_cast<double>(workingCopy.bytes_downloaded) * 100.0) /
                                         static_cast<double>(workingCopy.total_bytes))
                    : 0.0f;
                updateTaskProgress(taskId, workingCopy.bytes_downloaded, workingCopy.total_bytes, 0.0, pct, 0, false);
                setTaskState(taskId, DownloadState::PAUSED);
                OMNI_LOG_INFO(kDlTag, "Paused %s at %llu bytes",
                              taskId.c_str(), static_cast<unsigned long long>(workingCopy.bytes_downloaded));
                return false;
            }

            OMNI_LOG_WARN(kDlTag, "Attempt %u/%u failed on URL[%u] for %s: %s",
                          static_cast<unsigned int>(attempt),
                          static_cast<unsigned int>(workingCopy.max_retries),
                          static_cast<unsigned int>(urlIdx),
                          taskId.c_str(),
                          err.c_str());

            workingCopy.error_message = err;

            if (attempt < workingCopy.max_retries) {
                sleepMilliseconds(attempt * 1000U);
            }
        }

        if (urlIdx + 1 < candidateUrls.size()) {
            OMNI_LOG_INFO(kDlTag, "Switching to mirror[%u] for %s",
                          static_cast<unsigned int>(urlIdx + 1), taskId.c_str());
        }
    }

    setTaskState(taskId, DownloadState::FAILED,
                 workingCopy.error_message.empty() ? "All download mirrors failed" : workingCopy.error_message);
    return false;
}

bool DownloadManager::verifyDownloadedFile(DownloadTask& workingCopy, std::string& outError) {
    if (!workingCopy.expected_sha256.empty()) {
        std::string actualSha;
        if (!computeFileSha256Hex(workingCopy.part_file_path, actualSha)) {
            outError = "Failed to compute SHA-256 checksum";
            return false;
        }
        if (!equalsIgnoreCase(actualSha, workingCopy.expected_sha256)) {
            outError = "SHA-256 mismatch (expected " + workingCopy.expected_sha256 + ", got " + actualSha + ")";
            return false;
        }
        OMNI_LOG_INFO(kDlTag, "SHA-256 verified for %s", workingCopy.task_id.c_str());
    }

    if (workingCopy.verify_pkg_header && endsWithIgnoreCase(workingCopy.destination_path, ".pkg")) {
        const auto pkgInfo = omnilib::store::PkgInspector::inspectFile(workingCopy.part_file_path);
        if (!pkgInfo.validMagic || !pkgInfo.integrityOk) {
            outError = "PKG header verification failed: " + pkgInfo.errorMessage;
            return false;
        }
    }

    return true;
}

bool DownloadManager::splitFileForFat32(DownloadTask& workingCopy,
                                        const std::shared_ptr<TaskControl>& control,
                                        std::string& outError) {
    const std::uint64_t splitLimit = omnilib::core::ConfigManager::instance().getSnapshot().fat32SplitSizeBytes;
    std::uint64_t fileSize = 0;
    if (!getFileSize(workingCopy.destination_path, fileSize)) {
        outError = "Cannot stat file for FAT32 splitting";
        return false;
    }

    if (fileSize <= splitLimit) {
        return true;
    }

    OMNI_LOG_INFO(kDlTag, "Splitting %s (%llu bytes) into FAT32 parts (max %llu bytes)",
                  workingCopy.destination_path.c_str(),
                  static_cast<unsigned long long>(fileSize),
                  static_cast<unsigned long long>(splitLimit));

    std::vector<std::uint8_t> ioBuf(kIoBufferBytes);

#ifdef __lv2ppu__
    s32 srcFd = -1;
    if (sysFsOpen(workingCopy.destination_path.c_str(), SYS_O_RDONLY, &srcFd, nullptr, 0) != 0) {
        outError = "Cannot open source file for FAT32 split";
        return false;
    }
#else
    FILE* srcFp = std::fopen(workingCopy.destination_path.c_str(), "rb");
    if (srcFp == nullptr) {
        outError = "Cannot open source file for FAT32 split";
        return false;
    }
#endif

    std::uint64_t remaining = fileSize;
    std::uint32_t partIndex = 0;
    bool splitOk = true;

    while (remaining > 0) {
        if (control->cancelRequested.load(std::memory_order_acquire)) {
            splitOk = false;
            outError = "Cancelled during FAT32 split";
            break;
        }

        char suffix[16]{};
        snprintf(suffix, sizeof(suffix), ".666%02u", static_cast<unsigned int>(partIndex));
        const std::string partPath = workingCopy.destination_path + suffix;

        FileSink partSink;
        if (!partSink.openForAppend(partPath, true)) {
            splitOk = false;
            outError = "Cannot create FAT32 split part " + partPath;
            break;
        }

        std::uint64_t partTarget = std::min(remaining, splitLimit);
        while (partTarget > 0) {
            const std::size_t toRead = static_cast<std::size_t>(std::min<std::uint64_t>(partTarget, ioBuf.size()));
#ifdef __lv2ppu__
            u64 got = 0;
            if (sysFsRead(srcFd, ioBuf.data(), static_cast<u64>(toRead), &got) != 0 || got == 0) {
                splitOk = false;
                outError = "Read error during FAT32 split";
                break;
            }
            const std::size_t readCount = static_cast<std::size_t>(got);
#else
            const std::size_t readCount = std::fread(ioBuf.data(), 1, toRead, srcFp);
            if (readCount == 0) {
                splitOk = false;
                outError = "Read error during FAT32 split";
                break;
            }
#endif
            if (!partSink.write(ioBuf.data(), readCount)) {
                splitOk = false;
                outError = "Write error during FAT32 split";
                break;
            }
            partTarget -= readCount;
            remaining -= readCount;
        }

        partSink.close();
        if (!splitOk) {
            break;
        }
        ++partIndex;
    }

#ifdef __lv2ppu__
    sysFsClose(srcFd);
#else
    std::fclose(srcFp);
#endif

    if (splitOk) {
        removeFileIfExists(workingCopy.destination_path);
    }
    return splitOk;
}

void DownloadManager::executeTask(const std::string& taskId, std::shared_ptr<TaskControl> control) {
    DownloadTask workingCopy;
    bool found = false;

    lockMutex();
    for (const auto& entry : m_queue) {
        if (entry.task.task_id == taskId) {
            workingCopy = entry.task;
            found = true;
            break;
        }
    }
    unlockMutex();

    if (found) {
        if (downloadWithFailover(taskId, control, workingCopy)) {
            setTaskState(taskId, DownloadState::VERIFYING);
            std::string verifyErr;
            if (!verifyDownloadedFile(workingCopy, verifyErr)) {
                OMNI_LOG_ERROR(kDlTag, "Verification failed for %s: %s", taskId.c_str(), verifyErr.c_str());
                removeFileIfExists(workingCopy.part_file_path);
                setTaskState(taskId, DownloadState::FAILED, verifyErr);
            } else if (!renameFileAtomic(workingCopy.part_file_path, workingCopy.destination_path)) {
                setTaskState(taskId, DownloadState::FAILED, "Failed to finalize destination file");
            } else {
                const std::uint64_t splitThreshold =
                    omnilib::core::ConfigManager::instance().getSnapshot().fat32SplitSizeBytes;
                std::uint64_t finalSize = 0;
                getFileSize(workingCopy.destination_path, finalSize);

                if (workingCopy.split_for_fat32 && finalSize > splitThreshold) {
                    setTaskState(taskId, DownloadState::SPLITTING);
                    std::string splitErr;
                    if (!splitFileForFat32(workingCopy, control, splitErr)) {
                        setTaskState(taskId, DownloadState::FAILED, splitErr);
                    } else {
                        setTaskState(taskId, DownloadState::COMPLETED);
                    }
                } else {
                    setTaskState(taskId, DownloadState::COMPLETED);
                }
            }
        }
    }

    lockMutex();
    if (m_activeWorkers > 0) {
        --m_activeWorkers;
    }
    unlockMutex();

    pumpQueue();
}

} // namespace omnilib::network
