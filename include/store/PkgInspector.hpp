#pragma once

#include <cstdint>
#include <string>

namespace omnilib::store {

enum class PkgContentType : std::uint16_t {
    Unknown        = 0x0000,
    Ps3GameData    = 0x0001,
    PspEboot       = 0x0002,
    Ps3Theme       = 0x0009,
    Ps3Widget      = 0x000A,
    Ps3License     = 0x000B,
    PsVitaApp      = 0x000C
};

enum class PkgRevisionType : std::uint16_t {
    Unknown = 0x0000,
    Debug   = 0x0000,
    Retail  = 0x8000
};

struct PkgHeaderInfo {
    bool validMagic{false};
    bool integrityOk{false};
    std::uint16_t revision{0};
    std::uint16_t pkgType{0};
    std::uint32_t metaOffset{0};
    std::uint32_t metaCount{0};
    std::uint32_t headerSize{0};
    std::uint32_t itemCount{0};
    std::uint64_t totalSize{0};
    std::uint64_t dataOffset{0};
    std::uint64_t dataSize{0};
    std::uint64_t actualFileSize{0};
    std::string contentId;
    std::string titleId;
    std::string pkgTypeLabel;
    std::string errorMessage;
};

class PkgInspector final {
public:
    static constexpr std::size_t kHeaderProbeBytes = 256;
    static constexpr std::uint32_t kPkgMagic       = 0x7F504B47U; // "\x7FPKG"

    static PkgHeaderInfo inspectFile(const std::string& filePath);
    static PkgHeaderInfo parseHeaderBytes(const std::uint8_t* buffer,
                                          std::size_t bufferSize,
                                          std::uint64_t actualFileSize);
    static std::string describePkgType(std::uint16_t pkgType, std::uint16_t revision);
    static std::string extractTitleIdFromContentId(const std::string& contentId);
};

} // namespace omnilib::store
