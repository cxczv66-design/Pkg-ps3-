#include "network/HttpServer.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"
#include "store/PkgInspector.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#ifdef __lv2ppu__
#include <arpa/inet.h>
#include <net/net.h>
#include <net/netctl.h>
#include <net/select.h>
#include <net/socket.h>
#include <netinet/in.h>
#include <sys/file.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#endif

namespace omnilib::network {
namespace {

constexpr const char* kHttpTag = "HttpServer";

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string trimSpaces(const std::string& s) {
    std::size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        ++start;
    }
    std::size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
        --end;
    }
    return s.substr(start, end - start);
}

std::uint64_t parseUint64(const std::string& s) noexcept {
    std::uint64_t val = 0;
    for (unsigned char c : s) {
        if (c < '0' || c > '9') {
            break;
        }
        val = val * 10ULL + static_cast<std::uint64_t>(c - '0');
    }
    return val;
}

std::string jsonEscape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (char c : input) {
        if (c == '"') {
            out += "\\\"";
        } else if (c == '\\') {
            out += "\\\\";
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

} // namespace

HttpServer::HttpServer() {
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

HttpServer::~HttpServer() {
    stop();
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void HttpServer::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void HttpServer::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

void HttpServer::closeSocketFd(int& fd) noexcept {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

int HttpServer::setNonBlocking(int fd) noexcept {
    if (fd < 0) {
        return -1;
    }
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return -1;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

std::string HttpServer::detectLocalIpv4() {
#ifdef __lv2ppu__
    union net_ctl_info info {};
    if (netCtlGetInfo(NET_CTL_INFO_IP_ADDRESS, &info) == 0 && info.ip_address[0] != '\0') {
        return std::string(info.ip_address);
    }
#endif
    return "127.0.0.1";
}

void HttpServer::ensureUploadDirectory(const std::string& dirPath) {
    if (dirPath.empty()) {
        return;
    }
    std::string current;
    for (std::size_t i = 0; i < dirPath.size(); ++i) {
        current.push_back(dirPath[i]);
        if (dirPath[i] == '/' && current.size() > 1) {
#ifdef __lv2ppu__
            sysFsMkdir(current.c_str(), 0777);
#else
            ::mkdir(current.c_str(), 0755);
#endif
        }
    }
#ifdef __lv2ppu__
    sysFsMkdir(dirPath.c_str(), 0777);
#else
    ::mkdir(dirPath.c_str(), 0755);
#endif
}

void HttpServer::setTelemetryRefs(const HttpTelemetryRefs& refs) {
    lockMutex();
    m_refs = refs;
    if (m_refs.uploadDir.empty()) {
        m_refs.uploadDir = "/dev_hdd0/packages";
    }
    unlockMutex();
}

std::string HttpServer::sanitizePkgFilename(const std::string& rawName) {
    std::string base = rawName;
    const std::size_t slash = base.find_last_of("/\\");
    if (slash != std::string::npos) {
        base = base.substr(slash + 1);
    }

    std::string clean;
    clean.reserve(base.size());
    for (unsigned char ch : base) {
        if (std::isalnum(ch) || ch == '.' || ch == '_' || ch == '-') {
            clean.push_back(static_cast<char>(ch));
        } else if (ch == ' ') {
            clean.push_back('_');
        }
    }
    if (clean.empty() || clean == "." || clean == "..") {
        clean = "uploaded_package.pkg";
    }
    return clean;
}

std::string HttpServer::extractMultipartBoundary(const std::string& contentTypeHeader) {
    const std::string lower = toLowerAscii(contentTypeHeader);
    const std::size_t pos = lower.find("boundary=");
    if (pos == std::string::npos) {
        return {};
    }
    std::string boundary = contentTypeHeader.substr(pos + 9);
    const std::size_t semi = boundary.find(';');
    if (semi != std::string::npos) {
        boundary.resize(semi);
    }
    boundary = trimSpaces(boundary);
    if (boundary.size() >= 2 && boundary.front() == '"' && boundary.back() == '"') {
        boundary = boundary.substr(1, boundary.size() - 2);
    }
    return boundary;
}

std::string HttpServer::extractDispositionFilename(const std::string& partHeaders) {
    const std::string lower = toLowerAscii(partHeaders);
    const std::size_t pos = lower.find("filename=\"");
    if (pos == std::string::npos) {
        return {};
    }
    const std::size_t start = pos + 10;
    const std::size_t end = partHeaders.find('"', start);
    if (end == std::string::npos || end <= start) {
        return {};
    }
    return partHeaders.substr(start, end - start);
}

std::string HttpServer::extractQueryParam(const std::string& target, const std::string& key) {
    const std::size_t q = target.find('?');
    if (q == std::string::npos) {
        return {};
    }
    const std::string query = target.substr(q + 1);
    const std::string needle = key + "=";
    std::size_t pos = 0;
    while (pos < query.size()) {
        const std::size_t amp = query.find('&', pos);
        const std::string pair = (amp == std::string::npos) ? query.substr(pos) : query.substr(pos, amp - pos);
        if (pair.compare(0, needle.size(), needle) == 0) {
            return pair.substr(needle.size());
        }
        if (amp == std::string::npos) {
            break;
        }
        pos = amp + 1;
    }
    return {};
}

std::string HttpServer::findHeaderValue(const std::string& headerBlock, const std::string& headerName) {
    const std::string target = toLowerAscii(headerName) + ":";
    std::istringstream iss(headerBlock);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const std::string lowerLine = toLowerAscii(line);
        if (lowerLine.compare(0, target.size(), target) == 0) {
            return trimSpaces(line.substr(target.size()));
        }
    }
    return {};
}

bool HttpServer::start(omnilib::core::ThreadPool& pool, std::uint16_t port) {
    if (m_running.load(std::memory_order_acquire)) {
        return true;
    }

    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        OMNI_LOG_ERROR(kHttpTag, "socket() failed for HTTP server");
        return false;
    }

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(fd, 8) != 0) {
        int tmp = fd;
        closeSocketFd(tmp);
        lockMutex();
        m_status.last_error = "Failed to bind/listen on port " + std::to_string(port);
        unlockMutex();
        OMNI_LOG_ERROR(kHttpTag, "HTTP bind/listen failed on port %u", static_cast<unsigned>(port));
        return false;
    }

    socklen_t len = sizeof(addr);
    if (getsockname(fd, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
        m_port = ntohs(addr.sin_port);
    } else {
        m_port = port;
    }

    setNonBlocking(fd);

    lockMutex();
    m_listenFd = fd;
    m_stopRequested.store(false, std::memory_order_release);
    m_running.store(true, std::memory_order_release);
    m_status.running = true;
    m_status.port = m_port;
    m_status.bind_ip = detectLocalIpv4();
    m_status.last_error.clear();
    unlockMutex();

    emitStateEvent("started", m_status.bind_ip + ":" + std::to_string(m_port));
    OMNI_LOG_INFO(kHttpTag, "HTTP Dashboard running at http://%s:%u", m_status.bind_ip.c_str(), static_cast<unsigned>(m_port));

    m_serverFuture = pool.submit([this]() { runServerLoop(); });
    return true;
}

void HttpServer::stop() {
    m_stopRequested.store(true, std::memory_order_release);
    if (m_serverFuture.valid()) {
        m_serverFuture.wait();
    }

    lockMutex();
    closeSocketFd(m_listenFd);
    m_running.store(false, std::memory_order_release);
    m_status.running = false;
    unlockMutex();

    emitStateEvent("stopped", std::to_string(m_port));
}

HttpServerStatus HttpServer::getStatus() const {
    lockMutex();
    HttpServerStatus copy = m_status;
    unlockMutex();
    return copy;
}

void HttpServer::runServerLoop() {
    while (!m_stopRequested.load(std::memory_order_acquire)) {
        if (m_listenFd < 0) {
            break;
        }
        fd_set readSet;
        FD_ZERO(&readSet);
        FD_SET(m_listenFd, &readSet);

        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 50000; // 50ms poll

        const int ready = select(m_listenFd + 1, &readSet, nullptr, nullptr, &tv);
        if (ready <= 0) {
            continue;
        }

        sockaddr_in peer{};
        socklen_t len = sizeof(peer);
        const int clientFd = accept(m_listenFd, reinterpret_cast<sockaddr*>(&peer), &len);
        if (clientFd >= 0) {
            handleClientConnection(clientFd);
            int tmp = clientFd;
            closeSocketFd(tmp);
        }
    }
}

bool HttpServer::receiveRequestHeader(int clientFd,
                                      std::string& outHeaderBlock,
                                      std::string& outBodyRemainder) const {
    std::string raw;
    char buf[2048];
    while (raw.size() < kMaxHeaderBytes) {
        const ssize_t n = recv(clientFd, buf, sizeof(buf), 0);
        if (n <= 0) {
            if (n < 0 && (errno == EINTR || errno == EWOULDBLOCK || errno == EAGAIN)) {
                usleep(1000);
                continue;
            }
            break;
        }
        raw.append(buf, static_cast<std::size_t>(n));
        const std::size_t hdrEnd = raw.find("\r\n\r\n");
        if (hdrEnd != std::string::npos) {
            outHeaderBlock = raw.substr(0, hdrEnd);
            outBodyRemainder = raw.substr(hdrEnd + 4);
            return true;
        }
    }
    return false;
}

void HttpServer::handleClientConnection(int clientFd) {
    std::string headerBlock;
    std::string bodyRemainder;
    if (!receiveRequestHeader(clientFd, headerBlock, bodyRemainder)) {
        sendHttpResponse(clientFd, 400, "Bad Request", "text/plain", "Malformed HTTP request");
        return;
    }

    const std::size_t lineEnd = headerBlock.find("\r\n");
    const std::string requestLine = (lineEnd == std::string::npos) ? headerBlock : headerBlock.substr(0, lineEnd);
    std::istringstream rl(requestLine);
    std::string method;
    std::string target;
    rl >> method >> target;

    lockMutex();
    ++m_status.requests_served;
    unlockMutex();

    if (method == "GET" && (target == "/" || target == "/index.html")) {
        sendHttpResponse(clientFd, 200, "OK", "text/html; charset=utf-8", buildDashboardHtml());
    } else if (method == "GET" && target == "/api/status") {
        sendHttpResponse(clientFd, 200, "OK", "application/json; charset=utf-8", buildStatusJson());
    } else if (method == "POST" && target.compare(0, 7, "/upload") == 0) {
        handlePkgUpload(clientFd, target, headerBlock, bodyRemainder);
    } else {
        sendHttpResponse(clientFd, 404, "Not Found", "application/json", "{\"error\":\"Not found\"}");
    }
}

bool HttpServer::handlePkgUpload(int clientFd,
                                 const std::string& requestTarget,
                                 const std::string& headerBlock,
                                 const std::string& initialBodyBytes) {
    const std::string contentLengthStr = findHeaderValue(headerBlock, "Content-Length");
    const std::uint64_t contentLength = contentLengthStr.empty()
        ? 0ULL
        : parseUint64(contentLengthStr);

    const std::string contentType = findHeaderValue(headerBlock, "Content-Type");
    const std::string boundary = extractMultipartBoundary(contentType);

    std::string savedPath;
    std::uint64_t bytesWritten = 0;
    bool ok = false;

    if (!boundary.empty()) {
        ok = streamMultipartUpload(clientFd, boundary, initialBodyBytes, contentLength, savedPath, bytesWritten);
    } else {
        std::string filename = extractQueryParam(requestTarget, "filename");
        if (filename.empty()) {
            filename = findHeaderValue(headerBlock, "X-Filename");
        }
        ok = streamRawBodyUpload(clientFd, filename, initialBodyBytes, contentLength, savedPath, bytesWritten);
    }

    if (!ok) {
        sendHttpResponse(clientFd, 400, "Bad Request", "application/json", "{\"ok\":false,\"error\":\"Upload failed\"}");
        return false;
    }

    const auto pkgInfo = omnilib::store::PkgInspector::inspectFile(savedPath);

    lockMutex();
    ++m_status.pkg_uploads_completed;
    m_status.last_uploaded_file = savedPath;
    unlockMutex();

    emitStateEvent("pkg_uploaded", savedPath);
    omnilib::core::EventBus::instance().enqueue(
        omnilib::core::EventType::ToastNotification,
        std::make_shared<omnilib::core::StringEventPayload>("HTTP PKG Upload", savedPath)
    );

    std::ostringstream resp;
    resp << "{\"ok\":true,\"path\":\"" << jsonEscape(savedPath)
         << "\",\"bytes\":" << bytesWritten
         << ",\"validMagic\":" << (pkgInfo.validMagic ? "true" : "false")
         << ",\"contentId\":\"" << jsonEscape(pkgInfo.contentId) << "\"}";
    sendHttpResponse(clientFd, 200, "OK", "application/json; charset=utf-8", resp.str());
    return true;
}

bool HttpServer::streamMultipartUpload(int clientFd,
                                       const std::string& boundary,
                                       const std::string& initialBodyBytes,
                                       std::uint64_t contentLength,
                                       std::string& outSavedPath,
                                       std::uint64_t& outBytesWritten) {
    std::string buffer = initialBodyBytes;
    std::uint64_t totalRead = initialBodyBytes.size();
    char netBuf[8192];

    auto readMore = [&]() -> bool {
        if (contentLength > 0 && totalRead >= contentLength) {
            return false;
        }
        const ssize_t n = recv(clientFd, netBuf, sizeof(netBuf), 0);
        if (n <= 0) {
            return false;
        }
        buffer.append(netBuf, static_cast<std::size_t>(n));
        totalRead += static_cast<std::uint64_t>(n);
        return true;
    };

    while (buffer.find("\r\n\r\n") == std::string::npos && buffer.size() < kMaxHeaderBytes) {
        if (!readMore()) {
            break;
        }
    }

    const std::size_t partHdrEnd = buffer.find("\r\n\r\n");
    if (partHdrEnd == std::string::npos) {
        return false;
    }

    const std::string partHeaders = buffer.substr(0, partHdrEnd);
    std::string filename = extractDispositionFilename(partHeaders);
    filename = sanitizePkgFilename(filename);

    std::string uploadDir;
    lockMutex();
    uploadDir = m_refs.uploadDir;
    unlockMutex();
    ensureUploadDirectory(uploadDir);

    outSavedPath = uploadDir + "/" + filename;
    std::FILE* fp = std::fopen(outSavedPath.c_str(), "wb");
    if (fp == nullptr) {
        return false;
    }

    buffer.erase(0, partHdrEnd + 4);
    const std::string endMarker = "\r\n--" + boundary;
    outBytesWritten = 0;
    bool finished = false;

    while (!finished && !m_stopRequested.load(std::memory_order_acquire)) {
        const std::size_t endPos = buffer.find(endMarker);
        if (endPos != std::string::npos) {
            if (endPos > 0) {
                std::fwrite(buffer.data(), 1, endPos, fp);
                outBytesWritten += endPos;
            }
            finished = true;
            break;
        }

        if (buffer.size() > endMarker.size() + 4) {
            const std::size_t safeFlush = buffer.size() - (endMarker.size() + 4);
            std::fwrite(buffer.data(), 1, safeFlush, fp);
            outBytesWritten += safeFlush;
            buffer.erase(0, safeFlush);
        }

        if (!readMore()) {
            if (!buffer.empty()) {
                std::fwrite(buffer.data(), 1, buffer.size(), fp);
                outBytesWritten += buffer.size();
                buffer.clear();
            }
            finished = true;
        }
    }

    std::fflush(fp);
    std::fclose(fp);
    return outBytesWritten > 0;
}

bool HttpServer::streamRawBodyUpload(int clientFd,
                                     const std::string& filename,
                                     const std::string& initialBodyBytes,
                                     std::uint64_t contentLength,
                                     std::string& outSavedPath,
                                     std::uint64_t& outBytesWritten) {
    std::string uploadDir;
    lockMutex();
    uploadDir = m_refs.uploadDir;
    unlockMutex();
    ensureUploadDirectory(uploadDir);

    const std::string clean = sanitizePkgFilename(filename);
    outSavedPath = uploadDir + "/" + clean;
    std::FILE* fp = std::fopen(outSavedPath.c_str(), "wb");
    if (fp == nullptr) {
        return false;
    }

    outBytesWritten = 0;
    if (!initialBodyBytes.empty()) {
        std::fwrite(initialBodyBytes.data(), 1, initialBodyBytes.size(), fp);
        outBytesWritten += initialBodyBytes.size();
    }

    std::vector<char> ioBuf(kIoBufferSize);
    while ((contentLength == 0 || outBytesWritten < contentLength) &&
           !m_stopRequested.load(std::memory_order_acquire)) {
        const std::size_t toRead = (contentLength > 0)
            ? static_cast<std::size_t>(std::min<std::uint64_t>(ioBuf.size(), contentLength - outBytesWritten))
            : ioBuf.size();
        const ssize_t n = recv(clientFd, ioBuf.data(), toRead, 0);
        if (n <= 0) {
            break;
        }
        std::fwrite(ioBuf.data(), 1, static_cast<std::size_t>(n), fp);
        outBytesWritten += static_cast<std::uint64_t>(n);
    }

    std::fflush(fp);
    std::fclose(fp);
    return outBytesWritten > 0;
}

std::string HttpServer::buildStatusJson() const {
    HttpTelemetryRefs refsCopy;
    lockMutex();
    refsCopy = m_refs;
    unlockMutex();

    const auto thermal = refsCopy.thermalManager ? refsCopy.thermalManager->getSnapshot()
                                                 : omnilib::hardware::ThermalSnapshot{};
    const auto mem = refsCopy.systemAnalyzer ? refsCopy.systemAnalyzer->sampleMemory()
                                             : omnilib::hardware::MemorySnapshot{};
    const auto downloads = refsCopy.downloadManager ? refsCopy.downloadManager->getQueueSnapshot()
                                                    : std::vector<DownloadTask>{};

    std::uint64_t hddFreeBytes = 0;
    if (refsCopy.fileManager != nullptr) {
        for (const auto& dev : refsCopy.fileManager->detectStorageDevices()) {
            if (dev.mount_path == "/dev_hdd0" && dev.mounted) {
                hddFreeBytes = dev.free_bytes;
                break;
            }
        }
    }

    std::ostringstream oss;
    oss << "{"
        << "\"cellTempC\":" << thermal.cell_temp_c << ","
        << "\"rsxTempC\":" << thermal.rsx_temp_c << ","
        << "\"fanPercent\":" << static_cast<unsigned>(thermal.fan_speed_percent) << ","
        << "\"ramUsedPercent\":" << mem.used_percent << ","
        << "\"hddFreeBytes\":" << hddFreeBytes << ","
        << "\"downloadCount\":" << downloads.size() << ","
        << "\"downloads\":[";

    for (std::size_t i = 0; i < downloads.size(); ++i) {
        if (i > 0) {
            oss << ",";
        }
        oss << "{\"title\":\"" << jsonEscape(downloads[i].title) << "\","
            << "\"state\":\"" << DownloadManager::stateToString(downloads[i].state) << "\","
            << "\"progress\":" << downloads[i].progress_percent << ","
            << "\"speedKbps\":" << (downloads[i].speed_bps / 1024.0) << "}";
    }
    oss << "]}";
    return oss.str();
}

std::string HttpServer::buildDashboardHtml() const {
    std::ostringstream html;
    html << "<!DOCTYPE html><html lang='ar' dir='rtl'><head><meta charset='utf-8'>"
         << "<meta name='viewport' content='width=device-width,initial-scale=1'>"
         << "<title>OmniLib XMB Pro — Web Console</title>"
         << "<style>"
         << "body{margin:0;font-family:system-ui,-apple-system,sans-serif;background:#090d16;color:#e2e8f0;padding:20px;}"
         << ".wrap{max-width:920px;margin:0 auto;display:grid;gap:16px;}"
         << ".card{background:#111827;border:1px solid #1e293b;border-radius:12px;padding:18px;}"
         << ".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(170px,1fr));gap:12px;}"
         << ".stat{background:#0b1120;border:1px solid #1e293b;border-radius:10px;padding:12px;}"
         << ".k{font-size:12px;color:#94a3b8;} .v{font-size:22px;font-weight:700;color:#38bdf8;margin-top:4px;}"
         << "button{background:#2563eb;color:#fff;border:0;border-radius:8px;padding:10px 16px;font-weight:600;cursor:pointer;}"
         << "input[type=file]{color:#cbd5e1;margin:8px 0;display:block;width:100%;}"
         << ".bar{height:8px;background:#1e293b;border-radius:99px;overflow:hidden;margin-top:6px;}"
         << ".fill{height:100%;background:#38bdf8;}"
         << "</style></head><body><div class='wrap'>"
         << "<div class='card'><h1 style='margin:0 0 6px'>OmniLib XMB Pro (OMNI00001)</h1>"
         << "<div style='color:#94a3b8;font-size:13px'>لوحة مراقبة PS3 ورفع حزم .pkg عبر الشبكة المحلية</div></div>"
         << "<div class='card'><div class='grid' id='stats'>"
         << "<div class='stat'><div class='k'>حرارة CELL</div><div class='v' id='cell'>-- °C</div></div>"
         << "<div class='stat'><div class='k'>حرارة RSX</div><div class='v' id='rsx'>-- °C</div></div>"
         << "<div class='stat'><div class='k'>المروحة</div><div class='v' id='fan'>--%</div></div>"
         << "<div class='stat'><div class='k'>المساحة الحرة HDD</div><div class='v' id='hdd'>-- GB</div></div>"
         << "</div></div>"
         << "<div class='card'><h2 style='margin-top:0;font-size:17px'>رفع ملف PKG إلى /dev_hdd0/packages/</h2>"
         << "<form method='POST' action='/upload' enctype='multipart/form-data'>"
         << "<input type='file' name='pkgfile' accept='.pkg' required>"
         << "<button type='submit'>رفع الحزمة الآن</button></form></div>"
         << "<div class='card'><h2 style='margin-top:0;font-size:17px'>طابور التحميلات النشطة</h2>"
         << "<div id='dlList' style='font-size:14px;color:#94a3b8'>جاري التحديث...</div></div>"
         << "</div><script>"
         << "async function poll(){try{const r=await fetch('/api/status');const d=await r.json();"
         << "document.getElementById('cell').textContent=d.cellTempC.toFixed(1)+' °C';"
         << "document.getElementById('rsx').textContent=d.rsxTempC.toFixed(1)+' °C';"
         << "document.getElementById('fan').textContent=d.fanPercent+'%';"
         << "document.getElementById('hdd').textContent=(d.hddFreeBytes/1073741824).toFixed(1)+' GB';"
         << "const el=document.getElementById('dlList');"
         << "el.innerHTML=d.downloads.length?d.downloads.map(x=>`<div style='margin:8px 0'><b>${x.title}</b> (${x.state} ${x.progress.toFixed(1)}%)<div class='bar'><div class='fill' style='width:${x.progress}%'></div></div></div>`).join(''):'لا توجد تحميلات نشطة.';"
         << "}catch(e){}}poll();setInterval(poll,2000);"
         << "</script></body></html>";
    return html.str();
}

void HttpServer::sendHttpResponse(int clientFd,
                                  int statusCode,
                                  const char* statusText,
                                  const char* contentType,
                                  const std::string& body) const {
    std::ostringstream hdr;
    hdr << "HTTP/1.1 " << statusCode << " " << statusText << "\r\n"
        << "Content-Type: " << contentType << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Connection: close\r\n"
        << "Cache-Control: no-store\r\n\r\n";

    const std::string headStr = hdr.str();
    send(clientFd, headStr.data(), headStr.size(), 0);
    if (!body.empty()) {
        send(clientFd, body.data(), body.size(), 0);
    }
}

void HttpServer::emitStateEvent(const std::string& stateLabel, const std::string& detail) const {
    omnilib::core::EventBus::instance().enqueue(
        omnilib::core::EventType::HttpServerStateChanged,
        std::make_shared<omnilib::core::StringEventPayload>(stateLabel, detail)
    );
}

} // namespace omnilib::network
