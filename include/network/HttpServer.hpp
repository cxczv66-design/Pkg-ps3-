#pragma once

#include "core/ThreadPool.hpp"
#include "fs/FileManager.hpp"
#include "hardware/SystemAnalyzer.hpp"
#include "hardware/ThermalManager.hpp"
#include "network/DownloadManager.hpp"

#include <atomic>
#include <cstdint>
#include <future>
#include <string>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::network {

struct HttpTelemetryRefs {
    omnilib::hardware::ThermalManager* thermalManager{nullptr};
    omnilib::hardware::SystemAnalyzer* systemAnalyzer{nullptr};
    DownloadManager* downloadManager{nullptr};
    omnilib::fs::FileManager* fileManager{nullptr};
    std::string uploadDir{"/dev_hdd0/packages"};
};

struct HttpServerStatus {
    bool running{false};
    std::uint16_t port{8080};
    std::string bind_ip{"0.0.0.0"};
    std::uint64_t requests_served{0};
    std::uint64_t pkg_uploads_completed{0};
    std::string last_uploaded_file;
    std::string last_error;
};

class HttpServer final {
public:
    static constexpr std::uint16_t kDefaultPort      = 8080;
    static constexpr std::size_t kIoBufferSize       = 64ULL * 1024ULL; // 64 KB RAM-safe streaming
    static constexpr std::size_t kMaxHeaderBytes     = 16ULL * 1024ULL;

    HttpServer();
    ~HttpServer();

    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;
    HttpServer(HttpServer&&) = delete;
    HttpServer& operator=(HttpServer&&) = delete;

    void setTelemetryRefs(const HttpTelemetryRefs& refs);
    bool start(omnilib::core::ThreadPool& pool, std::uint16_t port = kDefaultPort);
    void stop();

    bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    std::uint16_t port() const noexcept { return m_port; }
    HttpServerStatus getStatus() const;

    // Pure testable helpers for HTML/JSON generation and upload parsing
    static std::string sanitizePkgFilename(const std::string& rawName);
    static std::string extractMultipartBoundary(const std::string& contentTypeHeader);
    static std::string extractDispositionFilename(const std::string& partHeaders);
    static std::string extractQueryParam(const std::string& target, const std::string& key);

    std::string buildStatusJson() const;
    std::string buildDashboardHtml() const;

private:
    void runServerLoop();
    void handleClientConnection(int clientFd);

    bool receiveRequestHeader(int clientFd,
                              std::string& outHeaderBlock,
                              std::string& outBodyRemainder) const;

    bool handlePkgUpload(int clientFd,
                         const std::string& requestTarget,
                         const std::string& headerBlock,
                         const std::string& initialBodyBytes);

    bool streamMultipartUpload(int clientFd,
                               const std::string& boundary,
                               const std::string& initialBodyBytes,
                               std::uint64_t contentLength,
                               std::string& outSavedPath,
                               std::uint64_t& outBytesWritten);

    bool streamRawBodyUpload(int clientFd,
                             const std::string& filename,
                             const std::string& initialBodyBytes,
                             std::uint64_t contentLength,
                             std::string& outSavedPath,
                             std::uint64_t& outBytesWritten);

    void sendHttpResponse(int clientFd,
                          int statusCode,
                          const char* statusText,
                          const char* contentType,
                          const std::string& body) const;

    void emitStateEvent(const std::string& stateLabel, const std::string& detail) const;
    void lockMutex() const;
    void unlockMutex() const;

    static void ensureUploadDirectory(const std::string& dirPath);
    static std::string findHeaderValue(const std::string& headerBlock, const std::string& headerName);
    static void closeSocketFd(int& fd) noexcept;
    static int setNonBlocking(int fd) noexcept;
    static std::string detectLocalIpv4();

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    HttpTelemetryRefs m_refs;
    int m_listenFd{-1};
    std::uint16_t m_port{kDefaultPort};
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopRequested{false};
    std::future<void> m_serverFuture;
    HttpServerStatus m_status;
};

} // namespace omnilib::network
