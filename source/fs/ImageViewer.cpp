#include "fs/ImageViewer.hpp"
#include "core/Logger.hpp"

#include <SDL2/SDL_image.h>

#include <algorithm>
#include <cctype>
#include <cmath>

#ifdef __lv2ppu__
#include <sys/file.h>
#else
#include <sys/stat.h>
#endif

namespace omnilib::fs {

namespace {

constexpr const char* kImgTag = "ImageViewer";

std::string lowerExtension(const std::string& path) {
    const std::size_t dot = path.find_last_of('.');
    const std::size_t slash = path.find_last_of('/');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        return {};
    }
    std::string ext = path.substr(dot + 1);
    for (char& ch : ext) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext;
}

std::string formatFromExt(const std::string& ext) {
    if (ext == "png") return "PNG";
    if (ext == "jpg" || ext == "jpeg") return "JPEG";
    if (ext == "bmp") return "BMP";
    return "IMAGE";
}

} // namespace

ImageViewer::~ImageViewer() {
    shutdown();
}

bool ImageViewer::isSupportedExtension(const std::string& filePath) noexcept {
    const std::string ext = lowerExtension(filePath);
    return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "bmp";
}

bool ImageViewer::init() {
    if (m_imgInitialized) {
        return true;
    }
    const int flags = IMG_INIT_PNG | IMG_INIT_JPG;
    const int initted = IMG_Init(flags);
    if ((initted & flags) == 0) {
        m_lastError = IMG_GetError() != nullptr ? IMG_GetError() : "IMG_Init failed";
        OMNI_LOG_ERROR(kImgTag, "SDL2_image init failed: %s", m_lastError.c_str());
        return false;
    }
    m_imgInitialized = true;
    OMNI_LOG_INFO(kImgTag, "SDL2_image initialized (PNG/JPG)");
    return true;
}

void ImageViewer::shutdown() {
    unload();
    if (m_imgInitialized) {
        IMG_Quit();
        m_imgInitialized = false;
    }
}

void ImageViewer::unload() {
    if (m_texture != nullptr) {
        SDL_DestroyTexture(m_texture);
        m_texture = nullptr;
    }
    m_info = ImageInfo{};
}

bool ImageViewer::loadImage(SDL_Renderer* renderer, const std::string& filePath) {
    unload();
    m_lastError.clear();

    if (renderer == nullptr || filePath.empty()) {
        m_lastError = "Invalid renderer or empty image path";
        return false;
    }
    if (!m_imgInitialized && !init()) {
        return false;
    }

    std::uint64_t fileSize = 0;
#ifdef __lv2ppu__
    sysFSStat st{};
    if (sysFsStat(filePath.c_str(), &st) != 0) {
        m_lastError = "Image file not found: " + filePath;
        return false;
    }
    fileSize = static_cast<std::uint64_t>(st.st_size);
#else
    struct stat st{};
    if (stat(filePath.c_str(), &st) != 0) {
        m_lastError = "Image file not found: " + filePath;
        return false;
    }
    fileSize = static_cast<std::uint64_t>(st.st_size);
#endif

    if (fileSize == 0 || fileSize > kMaxImageBytes) {
        m_lastError = "Image size outside safe RSX memory bounds (max 16 MB)";
        OMNI_LOG_WARN(kImgTag, "%s: %s", m_lastError.c_str(), filePath.c_str());
        return false;
    }

    SDL_Surface* surface = IMG_Load(filePath.c_str());
    if (surface == nullptr) {
        m_lastError = IMG_GetError() != nullptr ? IMG_GetError() : "IMG_Load failed";
        OMNI_LOG_WARN(kImgTag, "IMG_Load failed (%s): %s", filePath.c_str(), m_lastError.c_str());
        return false;
    }

    SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer, surface);
    const int w = surface->w;
    const int h = surface->h;
    SDL_FreeSurface(surface);

    if (texture == nullptr) {
        m_lastError = SDL_GetError() != nullptr ? SDL_GetError() : "SDL_CreateTextureFromSurface failed";
        OMNI_LOG_ERROR(kImgTag, "Texture upload failed: %s", m_lastError.c_str());
        return false;
    }

    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);

    m_texture = texture;
    m_info.file_path = filePath;
    m_info.format = formatFromExt(lowerExtension(filePath));
    m_info.width = w;
    m_info.height = h;
    m_info.file_size_bytes = fileSize;
    m_info.current_zoom = 1.0f;
    m_info.pan_x = 0.0f;
    m_info.pan_y = 0.0f;
    m_info.loaded = true;

    OMNI_LOG_INFO(kImgTag, "Loaded %s (%dx%d, %llu bytes)",
                  filePath.c_str(), w, h, static_cast<unsigned long long>(fileSize));
    return true;
}

void ImageViewer::render(SDL_Renderer* renderer, int viewportWidth, int viewportHeight) const {
    if (renderer == nullptr || m_texture == nullptr || !m_info.loaded || viewportWidth <= 0 || viewportHeight <= 0) {
        return;
    }

    const int drawW = std::max(1, static_cast<int>(std::lround(static_cast<float>(m_info.width) * m_info.current_zoom)));
    const int drawH = std::max(1, static_cast<int>(std::lround(static_cast<float>(m_info.height) * m_info.current_zoom)));

    SDL_Rect dstRect;
    dstRect.w = drawW;
    dstRect.h = drawH;
    dstRect.x = ((viewportWidth - drawW) / 2) + static_cast<int>(std::lround(m_info.pan_x));
    dstRect.y = ((viewportHeight - drawH) / 2) + static_cast<int>(std::lround(m_info.pan_y));

    SDL_RenderCopy(renderer, m_texture, nullptr, &dstRect);
}

void ImageViewer::fitToViewport(int viewportWidth, int viewportHeight) noexcept {
    if (!m_info.loaded || m_info.width <= 0 || m_info.height <= 0 || viewportWidth <= 0 || viewportHeight <= 0) {
        return;
    }
    const float sx = static_cast<float>(viewportWidth) / static_cast<float>(m_info.width);
    const float sy = static_cast<float>(viewportHeight) / static_cast<float>(m_info.height);
    setZoom(std::min(sx, sy));
    m_info.pan_x = 0.0f;
    m_info.pan_y = 0.0f;
}

void ImageViewer::resetView() noexcept {
    m_info.current_zoom = 1.0f;
    m_info.pan_x = 0.0f;
    m_info.pan_y = 0.0f;
}

void ImageViewer::setZoom(float zoom) noexcept {
    m_info.current_zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
}

void ImageViewer::zoomIn(float step) noexcept {
    setZoom(m_info.current_zoom + std::abs(step));
}

void ImageViewer::zoomOut(float step) noexcept {
    setZoom(m_info.current_zoom - std::abs(step));
}

void ImageViewer::panBy(float deltaX, float deltaY) noexcept {
    m_info.pan_x += deltaX;
    m_info.pan_y += deltaY;
}

void ImageViewer::panFromAnalogStick(float normalizedAxisX,
                                       float normalizedAxisY,
                                       float deltaSeconds,
                                       float speedPixelsPerSec) noexcept {
    if (!m_info.loaded || deltaSeconds <= 0.0f) {
        return;
    }
    const float ax = (std::abs(normalizedAxisX) >= kDefaultStickDeadzone) ? normalizedAxisX : 0.0f;
    const float ay = (std::abs(normalizedAxisY) >= kDefaultStickDeadzone) ? normalizedAxisY : 0.0f;
    if (ax == 0.0f && ay == 0.0f) {
        return;
    }
    m_info.pan_x -= ax * speedPixelsPerSec * deltaSeconds;
    m_info.pan_y -= ay * speedPixelsPerSec * deltaSeconds;
}

} // namespace omnilib::fs
