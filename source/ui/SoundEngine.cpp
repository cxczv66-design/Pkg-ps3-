#include "ui/SoundEngine.hpp"
#include "core/ConfigManager.hpp"
#include "core/Logger.hpp"

#include <algorithm>

#ifdef __lv2ppu__
#include <sys/file.h>
#else
#include <sys/stat.h>
#endif

namespace omnilib::ui {

namespace {

constexpr const char* kSfxTag = "SoundEngine";

bool audioFileExists(const std::string& path) noexcept {
#ifdef __lv2ppu__
    sysFSStat st{};
    return sysFsStat(path.c_str(), &st) == 0 && st.st_size > 0;
#else
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && st.st_size > 0;
#endif
}

} // namespace

SoundEngine::~SoundEngine() {
    shutdown();
}

std::string SoundEngine::findEffectFile(const std::string& sfxDir, const char* baseName) {
    const std::string prefix = (sfxDir.empty() || sfxDir.back() == '/')
        ? (sfxDir + baseName)
        : (sfxDir + "/" + baseName);

    if (audioFileExists(prefix + ".ogg")) {
        return prefix + ".ogg";
    }
    if (audioFileExists(prefix + ".wav")) {
        return prefix + ".wav";
    }
    return {};
}

bool SoundEngine::initialize(const std::string& sfxDir) {
    if (m_initialized) {
        return true;
    }

    syncWithConfig();

    const int mixFlags = MIX_INIT_OGG;
    if ((Mix_Init(mixFlags) & mixFlags) == 0) {
        OMNI_LOG_WARN(kSfxTag, "Mix_Init(OGG) note: %s", Mix_GetError());
    }

    if (Mix_OpenAudio(48000, MIX_DEFAULT_FORMAT, 2, 2048) != 0) {
        OMNI_LOG_WARN(kSfxTag, "Mix_OpenAudio unavailable: %s (running silent)", Mix_GetError());
        return false;
    }

    Mix_AllocateChannels(8);

    static constexpr const char* kNames[static_cast<std::size_t>(SoundEffect::Count)] = {
        "nav",
        "confirm",
        "back",
        "error",
        "complete",
        "alert"
    };

    for (std::size_t i = 0; i < m_chunks.size(); ++i) {
        const std::string path = findEffectFile(sfxDir, kNames[i]);
        if (!path.empty()) {
            m_chunks[i] = Mix_LoadWAV(path.c_str());
            if (m_chunks[i] == nullptr) {
                OMNI_LOG_WARN(kSfxTag, "Failed loading SFX %s: %s", path.c_str(), Mix_GetError());
            }
        }
    }

    m_initialized = true;
    setVolumePercent(m_volumePercent);
    OMNI_LOG_INFO(kSfxTag, "SoundEngine initialized (muted=%s, vol=%u%%)",
                  m_muted ? "true" : "false", static_cast<unsigned int>(m_volumePercent));
    return true;
}

void SoundEngine::shutdown() {
    for (auto*& chunk : m_chunks) {
        if (chunk != nullptr) {
            Mix_FreeChunk(chunk);
            chunk = nullptr;
        }
    }
    if (m_initialized) {
        Mix_CloseAudio();
        Mix_Quit();
        m_initialized = false;
    }
}

void SoundEngine::syncWithConfig() {
    const auto cfg = omnilib::core::ConfigManager::instance().getSnapshot();
    m_muted = cfg.sfxMuted;
    m_volumePercent = cfg.sfxVolumePercent;
}

void SoundEngine::setMuted(bool muted) {
    m_muted = muted;
    omnilib::core::ConfigManager::instance().setSfxMuted(muted, true);
}

void SoundEngine::setVolumePercent(std::uint8_t volumePercent) {
    m_volumePercent = std::clamp<std::uint8_t>(volumePercent, 0, 100);
    omnilib::core::ConfigManager::instance().setSfxVolumePercent(m_volumePercent, true);
    if (m_initialized) {
        const int sdlVol = static_cast<int>((static_cast<unsigned int>(m_volumePercent) * MIX_MAX_VOLUME) / 100U);
        Mix_Volume(-1, sdlVol);
    }
}

void SoundEngine::play(SoundEffect sfx) const {
    if (!m_initialized || m_muted || m_volumePercent == 0) {
        return;
    }
    const std::size_t idx = static_cast<std::size_t>(sfx);
    if (idx < m_chunks.size() && m_chunks[idx] != nullptr) {
        Mix_PlayChannel(-1, m_chunks[idx], 0);
    }
}

} // namespace omnilib::ui
