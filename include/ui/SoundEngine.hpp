#pragma once

#include <SDL2/SDL_mixer.h>

#include <array>
#include <cstdint>
#include <string>

namespace omnilib::ui {

enum class SoundEffect : std::uint8_t {
    Navigate         = 0,
    Confirm          = 1,
    Back             = 2,
    Error            = 3,
    DownloadComplete = 4,
    Alert            = 5,
    Count            = 6
};

class SoundEngine final {
public:
    static constexpr const char* kDefaultSfxDir = "/dev_hdd0/game/OMNI00001/USRDIR/sfx";

    SoundEngine() = default;
    ~SoundEngine();

    SoundEngine(const SoundEngine&) = delete;
    SoundEngine& operator=(const SoundEngine&) = delete;

    bool initialize(const std::string& sfxDir = kDefaultSfxDir);
    void shutdown();

    void play(SoundEffect sfx) const;
    void setMuted(bool muted);
    void setVolumePercent(std::uint8_t volumePercent);
    void syncWithConfig();

    bool isInitialized() const noexcept { return m_initialized; }
    bool isMuted() const noexcept { return m_muted; }
    std::uint8_t volumePercent() const noexcept { return m_volumePercent; }

private:
    static std::string findEffectFile(const std::string& sfxDir, const char* baseName);

    std::array<Mix_Chunk*, static_cast<std::size_t>(SoundEffect::Count)> m_chunks{};
    bool m_initialized{false};
    bool m_muted{false};
    std::uint8_t m_volumePercent{85};
};

} // namespace omnilib::ui
