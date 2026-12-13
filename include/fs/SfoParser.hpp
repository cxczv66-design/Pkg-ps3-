#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace omnilib::fs {

enum class SfoValueType : std::uint16_t {
    Utf8Special = 0x0004,
    Utf8        = 0x0204,
    Int32       = 0x0404
};

struct SfoEntry {
    std::string key;
    SfoValueType type{SfoValueType::Utf8};
    std::uint32_t max_length{0};
    std::string string_value;
    std::int32_t int_value{0};
    std::vector<std::uint8_t> raw_bytes;
};

struct SfoSummary {
    std::string title;
    std::string title_id;
    std::string version;
    std::string app_ver;
    std::string category;
    std::string ps3_system_ver;
};

class SfoParser final {
public:
    static constexpr std::uint32_t kSfoMagicLE = 0x46535000U; // Bytes: 0x00 'P' 'S' 'F'

    bool load(const std::string& filePath);
    bool loadFromMemory(const std::uint8_t* data, std::size_t size);
    bool save(const std::string& filePath = "") const;

    SfoSummary getSummary() const;
    std::string getString(const std::string& key, const std::string& fallback = "") const;
    std::int32_t getInt(const std::string& key, std::int32_t fallback = 0) const;

    bool setStringValue(const std::string& key,
                        const std::string& value,
                        std::uint32_t defaultMaxLen = 128);
    bool setIntValue(const std::string& key, std::int32_t value);

    const std::vector<SfoEntry>& entries() const noexcept { return m_entries; }
    bool isLoaded() const noexcept { return m_loaded; }

private:
    std::string m_sourcePath;
    std::uint32_t m_version{0x00000101U};
    std::vector<SfoEntry> m_entries;
    bool m_loaded{false};
};

} // namespace omnilib::fs
