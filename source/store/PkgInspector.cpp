#include "store/PkgInspector.hpp"
#include "core/Logger.hpp"

#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>

#ifdef __lv2ppu__
#include <sys/file.h>
#else
#include <sys/stat.h>
#endif

namespace omnilib::store {

namespace {

inline std::uint16_t readBe16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(p[0]) << 8U) |
        static_cast<std::uint16_t>(p[1])
    );
}

inline std::uint32_t readBe32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24U) |
           (static_cast<std::uint32_t>(p[1]) << 16U) |
           (static_cast<std::uint32_t>(p[2]) << 8U)  |
           static_cast<std::uint32_t>(p[3]);
}

inline std::uint64_t readBe64(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint64_t>(p[0]) << 56U) |
           (static_cast<std::uint64_t>(p[1]) << 48U) |
           (static_cast<std::uint64_t>(p[2]) << 40U) |
           (static_cast<std::uint64_t>(p[3]) << 32U) |
           (static_cast<std::uint64_t>(p[4]) << 24U) |
           (static_cast<std::uint64_t>(p[5]) << 16U) |
           (static_cast<std::uint64_t>(p[6]) << 8U)  |
           static_cast<std::uint64_t>(p[7]);
}

bool isPrintableContentIdChar(unsigned char ch) noexcept {
    return std::isalnum(ch) != 0 || ch == '-' || ch == '_';
}

} // namespace

PkgHeaderInfo PkgInspector::inspectFile(const std::string& filePath) {
    PkgHeaderInfo info;
    if (filePath.empty()) {
        info.errorMessage = "Empty PKG file path";
        return info;
    }

    std::array<std::uint8_t, kHeaderProbeBytes> probe{};
    std::size_t bytesRead = 0;
    std::uint64_t fileSize = 0;

#ifdef __lv2ppu__
    sysFSStat st{};
    if (sysFsStat(filePath.c_str(), &st) != 0) {
        info.errorMessage = "Cannot stat PKG file";
        OMNI_LOG_WARN("PkgInspector", "sysFsStat failed for %s", filePath.c_str());
        return info;
    }
    fileSize = static_cast<std::uint64_t>(st.st_size);

    s32 fd = -1;
    if (sysFsOpen(filePath.c_str(), SYS_O_RDONLY, &fd, nullptr, 0) != 0) {
        info.errorMessage = "Cannot open PKG file";
        OMNI_LOG_WARN("PkgInspector", "sysFsOpen failed for %s", filePath.c_str());
        return info;
    }

    u64 readCount = 0;
    const s32 readRet = sysFsRead(fd, probe.data(), static_cast<u64>(probe.size()), &readCount);
    sysFsClose(fd);

    if (readRet != 0) {
        info.errorMessage = "Read error while probing PKG header";
        return info;
    }
    bytesRead = static_cast<std::size_t>(readCount);
#else
    struct stat st{};
    if (stat(filePath.c_str(), &st) != 0 || st.st_size < 0) {
        info.errorMessage = "Cannot stat PKG file";
        return info;
    }
    fileSize = static_cast<std::uint64_t>(st.st_size);

    FILE* fp = std::fopen(filePath.c_str(), "rb");
    if (fp == nullptr) {
        info.errorMessage = "Cannot open PKG file";
        return info;
    }
    bytesRead = std::fread(probe.data(), 1, probe.size(), fp);
    std::fclose(fp);
#endif

    info = parseHeaderBytes(probe.data(), bytesRead, fileSize);
    if (!info.integrityOk) {
        OMNI_LOG_WARN("PkgInspector", "PKG inspection failed (%s): %s",
                      filePath.c_str(), info.errorMessage.c_str());
    } else {
        OMNI_LOG_INFO("PkgInspector", "Verified PKG %s [%s | %llu bytes]",
                      info.contentId.c_str(), info.pkgTypeLabel.c_str(),
                      static_cast<unsigned long long>(info.actualFileSize));
    }
    return info;
}

PkgHeaderInfo PkgInspector::parseHeaderBytes(const std::uint8_t* buffer,
                                             std::size_t bufferSize,
                                             std::uint64_t actualFileSize) {
    PkgHeaderInfo info;
    info.actualFileSize = actualFileSize;

    if (buffer == nullptr || bufferSize < 0x60U) {
        info.errorMessage = "File smaller than minimum 96-byte PKG header";
        return info;
    }

    // Verify 0x7F 0x50 0x4B 0x47 ("\x7FPKG") magic
    const std::uint32_t magic = readBe32(buffer);
    if (magic != kPkgMagic) {
        info.validMagic = false;
        info.errorMessage = "Invalid PKG magic signature (expected 7F 50 4B 47)";
        return info;
    }
    info.validMagic = true;

    info.revision   = readBe16(buffer + 0x04);
    info.pkgType    = readBe16(buffer + 0x06);
    info.metaOffset = readBe32(buffer + 0x08);
    info.metaCount  = readBe32(buffer + 0x0C);
    info.headerSize = readBe32(buffer + 0x10);
    info.itemCount  = readBe32(buffer + 0x14);
    info.totalSize  = readBe64(buffer + 0x18);
    info.dataOffset = readBe64(buffer + 0x20);
    info.dataSize   = readBe64(buffer + 0x28);

    // Content ID starts at 0x30 (36 chars standard, up to 48 bytes reserved)
    std::string cid;
    cid.reserve(48);
    for (std::size_t i = 0; i < 48 && (0x30U + i) < bufferSize; ++i) {
        const unsigned char ch = buffer[0x30U + i];
        if (ch == '\0') {
            break;
        }
        if (!isPrintableContentIdChar(ch)) {
            break;
        }
        cid.push_back(static_cast<char>(ch));
    }

    info.contentId = std::move(cid);
    info.titleId = extractTitleIdFromContentId(info.contentId);
    info.pkgTypeLabel = describePkgType(info.pkgType, info.revision);

    // Integrity checks on header offsets and file size
    if (info.contentId.size() < 16) {
        info.errorMessage = "Malformed or missing Content ID in PKG header";
        return info;
    }

    if (info.totalSize == 0 || info.dataOffset < 0x80U) {
        info.errorMessage = "Invalid PKG dataOffset or totalSize";
        return info;
    }

    if (info.dataOffset > actualFileSize ||
        info.dataSize > (actualFileSize - info.dataOffset)) {
        info.errorMessage = "PKG file is truncated (data region exceeds file size)";
        return info;
    }

    if (actualFileSize < info.totalSize) {
        info.errorMessage = "PKG file size is smaller than declared totalSize";
        return info;
    }

    info.integrityOk = true;
    return info;
}

std::string PkgInspector::describePkgType(std::uint16_t pkgType, std::uint16_t revision) {
    const char* revStr = (revision & 0x8000U) != 0 ? "Retail" : "Debug";
    const char* typeStr = "Unknown";

    switch (pkgType) {
        case 0x0001: typeStr = "PS3 Game/Homebrew"; break;
        case 0x0002: typeStr = "PSP/PS1 Classics"; break;
        case 0x0009: typeStr = "PS3 Theme"; break;
        case 0x000A: typeStr = "PS3 Widget"; break;
        case 0x000B: typeStr = "PS3 License"; break;
        case 0x000C: typeStr = "PS Vita App"; break;
        default:     typeStr = "PS3 Package"; break;
    }

    return std::string(typeStr) + " (" + revStr + ")";
}

std::string PkgInspector::extractTitleIdFromContentId(const std::string& contentId) {
    // Standard format: XXYYYY-TITLEID__-PRODUCT (e.g. UP0001-OMNI00001_00-OMNILIBXMBPRO001)
    const std::size_t firstDash = contentId.find('-');
    if (firstDash == std::string::npos) {
        return {};
    }
    const std::size_t start = firstDash + 1;
    if (start + 9 > contentId.size()) {
        return {};
    }
    return contentId.substr(start, 9);
}

} // namespace omnilib::store
