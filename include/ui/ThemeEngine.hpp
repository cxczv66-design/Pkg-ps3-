#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace omnilib::ui {

struct RgbaColor {
    std::uint8_t r{0};
    std::uint8_t g{0};
    std::uint8_t b{0};
    std::uint8_t a{255};
};

struct ThemePalette {
    std::string id;
    std::string display_name;
    bool is_dark{true};
    std::uint8_t card_opacity{218};

    RgbaColor background_top;
    RgbaColor background_bottom;
    RgbaColor wave_primary;
    RgbaColor wave_secondary;
    RgbaColor card_bg;
    RgbaColor card_border;
    RgbaColor accent_glow;
    RgbaColor text_primary;
    RgbaColor text_secondary;
    RgbaColor success;
    RgbaColor warning;
    RgbaColor danger;
};

class ThemeEngine final {
public:
    static constexpr const char* kDefaultThemePath = "/dev_hdd0/game/OMNI00001/USRDIR/theme.json";

    ThemeEngine();

    bool initialize(const std::string& customThemePath = kDefaultThemePath);
    bool loadCustomThemeJson(const std::string& jsonPath);
    bool saveCustomThemeJson(const std::string& jsonPath = kDefaultThemePath) const;

    bool applyTheme(const std::string& themeId);
    void cycleNextTheme();
    void setNightMode(bool enabled);
    void setCardOpacity(std::uint8_t alpha);

    const ThemePalette& activePalette() const noexcept { return m_active; }
    std::vector<ThemePalette> availableThemes() const;

    static bool parseHexColor(const std::string& hex, RgbaColor& outColor) noexcept;

private:
    void registerBuiltInThemes();

    std::vector<ThemePalette> m_presets;
    ThemePalette m_active;
    bool m_nightMode{true};
};

} // namespace omnilib::ui
