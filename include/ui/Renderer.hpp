#pragma once

#include "ui/ThemeEngine.hpp"

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>

#include <array>
#include <cstdint>
#include <deque>
#include <list>
#include <string>
#include <unordered_map>

namespace omnilib::ui {

enum class FontRole : std::uint8_t {
    Small   = 0,
    Regular = 1,
    Bold    = 2,
    Title   = 3,
    Count   = 4
};

enum class TextAlign : std::uint8_t {
    Left   = 0,
    Center = 1,
    Right  = 2
};

enum class ToastLevel : std::uint8_t {
    Info    = 0,
    Success = 1,
    Warning = 2,
    Error   = 3
};

struct ToastItem {
    std::string title;
    std::string detail;
    ToastLevel level{ToastLevel::Info};
    float remaining_sec{3.5f};
    float total_sec{3.5f};
};

class Renderer final {
public:
    static constexpr int kLogicalWidth         = 1280;
    static constexpr int kLogicalHeight        = 720;
    static constexpr std::size_t kMaxTextCache   = 128;
    static constexpr std::size_t kMaxActiveToast = 4;

    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Must be called strictly on the Main Render Thread
    bool initialize(SDL_Window* window,
                    SDL_Renderer* sdlRenderer,
                    const std::string& fontPath = "/dev_hdd0/game/OMNI00001/USRDIR/fonts/Cairo.ttf",
                    int logicalWidth = kLogicalWidth,
                    int logicalHeight = kLogicalHeight);
    void shutdown();

    void beginFrame(const ThemePalette& palette, float elapsedTimeSec);
    void endFrame(const ThemePalette& palette, float deltaSec, bool rtl);

    // XMB Dynamic Wave Background (Feature 37)
    void renderXmbWaveBackground(const ThemePalette& palette, float elapsedTimeSec);

    // UI Drawing Primitives (60FPS RSX friendly)
    void drawFilledRect(int x, int y, int w, int h, const RgbaColor& color) const;
    void drawRectOutline(int x, int y, int w, int h, const RgbaColor& color) const;
    void drawRoundedPanel(int x,
                          int y,
                          int w,
                          int h,
                          const RgbaColor& fillColor,
                          const RgbaColor& borderColor,
                          bool focusedGlow = false,
                          const RgbaColor& glowColor = RgbaColor{56, 189, 248, 220}) const;
    void drawProgressBar(int x,
                         int y,
                         int w,
                         int h,
                         float progress01,
                         const RgbaColor& fillColor,
                         const RgbaColor& trackColor,
                         const RgbaColor& borderColor) const;
    void drawTextureRect(SDL_Texture* texture,
                         int x,
                         int y,
                         int w,
                         int h,
                         bool preserveAspect = true) const;

    // Text Rendering routed through ArabicShaper (Feature 38)
    void drawText(const std::string& utf8Text,
                  int x,
                  int y,
                  FontRole role,
                  const RgbaColor& color,
                  bool baseRtl = true);
    void drawTextAligned(const std::string& utf8Text,
                         int x,
                         int y,
                         int maxWidth,
                         FontRole role,
                         const RgbaColor& color,
                         TextAlign align,
                         bool baseRtl = true);
    int measureTextWidth(const std::string& utf8Text, FontRole role, bool baseRtl = true) const;

    // Toast Notifications (EventBus integrated)
    void pushToast(const std::string& title,
                   const std::string& detail,
                   ToastLevel level = ToastLevel::Info,
                   float durationSec = 3.5f);
    void renderToasts(float deltaSec, const ThemePalette& palette, bool rtl);
    std::size_t activeToastCount() const noexcept { return m_toasts.size(); }

    // Idle Screensaver / Screen Dimmer (Feature 44)
    void recordUserActivity() noexcept;
    void updateIdleState(float deltaSec, std::uint32_t dimmerTimeoutSec) noexcept;
    void renderDimmerOverlay() const;
    bool isDimmerActive() const noexcept { return m_dimAlpha > 0.5f; }
    std::uint8_t currentDimAlpha() const noexcept {
        return static_cast<std::uint8_t>(m_dimAlpha);
    }

    int logicalWidth() const noexcept { return m_logicalWidth; }
    int logicalHeight() const noexcept { return m_logicalHeight; }
    SDL_Renderer* sdlRenderer() const noexcept { return m_sdlRenderer; }

private:
    struct CachedTextEntry {
        std::string cacheKey;
        SDL_Texture* texture{nullptr};
        int width{0};
        int height{0};
    };

    struct AmbientParticle {
        float baseX{0.0f};
        float baseY{0.0f};
        float speedX{0.0f};
        float speedY{0.0f};
        float radius{2.0f};
        std::uint8_t alpha{70};
    };

    bool loadFontsWithFallback(const std::string& preferredFontPath);
    void clearTextCache();
    const CachedTextEntry* acquireTextTexture(const std::string& shapedUtf8,
                                              FontRole role,
                                              const RgbaColor& color);
    void initParticles();

    SDL_Window* m_window{nullptr};
    SDL_Renderer* m_sdlRenderer{nullptr};
    int m_logicalWidth{kLogicalWidth};
    int m_logicalHeight{kLogicalHeight};
    bool m_ttfInitialized{false};

    std::array<TTF_Font*, static_cast<std::size_t>(FontRole::Count)> m_fonts{};
    std::array<AmbientParticle, 20> m_particles{};

    // Main-thread bounded text texture LRU cache for steady 60FPS
    std::list<CachedTextEntry> m_textLru;
    std::unordered_map<std::string, std::list<CachedTextEntry>::iterator> m_textMap;

    std::deque<ToastItem> m_toasts;
    float m_idleSeconds{0.0f};
    float m_dimAlpha{0.0f};
};

} // namespace omnilib::ui
