#pragma once

#include <SDL2/SDL.h>

#include <cstdint>
#include <string>

namespace omnilib::fs {

struct ImageInfo {
    std::string file_path;
    std::string format;
    int width{0};
    int height{0};
    std::uint64_t file_size_bytes{0};
    float current_zoom{1.0f};
    float pan_x{0.0f};
    float pan_y{0.0f};
    bool loaded{false};
};

class ImageViewer final {
public:
    static constexpr float kMinZoom              = 0.10f;
    static constexpr float kMaxZoom              = 8.00f;
    static constexpr float kDefaultStickDeadzone = 0.18f;
    static constexpr std::uint64_t kMaxImageBytes = 16ULL * 1024ULL * 1024ULL; // Protect PS3 RSX VRAM

    ImageViewer() = default;
    ~ImageViewer();

    ImageViewer(const ImageViewer&) = delete;
    ImageViewer& operator=(const ImageViewer&) = delete;
    ImageViewer(ImageViewer&&) = delete;
    ImageViewer& operator=(ImageViewer&&) = delete;

    static bool isSupportedExtension(const std::string& filePath) noexcept;

    bool init();
    void shutdown();

    bool loadImage(SDL_Renderer* renderer, const std::string& filePath);
    void unload();

    void render(SDL_Renderer* renderer, int viewportWidth, int viewportHeight) const;

    // Zoom & Pan controls (D-Pad / Analog stick)
    void fitToViewport(int viewportWidth, int viewportHeight) noexcept;
    void resetView() noexcept;
    void setZoom(float zoom) noexcept;
    void zoomIn(float step = 0.25f) noexcept;
    void zoomOut(float step = 0.25f) noexcept;
    void panBy(float deltaX, float deltaY) noexcept;
    void panFromAnalogStick(float normalizedAxisX,
                            float normalizedAxisY,
                            float deltaSeconds,
                            float speedPixelsPerSec = 520.0f) noexcept;

    const ImageInfo& info() const noexcept { return m_info; }
    bool isLoaded() const noexcept { return m_texture != nullptr && m_info.loaded; }
    const std::string& lastError() const noexcept { return m_lastError; }

private:
    SDL_Texture* m_texture{nullptr};
    ImageInfo m_info;
    bool m_imgInitialized{false};
    std::string m_lastError;
};

} // namespace omnilib::fs
