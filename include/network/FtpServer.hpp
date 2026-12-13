#pragma once

#include "core/ThreadPool.hpp"

#include <atomic>
#include <cstdint>
#include <future>
#include <string>
#include <vector>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::network {

struct FtpServerStatus {
    bool running{false};
    std::uint16_t port{2121};
    std::string bind_ip{"0.0.0.0"};
    std::size_t active_sessions{0};
    std::uint64_t total_bytes_sent{0};
    std::uint64_t total_bytes_received{0};
    double current_speed_bps{0.0};
    std::string last_client_ip;
    std::string last_command;
    std::string last_error;
};

class FtpServer final {
public:
    static constexpr std::uint16_t kDefaultPort      = 2121;
    static constexpr std::size_t kMaxClients         = 4;
    static constexpr std::size_t kTransferBufferSize = 64ULL * 1024ULL; // 64 KB RAM-safe buffer

    FtpServer();
    ~FtpServer();

    FtpServer(const FtpServer&) = delete;
    FtpServer& operator=(const FtpServer&) = delete;
    FtpServer(FtpServer&&) = delete;
    FtpServer& operator=(FtpServer&&) = delete;

    void setCredentials(std::string username, std::string password);
    void setAdvertiseIp(std::string ipAddress);
    void setDefaultRootDir(std::string rootDir);

    bool start(omnilib::core::ThreadPool& pool, std::uint16_t port = kDefaultPort);
    void stop();

    bool isRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
    std::uint16_t port() const noexcept { return m_port; }
    FtpServerStatus getStatus() const;

    // Pure testable path & command helpers
    static std::string resolveFtpPath(const std::string& cwd, const std::string& arg);
    static bool formatPasvResponse(const std::string& ip, std::uint16_t dataPort, std::string& outReply);

private:
    struct ClientSession {
        int ctrlFd{-1};
        int pasvListenFd{-1};
        std::string clientIp;
        std::string cwd{"/dev_hdd0"};
        std::string pendingUser;
        bool authenticated{false};
        bool binaryType{true};
        std::string renameFromPath;
        std::string recvBuffer;
        std::uint64_t connectedAtMs{0};
    };

    void runServerLoop();
    void acceptPendingClients();
    void serviceSession(ClientSession& session, bool& outClosed);
    void handleCommandLine(ClientSession& session, const std::string& rawLine, bool& outClosed);

    bool openPasvListener(ClientSession& session, std::uint16_t& outPort);
    int acceptPasvDataSocket(ClientSession& session, std::uint32_t timeoutMs = 4000);
    void closePasvListener(ClientSession& session);
    void closeSession(ClientSession& session);

    bool sendReply(int ctrlFd, int code, const std::string& text) const;
    bool sendRawText(int fd, const std::string& data) const;
    void emitStateEvent(const std::string& stateLabel, const std::string& detail) const;

    void lockMutex() const;
    void unlockMutex() const;

    static int setNonBlocking(int fd) noexcept;
    static void closeSocketFd(int& fd) noexcept;
    static std::string formatLsLine(const std::string& name, bool isDir, std::uint64_t sizeBytes, std::uint64_t mtime);
    static std::string detectLocalIpv4(const std::string& fallbackIp);
    static std::uint64_t monotonicMillis() noexcept;

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    int m_listenFd{-1};
    std::uint16_t m_port{kDefaultPort};
    std::string m_advertiseIp{"127.0.0.1"};
    std::string m_defaultRoot{"/"};
    std::string m_authUser;
    std::string m_authPass;

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopRequested{false};
    std::future<void> m_serverFuture;
    std::vector<ClientSession> m_sessions;
    FtpServerStatus m_status;
};

} // namespace omnilib::network
