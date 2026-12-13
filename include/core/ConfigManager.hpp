#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::core {

enum class FanControlMode : std::uint8_t {
    SysconAuto = 0,
    Manual     = 1,
    Dynamic    = 2
};

struct ProxyConfig {
    bool enabled{false};
    std::string host;
    std::uint16_t port{8080};
    std::string username;
    std::string password;
};

struct RepoEndpoint {
    std::string id;
    std::string name;
    std::string url;
    bool enabled{true};
};

struct AppConfig {
    std::uint32_t schemaVersion{1};
    std::string language{"ar"};
    std::string theme{"xmb_obsidian"};
    bool rtlEnabled{true};

    // Hardware & Cooling (Module 4)
    FanControlMode fanMode{FanControlMode::Dynamic};
    std::uint8_t manualFanSpeedPercent{40};
    std::uint8_t targetMaxTempC{68};

    // Network & Proxy (Modules 1, 2, 6)
    ProxyConfig proxy;
    std::uint16_t ftpPort{2121};
    std::uint16_t httpPort{8080};
    bool ftpAutoStart{false};
    bool httpAutoStart{false};

    // Download & Storage (Module 2)
    std::string downloadDir{"/dev_hdd0/packages"};
    std::uint64_t fat32SplitSizeBytes{4294901760ULL}; // ~4 GB - 64 KB
    std::uint8_t maxConcurrentDownloads{2};
    std::uint32_t maxDownloadSpeedKbps{0}; // 0 = unlimited
    std::uint8_t workerThreads{3};

    // UI, Audio & Screensaver (Module 5)
    bool sfxMuted{false};
    std::uint8_t sfxVolumePercent{85};
    std::uint32_t dimmerTimeoutSec{300};

    // Store Repositories (Module 1)
    std::vector<RepoEndpoint> repositories;
    std::vector<std::string> rssFeeds;
};

class ConfigManager final {
public:
    static constexpr const char* kDefaultConfigPath = "/dev_hdd0/game/OMNI00001/USRDIR/config.json";

    static ConfigManager& instance();

    ConfigManager(const ConfigManager&) = delete;
    ConfigManager& operator=(const ConfigManager&) = delete;
    ConfigManager(ConfigManager&&) = delete;
    ConfigManager& operator=(ConfigManager&&) = delete;

    bool initialize(const std::string& configPath = kDefaultConfigPath);
    bool load();
    bool save();
    void resetToDefaults();

    AppConfig getSnapshot() const;
    void updateConfig(const AppConfig& nextConfig, bool persistImmediately = true);

    std::string getLanguage() const;
    void setLanguage(const std::string& lang, bool persist = true);

    std::string getTheme() const;
    void setTheme(const std::string& themeName, bool persist = true);

    std::uint8_t getFanSpeedPercent() const;
    void setFanSettings(FanControlMode mode, std::uint8_t percent, std::uint8_t targetTempC, bool persist = true);

    ProxyConfig getProxyConfig() const;
    void setProxyConfig(const ProxyConfig& proxy, bool persist = true);

    std::vector<RepoEndpoint> getRepositories() const;
    void setRepositories(const std::vector<RepoEndpoint>& repos, bool persist = true);

    bool isSfxMuted() const;
    void setSfxMuted(bool muted, bool persist = true);
    std::uint8_t getSfxVolumePercent() const;
    void setSfxVolumePercent(std::uint8_t volumePercent, bool persist = true);
    std::uint32_t getDimmerTimeoutSec() const;
    void setDimmerTimeoutSec(std::uint32_t seconds, bool persist = true);

    std::string getConfigPath() const;
    bool isLoaded() const;

private:
    ConfigManager();
    ~ConfigManager();

    void lockMutex() const;
    void unlockMutex() const;

    static AppConfig makeDefaultConfig();
    static void clampAndValidateLocked(AppConfig& cfg);
    static void ensureParentDirectory(const std::string& filePath);
    static bool readFileToString(const std::string& filePath, std::string& outContent);
    static bool writeStringAtomically(const std::string& filePath, const std::string& content);

    static std::string serializeToJson(const AppConfig& cfg);
    static bool deserializeFromJson(const std::string& jsonText, AppConfig& outCfg);

    static FanControlMode fanModeFromString(const char* str) noexcept;
    static const char* fanModeToString(FanControlMode mode) noexcept;

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    std::string m_configPath{kDefaultConfigPath};
    AppConfig m_config;
    bool m_loaded{false};
};

} // namespace omnilib::core
