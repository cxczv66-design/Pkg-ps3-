#include "fs/ArchiveManager.hpp"
#include "fs/FileManager.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef __lv2ppu__
#include <sys/file.h>
#else
#include <unistd.h>
#endif

namespace omnilib::fs {

namespace {

constexpr const char* kArcTag = "ArchiveManager";

constexpr std::uint32_t kZipLocalSig   = 0x04034B50U;
constexpr std::uint32_t kZipCentralSig = 0x02014B50U;
constexpr std::uint32_t kZipEocdSig    = 0x06054B50U;

constexpr std::uint16_t kZipMethodStore   = 0U;
constexpr std::uint16_t kZipMethodDeflate = 8U;

inline std::uint16_t readLe16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(p[0]) |
        (static_cast<std::uint16_t>(p[1]) << 8U)
    );
}

inline std::uint32_t readLe32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8U) |
           (static_cast<std::uint32_t>(p[2]) << 16U) |
           (static_cast<std::uint32_t>(p[3]) << 24U);
}

inline void writeLe16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
}

inline void writeLe32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
}

std::string toLowerAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

std::string sanitizeArchivePath(std::string raw) {
    for (char& ch : raw) {
        if (ch == '\\') {
            ch = '/';
        }
    }
    while (raw.size() >= 2 && raw[0] == '.' && raw[1] == '/') {
        raw.erase(0, 2);
    }
    while (!raw.empty() && raw.front() == '/') {
        raw.erase(0, 1);
    }
    return raw;
}

class BinaryFile final {
public:
    BinaryFile() = default;
    ~BinaryFile() { close(); }

    BinaryFile(const BinaryFile&) = delete;
    BinaryFile& operator=(const BinaryFile&) = delete;

    bool openRead(const std::string& path) {
        close();
#ifdef __lv2ppu__
        sysFSStat st{};
        if (sysFsStat(path.c_str(), &st) != 0) {
            return false;
        }
        if (sysFsOpen(path.c_str(), SYS_O_RDONLY, &m_fd, nullptr, 0) != 0) {
            m_fd = -1;
            return false;
        }
        m_size = static_cast<std::uint64_t>(st.st_size);
        m_open = true;
        return true;
#else
        m_fp = std::fopen(path.c_str(), "rb");
        if (m_fp == nullptr) {
            return false;
        }
        if (std::fseek(m_fp, 0, SEEK_END) == 0) {
            const long len = std::ftell(m_fp);
            m_size = (len > 0) ? static_cast<std::uint64_t>(len) : 0ULL;
            std::fseek(m_fp, 0, SEEK_SET);
        }
        m_open = true;
        return true;
#endif
    }

    bool openWrite(const std::string& path) {
        close();
        m_writeMode = true;
#ifdef __lv2ppu__
        if (sysFsOpen(path.c_str(), SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &m_fd, nullptr, 0) != 0) {
            m_fd = -1;
            return false;
        }
        m_open = true;
        return true;
#else
        m_fp = std::fopen(path.c_str(), "wb");
        if (m_fp == nullptr) {
            return false;
        }
        m_open = true;
        return true;
#endif
    }

    void close() {
        if (!m_open) {
            return;
        }
#ifdef __lv2ppu__
        if (m_fd >= 0) {
            sysFsClose(m_fd);
            m_fd = -1;
        }
#else
        if (m_fp != nullptr) {
            std::fclose(m_fp);
            m_fp = nullptr;
        }
#endif
        m_open = false;
        m_writeMode = false;
    }

    bool seek(std::uint64_t offset) {
        if (!m_open) {
            return false;
        }
#ifdef __lv2ppu__
        u64 actualPos = 0;
        return sysFsLseek(m_fd, static_cast<s64>(offset), SEEK_SET, &actualPos) == 0;
#else
        return std::fseek(m_fp, static_cast<long>(offset), SEEK_SET) == 0;
#endif
    }

    bool tell(std::uint64_t& outOffset) {
        if (!m_open) {
            return false;
        }
#ifdef __lv2ppu__
        u64 actualPos = 0;
        if (sysFsLseek(m_fd, 0, SEEK_CUR, &actualPos) != 0) {
            return false;
        }
        outOffset = static_cast<std::uint64_t>(actualPos);
        return true;
#else
        const long pos = std::ftell(m_fp);
        if (pos < 0) {
            return false;
        }
        outOffset = static_cast<std::uint64_t>(pos);
        return true;
#endif
    }

    std::size_t read(void* dst, std::size_t bytes) {
        if (!m_open || bytes == 0) {
            return 0;
        }
#ifdef __lv2ppu__
        u64 got = 0;
        if (sysFsRead(m_fd, dst, static_cast<u64>(bytes), &got) != 0) {
            return 0;
        }
        return static_cast<std::size_t>(got);
#else
        return std::fread(dst, 1, bytes, m_fp);
#endif
    }

    bool readExact(void* dst, std::size_t bytes) {
        auto* out = static_cast<std::uint8_t*>(dst);
        std::size_t total = 0;
        while (total < bytes) {
            const std::size_t got = read(out + total, bytes - total);
            if (got == 0) {
                return false;
            }
            total += got;
        }
        return true;
    }

    bool writeAll(const void* src, std::size_t bytes) {
        if (!m_open || !m_writeMode) {
            return false;
        }
        if (bytes == 0) {
            return true;
        }
        const auto* ptr = static_cast<const std::uint8_t*>(src);
        std::size_t written = 0;
#ifdef __lv2ppu__
        while (written < bytes) {
            u64 chunk = 0;
            if (sysFsWrite(m_fd, ptr + written, static_cast<u64>(bytes - written), &chunk) != 0 || chunk == 0) {
                return false;
            }
            written += static_cast<std::size_t>(chunk);
        }
        return true;
#else
        while (written < bytes) {
            const std::size_t chunk = std::fwrite(ptr + written, 1, bytes - written, m_fp);
            if (chunk == 0) {
                return false;
            }
            written += chunk;
        }
        return true;
#endif
    }

    std::uint64_t size() const noexcept { return m_size; }
    bool isOpen() const noexcept { return m_open; }

private:
#ifdef __lv2ppu__
    s32 m_fd{-1};
#else
    FILE* m_fp{nullptr};
#endif
    std::uint64_t m_size{0};
    bool m_open{false};
    bool m_writeMode{false};
};

struct ZipCentralRecord {
    ArchiveEntryInfo info;
    std::uint64_t localHeaderOffset{0};
};

bool parseZipCentralDirectory(BinaryFile& file,
                              std::vector<ZipCentralRecord>& outRecords,
                              std::string& outError) {
    outRecords.clear();
    const std::uint64_t fileSize = file.size();
    if (fileSize < 22ULL) {
        outError = "File too small to be a ZIP archive";
        return false;
    }

    // Search up to last 64KB + 22 bytes for EOCD signature 0x06054B50
    const std::size_t tailWindow = static_cast<std::size_t>(std::min<std::uint64_t>(fileSize, 65557ULL));
    const std::uint64_t tailStart = fileSize - tailWindow;
    std::vector<std::uint8_t> tail(tailWindow);

    if (!file.seek(tailStart) || !file.readExact(tail.data(), tailWindow)) {
        outError = "Failed to read ZIP tail";
        return false;
    }

    std::size_t eocdPos = std::string::npos;
    for (std::size_t i = tailWindow - 22U; ; --i) {
        if (readLe32(tail.data() + i) == kZipEocdSig) {
            const std::uint16_t commentLen = readLe16(tail.data() + i + 20U);
            if (i + 22U + commentLen == tailWindow) {
                eocdPos = i;
                break;
            }
        }
        if (i == 0) {
            break;
        }
    }

    if (eocdPos == std::string::npos) {
        outError = "ZIP End of Central Directory signature not found";
        return false;
    }

    const std::uint16_t entryCount = readLe16(tail.data() + eocdPos + 10U);
    const std::uint32_t cdSize     = readLe32(tail.data() + eocdPos + 12U);
    const std::uint32_t cdOffset   = readLe32(tail.data() + eocdPos + 16U);

    if (static_cast<std::uint64_t>(cdOffset) + static_cast<std::uint64_t>(cdSize) > fileSize) {
        outError = "ZIP Central Directory exceeds file bounds";
        return false;
    }

    if (entryCount == 0 || cdSize == 0) {
        return true;
    }

    std::vector<std::uint8_t> cd(cdSize);
    if (!file.seek(cdOffset) || !file.readExact(cd.data(), cdSize)) {
        outError = "Failed to read ZIP Central Directory";
        return false;
    }

    outRecords.reserve(entryCount);
    std::size_t cursor = 0;
    for (std::uint16_t idx = 0; idx < entryCount; ++idx) {
        if (cursor + 46U > cd.size() || readLe32(cd.data() + cursor) != kZipCentralSig) {
            outError = "Malformed ZIP Central Directory header";
            return false;
        }

        const std::uint16_t method     = readLe16(cd.data() + cursor + 10U);
        const std::uint32_t crc        = readLe32(cd.data() + cursor + 16U);
        const std::uint32_t compSize   = readLe32(cd.data() + cursor + 20U);
        const std::uint32_t uncompSize = readLe32(cd.data() + cursor + 24U);
        const std::uint16_t nameLen    = readLe16(cd.data() + cursor + 28U);
        const std::uint16_t extraLen   = readLe16(cd.data() + cursor + 30U);
        const std::uint16_t commLen    = readLe16(cd.data() + cursor + 32U);
        const std::uint32_t localOff   = readLe32(cd.data() + cursor + 42U);

        if (cursor + 46U + nameLen + extraLen + commLen > cd.size()) {
            outError = "Truncated ZIP Central Directory entry";
            return false;
        }

        std::string rawName(reinterpret_cast<const char*>(cd.data() + cursor + 46U), nameLen);
        std::string cleanName = sanitizeArchivePath(std::move(rawName));

        ZipCentralRecord rec;
        rec.info.is_dir = (!cleanName.empty() && cleanName.back() == '/');
        rec.info.path = std::move(cleanName);
        rec.info.method = method;
        rec.info.crc32 = crc;
        rec.info.compressed_size = compSize;
        rec.info.uncompressed_size = uncompSize;
        rec.localHeaderOffset = localOff;
        outRecords.push_back(std::move(rec));

        cursor += 46U + nameLen + extraLen + commLen;
    }

    return true;
}

std::uint64_t parseOctalField(const std::uint8_t* field, std::size_t len) noexcept {
    std::uint64_t value = 0;
    std::size_t i = 0;
    while (i < len && (field[i] == ' ' || field[i] == '\0')) {
        ++i;
    }
    while (i < len && field[i] >= '0' && field[i] <= '7') {
        value = (value << 3U) | static_cast<std::uint64_t>(field[i] - '0');
        ++i;
    }
    return value;
}

bool verifyTarHeaderChecksum(const std::uint8_t* block) noexcept {
    const std::uint64_t expected = parseOctalField(block + 148, 8);
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < 512U; ++i) {
        const std::uint8_t byteVal = (i >= 148U && i < 156U) ? static_cast<std::uint8_t>(' ') : block[i];
        sum += byteVal;
    }
    return sum == expected;
}

bool isAllZeroBlock(const std::uint8_t* block, std::size_t len) noexcept {
    for (std::size_t i = 0; i < len; ++i) {
        if (block[i] != 0) {
            return false;
        }
    }
    return true;
}

struct ZipBuildSource {
    std::string absPath;
    std::string relPath;
    bool isDir{false};
    std::uint64_t sizeBytes{0};
};

void collectZipSourcesRecursive(const std::string& currentPath,
                                const std::string& relPrefix,
                                std::vector<ZipBuildSource>& outSources) {
    FileEntry st;
    if (!FileManager::statPath(currentPath, st)) {
        return;
    }
    if (!st.is_dir) {
        outSources.push_back(ZipBuildSource{currentPath, relPrefix, false, st.size_bytes});
        return;
    }

    if (!relPrefix.empty()) {
        std::string dirEntryName = relPrefix;
        if (dirEntryName.back() != '/') {
            dirEntryName.push_back('/');
        }
        outSources.push_back(ZipBuildSource{currentPath, dirEntryName, true, 0});
    }

    std::vector<FileEntry> children;
    if (!FileManager::listDirectory(currentPath, children, false)) {
        return;
    }
    for (const auto& child : children) {
        const std::string nextRel = relPrefix.empty() ? child.name : (relPrefix + "/" + child.name);
        collectZipSourcesRecursive(child.full_path, nextRel, outSources);
    }
}

} // namespace

ArchiveFormat ArchiveManager::detectFormat(const std::string& archivePath) noexcept {
    const std::string lower = toLowerAscii(archivePath);
    if (lower.size() >= 7 && lower.compare(lower.size() - 7, 7, ".tar.gz") == 0) {
        return ArchiveFormat::TarGz;
    }
    if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".tgz") == 0) {
        return ArchiveFormat::TarGz;
    }
    if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".zip") == 0) {
        return ArchiveFormat::Zip;
    }
    return ArchiveFormat::Unknown;
}

bool ArchiveManager::isSafeRelativePath(const std::string& entryPath) noexcept {
    if (entryPath.empty() || entryPath.front() == '/') {
        return false;
    }
    if (entryPath.find('\0') != std::string::npos || entryPath.find(':') != std::string::npos) {
        return false;
    }

    std::size_t start = 0;
    while (start <= entryPath.size()) {
        const std::size_t slash = entryPath.find('/', start);
        const std::size_t len = (slash == std::string::npos) ? (entryPath.size() - start) : (slash - start);
        if (len == 2 && entryPath[start] == '.' && entryPath[start + 1] == '.') {
            return false;
        }
        if (slash == std::string::npos) {
            break;
        }
        start = slash + 1;
    }
    return true;
}

bool ArchiveManager::ensureDirectoryTree(const std::string& dirPath) const {
    if (dirPath.empty() || dirPath == "/") {
        return true;
    }

    std::string current;
    current.reserve(dirPath.size());
    for (std::size_t i = 0; i < dirPath.size(); ++i) {
        const char ch = dirPath[i];
        current.push_back(ch);
        if ((ch == '/' && current.size() > 1) || i + 1 == dirPath.size()) {
            std::string probe = current;
            if (probe.size() > 1 && probe.back() == '/') {
                probe.pop_back();
            }
            if (!probe.empty()) {
                FileEntry st;
                if (!FileManager::statPath(probe, st)) {
#ifdef __lv2ppu__
                    sysFsMkdir(probe.c_str(), 0777);
#else
                    FileManager fm;
                    fm.createDirectory(probe);
#endif
                }
            }
        }
    }
    FileEntry check;
    return FileManager::statPath(dirPath, check) && check.is_dir;
}

void ArchiveManager::emitProgress(const std::string& op,
                                  const std::string& currentItem,
                                  std::size_t filesDone,
                                  std::size_t filesTotal,
                                  std::uint64_t bytesDone,
                                  std::uint64_t bytesTotal,
                                  bool completed) const {
    auto payload = std::make_shared<omnilib::core::ProgressEventPayload>();
    payload->taskId = op;
    payload->title = currentItem;
    payload->stateLabel = completed ? "COMPLETED" : "RUNNING";
    payload->bytesDone = bytesDone;
    payload->bytesTotal = bytesTotal;
    if (bytesTotal > 0) {
        payload->progressPercent = static_cast<float>(
            std::min(100.0, (static_cast<double>(bytesDone) * 100.0) / static_cast<double>(bytesTotal))
        );
    } else if (filesTotal > 0) {
        payload->progressPercent = static_cast<float>(
            std::min(100.0, (static_cast<double>(filesDone) * 100.0) / static_cast<double>(filesTotal))
        );
    } else {
        payload->progressPercent = completed ? 100.0f : 0.0f;
    }

    omnilib::core::EventBus::instance().enqueue(
        completed ? omnilib::core::EventType::FileOperationCompleted
                  : omnilib::core::EventType::FileOperationProgress,
        payload
    );
}

bool ArchiveManager::listZipEntries(const std::string& zipPath,
                                    std::vector<ArchiveEntryInfo>& outEntries) const {
    outEntries.clear();
    BinaryFile file;
    if (!file.openRead(zipPath)) {
        return false;
    }
    std::vector<ZipCentralRecord> records;
    std::string err;
    if (!parseZipCentralDirectory(file, records, err)) {
        OMNI_LOG_WARN(kArcTag, "ZIP listing failed (%s): %s", zipPath.c_str(), err.c_str());
        return false;
    }
    outEntries.reserve(records.size());
    for (const auto& rec : records) {
        outEntries.push_back(rec.info);
    }
    return true;
}

ArchiveResult ArchiveManager::extractZip(const std::string& zipPath, const std::string& destDir) {
    ArchiveResult result;
    result.archive_path = zipPath;
    result.target_dir = destDir;

    if (m_active.exchange(true, std::memory_order_acq_rel)) {
        result.error_message = "Another archive operation is already active";
        return result;
    }
    m_cancelRequested.store(false, std::memory_order_release);

    auto clearActive = [this]() {
        m_active.store(false, std::memory_order_release);
    };

    BinaryFile zipFile;
    if (!zipFile.openRead(zipPath)) {
        result.error_message = "Unable to open ZIP archive: " + zipPath;
        clearActive();
        return result;
    }

    std::vector<ZipCentralRecord> records;
    if (!parseZipCentralDirectory(zipFile, records, result.error_message)) {
        clearActive();
        return result;
    }

    if (!ensureDirectoryTree(destDir)) {
        result.error_message = "Unable to create destination directory: " + destDir;
        clearActive();
        return result;
    }

    result.total_files = records.size();
    std::uint64_t totalBytes = 0;
    for (const auto& r : records) {
        totalBytes += r.info.uncompressed_size;
    }

    auto startPayload = std::make_shared<omnilib::core::StringEventPayload>("extract_zip", zipPath);
    omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::FileOperationStarted, startPayload);

    std::vector<std::uint8_t> inBuf(kIoBufferBytes);
    std::vector<std::uint8_t> outBuf(kIoBufferBytes);

    for (const auto& rec : records) {
        if (m_cancelRequested.load(std::memory_order_acquire)) {
            result.cancelled = true;
            result.error_message = "Extraction cancelled by user";
            emitProgress("extract_zip", rec.info.path, result.files_processed, result.total_files,
                         result.bytes_processed, totalBytes, true);
            clearActive();
            return result;
        }

        if (!isSafeRelativePath(rec.info.path)) {
            OMNI_LOG_WARN(kArcTag, "Skipping unsafe ZIP entry path: %s", rec.info.path.c_str());
            continue;
        }

        const std::string targetPath = FileManager::joinPath(destDir, rec.info.path);
        if (rec.info.is_dir) {
            ensureDirectoryTree(targetPath);
            ++result.files_processed;
            emitProgress("extract_zip", rec.info.path, result.files_processed, result.total_files,
                         result.bytes_processed, totalBytes, false);
            continue;
        }

        ensureDirectoryTree(FileManager::parentPath(targetPath));

        std::uint8_t lfh[30]{};
        if (!zipFile.seek(rec.localHeaderOffset) ||
            !zipFile.readExact(lfh, sizeof(lfh)) ||
            readLe32(lfh) != kZipLocalSig) {
            result.error_message = "Invalid ZIP local header for: " + rec.info.path;
            clearActive();
            return result;
        }

        const std::uint16_t lfhNameLen  = readLe16(lfh + 26U);
        const std::uint16_t lfhExtraLen = readLe16(lfh + 28U);
        const std::uint64_t dataOffset  = rec.localHeaderOffset + 30ULL + lfhNameLen + lfhExtraLen;
        if (!zipFile.seek(dataOffset)) {
            result.error_message = "Failed to seek to ZIP payload for: " + rec.info.path;
            clearActive();
            return result;
        }

        BinaryFile outFile;
        if (!outFile.openWrite(targetPath)) {
            result.error_message = "Unable to create output file: " + targetPath;
            clearActive();
            return result;
        }

        uLong runningCrc = crc32(0L, Z_NULL, 0);

        if (rec.info.method == kZipMethodStore) {
            std::uint64_t remaining = rec.info.compressed_size;
            while (remaining > 0) {
                if (m_cancelRequested.load(std::memory_order_acquire)) {
                    result.cancelled = true;
                    result.error_message = "Extraction cancelled by user";
                    clearActive();
                    return result;
                }
                const std::size_t toRead = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, inBuf.size()));
                if (!zipFile.readExact(inBuf.data(), toRead)) {
                    result.error_message = "Unexpected EOF in ZIP Store entry: " + rec.info.path;
                    clearActive();
                    return result;
                }
                if (!outFile.writeAll(inBuf.data(), toRead)) {
                    result.error_message = "Write failure for: " + targetPath;
                    clearActive();
                    return result;
                }
                runningCrc = crc32(runningCrc, inBuf.data(), static_cast<uInt>(toRead));
                remaining -= toRead;
                result.bytes_processed += toRead;
            }
        } else if (rec.info.method == kZipMethodDeflate) {
            z_stream zs{};
            if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
                result.error_message = "zlib inflateInit2 failed";
                clearActive();
                return result;
            }

            std::uint64_t remaining = rec.info.compressed_size;
            int zStatus = Z_OK;
            bool streamError = false;

            while (zStatus != Z_STREAM_END) {
                if (m_cancelRequested.load(std::memory_order_acquire)) {
                    inflateEnd(&zs);
                    result.cancelled = true;
                    result.error_message = "Extraction cancelled by user";
                    clearActive();
                    return result;
                }

                if (zs.avail_in == 0 && remaining > 0) {
                    const std::size_t toRead = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, inBuf.size()));
                    if (!zipFile.readExact(inBuf.data(), toRead)) {
                        streamError = true;
                        result.error_message = "Truncated deflate stream: " + rec.info.path;
                        break;
                    }
                    remaining -= toRead;
                    zs.next_in = inBuf.data();
                    zs.avail_in = static_cast<uInt>(toRead);
                } else if (zs.avail_in == 0 && remaining == 0) {
                    streamError = true;
                    result.error_message = "Incomplete deflate stream: " + rec.info.path;
                    break;
                }

                zs.next_out = outBuf.data();
                zs.avail_out = static_cast<uInt>(outBuf.size());

                zStatus = inflate(&zs, Z_NO_FLUSH);
                if (zStatus != Z_OK && zStatus != Z_STREAM_END) {
                    streamError = true;
                    result.error_message = "zlib inflate error in: " + rec.info.path;
                    break;
                }

                const std::size_t produced = outBuf.size() - zs.avail_out;
                if (produced > 0) {
                    if (!outFile.writeAll(outBuf.data(), produced)) {
                        streamError = true;
                        result.error_message = "Disk write failed for: " + targetPath;
                        break;
                    }
                    runningCrc = crc32(runningCrc, outBuf.data(), static_cast<uInt>(produced));
                    result.bytes_processed += produced;
                }
            }

            inflateEnd(&zs);
            if (streamError) {
                clearActive();
                return result;
            }
        } else {
            result.error_message = "Unsupported ZIP compression method (" +
                                   std::to_string(rec.info.method) + ") for: " + rec.info.path;
            clearActive();
            return result;
        }

        outFile.close();

        if (rec.info.crc32 != 0 && static_cast<std::uint32_t>(runningCrc) != rec.info.crc32) {
            result.error_message = "CRC-32 mismatch for: " + rec.info.path;
            clearActive();
            return result;
        }

        ++result.files_processed;
        emitProgress("extract_zip", rec.info.path, result.files_processed, result.total_files,
                     result.bytes_processed, totalBytes, false);
    }

    result.success = true;
    emitProgress("extract_zip", zipPath, result.files_processed, result.total_files,
                 result.bytes_processed, totalBytes, true);
    OMNI_LOG_INFO(kArcTag, "Extracted ZIP (%zu entries) -> %s", result.files_processed, destDir.c_str());
    clearActive();
    return result;
}

ArchiveResult ArchiveManager::extractTarGz(const std::string& tarGzPath, const std::string& destDir) {
    ArchiveResult result;
    result.archive_path = tarGzPath;
    result.target_dir = destDir;

    if (m_active.exchange(true, std::memory_order_acq_rel)) {
        result.error_message = "Another archive operation is already active";
        return result;
    }
    m_cancelRequested.store(false, std::memory_order_release);

    auto clearActive = [this]() {
        m_active.store(false, std::memory_order_release);
    };

    BinaryFile gzFile;
    if (!gzFile.openRead(tarGzPath)) {
        result.error_message = "Unable to open TAR.GZ archive: " + tarGzPath;
        clearActive();
        return result;
    }

    if (!ensureDirectoryTree(destDir)) {
        result.error_message = "Unable to create destination directory: " + destDir;
        clearActive();
        return result;
    }

    z_stream zs{};
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) {
        result.error_message = "zlib gzip inflateInit2 failed";
        clearActive();
        return result;
    }

    auto startPayload = std::make_shared<omnilib::core::StringEventPayload>("extract_targz", tarGzPath);
    omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::FileOperationStarted, startPayload);

    std::vector<std::uint8_t> inBuf(kIoBufferBytes);
    std::vector<std::uint8_t> outBuf(kIoBufferBytes);
    std::vector<std::uint8_t> tarRing;
    tarRing.reserve(kIoBufferBytes * 2);

    enum class TarState { Header, FileData, FilePad, Done };
    TarState state = TarState::Header;
    std::uint64_t currentFileRemaining = 0;
    std::size_t currentPadRemaining = 0;
    std::string pendingLongName;
    std::string activeEntryName;
    BinaryFile currentOutFile;

    auto handleTarStreamChunk = [&](const std::uint8_t* data, std::size_t len) -> bool {
        tarRing.insert(tarRing.end(), data, data + len);
        std::size_t consumed = 0;

        while (state != TarState::Done) {
            const std::size_t available = tarRing.size() - consumed;
            if (state == TarState::Header) {
                if (available < 512U) {
                    break;
                }
                const std::uint8_t* blk = tarRing.data() + consumed;
                if (isAllZeroBlock(blk, 512U)) {
                    consumed += 512U;
                    continue;
                }
                if (!verifyTarHeaderChecksum(blk)) {
                    result.error_message = "Corrupt USTAR header checksum";
                    return false;
                }

                const char typeFlag = static_cast<char>(blk[156]);
                const std::uint64_t entrySize = parseOctalField(blk + 124, 12);

                if (typeFlag == 'L') {
                    // GNU tar long filename payload follows in next block(s)
                    const std::size_t blocks = static_cast<std::size_t>((entrySize + 511ULL) / 512ULL);
                    const std::size_t needed = blocks * 512U;
                    if (available < 512U + needed) {
                        break; // Wait until full longname arrives
                    }
                    const char* longPtr = reinterpret_cast<const char*>(blk + 512U);
                    pendingLongName.assign(longPtr, strnlen(longPtr, static_cast<std::size_t>(entrySize)));
                    consumed += 512U + needed;
                    continue;
                }

                consumed += 512U;

                std::string nameField(reinterpret_cast<const char*>(blk), strnlen(reinterpret_cast<const char*>(blk), 100U));
                std::string prefixField(reinterpret_cast<const char*>(blk + 345), strnlen(reinterpret_cast<const char*>(blk + 345), 155U));
                std::string combinedName = prefixField.empty() ? nameField : (prefixField + "/" + nameField);
                if (!pendingLongName.empty()) {
                    combinedName = std::move(pendingLongName);
                    pendingLongName.clear();
                }

                activeEntryName = sanitizeArchivePath(std::move(combinedName));
                if (!isSafeRelativePath(activeEntryName)) {
                    // Skip unsafe entries safely by draining payload
                    currentFileRemaining = entrySize;
                    currentPadRemaining = static_cast<std::size_t>((512ULL - (entrySize % 512ULL)) % 512ULL);
                    state = (currentFileRemaining > 0) ? TarState::FileData : TarState::Header;
                    continue;
                }

                const std::string targetPath = FileManager::joinPath(destDir, activeEntryName);
                if (typeFlag == '5' || (!activeEntryName.empty() && activeEntryName.back() == '/')) {
                    ensureDirectoryTree(targetPath);
                    ++result.files_processed;
                    emitProgress("extract_targz", activeEntryName, result.files_processed, 0,
                                 result.bytes_processed, 0, false);
                } else if (typeFlag == '0' || typeFlag == '\0') {
                    ensureDirectoryTree(FileManager::parentPath(targetPath));
                    if (!currentOutFile.openWrite(targetPath)) {
                        result.error_message = "Unable to create TAR output file: " + targetPath;
                        return false;
                    }
                    currentFileRemaining = entrySize;
                    currentPadRemaining = static_cast<std::size_t>((512ULL - (entrySize % 512ULL)) % 512ULL);
                    if (currentFileRemaining == 0) {
                        currentOutFile.close();
                        ++result.files_processed;
                    } else {
                        state = TarState::FileData;
                    }
                } else {
                    // Skip unsupported link/special node payloads cleanly
                    currentFileRemaining = entrySize;
                    currentPadRemaining = static_cast<std::size_t>((512ULL - (entrySize % 512ULL)) % 512ULL);
                    if (currentFileRemaining > 0) {
                        state = TarState::FileData;
                    }
                }
            } else if (state == TarState::FileData) {
                if (available == 0) {
                    break;
                }
                const std::size_t take = static_cast<std::size_t>(std::min<std::uint64_t>(available, currentFileRemaining));
                if (currentOutFile.isOpen()) {
                    if (!currentOutFile.writeAll(tarRing.data() + consumed, take)) {
                        result.error_message = "Disk write failure during TAR.GZ extraction";
                        return false;
                    }
                }
                consumed += take;
                currentFileRemaining -= take;
                result.bytes_processed += take;

                if (currentFileRemaining == 0) {
                    currentOutFile.close();
                    ++result.files_processed;
                    emitProgress("extract_targz", activeEntryName, result.files_processed, 0,
                                 result.bytes_processed, 0, false);
                    state = (currentPadRemaining > 0) ? TarState::FilePad : TarState::Header;
                }
            } else if (state == TarState::FilePad) {
                if (available < currentPadRemaining) {
                    break;
                }
                consumed += currentPadRemaining;
                currentPadRemaining = 0;
                state = TarState::Header;
            }
        }

        if (consumed > 0) {
            tarRing.erase(tarRing.begin(), tarRing.begin() + static_cast<std::ptrdiff_t>(consumed));
        }
        return true;
    };

    int zStatus = Z_OK;
    bool ok = true;
    while (zStatus != Z_STREAM_END) {
        if (m_cancelRequested.load(std::memory_order_acquire)) {
            result.cancelled = true;
            result.error_message = "TAR.GZ extraction cancelled";
            ok = false;
            break;
        }

        if (zs.avail_in == 0) {
            const std::size_t got = gzFile.read(inBuf.data(), inBuf.size());
            if (got == 0) {
                result.error_message = "Unexpected EOF while reading .tar.gz";
                ok = false;
                break;
            }
            zs.next_in = inBuf.data();
            zs.avail_in = static_cast<uInt>(got);
        }

        zs.next_out = outBuf.data();
        zs.avail_out = static_cast<uInt>(outBuf.size());
        zStatus = inflate(&zs, Z_NO_FLUSH);
        if (zStatus != Z_OK && zStatus != Z_STREAM_END) {
            result.error_message = "zlib gzip inflate error";
            ok = false;
            break;
        }

        const std::size_t produced = outBuf.size() - zs.avail_out;
        if (produced > 0 && !handleTarStreamChunk(outBuf.data(), produced)) {
            ok = false;
            break;
        }
    }

    currentOutFile.close();
    inflateEnd(&zs);

    if (ok) {
        result.success = true;
        result.total_files = result.files_processed;
        emitProgress("extract_targz", tarGzPath, result.files_processed, result.total_files,
                     result.bytes_processed, result.bytes_processed, true);
        OMNI_LOG_INFO(kArcTag, "Extracted TAR.GZ (%zu entries) -> %s", result.files_processed, destDir.c_str());
    }

    clearActive();
    return result;
}

ArchiveResult ArchiveManager::extractAuto(const std::string& archivePath, const std::string& destDir) {
    switch (detectFormat(archivePath)) {
        case ArchiveFormat::Zip:
            return extractZip(archivePath, destDir);
        case ArchiveFormat::TarGz:
            return extractTarGz(archivePath, destDir);
        default: {
            ArchiveResult r;
            r.archive_path = archivePath;
            r.target_dir = destDir;
            r.error_message = "Unsupported archive extension (expected .zip, .tar.gz, or .tgz)";
            return r;
        }
    }
}

ArchiveResult ArchiveManager::createZip(const std::string& sourcePath,
                                        const std::string& destZipPath,
                                        int compressionLevel) {
    ArchiveResult result;
    result.archive_path = destZipPath;
    result.target_dir = sourcePath;

    if (m_active.exchange(true, std::memory_order_acq_rel)) {
        result.error_message = "Another archive operation is already active";
        return result;
    }
    m_cancelRequested.store(false, std::memory_order_release);

    auto clearActive = [this]() {
        m_active.store(false, std::memory_order_release);
    };

    const int safeLevel = std::clamp(compressionLevel, 0, 9);
    std::vector<ZipBuildSource> sources;
    FileEntry rootStat;
    if (!FileManager::statPath(sourcePath, rootStat)) {
        result.error_message = "Source path does not exist: " + sourcePath;
        clearActive();
        return result;
    }

    if (rootStat.is_dir) {
        collectZipSourcesRecursive(sourcePath, "", sources);
    } else {
        collectZipSourcesRecursive(sourcePath, FileManager::baseName(sourcePath), sources);
    }

    ensureDirectoryTree(FileManager::parentPath(destZipPath));
    BinaryFile outZip;
    if (!outZip.openWrite(destZipPath)) {
        result.error_message = "Cannot create output ZIP file: " + destZipPath;
        clearActive();
        return result;
    }

    result.total_files = sources.size();
    std::uint64_t totalBytes = 0;
    for (const auto& s : sources) {
        totalBytes += s.sizeBytes;
    }

    auto startPayload = std::make_shared<omnilib::core::StringEventPayload>("create_zip", destZipPath);
    omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::FileOperationStarted, startPayload);

    struct BuiltCdRecord {
        std::string relPath;
        std::uint16_t method{0};
        std::uint32_t crc32{0};
        std::uint32_t compSize{0};
        std::uint32_t uncompSize{0};
        std::uint32_t localOffset{0};
    };
    std::vector<BuiltCdRecord> cdRecords;
    cdRecords.reserve(sources.size());

    std::vector<std::uint8_t> inBuf(kIoBufferBytes);
    std::vector<std::uint8_t> outBuf(kIoBufferBytes);

    for (const auto& src : sources) {
        if (m_cancelRequested.load(std::memory_order_acquire)) {
            outZip.close();
            result.cancelled = true;
            result.error_message = "ZIP creation cancelled by user";
            clearActive();
            return result;
        }

        std::uint64_t localOff = 0;
        if (!outZip.tell(localOff)) {
            outZip.close();
            result.error_message = "Failed to query ZIP stream offset";
            clearActive();
            return result;
        }

        const std::uint16_t method = (src.isDir || safeLevel == 0 || src.sizeBytes == 0)
            ? kZipMethodStore
            : kZipMethodDeflate;

        std::vector<std::uint8_t> lfh;
        lfh.reserve(30U + src.relPath.size());
        writeLe32(lfh, kZipLocalSig);
        writeLe16(lfh, 20U); // Version needed 2.0
        writeLe16(lfh, 0U);  // General flags
        writeLe16(lfh, method);
        writeLe16(lfh, 0U);  // Mod time
        writeLe16(lfh, 0x5421U); // Mod date
        writeLe32(lfh, 0U);  // CRC placeholder (offset +14)
        writeLe32(lfh, 0U);  // Comp size placeholder (offset +18)
        writeLe32(lfh, 0U);  // Uncomp size placeholder (offset +22)
        writeLe16(lfh, static_cast<std::uint16_t>(src.relPath.size()));
        writeLe16(lfh, 0U);  // Extra len
        lfh.insert(lfh.end(), src.relPath.begin(), src.relPath.end());

        if (!outZip.writeAll(lfh.data(), lfh.size())) {
            outZip.close();
            result.error_message = "Failed writing ZIP local header";
            clearActive();
            return result;
        }

        BuiltCdRecord cdRec;
        cdRec.relPath = src.relPath;
        cdRec.method = method;
        cdRec.localOffset = static_cast<std::uint32_t>(localOff);

        if (!src.isDir && src.sizeBytes > 0) {
            BinaryFile inFile;
            if (!inFile.openRead(src.absPath)) {
                outZip.close();
                result.error_message = "Unable to read source file: " + src.absPath;
                clearActive();
                return result;
            }

            uLong runningCrc = crc32(0L, Z_NULL, 0);
            std::uint64_t totalRead = 0;
            std::uint64_t totalCompressed = 0;

            if (method == kZipMethodStore) {
                while (true) {
                    const std::size_t got = inFile.read(inBuf.data(), inBuf.size());
                    if (got == 0) {
                        break;
                    }
                    if (!outZip.writeAll(inBuf.data(), got)) {
                        outZip.close();
                        result.error_message = "Failed writing Store entry payload";
                        clearActive();
                        return result;
                    }
                    runningCrc = crc32(runningCrc, inBuf.data(), static_cast<uInt>(got));
                    totalRead += got;
                    totalCompressed += got;
                    result.bytes_processed += got;
                }
            } else {
                z_stream zs{};
                if (deflateInit2(&zs, safeLevel, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
                    outZip.close();
                    result.error_message = "zlib deflateInit2 failed";
                    clearActive();
                    return result;
                }

                bool eofReached = false;
                while (true) {
                    const std::size_t got = inFile.read(inBuf.data(), inBuf.size());
                    if (got == 0) {
                        eofReached = true;
                    } else {
                        runningCrc = crc32(runningCrc, inBuf.data(), static_cast<uInt>(got));
                        totalRead += got;
                        result.bytes_processed += got;
                    }

                    zs.next_in = inBuf.data();
                    zs.avail_in = static_cast<uInt>(got);
                    const int flushMode = eofReached ? Z_FINISH : Z_NO_FLUSH;

                    int dStatus = Z_OK;
                    do {
                        zs.next_out = outBuf.data();
                        zs.avail_out = static_cast<uInt>(outBuf.size());
                        dStatus = deflate(&zs, flushMode);
                        if (dStatus == Z_STREAM_ERROR) {
                            deflateEnd(&zs);
                            outZip.close();
                            result.error_message = "zlib deflate stream error";
                            clearActive();
                            return result;
                        }
                        const std::size_t produced = outBuf.size() - zs.avail_out;
                        if (produced > 0) {
                            if (!outZip.writeAll(outBuf.data(), produced)) {
                                deflateEnd(&zs);
                                outZip.close();
                                result.error_message = "Failed writing deflated payload";
                                clearActive();
                                return result;
                            }
                            totalCompressed += produced;
                        }
                    } while (zs.avail_out == 0);

                    if (eofReached && dStatus == Z_STREAM_END) {
                        break;
                    }
                }
                deflateEnd(&zs);
            }

            cdRec.crc32 = static_cast<std::uint32_t>(runningCrc);
            cdRec.compSize = static_cast<std::uint32_t>(totalCompressed);
            cdRec.uncompSize = static_cast<std::uint32_t>(totalRead);

            std::uint64_t endOff = 0;
            outZip.tell(endOff);
            std::vector<std::uint8_t> patch;
            patch.reserve(12);
            writeLe32(patch, cdRec.crc32);
            writeLe32(patch, cdRec.compSize);
            writeLe32(patch, cdRec.uncompSize);

            if (!outZip.seek(localOff + 14ULL) ||
                !outZip.writeAll(patch.data(), patch.size()) ||
                !outZip.seek(endOff)) {
                outZip.close();
                result.error_message = "Failed patching ZIP local header sizes";
                clearActive();
                return result;
            }
        }

        cdRecords.push_back(std::move(cdRec));
        ++result.files_processed;
        emitProgress("create_zip", src.relPath, result.files_processed, result.total_files,
                     result.bytes_processed, totalBytes, false);
    }

    std::uint64_t cdStartOffset = 0;
    outZip.tell(cdStartOffset);

    std::vector<std::uint8_t> cdBuffer;
    for (const auto& rec : cdRecords) {
        writeLe32(cdBuffer, kZipCentralSig);
        writeLe16(cdBuffer, 20U); // Version made by
        writeLe16(cdBuffer, 20U); // Version needed
        writeLe16(cdBuffer, 0U);  // Flags
        writeLe16(cdBuffer, rec.method);
        writeLe16(cdBuffer, 0U);
        writeLe16(cdBuffer, 0x5421U);
        writeLe32(cdBuffer, rec.crc32);
        writeLe32(cdBuffer, rec.compSize);
        writeLe32(cdBuffer, rec.uncompSize);
        writeLe16(cdBuffer, static_cast<std::uint16_t>(rec.relPath.size()));
        writeLe16(cdBuffer, 0U);
        writeLe16(cdBuffer, 0U);
        writeLe16(cdBuffer, 0U);
        writeLe16(cdBuffer, 0U);
        writeLe32(cdBuffer, (rec.relPath.back() == '/') ? 0x10U : 0x20U);
        writeLe32(cdBuffer, rec.localOffset);
        cdBuffer.insert(cdBuffer.end(), rec.relPath.begin(), rec.relPath.end());
    }

    if (!cdBuffer.empty() && !outZip.writeAll(cdBuffer.data(), cdBuffer.size())) {
        outZip.close();
        result.error_message = "Failed writing ZIP Central Directory";
        clearActive();
        return result;
    }

    std::vector<std::uint8_t> eocd;
    eocd.reserve(22U);
    writeLe32(eocd, kZipEocdSig);
    writeLe16(eocd, 0U);
    writeLe16(eocd, 0U);
    writeLe16(eocd, static_cast<std::uint16_t>(cdRecords.size()));
    writeLe16(eocd, static_cast<std::uint16_t>(cdRecords.size()));
    writeLe32(eocd, static_cast<std::uint32_t>(cdBuffer.size()));
    writeLe32(eocd, static_cast<std::uint32_t>(cdStartOffset));
    writeLe16(eocd, 0U);

    if (!outZip.writeAll(eocd.data(), eocd.size())) {
        outZip.close();
        result.error_message = "Failed writing ZIP EOCD";
        clearActive();
        return result;
    }

    outZip.close();
    result.success = true;
    emitProgress("create_zip", destZipPath, result.files_processed, result.total_files,
                 result.bytes_processed, totalBytes, true);
    OMNI_LOG_INFO(kArcTag, "Created ZIP (%zu entries) -> %s", result.files_processed, destZipPath.c_str());
    clearActive();
    return result;
}

omnilib::core::TaskFuture<ArchiveResult> ArchiveManager::extractZipAsync(omnilib::core::ThreadPool& pool,
                                                                         const std::string& zipPath,
                                                                         const std::string& destDir) {
    return pool.submit([this, zipPath, destDir]() {
        return extractZip(zipPath, destDir);
    });
}

omnilib::core::TaskFuture<ArchiveResult> ArchiveManager::extractTarGzAsync(omnilib::core::ThreadPool& pool,
                                                                           const std::string& tarGzPath,
                                                                           const std::string& destDir) {
    return pool.submit([this, tarGzPath, destDir]() {
        return extractTarGz(tarGzPath, destDir);
    });
}

omnilib::core::TaskFuture<ArchiveResult> ArchiveManager::extractAutoAsync(omnilib::core::ThreadPool& pool,
                                                                          const std::string& archivePath,
                                                                          const std::string& destDir) {
    return pool.submit([this, archivePath, destDir]() {
        return extractAuto(archivePath, destDir);
    });
}

omnilib::core::TaskFuture<ArchiveResult> ArchiveManager::createZipAsync(omnilib::core::ThreadPool& pool,
                                                                        const std::string& sourcePath,
                                                                        const std::string& destZipPath,
                                                                        int compressionLevel) {
    return pool.submit([this, sourcePath, destZipPath, compressionLevel]() {
        return createZip(sourcePath, destZipPath, compressionLevel);
    });
}

void ArchiveManager::requestCancel() noexcept {
    m_cancelRequested.store(true, std::memory_order_release);
}

bool ArchiveManager::isActive() const noexcept {
    return m_active.load(std::memory_order_acquire);
}

} // namespace omnilib::fs
