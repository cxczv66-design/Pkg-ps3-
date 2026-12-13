#include "network/FtpServer.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"
#include "fs/FileManager.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __lv2ppu__
#include <arpa/inet.h>
#include <lv2/sysfs.h>
#include <net/net.h>
#include <net/netctl.h>
#include <net/select.h>
#include <net/socket.h>
#include <netinet/in.h>
#include <sys/file.h>
#include <sys/systime.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#endif

namespace omnilib::network {
namespace {

constexpr const char* kFtpTag = "FtpServer";

std::string toUpperAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string trimCrLfAndSpaces(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    std::size_t first = 0;
    while (first < s.size() && (s[first] == ' ' || s[first] == '\t')) {
        ++first;
    }
    return s.substr(first);
}

std::string resolveWorkingDir(const std::string& path) {
    if (path.empty()) {
        return "/";
    }
    std::vector<std::string> parts;
    std::size_t i = 0;
    while (i < path.size()) {
        while (i < path.size() && path[i] == '/') {
            ++i;
        }
        if (i >= path.size()) {
            break;
        }
        const std::size_t slash = path.find('/', i);
        const std::string seg = (slash == std::string::npos) ? path.substr(i) : path.substr(i, slash - i);
        if (seg == "..") {
            if (!parts.empty()) {
                parts.pop_back();
            }
        } else if (!seg.empty() && seg != ".") {
            parts.push_back(seg);
        }
        if (slash == std::string::npos) {
            break;
        }
        i = slash + 1;
    }

    if (parts.empty()) {
        return "/";
    }
    std::string out;
    for (const auto& part : parts) {
        out.push_back('/');
        out += part;
    }
    return out;
}

bool makeDirRecursive(const std::string& dirPath) {
#ifdef __lv2ppu__
    return sysFsMkdir(dirPath.c_str(), 0777) == 0;
#else
    return ::mkdir(dirPath.c_str(), 0755) == 0 || errno == EEXIST;
#endif
}

} // namespace

FtpServer::FtpServer() {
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

FtpServer::~FtpServer() {
    stop();
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void FtpServer::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void FtpServer::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

void FtpServer::setCredentials(std::string username, std::string password) {
    lockMutex();
    m_authUser = std::move(username);
    m_authPass = std::move(password);
    unlockMutex();
}

void FtpServer::setAdvertiseIp(std::string ipAddress) {
    lockMutex();
    m_advertiseIp = std::move(ipAddress);
    unlockMutex();
}

void FtpServer::setDefaultRootDir(std::string rootDir) {
    lockMutex();
    m_defaultRoot = rootDir.empty() ? "/" : resolveWorkingDir(rootDir);
    unlockMutex();
}

int FtpServer::setNonBlocking(int fd) noexcept {
    if (fd < 0) {
        return -1;
    }
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

void FtpServer::closeSocketFd(int& fd) noexcept {
    if (fd >= 0) {
#ifdef __lv2ppu__
        closesocket(fd);
#else
        ::close(fd);
#endif
        fd = -1;
    }
}

std::uint64_t FtpServer::monotonicMillis() noexcept {
#ifdef __lv2ppu__
    u64 sec = 0;
    u64 nsec = 0;
    sysGetCurrentTime(&sec, &nsec);
    return static_cast<std::uint64_t>(sec) * 1000ULL + static_cast<std::uint64_t>(nsec / 1000000ULL);
#else
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
#endif
}

std::string FtpServer::detectLocalIpv4(const std::string& fallbackIp) {
#ifdef __lv2ppu__
    union net_ctl_info info {};
    if (netCtlGetInfo(NET_CTL_INFO_IP_ADDRESS, &info) == 0 && info.ip_address[0] != '\0') {
        return std::string(info.ip_address);
    }
#endif
    return fallbackIp.empty() ? std::string("127.0.0.1") : fallbackIp;
}

std::string FtpServer::resolveFtpPath(const std::string& cwd, const std::string& arg) {
    const std::string cleanArg = trimCrLfAndSpaces(arg);
    if (cleanArg.empty()) {
        return resolveWorkingDir(cwd);
    }
    if (cleanArg[0] == '/') {
        return resolveWorkingDir(cleanArg);
    }
    const std::string combined = (cwd == "/") ? ("/" + cleanArg) : (cwd + "/" + cleanArg);
    return resolveWorkingDir(combined);
}

bool FtpServer::formatPasvResponse(const std::string& ip, std::uint16_t dataPort, std::string& outReply) {
    unsigned int a = 127, b = 0, c = 0, d = 1;
    if (sscanf(ip.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d) != 4 ||
        a > 255 || b > 255 || c > 255 || d > 255) {
        return false;
    }
    const unsigned int p1 = (dataPort >> 8U) & 0xFFU;
    const unsigned int p2 = dataPort & 0xFFU;
    char buf[128];
    snprintf(buf, sizeof(buf), "Entering Passive Mode (%u,%u,%u,%u,%u,%u)", a, b, c, d, p1, p2);
    outReply = buf;
    return true;
}

std::string FtpServer::formatLsLine(const std::string& name, bool isDir, std::uint64_t sizeBytes, std::uint64_t mtime) {
    const std::time_t t = static_cast<std::time_t>(mtime);
    std::tm tmVal{};
#ifdef __lv2ppu__
    std::tm* tmp = std::gmtime(&t);
    if (tmp != nullptr) {
        tmVal = *tmp;
    }
#else
    gmtime_r(&t, &tmVal);
#endif
    static const char* kMonths[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    const int monthIdx = std::clamp(tmVal.tm_mon, 0, 11);
    char line[512];
    snprintf(
        line, sizeof(line),
        "%crwxr-xr-x 1 ps3 ps3 %12llu %s %2d %02d:%02d %s\r\n",
        isDir ? 'd' : '-',
        static_cast<unsigned long long>(sizeBytes),
        kMonths[monthIdx],
        tmVal.tm_mday > 0 ? tmVal.tm_mday : 1,
        tmVal.tm_hour,
        tmVal.tm_min,
        name.c_str()
    );
    return std::string(line);
}

bool FtpServer::start(omnilib::core::ThreadPool& pool, std::uint16_t port) {
    if (m_running.load(std::memory_order_acquire)) {
        return true;
    }

    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        lockMutex();
        m_status.last_error = "socket() failed";
        unlockMutex();
        OMNI_LOG_ERROR(kFtpTag, "Failed to create FTP listen socket (errno=%d)", errno);
        return false;
    }

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        OMNI_LOG_ERROR(kFtpTag, "bind() failed on port %u (errno=%d)", static_cast<unsigned>(port), errno);
        int tmp = fd;
        closeSocketFd(tmp);
        lockMutex();
        m_status.last_error = "bind() failed on port " + std::to_string(port);
        unlockMutex();
        return false;
    }

    socklen_t len = sizeof(addr);
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
        m_port = ntohs(addr.sin_port);
    } else {
        m_port = port;
    }

    if (listen(fd, static_cast<int>(kMaxClients)) != 0) {
        int tmp = fd;
        closeSocketFd(tmp);
        OMNI_LOG_ERROR(kFtpTag, "listen() failed on port %u", static_cast<unsigned>(m_port));
        return false;
    }

    setNonBlocking(fd);

    lockMutex();
    m_listenFd = fd;
    m_stopRequested.store(false, std::memory_order_release);
    m_running.store(true, std::memory_order_release);
    m_status.running = true;
    m_status.port = m_port;
    m_status.bind_ip = detectLocalIpv4(m_advertiseIp);
    m_status.last_error.clear();
    unlockMutex();

    emitStateEvent("started", m_status.bind_ip + ":" + std::to_string(m_port));
    OMNI_LOG_INFO(kFtpTag, "FTP Server listening on %s:%u", m_status.bind_ip.c_str(), static_cast<unsigned>(m_port));

    m_serverFuture = pool.submit([this]() { runServerLoop(); });
    return true;
}

void FtpServer::stop() {
    m_stopRequested.store(true, std::memory_order_release);
    if (m_serverFuture.valid()) {
        m_serverFuture.wait();
    }

    lockMutex();
    closeSocketFd(m_listenFd);
    for (auto& session : m_sessions) {
        closeSession(session);
    }
    m_sessions.clear();
    m_running.store(false, std::memory_order_release);
    m_status.running = false;
    m_status.active_sessions = 0;
    m_status.current_speed_bps = 0.0;
    unlockMutex();

    emitStateEvent("stopped", std::to_string(m_port));
    OMNI_LOG_INFO(kFtpTag, "FTP Server stopped");
}

FtpServerStatus FtpServer::getStatus() const {
    lockMutex();
    FtpServerStatus copy = m_status;
    copy.active_sessions = m_sessions.size();
    unlockMutex();
    return copy;
}

void FtpServer::runServerLoop() {
    while (!m_stopRequested.load(std::memory_order_acquire)) {
        fd_set readSet;
        FD_ZERO(&readSet);

        int maxFd = m_listenFd;
        if (m_listenFd >= 0) {
            FD_SET(m_listenFd, &readSet);
        }
        for (const auto& s : m_sessions) {
            if (s.ctrlFd >= 0) {
                FD_SET(s.ctrlFd, &readSet);
                maxFd = std::max(maxFd, s.ctrlFd);
            }
        }

        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 50000; // 50 ms responsive non-blocking poll

        const int ready = (maxFd >= 0) ? select(maxFd + 1, &readSet, nullptr, nullptr, &tv) : 0;
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        if (m_listenFd >= 0 && FD_ISSET(m_listenFd, &readSet)) {
            acceptPendingClients();
        }

        for (std::size_t i = 0; i < m_sessions.size();) {
            bool closed = false;
            if (m_sessions[i].ctrlFd >= 0 && FD_ISSET(m_sessions[i].ctrlFd, &readSet)) {
                serviceSession(m_sessions[i], closed);
            }
            if (closed) {
                closeSession(m_sessions[i]);
                m_sessions.erase(m_sessions.begin() + static_cast<std::ptrdiff_t>(i));
                lockMutex();
                m_status.active_sessions = m_sessions.size();
                unlockMutex();
            } else {
                ++i;
            }
        }
    }
}

void FtpServer::acceptPendingClients() {
    while (!m_stopRequested.load(std::memory_order_acquire)) {
        sockaddr_in clientAddr{};
        socklen_t clientLen = sizeof(clientAddr);
        const int clientFd = accept(m_listenFd, reinterpret_cast<sockaddr*>(&clientAddr), &clientLen);
        if (clientFd < 0) {
            break;
        }

        if (m_sessions.size() >= kMaxClients) {
            sendReply(clientFd, 421, "Too many active FTP sessions");
            int tmp = clientFd;
            closeSocketFd(tmp);
            continue;
        }

        setNonBlocking(clientFd);
        ClientSession session;
        session.ctrlFd = clientFd;
        session.clientIp = inet_ntoa(clientAddr.sin_addr);
        session.cwd = (m_defaultRoot == "/") ? "/dev_hdd0" : m_defaultRoot;
        session.authenticated = m_authPass.empty();
        session.connectedAtMs = monotonicMillis();

        sendReply(clientFd, 220, "OmniLib XMB Pro FTP Server Ready");
        m_sessions.push_back(std::move(session));

        lockMutex();
        m_status.active_sessions = m_sessions.size();
        m_status.last_client_ip = m_sessions.back().clientIp;
        unlockMutex();

        emitStateEvent("client_connected", m_sessions.back().clientIp);
    }
}

void FtpServer::serviceSession(ClientSession& session, bool& outClosed) {
    char buf[1024];
    const ssize_t n = recv(session.ctrlFd, buf, sizeof(buf), 0);
    if (n <= 0) {
        if (n < 0 && (errno == EWOULDBLOCK || errno == EAGAIN)) {
            return;
        }
        outClosed = true;
        return;
    }

    session.recvBuffer.append(buf, static_cast<std::size_t>(n));
    if (session.recvBuffer.size() > 8192U) {
        sendReply(session.ctrlFd, 500, "Command line too long");
        outClosed = true;
        return;
    }

    while (!outClosed) {
        const std::size_t nlPos = session.recvBuffer.find('\n');
        if (nlPos == std::string::npos) {
            break;
        }
        std::string line = session.recvBuffer.substr(0, nlPos + 1);
        session.recvBuffer.erase(0, nlPos + 1);
        handleCommandLine(session, line, outClosed);
    }
}

void FtpServer::handleCommandLine(ClientSession& session, const std::string& rawLine, bool& outClosed) {
    const std::string line = trimCrLfAndSpaces(rawLine);
    if (line.empty()) {
        return;
    }

    const std::size_t sp = line.find(' ');
    const std::string cmd = toUpperAscii((sp == std::string::npos) ? line : line.substr(0, sp));
    const std::string arg = (sp == std::string::npos) ? std::string() : trimCrLfAndSpaces(line.substr(sp + 1));

    lockMutex();
    m_status.last_command = cmd;
    unlockMutex();

    if (cmd == "QUIT") {
        sendReply(session.ctrlFd, 221, "Goodbye from OmniLib FTP");
        outClosed = true;
        return;
    }
    if (cmd == "USER") {
        session.pendingUser = arg;
        if (m_authPass.empty()) {
            session.authenticated = true;
            sendReply(session.ctrlFd, 230, "Login successful");
        } else {
            sendReply(session.ctrlFd, 331, "Password required");
        }
        return;
    }
    if (cmd == "PASS") {
        if (m_authPass.empty() ||
            ((m_authUser.empty() || session.pendingUser == m_authUser) && arg == m_authPass)) {
            session.authenticated = true;
            sendReply(session.ctrlFd, 230, "User logged in");
        } else {
            session.authenticated = false;
            sendReply(session.ctrlFd, 530, "Authentication failed");
        }
        return;
    }
    if (!session.authenticated) {
        sendReply(session.ctrlFd, 530, "Please login with USER and PASS");
        return;
    }

    if (cmd == "SYST") {
        sendReply(session.ctrlFd, 215, "UNIX Type: L8 (PS3 CellOS)");
    } else if (cmd == "FEAT") {
        sendRawText(session.ctrlFd, "211-Features:\r\n SIZE\r\n PASV\r\n UTF8\r\n211 End\r\n");
    } else if (cmd == "NOOP") {
        sendReply(session.ctrlFd, 200, "OK");
    } else if (cmd == "PWD" || cmd == "XPWD") {
        sendReply(session.ctrlFd, 257, "\"" + session.cwd + "\" is current directory");
    } else if (cmd == "TYPE") {
        session.binaryType = (!arg.empty() && (arg[0] == 'I' || arg[0] == 'i'));
        sendReply(session.ctrlFd, 200, session.binaryType ? "Type set to I (Binary)" : "Type set to A (ASCII)");
    } else if (cmd == "CDUP") {
        session.cwd = resolveFtpPath(session.cwd, "..");
        sendReply(session.ctrlFd, 250, "Directory changed to " + session.cwd);
    } else if (cmd == "CWD") {
        const std::string target = resolveFtpPath(session.cwd, arg);
        omnilib::fs::FileEntry entry;
        if (target == "/" || (omnilib::fs::FileManager::statPath(target, entry) && entry.is_dir)) {
            session.cwd = target;
            sendReply(session.ctrlFd, 250, "CWD command successful");
        } else {
            sendReply(session.ctrlFd, 550, "Directory not found");
        }
    } else if (cmd == "SIZE") {
        const std::string target = resolveFtpPath(session.cwd, arg);
        omnilib::fs::FileEntry entry;
        if (omnilib::fs::FileManager::statPath(target, entry) && !entry.is_dir) {
            sendReply(session.ctrlFd, 213, std::to_string(entry.size_bytes));
        } else {
            sendReply(session.ctrlFd, 550, "File unavailable");
        }
    } else if (cmd == "MKD" || cmd == "XMKD") {
        const std::string target = resolveFtpPath(session.cwd, arg);
        if (makeDirRecursive(target)) {
            sendReply(session.ctrlFd, 257, "\"" + target + "\" created");
        } else {
            sendReply(session.ctrlFd, 550, "Failed to create directory");
        }
    } else if (cmd == "DELE") {
        const std::string target = resolveFtpPath(session.cwd, arg);
        if (omnilib::fs::FileManager::isProtectedSystemPath(target)) {
            sendReply(session.ctrlFd, 550, "Protected system path denied");
            return;
        }
#ifdef __lv2ppu__
        const bool ok = (sysFsUnlink(target.c_str()) == 0);
#else
        const bool ok = (::unlink(target.c_str()) == 0);
#endif
        sendReply(session.ctrlFd, ok ? 250 : 550, ok ? "File deleted" : "Delete failed");
    } else if (cmd == "RMD" || cmd == "XRMD") {
        const std::string target = resolveFtpPath(session.cwd, arg);
        if (omnilib::fs::FileManager::isProtectedSystemPath(target)) {
            sendReply(session.ctrlFd, 550, "Protected system path denied");
            return;
        }
#ifdef __lv2ppu__
        const bool ok = (sysFsRmdir(target.c_str()) == 0);
#else
        const bool ok = (::rmdir(target.c_str()) == 0);
#endif
        sendReply(session.ctrlFd, ok ? 250 : 550, ok ? "Directory removed" : "Remove directory failed");
    } else if (cmd == "RNFR") {
        const std::string target = resolveFtpPath(session.cwd, arg);
        omnilib::fs::FileEntry entry;
        if (!omnilib::fs::FileManager::isProtectedSystemPath(target) &&
            omnilib::fs::FileManager::statPath(target, entry)) {
            session.renameFromPath = target;
            sendReply(session.ctrlFd, 350, "Ready for RNTO");
        } else {
            sendReply(session.ctrlFd, 550, "Source path unavailable");
        }
    } else if (cmd == "RNTO") {
        if (session.renameFromPath.empty()) {
            sendReply(session.ctrlFd, 503, "RNFR required first");
            return;
        }
        const std::string dst = resolveFtpPath(session.cwd, arg);
        if (omnilib::fs::FileManager::isProtectedSystemPath(dst)) {
            sendReply(session.ctrlFd, 550, "Protected destination denied");
            return;
        }
#ifdef __lv2ppu__
        const bool ok = (sysLv2FsRename(session.renameFromPath.c_str(), dst.c_str()) == 0);
#else
        const bool ok = (std::rename(session.renameFromPath.c_str(), dst.c_str()) == 0);
#endif
        session.renameFromPath.clear();
        sendReply(session.ctrlFd, ok ? 250 : 550, ok ? "Rename successful" : "Rename failed");
    } else if (cmd == "PASV") {
        std::uint16_t dataPort = 0;
        if (!openPasvListener(session, dataPort)) {
            sendReply(session.ctrlFd, 425, "Unable to open passive data socket");
            return;
        }
        std::string reply;
        const std::string ip = detectLocalIpv4(m_advertiseIp);
        if (!formatPasvResponse(ip, dataPort, reply)) {
            formatPasvResponse("127.0.0.1", dataPort, reply);
        }
        sendReply(session.ctrlFd, 227, reply);
    } else if (cmd == "LIST" || cmd == "NLST") {
        const std::string target = arg.empty() ? session.cwd : resolveFtpPath(session.cwd, arg);
        std::vector<omnilib::fs::FileEntry> entries;
        if (!omnilib::fs::FileManager::listDirectory(target, entries, true)) {
            sendReply(session.ctrlFd, 550, "Cannot list directory");
            closePasvListener(session);
            return;
        }
        const int dataFd = acceptPasvDataSocket(session);
        if (dataFd < 0) {
            sendReply(session.ctrlFd, 425, "No passive data connection");
            return;
        }
        sendReply(session.ctrlFd, 150, "Opening data connection for directory listing");

        std::string listing;
        for (const auto& entry : entries) {
            if (cmd == "NLST") {
                listing += entry.name + "\r\n";
            } else {
                listing += formatLsLine(entry.name, entry.is_dir, entry.size_bytes, entry.modified_time);
            }
        }
        sendRawText(dataFd, listing);
        int tmp = dataFd;
        closeSocketFd(tmp);
        sendReply(session.ctrlFd, 226, "Transfer complete");
    } else if (cmd == "RETR") {
        const std::string target = resolveFtpPath(session.cwd, arg);
        std::FILE* fp = std::fopen(target.c_str(), "rb");
        if (fp == nullptr) {
            sendReply(session.ctrlFd, 550, "File not found");
            closePasvListener(session);
            return;
        }
        const int dataFd = acceptPasvDataSocket(session);
        if (dataFd < 0) {
            std::fclose(fp);
            sendReply(session.ctrlFd, 425, "No passive data connection");
            return;
        }

        sendReply(session.ctrlFd, 150, "Opening binary mode data connection for " + target);
        std::vector<char> ioBuf(kTransferBufferSize);
        const std::uint64_t tStart = monotonicMillis();
        std::uint64_t sentTotal = 0;
        bool ok = true;

        while (!m_stopRequested.load(std::memory_order_acquire)) {
            const std::size_t readBytes = std::fread(ioBuf.data(), 1, ioBuf.size(), fp);
            if (readBytes == 0) {
                break;
            }
            std::size_t offset = 0;
            while (offset < readBytes) {
                const ssize_t sent = send(dataFd, ioBuf.data() + offset, readBytes - offset, 0);
                if (sent <= 0) {
                    ok = false;
                    break;
                }
                offset += static_cast<std::size_t>(sent);
                sentTotal += static_cast<std::uint64_t>(sent);
            }
            if (!ok) {
                break;
            }
        }

        std::fclose(fp);
        int tmp = dataFd;
        closeSocketFd(tmp);

        const std::uint64_t dtMs = std::max<std::uint64_t>(1, monotonicMillis() - tStart);
        lockMutex();
        m_status.total_bytes_sent += sentTotal;
        m_status.current_speed_bps = (static_cast<double>(sentTotal) * 1000.0) / static_cast<double>(dtMs);
        unlockMutex();

        sendReply(session.ctrlFd, ok ? 226 : 426, ok ? "Transfer complete" : "Transfer aborted");
        emitStateEvent("transfer_sent", target);
    } else if (cmd == "STOR") {
        const std::string target = resolveFtpPath(session.cwd, arg);
        if (omnilib::fs::FileManager::isProtectedSystemPath(target)) {
            sendReply(session.ctrlFd, 550, "Protected destination denied");
            closePasvListener(session);
            return;
        }
        std::FILE* fp = std::fopen(target.c_str(), "wb");
        if (fp == nullptr) {
            sendReply(session.ctrlFd, 550, "Cannot create destination file");
            closePasvListener(session);
            return;
        }
        const int dataFd = acceptPasvDataSocket(session);
        if (dataFd < 0) {
            std::fclose(fp);
            sendReply(session.ctrlFd, 425, "No passive data connection");
            return;
        }

        sendReply(session.ctrlFd, 150, "Ready to receive file " + target);
        std::vector<char> ioBuf(kTransferBufferSize);
        const std::uint64_t tStart = monotonicMillis();
        std::uint64_t recvTotal = 0;
        bool ok = true;

        while (!m_stopRequested.load(std::memory_order_acquire)) {
            const ssize_t n = recv(dataFd, ioBuf.data(), ioBuf.size(), 0);
            if (n == 0) {
                break;
            }
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                ok = false;
                break;
            }
            if (std::fwrite(ioBuf.data(), 1, static_cast<std::size_t>(n), fp) != static_cast<std::size_t>(n)) {
                ok = false;
                break;
            }
            recvTotal += static_cast<std::uint64_t>(n);
        }

        std::fflush(fp);
        std::fclose(fp);
        int tmp = dataFd;
        closeSocketFd(tmp);

        const std::uint64_t dtMs = std::max<std::uint64_t>(1, monotonicMillis() - tStart);
        lockMutex();
        m_status.total_bytes_received += recvTotal;
        m_status.current_speed_bps = (static_cast<double>(recvTotal) * 1000.0) / static_cast<double>(dtMs);
        unlockMutex();

        sendReply(session.ctrlFd, ok ? 226 : 451, ok ? "Upload complete" : "Write failed");
        emitStateEvent("transfer_received", target);
    } else {
        sendReply(session.ctrlFd, 502, "Command not implemented: " + cmd);
    }
}

bool FtpServer::openPasvListener(ClientSession& session, std::uint16_t& outPort) {
    closePasvListener(session);

    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return false;
    }

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = 0; // Ephemeral port

    if (bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(fd, 1) != 0) {
        int tmp = fd;
        closeSocketFd(tmp);
        return false;
    }

    socklen_t len = sizeof(addr);
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        int tmp = fd;
        closeSocketFd(tmp);
        return false;
    }

    setNonBlocking(fd);
    session.pasvListenFd = fd;
    outPort = ntohs(addr.sin_port);
    return true;
}

int FtpServer::acceptPasvDataSocket(ClientSession& session, std::uint32_t timeoutMs) {
    if (session.pasvListenFd < 0) {
        return -1;
    }

    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(session.pasvListenFd, &readSet);

    timeval tv{};
    tv.tv_sec = static_cast<long>(timeoutMs / 1000U);
    tv.tv_usec = static_cast<long>((timeoutMs % 1000U) * 1000U);

    int dataFd = -1;
    if (select(session.pasvListenFd + 1, &readSet, nullptr, nullptr, &tv) > 0) {
        sockaddr_in peer{};
        socklen_t len = sizeof(peer);
        dataFd = accept(session.pasvListenFd, reinterpret_cast<sockaddr*>(&peer), &len);
    }
    closePasvListener(session);
    return dataFd;
}

void FtpServer::closePasvListener(ClientSession& session) {
    closeSocketFd(session.pasvListenFd);
}

void FtpServer::closeSession(ClientSession& session) {
    closePasvListener(session);
    closeSocketFd(session.ctrlFd);
}

bool FtpServer::sendReply(int ctrlFd, int code, const std::string& text) const {
    const std::string line = std::to_string(code) + " " + text + "\r\n";
    return sendRawText(ctrlFd, line);
}

bool FtpServer::sendRawText(int fd, const std::string& data) const {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = send(fd, data.data() + sent, data.size() - sent, 0);
        if (n < 0) {
            if (errno == EWOULDBLOCK || errno == EAGAIN) {
                usleep(1000);
                continue;
            }
            return false;
        }
        if (n == 0) {
            return false;
        }
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

void FtpServer::emitStateEvent(const std::string& stateLabel, const std::string& detail) const {
    omnilib::core::EventBus::instance().enqueue(
        omnilib::core::EventType::FtpServerStateChanged,
        std::make_shared<omnilib::core::StringEventPayload>(stateLabel, detail)
    );
}

} // namespace omnilib::network
