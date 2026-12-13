#include "ui/ThemeEngine.hpp"
#include "core/ConfigManager.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"

#include <cJSON.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <memory>

#ifdef __lv2ppu__
#include <sys/file.h>
#else
#include <sys/stat.h>
#endif

namespace omnilib::ui {

namespace {

constexpr const char* kThemeTag = "ThemeEngine";

struct ScopedJson {
    cJSON* ptr{nullptr};
    explicit ScopedJson(cJSON* p) : ptr(p) {}
    ~ScopedJson() {
        if (ptr != nullptr) {
            cJSON_Delete(ptr);
        }
    }
    ScopedJson(const ScopedJson&) = delete;
    ScopedJson& operator=(const ScopedJson&) = delete;
};

bool readTextFile(const std::string& path, std::string& out) {
    out.clear();
#ifdef __lv2ppu__
    sysFSStat st{};
    if (sysFsStat(path.c_str(), &st) != 0 || st.st_size <= 0 || st.st_size > 262144) {
        return false;
    }
    s32 fd = -1;
    if (sysFsOpen(path.c_str(), SYS_O_RDONLY, &fd, nullptr, 0) != 0) {
        return false;
    }
    out.resize(static_cast<std::size_t>(st.st_size));
    u64 total = 0;
    while (total < static_cast<u64>(st.st_size)) {
        u64 got = 0;
        if (sysFsRead(fd, &out[total], static_cast<u64>(st.st_size) - total, &got) != 0 || got == 0) {
            break;
        }
        total += got;
    }
    sysFsClose(fd);
    return total == static_cast<u64>(st.st_size);
#else
    struct stat st{};
    if (stat(path.c_str(), &st) != 0 || st.st_size <= 0 || st.st_size > 262144) {
        return false;
    }
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (fp == nullptr) {
        return false;
    }
    out.resize(static_cast<std::size_t>(st.st_size));
    const std::size_t got = std::fread(&out[0], 1, out.size(), fp);
    std::fclose(fp);
    return got == out.size();
#endif
}

std::string colorToHex(const RgbaColor& c) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X", c.r, c.g, c.b, c.a);
    return std::string(buf);
}

void readColorField(const cJSON* obj, const char* key, RgbaColor& target) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsString(item) && item->valuestring != nullptr) {
        ThemeEngine::parseHexColor(item->valuestring, target);
    }
}

} // namespace

ThemeEngine::ThemeEngine() {
    registerBuiltInThemes();
    m_active = m_presets.front();
}

void ThemeEngine::registerBuiltInThemes() {
    m_presets.clear();

    // 1. XMB Classic Blue
    m_presets.push_back(ThemePalette{
        "xmb_classic_blue",
        "XMB Classic Blue",
        true,
        215,
        RgbaColor{9, 25, 58, 255},
        RgbaColor{4, 10, 26, 255},
        RgbaColor{56, 138, 255, 85},
        RgbaColor{120, 190, 255, 55},
        RgbaColor{14, 28, 56, 215},
        RgbaColor{74, 130, 214, 160},
        RgbaColor{59, 130, 246, 255},
        RgbaColor{245, 248, 255, 255},
        RgbaColor{168, 186, 214, 255},
        RgbaColor{34, 197, 94, 255},
        RgbaColor{245, 158, 11, 255},
        RgbaColor{239, 68, 68, 255}
    });

    // 2. AMOLED Dark
    m_presets.push_back(ThemePalette{
        "amoled_dark",
        "AMOLED Dark",
        true,
        232,
        RgbaColor{0, 0, 0, 255},
        RgbaColor{8, 11, 18, 255},
        RgbaColor{59, 130, 246, 70},
        RgbaColor{148, 163, 184, 38},
        RgbaColor{12, 16, 24, 232},
        RgbaColor{45, 58, 82, 175},
        RgbaColor{56, 189, 248, 255},
        RgbaColor{248, 250, 252, 255},
        RgbaColor{148, 163, 184, 255},
        RgbaColor{16, 185, 129, 255},
        RgbaColor{245, 158, 11, 255},
        RgbaColor{244, 63, 94, 255}
    });

    // 3. Cyber Neon
    m_presets.push_back(ThemePalette{
        "cyber_neon",
        "Cyber Neon",
        true,
        210,
        RgbaColor{13, 10, 32, 255},
        RgbaColor{5, 6, 18, 255},
        RgbaColor{0, 240, 255, 85},
        RgbaColor{236, 72, 153, 65},
        RgbaColor{20, 18, 44, 210},
        RgbaColor{0, 224, 255, 165},
        RgbaColor{34, 211, 238, 255},
        RgbaColor{240, 249, 255, 255},
        RgbaColor{165, 180, 252, 255},
        RgbaColor{52, 211, 153, 255},
        RgbaColor{250, 204, 21, 255},
        RgbaColor{251, 113, 133, 255}
    });

    // 4. Crimson Pro
    m_presets.push_back(ThemePalette{
        "crimson_pro",
        "Crimson Pro",
        true,
        220,
        RgbaColor{32, 7, 14, 255},
        RgbaColor{10, 4, 8, 255},
        RgbaColor{225, 29, 72, 90},
        RgbaColor{251, 113, 133, 50},
        RgbaColor{28, 10, 16, 220},
        RgbaColor{159, 18, 57, 175},
        RgbaColor{244, 63, 94, 255},
        RgbaColor{255, 241, 242, 255},
        RgbaColor{203, 173, 180, 255},
        RgbaColor{34, 197, 94, 255},
        RgbaColor{251, 191, 36, 255},
        RgbaColor{239, 68, 68, 255}
    });
}

bool ThemeEngine::parseHexColor(const std::string& hex, RgbaColor& outColor) noexcept {
    if (hex.empty()) {
        return false;
    }
    const char* ptr = (hex[0] == '#') ? (hex.c_str() + 1) : hex.c_str();
    const std::size_t len = std::strlen(ptr);
    if (len != 6U && len != 8U) {
        return false;
    }
    for (std::size_t i = 0; i < len; ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(ptr[i]))) {
            return false;
        }
    }

    const unsigned long val = std::strtoul(ptr, nullptr, 16);
    if (len == 6U) {
        outColor.r = static_cast<std::uint8_t>((val >> 16U) & 0xFFU);
        outColor.g = static_cast<std::uint8_t>((val >> 8U) & 0xFFU);
        outColor.b = static_cast<std::uint8_t>(val & 0xFFU);
        outColor.a = 255;
    } else {
        outColor.r = static_cast<std::uint8_t>((val >> 24U) & 0xFFU);
        outColor.g = static_cast<std::uint8_t>((val >> 16U) & 0xFFU);
        outColor.b = static_cast<std::uint8_t>((val >> 8U) & 0xFFU);
        outColor.a = static_cast<std::uint8_t>(val & 0xFFU);
    }
    return true;
}

bool ThemeEngine::initialize(const std::string& customThemePath) {
    const std::string configuredTheme = omnilib::core::ConfigManager::instance().getTheme();
    applyTheme(configuredTheme);
    if (!customThemePath.empty()) {
        loadCustomThemeJson(customThemePath);
    }
    OMNI_LOG_INFO(kThemeTag, "ThemeEngine ready (active=%s)", m_active.id.c_str());
    return true;
}

bool ThemeEngine::applyTheme(const std::string& themeId) {
    std::string resolved = themeId;
    if (resolved == "xmb_obsidian") {
        resolved = "amoled_dark";
    } else if (resolved == "xmb_crimson") {
        resolved = "crimson_pro";
    } else if (resolved == "xmb_midnight") {
        resolved = "xmb_classic_blue";
    }

    for (const auto& preset : m_presets) {
        if (preset.id == resolved) {
            m_active = preset;
            m_active.card_bg.a = m_active.card_opacity;
            omnilib::core::ConfigManager::instance().setTheme(m_active.id, true);
            return true;
        }
    }
    return false;
}

void ThemeEngine::cycleNextTheme() {
    std::size_t idx = 0;
    for (std::size_t i = 0; i < m_presets.size(); ++i) {
        if (m_presets[i].id == m_active.id) {
            idx = (i + 1U) % m_presets.size();
            break;
        }
    }
    applyTheme(m_presets[idx].id);
}

void ThemeEngine::setNightMode(bool enabled) {
    m_nightMode = enabled;
    if (enabled) {
        m_active.background_top.r = static_cast<std::uint8_t>(m_active.background_top.r * 0.65f);
        m_active.background_top.g = static_cast<std::uint8_t>(m_active.background_top.g * 0.65f);
        m_active.background_top.b = static_cast<std::uint8_t>(m_active.background_top.b * 0.65f);
    } else {
        applyTheme(m_active.id);
    }
}

void ThemeEngine::setCardOpacity(std::uint8_t alpha) {
    m_active.card_opacity = std::clamp<std::uint8_t>(alpha, 96, 250);
    m_active.card_bg.a = m_active.card_opacity;
}

bool ThemeEngine::loadCustomThemeJson(const std::string& jsonPath) {
    std::string text;
    if (!readTextFile(jsonPath, text)) {
        return false;
    }

    ScopedJson root(cJSON_Parse(text.c_str()));
    if (!root.ptr || !cJSON_IsObject(root.ptr)) {
        return false;
    }

    ThemePalette custom = m_active;
    custom.id = "custom_theme";
    custom.display_name = "Custom Theme";

    if (const cJSON* name = cJSON_GetObjectItemCaseSensitive(root.ptr, "name");
        cJSON_IsString(name) && name->valuestring != nullptr) {
        custom.display_name = name->valuestring;
    }
    if (const cJSON* op = cJSON_GetObjectItemCaseSensitive(root.ptr, "cardOpacity");
        cJSON_IsNumber(op)) {
        custom.card_opacity = static_cast<std::uint8_t>(std::clamp(op->valueint, 96, 250));
    }

    readColorField(root.ptr, "backgroundTop", custom.background_top);
    readColorField(root.ptr, "backgroundBottom", custom.background_bottom);
    readColorField(root.ptr, "wavePrimary", custom.wave_primary);
    readColorField(root.ptr, "waveSecondary", custom.wave_secondary);
    readColorField(root.ptr, "cardBg", custom.card_bg);
    readColorField(root.ptr, "cardBorder", custom.card_border);
    readColorField(root.ptr, "accentGlow", custom.accent_glow);
    readColorField(root.ptr, "textPrimary", custom.text_primary);
    readColorField(root.ptr, "textSecondary", custom.text_secondary);
    custom.card_bg.a = custom.card_opacity;

    m_active = custom;
    omnilib::core::EventBus::instance().enqueue(
        omnilib::core::EventType::ThemeChanged,
        std::make_shared<omnilib::core::StringEventPayload>(m_active.id, m_active.display_name)
    );
    OMNI_LOG_INFO(kThemeTag, "Loaded custom theme from %s", jsonPath.c_str());
    return true;
}

bool ThemeEngine::saveCustomThemeJson(const std::string& jsonPath) const {
    ScopedJson root(cJSON_CreateObject());
    if (!root.ptr) {
        return false;
    }
    cJSON_AddStringToObject(root.ptr, "name", m_active.display_name.c_str());
    cJSON_AddNumberToObject(root.ptr, "cardOpacity", m_active.card_opacity);
    cJSON_AddStringToObject(root.ptr, "backgroundTop", colorToHex(m_active.background_top).c_str());
    cJSON_AddStringToObject(root.ptr, "backgroundBottom", colorToHex(m_active.background_bottom).c_str());
    cJSON_AddStringToObject(root.ptr, "wavePrimary", colorToHex(m_active.wave_primary).c_str());
    cJSON_AddStringToObject(root.ptr, "waveSecondary", colorToHex(m_active.wave_secondary).c_str());
    cJSON_AddStringToObject(root.ptr, "cardBg", colorToHex(m_active.card_bg).c_str());
    cJSON_AddStringToObject(root.ptr, "cardBorder", colorToHex(m_active.card_border).c_str());
    cJSON_AddStringToObject(root.ptr, "accentGlow", colorToHex(m_active.accent_glow).c_str());
    cJSON_AddStringToObject(root.ptr, "textPrimary", colorToHex(m_active.text_primary).c_str());
    cJSON_AddStringToObject(root.ptr, "textSecondary", colorToHex(m_active.text_secondary).c_str());

    char* printed = cJSON_Print(root.ptr);
    if (printed == nullptr) {
        return false;
    }

    bool ok = false;
#ifdef __lv2ppu__
    s32 fd = -1;
    if (sysFsOpen(jsonPath.c_str(), SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &fd, nullptr, 0) == 0) {
        const std::size_t len = std::strlen(printed);
        u64 written = 0;
        ok = (sysFsWrite(fd, printed, len, &written) == 0 && written == len);
        sysFsClose(fd);
    }
#else
    FILE* fp = std::fopen(jsonPath.c_str(), "wb");
    if (fp != nullptr) {
        const std::size_t len = std::strlen(printed);
        ok = (std::fwrite(printed, 1, len, fp) == len);
        std::fclose(fp);
    }
#endif
    cJSON_free(printed);
    return ok;
}

std::vector<ThemePalette> ThemeEngine::availableThemes() const {
    return m_presets;
}

} // namespace omnilib::ui
