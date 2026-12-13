#include "fs/SfoParser.hpp"
#include "core/Logger.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

#ifdef __lv2ppu__
#include <sys/file.h>
#else
#include <sys/stat.h>
#endif

namespace omnilib::fs {

namespace {

constexpr const char* kSfoTag = "SfoParser";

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

void align4(std::vector<std::uint8_t>& buf) {
    while ((buf.size() % 4U) != 0U) {
        buf.push_back(0x00);
    }
}

} // namespace

bool SfoParser::load(const std::string& filePath) {
    if (filePath.empty()) {
        return false;
    }

    std::vector<std::uint8_t> raw;

#ifdef __lv2ppu__
    sysFSStat st{};
    if (sysFsStat(filePath.c_str(), &st) != 0 || st.st_size < 20 || st.st_size > (512ULL * 1024ULL)) {
        return false;
    }
    s32 fd = -1;
    if (sysFsOpen(filePath.c_str(), SYS_O_RDONLY, &fd, nullptr, 0) != 0) {
        return false;
    }
    raw.resize(static_cast<std::size_t>(st.st_size));
    u64 totalRead = 0;
    while (totalRead < static_cast<u64>(st.st_size)) {
        u64 chunk = 0;
        if (sysFsRead(fd, raw.data() + totalRead, static_cast<u64>(st.st_size) - totalRead, &chunk) != 0 || chunk == 0) {
            break;
        }
        totalRead += chunk;
    }
    sysFsClose(fd);
    if (totalRead != static_cast<u64>(st.st_size)) {
        return false;
    }
#else
    struct stat st{};
    if (stat(filePath.c_str(), &st) != 0 || st.st_size < 20 || st.st_size > (512L * 1024L)) {
        return false;
    }
    FILE* fp = std::fopen(filePath.c_str(), "rb");
    if (fp == nullptr) {
        return false;
    }
    raw.resize(static_cast<std::size_t>(st.st_size));
    const std::size_t got = std::fread(raw.data(), 1, raw.size(), fp);
    std::fclose(fp);
    if (got != raw.size()) {
        return false;
    }
#endif

    if (!loadFromMemory(raw.data(), raw.size())) {
        return false;
    }
    m_sourcePath = filePath;
    return true;
}

bool SfoParser::loadFromMemory(const std::uint8_t* data, std::size_t size) {
    m_entries.clear();
    m_loaded = false;

    if (data == nullptr || size < 20) {
        return false;
    }

    // Verify 0x00 0x50 0x53 0x46 ("\0PSF")
    const std::uint32_t magic = readLe32(data);
    if (magic != kSfoMagicLE) {
        OMNI_LOG_WARN(kSfoTag, "Invalid PARAM.SFO magic: 0x%08X", static_cast<unsigned int>(magic));
        return false;
    }

    m_version = readLe32(data + 0x04);
    const std::uint32_t keyTableOffset  = readLe32(data + 0x08);
    const std::uint32_t dataTableOffset = readLe32(data + 0x0C);
    const std::uint32_t entryCount      = readLe32(data + 0x10);

    if (keyTableOffset >= size || dataTableOffset > size) {
        return false;
    }
    if (20ULL + static_cast<std::uint64_t>(entryCount) * 16ULL > size) {
        return false;
    }

    m_entries.reserve(entryCount);

    for (std::uint32_t i = 0; i < entryCount; ++i) {
        const std::size_t pos = 20U + static_cast<std::size_t>(i) * 16U;
        const std::uint16_t keyOffset  = readLe16(data + pos + 0x00);
        const std::uint16_t dataFmt    = readLe16(data + pos + 0x02);
        const std::uint32_t dataLen    = readLe32(data + pos + 0x04);
        const std::uint32_t dataMaxLen = readLe32(data + pos + 0x08);
        const std::uint32_t dataOffset = readLe32(data + pos + 0x0C);

        const std::size_t absKey = static_cast<std::size_t>(keyTableOffset) + keyOffset;
        const std::size_t absVal = static_cast<std::size_t>(dataTableOffset) + dataOffset;

        if (absKey >= size || absVal + dataMaxLen > size || dataLen > dataMaxLen) {
            return false;
        }

        const char* keyPtr = reinterpret_cast<const char*>(data + absKey);
        const std::size_t keyLen = strnlen(keyPtr, size - absKey);

        SfoEntry entry;
        entry.key.assign(keyPtr, keyLen);
        entry.type = static_cast<SfoValueType>(dataFmt);
        entry.max_length = std::max<std::uint32_t>(dataMaxLen, 4U);

        if (dataFmt == static_cast<std::uint16_t>(SfoValueType::Utf8) && dataLen > 0) {
            const char* valPtr = reinterpret_cast<const char*>(data + absVal);
            const std::size_t actualLen = strnlen(valPtr, dataLen);
            entry.string_value.assign(valPtr, actualLen);
        } else if (dataFmt == static_cast<std::uint16_t>(SfoValueType::Int32) && dataMaxLen >= 4) {
            entry.int_value = static_cast<std::int32_t>(readLe32(data + absVal));
        } else {
            entry.raw_bytes.assign(data + absVal, data + absVal + dataLen);
        }

        m_entries.push_back(std::move(entry));
    }

    m_loaded = true;
    return true;
}

bool SfoParser::save(const std::string& filePath) const {
    if (!m_loaded) {
        return false;
    }
    const std::string targetPath = filePath.empty() ? m_sourcePath : filePath;
    if (targetPath.empty()) {
        return false;
    }

    std::vector<SfoEntry> sorted = m_entries;
    std::sort(sorted.begin(), sorted.end(), [](const SfoEntry& a, const SfoEntry& b) {
        return a.key < b.key;
    });

    std::vector<std::uint8_t> keyTable;
    std::vector<std::uint8_t> dataTable;
    std::vector<std::uint16_t> keyOffsets(sorted.size(), 0);
    std::vector<std::uint32_t> dataOffsets(sorted.size(), 0);
    std::vector<std::uint32_t> dataLens(sorted.size(), 0);
    std::vector<std::uint32_t> dataMaxLens(sorted.size(), 0);

    for (std::size_t i = 0; i < sorted.size(); ++i) {
        const auto& entry = sorted[i];
        keyOffsets[i] = static_cast<std::uint16_t>(keyTable.size());
        keyTable.insert(keyTable.end(), entry.key.begin(), entry.key.end());
        keyTable.push_back('\0');

        dataOffsets[i] = static_cast<std::uint32_t>(dataTable.size());

        if (entry.type == SfoValueType::Utf8) {
            const std::uint32_t maxLen = std::max<std::uint32_t>(
                entry.max_length,
                static_cast<std::uint32_t>(entry.string_value.size() + 1U)
            );
            const std::uint32_t paddedMax = (maxLen + 3U) & ~3U;
            const std::uint32_t valLen = static_cast<std::uint32_t>(entry.string_value.size() + 1U);
            dataLens[i] = valLen;
            dataMaxLens[i] = paddedMax;

            dataTable.insert(dataTable.end(), entry.string_value.begin(), entry.string_value.end());
            dataTable.push_back('\0');
            for (std::uint32_t p = valLen; p < paddedMax; ++p) {
                dataTable.push_back(0x00);
            }
        } else if (entry.type == SfoValueType::Int32) {
            dataLens[i] = 4U;
            dataMaxLens[i] = 4U;
            writeLe32(dataTable, static_cast<std::uint32_t>(entry.int_value));
        } else {
            const std::uint32_t len = static_cast<std::uint32_t>(entry.raw_bytes.size());
            const std::uint32_t maxLen = std::max(entry.max_length, len);
            const std::uint32_t paddedMax = (maxLen + 3U) & ~3U;
            dataLens[i] = len;
            dataMaxLens[i] = paddedMax;

            dataTable.insert(dataTable.end(), entry.raw_bytes.begin(), entry.raw_bytes.end());
            for (std::uint32_t p = len; p < paddedMax; ++p) {
                dataTable.push_back(0x00);
            }
        }
    }

    align4(keyTable);

    const std::uint32_t entryCount = static_cast<std::uint32_t>(sorted.size());
    const std::uint32_t keyTableOffset = 20U + entryCount * 16U;
    const std::uint32_t dataTableOffset = keyTableOffset + static_cast<std::uint32_t>(keyTable.size());

    std::vector<std::uint8_t> out;
    out.reserve(dataTableOffset + dataTable.size());

    writeLe32(out, kSfoMagicLE);
    writeLe32(out, m_version);
    writeLe32(out, keyTableOffset);
    writeLe32(out, dataTableOffset);
    writeLe32(out, entryCount);

    for (std::size_t i = 0; i < sorted.size(); ++i) {
        writeLe16(out, keyOffsets[i]);
        writeLe16(out, static_cast<std::uint16_t>(sorted[i].type));
        writeLe32(out, dataLens[i]);
        writeLe32(out, dataMaxLens[i]);
        writeLe32(out, dataOffsets[i]);
    }

    out.insert(out.end(), keyTable.begin(), keyTable.end());
    out.insert(out.end(), dataTable.begin(), dataTable.end());

    const std::string tmpPath = targetPath + ".tmp";

#ifdef __lv2ppu__
    s32 fd = -1;
    if (sysFsOpen(tmpPath.c_str(), SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &fd, nullptr, 0) != 0) {
        return false;
    }
    u64 writtenTotal = 0;
    bool ok = true;
    while (writtenTotal < static_cast<u64>(out.size())) {
        u64 chunk = 0;
        if (sysFsWrite(fd, out.data() + writtenTotal, static_cast<u64>(out.size()) - writtenTotal, &chunk) != 0 || chunk == 0) {
            ok = false;
            break;
        }
        writtenTotal += chunk;
    }
    sysFsClose(fd);
    if (!ok) {
        sysFsUnlink(tmpPath.c_str());
        return false;
    }
    sysFsChmod(tmpPath.c_str(), 0666);
    sysFsUnlink(targetPath.c_str());
    if (sysFsRename(tmpPath.c_str(), targetPath.c_str()) != 0) {
        sysFsUnlink(tmpPath.c_str());
        return false;
    }
    return true;
#else
    FILE* fp = std::fopen(tmpPath.c_str(), "wb");
    if (fp == nullptr) {
        return false;
    }
    const std::size_t written = std::fwrite(out.data(), 1, out.size(), fp);
    std::fflush(fp);
    std::fclose(fp);
    if (written != out.size()) {
        std::remove(tmpPath.c_str());
        return false;
    }
    std::remove(targetPath.c_str());
    if (std::rename(tmpPath.c_str(), targetPath.c_str()) != 0) {
        std::remove(tmpPath.c_str());
        return false;
    }
    return true;
#endif
}

SfoSummary SfoParser::getSummary() const {
    SfoSummary s;
    s.title          = getString("TITLE");
    s.title_id       = getString("TITLE_ID");
    s.version        = getString("VERSION");
    s.app_ver        = getString("APP_VER");
    s.category       = getString("CATEGORY");
    s.ps3_system_ver = getString("PS3_SYSTEM_VER");
    return s;
}

std::string SfoParser::getString(const std::string& key, const std::string& fallback) const {
    for (const auto& entry : m_entries) {
        if (entry.key == key && entry.type == SfoValueType::Utf8) {
            return entry.string_value;
        }
    }
    return fallback;
}

std::int32_t SfoParser::getInt(const std::string& key, std::int32_t fallback) const {
    for (const auto& entry : m_entries) {
        if (entry.key == key && entry.type == SfoValueType::Int32) {
            return entry.int_value;
        }
    }
    return fallback;
}

bool SfoParser::setStringValue(const std::string& key,
                               const std::string& value,
                               std::uint32_t defaultMaxLen) {
    if (key.empty()) {
        return false;
    }
    for (auto& entry : m_entries) {
        if (entry.key == key) {
            entry.type = SfoValueType::Utf8;
            entry.string_value = value;
            if (entry.max_length < value.size() + 1U) {
                entry.max_length = static_cast<std::uint32_t>(value.size() + 1U);
            }
            m_loaded = true;
            return true;
        }
    }

    SfoEntry added;
    added.key = key;
    added.type = SfoValueType::Utf8;
    added.string_value = value;
    added.max_length = std::max<std::uint32_t>(defaultMaxLen, static_cast<std::uint32_t>(value.size() + 1U));
    m_entries.push_back(std::move(added));
    m_loaded = true;
    return true;
}

bool SfoParser::setIntValue(const std::string& key, std::int32_t value) {
    if (key.empty()) {
        return false;
    }
    for (auto& entry : m_entries) {
        if (entry.key == key) {
            entry.type = SfoValueType::Int32;
            entry.int_value = value;
            entry.max_length = 4U;
            m_loaded = true;
            return true;
        }
    }

    SfoEntry added;
    added.key = key;
    added.type = SfoValueType::Int32;
    added.int_value = value;
    added.max_length = 4U;
    m_entries.push_back(std::move(added));
    m_loaded = true;
    return true;
}

} // namespace omnilib::fs
