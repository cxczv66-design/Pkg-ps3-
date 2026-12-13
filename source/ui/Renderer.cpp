#include "ui/Renderer.hpp"
#include "core/Logger.hpp"
#include "ui/ArabicShaper.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace omnilib::ui {
namespace {

constexpr const char* kRenderTag = "Renderer";
constexpr float kPi = 3.14159265f;

std::uint8_t lerpU8(std::uint8_t a, std::uint8_t b, float t) noexcept {
    const float clamped = std::max(0.0f, std::min(1.0f, t));
    return static_cast<std::uint8_t>(static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * clamped);
}

std::string buildTextCacheKey(const std::string& shaped, FontRole role, const RgbaColor& color) {
    char header[48];
    std::snprintf(header, sizeof(header), "%u|%02X%02X%02X%02X|",
                  static_cast<unsigned>(role),
                  color.r, color.g, color.b, color.a);
    return std::string(header) + shaped;
}

} // namespace

Renderer::~Renderer() {
    shutdown();
}

bool Renderer::initialize(SDL_Window* window,
                          SDL_Renderer* sdlRenderer,
                          const std::string& fontPath,
                          int logicalWidth,
                          int logicalHeight) {
    shutdown();

    m_window = window;
    m_sdlRenderer = sdlRenderer;
    m_logicalWidth = (logicalWidth > 0) ? logicalWidth : kLogicalWidth;
    m_logicalHeight = (logicalHeight > 0) ? logicalHeight : kLogicalHeight;

    if (m_sdlRenderer == nullptr) {
        OMNI_LOG_ERROR(kRenderTag, "Renderer initialize failed: null SDL_Renderer");
        return false;
    }

    SDL_RenderSetLogicalSize(m_sdlRenderer, m_logicalWidth, m_logicalHeight);
    SDL_SetRenderDrawBlendMode(m_sdlRenderer, SDL_BLENDMODE_BLEND);

    if (TTF_WasInit() == 0) {
        if (TTF_Init() != 0) {
            OMNI_LOG_WARN(kRenderTag, "TTF_Init warning: %s", TTF_GetError());
        } else {
            m_ttfInitialized = true;
        }
    } else {
        m_ttfInitialized = true;
    }

    if (m_ttfInitialized) {
        loadFontsWithFallback(fontPath);
    }

    initParticles();
    m_idleSeconds = 0.0f;
    m_dimAlpha = 0.0f;

    OMNI_LOG_INFO(kRenderTag, "Renderer ready (%dx%d logical)", m_logicalWidth, m_logicalHeight);
    return true;
}

void Renderer::shutdown() {
    clearTextCache();
    m_toasts.clear();

    for (auto& font : m_fonts) {
        if (font != nullptr) {
            TTF_CloseFont(font);
            font = nullptr;
        }
    }

    if (m_ttfInitialized && TTF_WasInit() != 0) {
        TTF_Quit();
    }
    m_ttfInitialized = false;
    m_sdlRenderer = nullptr;
    m_window = nullptr;
}

void Renderer::beginFrame(const ThemePalette& palette, float elapsedTimeSec) {
    if (m_sdlRenderer == nullptr) {
        return;
    }
    SDL_SetRenderDrawColor(m_sdlRenderer,
                           palette.background_top.r,
                           palette.background_top.g,
                           palette.background_top.b,
                           255);
    SDL_RenderClear(m_sdlRenderer);
    renderXmbWaveBackground(palette, elapsedTimeSec);
}

void Renderer::endFrame(const ThemePalette& palette, float deltaSec, bool rtl) {
    if (m_sdlRenderer == nullptr) {
        return;
    }
    renderToasts(deltaSec, palette, rtl);
    renderDimmerOverlay();
    SDL_RenderPresent(m_sdlRenderer);
}

void Renderer::renderXmbWaveBackground(const ThemePalette& palette, float elapsedTimeSec) {
    if (m_sdlRenderer == nullptr) {
        return;
    }

    // 1. Vertical gradient sky/backdrop using 36 crisp horizontal bands
    constexpr int kBands = 36;
    const int bandHeight = (m_logicalHeight / kBands) + 1;
    for (int i = 0; i < kBands; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kBands - 1);
        const RgbaColor c{
            lerpU8(palette.background_top.r, palette.background_bottom.r, t),
            lerpU8(palette.background_top.g, palette.background_bottom.g, t),
            lerpU8(palette.background_top.b, palette.background_bottom.b, t),
            255
        };
        drawFilledRect(0, i * (m_logicalHeight / kBands), m_logicalWidth, bandHeight, c);
    }

    // 2. Three layered smooth sinusoidal XMB ribbon waves
    struct WaveSpec {
        float baseYRatio;
        float amplitude;
        float frequency;
        float speed;
        float thickness;
        RgbaColor color;
    };

    const std::array<WaveSpec, 3> waves = {{
        {0.58f, 36.0f, 0.0042f, 0.85f, 30.0f, palette.wave_primary},
        {0.64f, 44.0f, 0.0034f, -0.62f, 24.0f, palette.wave_secondary},
        {0.52f, 26.0f, 0.0055f, 1.15f, 14.0f, RgbaColor{
            palette.accent_glow.r, palette.accent_glow.g, palette.accent_glow.b, 42
        }}
    }};

    constexpr int kStepX = 16;
    for (const auto& wave : waves) {
        const float baseY = static_cast<float>(m_logicalHeight) * wave.baseYRatio;
        for (int x = 0; x < m_logicalWidth; x += kStepX) {
            const float angle = static_cast<float>(x) * wave.frequency + elapsedTimeSec * wave.speed;
            const float harmonic = 0.45f * std::sin(angle * 0.55f + 1.3f);
            const float centerY = baseY + (std::sin(angle) + harmonic) * wave.amplitude;
            const int ribbonTop = static_cast<int>(centerY - wave.thickness * 0.5f);
            const int ribbonH = std::max(4, static_cast<int>(wave.thickness));

            drawFilledRect(x, ribbonTop, kStepX + 1, ribbonH, wave.color);
            // Bright specular crest along upper edge
            RgbaColor crest = wave.color;
            crest.a = static_cast<std::uint8_t>(std::min<int>(255, static_cast<int>(wave.color.a) + 38));
            drawFilledRect(x, ribbonTop, kStepX + 1, 2, crest);
        }
    }

    // 3. Lightweight floating ambient dust motes
    for (const auto& p : m_particles) {
        const float px = std::fmod(p.baseX + elapsedTimeSec * p.speedX, static_cast<float>(m_logicalWidth));
        const float pyRaw = p.baseY - elapsedTimeSec * p.speedY;
        float py = std::fmod(pyRaw, static_cast<float>(m_logicalHeight));
        if (py < 0.0f) {
            py += static_cast<float>(m_logicalHeight);
        }
        const int sz = std::max(2, static_cast<int>(p.radius));
        const float pulse = 0.65f + 0.35f * std::sin(elapsedTimeSec * 1.4f + p.baseX * 0.02f);
        const RgbaColor moteColor{
            palette.accent_glow.r,
            palette.accent_glow.g,
            palette.accent_glow.b,
            static_cast<std::uint8_t>(static_cast<float>(p.alpha) * pulse)
        };
        drawFilledRect(static_cast<int>(px), static_cast<int>(py), sz, sz, moteColor);
    }
}

void Renderer::drawFilledRect(int x, int y, int w, int h, const RgbaColor& color) const {
    if (m_sdlRenderer == nullptr || w <= 0 || h <= 0) {
        return;
    }
    SDL_SetRenderDrawColor(m_sdlRenderer, color.r, color.g, color.b, color.a);
    SDL_Rect rect{x, y, w, h};
    SDL_RenderFillRect(m_sdlRenderer, &rect);
}

void Renderer::drawRectOutline(int x, int y, int w, int h, const RgbaColor& color) const {
    if (m_sdlRenderer == nullptr || w <= 0 || h <= 0) {
        return;
    }
    SDL_SetRenderDrawColor(m_sdlRenderer, color.r, color.g, color.b, color.a);
    SDL_Rect rect{x, y, w, h};
    SDL_RenderDrawRect(m_sdlRenderer, &rect);
}

void Renderer::drawRoundedPanel(int x,
                                int y,
                                int w,
                                int h,
                                const RgbaColor& fillColor,
                                const RgbaColor& borderColor,
                                bool focusedGlow,
                                const RgbaColor& glowColor) const {
    if (m_sdlRenderer == nullptr || w <= 4 || h <= 4) {
        return;
    }

    if (focusedGlow) {
        RgbaColor outerGlow = glowColor;
        outerGlow.a = 65;
        drawRectOutline(x - 3, y - 3, w + 6, h + 6, outerGlow);
        outerGlow.a = 135;
        drawRectOutline(x - 1, y - 1, w + 2, h + 2, outerGlow);
    }

    // Main body + recessed top/bottom strips to emulate 2px rounded corners cheaply on RSX
    drawFilledRect(x + 2, y, w - 4, h, fillColor);
    drawFilledRect(x, y + 2, 2, h - 4, fillColor);
    drawFilledRect(x + w - 2, y + 2, 2, h - 4, fillColor);

    const RgbaColor activeBorder = focusedGlow ? glowColor : borderColor;
    drawRectOutline(x, y, w, h, activeBorder);

    // Subtle glass top highlight
    RgbaColor sheen{255, 255, 255, focusedGlow ? std::uint8_t{36} : std::uint8_t{16}};
    drawFilledRect(x + 3, y + 1, w - 6, 1, sheen);
}

void Renderer::drawProgressBar(int x,
                               int y,
                               int w,
                               int h,
                               float progress01,
                               const RgbaColor& fillColor,
                               const RgbaColor& trackColor,
                               const RgbaColor& borderColor) const {
    if (m_sdlRenderer == nullptr || w <= 2 || h <= 2) {
        return;
    }
    const float clamped = std::max(0.0f, std::min(1.0f, progress01));
    drawFilledRect(x, y, w, h, trackColor);
    const int fillW = static_cast<int>(static_cast<float>(w - 2) * clamped);
    if (fillW > 0) {
        drawFilledRect(x + 1, y + 1, fillW, h - 2, fillColor);
    }
    drawRectOutline(x, y, w, h, borderColor);
}

void Renderer::drawTextureRect(SDL_Texture* texture,
                               int x,
                               int y,
                               int w,
                               int h,
                               bool preserveAspect) const {
    if (m_sdlRenderer == nullptr || texture == nullptr || w <= 0 || h <= 0) {
        return;
    }

    SDL_Rect dst{x, y, w, h};
    if (preserveAspect) {
        int texW = 0;
        int texH = 0;
        if (SDL_QueryTexture(texture, nullptr, nullptr, &texW, &texH) == 0 && texW > 0 && texH > 0) {
            const float scaleX = static_cast<float>(w) / static_cast<float>(texW);
            const float scaleY = static_cast<float>(h) / static_cast<float>(texH);
            const float scale = std::min(scaleX, scaleY);
            dst.w = std::max(1, static_cast<int>(static_cast<float>(texW) * scale));
            dst.h = std::max(1, static_cast<int>(static_cast<float>(texH) * scale));
            dst.x = x + (w - dst.w) / 2;
            dst.y = y + (h - dst.h) / 2;
        }
    }
    SDL_RenderCopy(m_sdlRenderer, texture, nullptr, &dst);
}

void Renderer::drawText(const std::string& utf8Text,
                        int x,
                        int y,
                        FontRole role,
                        const RgbaColor& color,
                        bool baseRtl) {
    if (m_sdlRenderer == nullptr || utf8Text.empty()) {
        return;
    }
    const bool needsShape = baseRtl || ArabicShaper::containsArabic(utf8Text);
    const std::string rendered = needsShape
        ? ArabicShaper::shapeAndReorderForRender(utf8Text, baseRtl)
        : utf8Text;

    const CachedTextEntry* entry = acquireTextTexture(rendered, role, color);
    if (entry == nullptr || entry->texture == nullptr) {
        return;
    }
    SDL_Rect dst{x, y, entry->width, entry->height};
    SDL_RenderCopy(m_sdlRenderer, entry->texture, nullptr, &dst);
}

void Renderer::drawTextAligned(const std::string& utf8Text,
                               int x,
                               int y,
                               int maxWidth,
                               FontRole role,
                               const RgbaColor& color,
                               TextAlign align,
                               bool baseRtl) {
    if (m_sdlRenderer == nullptr || utf8Text.empty() || maxWidth <= 0) {
        return;
    }

    const bool needsShape = baseRtl || ArabicShaper::containsArabic(utf8Text);
    const std::string rendered = needsShape
        ? ArabicShaper::shapeAndReorderForRender(utf8Text, baseRtl)
        : utf8Text;

    const CachedTextEntry* entry = acquireTextTexture(rendered, role, color);
    if (entry == nullptr || entry->texture == nullptr) {
        return;
    }

    int drawX = x;
    if (align == TextAlign::Center) {
        drawX = x + std::max(0, (maxWidth - entry->width) / 2);
    } else if (align == TextAlign::Right) {
        drawX = x + std::max(0, maxWidth - entry->width);
    }

    const int visibleW = std::min(entry->width, maxWidth);
    SDL_Rect src{0, 0, visibleW, entry->height};
    SDL_Rect dst{drawX, y, visibleW, entry->height};
    SDL_RenderCopy(m_sdlRenderer, entry->texture, &src, &dst);
}

int Renderer::measureTextWidth(const std::string& utf8Text, FontRole role, bool baseRtl) const {
    if (utf8Text.empty()) {
        return 0;
    }
    const std::size_t idx = static_cast<std::size_t>(role);
    TTF_Font* font = (idx < m_fonts.size()) ? m_fonts[idx] : nullptr;
    if (font == nullptr) {
        return static_cast<int>(utf8Text.size()) * 9;
    }
    const std::string shaped = (baseRtl || ArabicShaper::containsArabic(utf8Text))
        ? ArabicShaper::shapeAndReorderForRender(utf8Text, baseRtl)
        : utf8Text;
    int w = 0;
    int h = 0;
    if (TTF_SizeUTF8(font, shaped.c_str(), &w, &h) == 0) {
        return w;
    }
    return static_cast<int>(utf8Text.size()) * 9;
}

void Renderer::pushToast(const std::string& title,
                         const std::string& detail,
                         ToastLevel level,
                         float durationSec) {
    if (m_toasts.size() >= kMaxActiveToast) {
        m_toasts.pop_front();
    }
    const float safeDur = std::max(0.8f, durationSec);
    m_toasts.push_back(ToastItem{title, detail, level, safeDur, safeDur});
}

void Renderer::renderToasts(float deltaSec, const ThemePalette& palette, bool rtl) {
    for (auto& toast : m_toasts) {
        toast.remaining_sec -= std::max(0.0f, deltaSec);
    }
    while (!m_toasts.empty() && m_toasts.front().remaining_sec <= 0.0f) {
        m_toasts.pop_front();
    }

    if (m_sdlRenderer == nullptr || m_toasts.empty()) {
        return;
    }

    constexpr int kToastW = 390;
    constexpr int kToastH = 68;
    constexpr int kMargin = 20;
    const int baseX = rtl ? kMargin : (m_logicalWidth - kToastW - kMargin);
    int currentY = 66;

    for (const auto& toast : m_toasts) {
        RgbaColor accent = palette.accent_glow;
        if (toast.level == ToastLevel::Success) {
            accent = palette.success;
        } else if (toast.level == ToastLevel::Warning) {
            accent = palette.warning;
        } else if (toast.level == ToastLevel::Error) {
            accent = palette.danger;
        }

        const float fadeRatio = std::min(1.0f, toast.remaining_sec / 0.4f);
        RgbaColor bg = palette.card_bg;
        bg.a = static_cast<std::uint8_t>(static_cast<float>(bg.a) * fadeRatio);
        RgbaColor border = accent;
        border.a = static_cast<std::uint8_t>(220.0f * fadeRatio);

        drawRoundedPanel(baseX, currentY, kToastW, kToastH, bg, border, true, border);
        drawFilledRect(rtl ? (baseX + kToastW - 6) : baseX, currentY + 4, 6, kToastH - 8, border);

        const TextAlign align = rtl ? TextAlign::Right : TextAlign::Left;
        const int textX = baseX + 14;
        const int textW = kToastW - 28;
        drawTextAligned(toast.title, textX, currentY + 8, textW, FontRole::Bold, palette.text_primary, align, rtl);
        if (!toast.detail.empty()) {
            drawTextAligned(toast.detail, textX, currentY + 34, textW, FontRole::Small, palette.text_secondary, align, rtl);
        }

        currentY += kToastH + 10;
    }
}

void Renderer::recordUserActivity() noexcept {
    m_idleSeconds = 0.0f;
    m_dimAlpha = 0.0f;
}

void Renderer::updateIdleState(float deltaSec, std::uint32_t dimmerTimeoutSec) noexcept {
    if (dimmerTimeoutSec == 0) {
        m_idleSeconds = 0.0f;
        m_dimAlpha = 0.0f;
        return;
    }

    m_idleSeconds += std::max(0.0f, deltaSec);
    if (m_idleSeconds >= static_cast<float>(dimmerTimeoutSec)) {
        m_dimAlpha = std::min(195.0f, m_dimAlpha + deltaSec * 140.0f);
    } else {
        m_dimAlpha = std::max(0.0f, m_dimAlpha - deltaSec * 280.0f);
    }
}

void Renderer::renderDimmerOverlay() const {
    if (m_sdlRenderer == nullptr || m_dimAlpha <= 0.5f) {
        return;
    }
    const RgbaColor dim{0, 0, 0, static_cast<std::uint8_t>(std::min(220.0f, m_dimAlpha))};
    drawFilledRect(0, 0, m_logicalWidth, m_logicalHeight, dim);
}

bool Renderer::loadFontsWithFallback(const std::string& preferredFontPath) {
    const std::array<std::string, 5> candidates = {
        preferredFontPath,
        "/dev_hdd0/game/OMNI00001/USRDIR/fonts/Cairo.ttf",
        "/dev_hdd0/game/OMNI00001/USRDIR/fonts/NotoSansArabic-Regular.ttf",
        "/dev_flash/data/font/SCE-PS3-VR-R-LATIN2.TTF",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
    };

    const std::array<int, static_cast<std::size_t>(FontRole::Count)> sizes = {15, 19, 23, 30};

    for (const auto& candidate : candidates) {
        if (candidate.empty()) {
            continue;
        }
        TTF_Font* probe = TTF_OpenFont(candidate.c_str(), sizes[1]);
        if (probe != nullptr) {
            TTF_CloseFont(probe);
            for (std::size_t i = 0; i < m_fonts.size(); ++i) {
                m_fonts[i] = TTF_OpenFont(candidate.c_str(), sizes[i]);
            }
            OMNI_LOG_INFO(kRenderTag, "Loaded font family: %s", candidate.c_str());
            return true;
        }
    }

    OMNI_LOG_WARN(kRenderTag, "No TTF font file opened; running with headless/fallback metrics");
    return false;
}

void Renderer::clearTextCache() {
    for (auto& entry : m_textLru) {
        if (entry.texture != nullptr) {
            SDL_DestroyTexture(entry.texture);
            entry.texture = nullptr;
        }
    }
    m_textLru.clear();
    m_textMap.clear();
}

const Renderer::CachedTextEntry* Renderer::acquireTextTexture(const std::string& shapedUtf8,
                                                                FontRole role,
                                                                const RgbaColor& color) {
    const std::size_t roleIdx = static_cast<std::size_t>(role);
    TTF_Font* font = (roleIdx < m_fonts.size()) ? m_fonts[roleIdx] : nullptr;
    if (font == nullptr || m_sdlRenderer == nullptr) {
        return nullptr;
    }

    const std::string key = buildTextCacheKey(shapedUtf8, role, color);
    auto it = m_textMap.find(key);
    if (it != m_textMap.end()) {
        m_textLru.splice(m_textLru.begin(), m_textLru, it->second);
        return &(*it->second);
    }

    SDL_Color sdlCol{color.r, color.g, color.b, color.a};
    SDL_Surface* surf = TTF_RenderUTF8_Blended(font, shapedUtf8.c_str(), sdlCol);
    if (surf == nullptr) {
        return nullptr;
    }

    SDL_Texture* tex = SDL_CreateTextureFromSurface(m_sdlRenderer, surf);
    const int w = surf->w;
    const int h = surf->h;
    SDL_FreeSurface(surf);
    if (tex == nullptr) {
        return nullptr;
    }

    while (m_textLru.size() >= kMaxTextCache) {
        const auto& victim = m_textLru.back();
        if (victim.texture != nullptr) {
            SDL_DestroyTexture(victim.texture);
        }
        m_textMap.erase(victim.cacheKey);
        m_textLru.pop_back();
    }

    m_textLru.push_front(CachedTextEntry{key, tex, w, h});
    m_textMap[key] = m_textLru.begin();
    return &m_textLru.front();
}

void Renderer::initParticles() {
    for (std::size_t i = 0; i < m_particles.size(); ++i) {
        const float fi = static_cast<float>(i);
        m_particles[i].baseX = std::fmod(fi * 173.0f + 41.0f, static_cast<float>(m_logicalWidth));
        m_particles[i].baseY = std::fmod(fi * 97.0f + 29.0f, static_cast<float>(m_logicalHeight));
        m_particles[i].speedX = 8.0f + std::fmod(fi * 5.3f, 18.0f);
        m_particles[i].speedY = 6.0f + std::fmod(fi * 3.7f, 14.0f);
        m_particles[i].radius = 2.0f + static_cast<float>(i % 3);
        m_particles[i].alpha = static_cast<std::uint8_t>(38 + (i % 4) * 18);
    }
}

} // namespace omnilib::ui
