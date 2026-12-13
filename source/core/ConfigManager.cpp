#include "core/ConfigManager.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

#include <cJSON.h>

#ifdef __lv2ppu__
#include <lv2/sysfs.h>
#include <sys/file.h>
#else
#include <sys/stat.h>
#endif

namespace omnilib::core {

namespace {

struct CJsonDeleter {
    void operator()(cJSON* ptr) const noexcept {
        if (ptr != nullptr) {
            cJSON_Delete(ptr);
        }
    }
};

struct CJsonStringDeleter {
    void operator()(char* ptr) const noexcept {
        if (ptr != nullptr) {
            cJSON_free(ptr);
        }
    }
};

using UniqueCJson = std::unique_ptr<cJSON, CJsonDeleter>;
using UniqueCJsonString = std::unique_ptr<char, CJsonStringDeleter>;

} // namespace

ConfigManager& ConfigManager::instance() {
    static ConfigManager singleton;
    return singleton;
}

ConfigManager::ConfigManager() {
#ifdef __lv2ppu__
    sys_mutex_attr_t attr;
    sysMutexAttrInitialize(attr);
    attr.attr_protocol = SYS_MUTEX_PROTOCOL_FIFO;
    attr.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
    if (sysMutexCreate(&m_mutex, &attr) == 0) {
        m_mutexCreated = true;
    }
#endif
    m_config = makeDefaultConfig();
}

ConfigManager::~ConfigManager() {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void ConfigManager::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void ConfigManager::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

AppConfig ConfigManager::makeDefaultConfig() {
    AppConfig cfg;
    cfg.schemaVersion = 1;
    cfg.language = "ar";
    cfg.theme = "xmb_obsidian";
    cfg.rtlEnabled = true;

    cfg.fanMode = FanControlMode::Dynamic;
    cfg.manualFanSpeedPercent = 40;
    cfg.targetMaxTempC = 68;

    cfg.proxy = ProxyConfig{false, "", 8080, "", ""};
    cfg.ftpPort = 2121;
    cfg.httpPort = 8080;
    cfg.ftpAutoStart = false;
    cfg.httpAutoStart = false;

    cfg.downloadDir = "/dev_hdd0/packages";
    cfg.fat32SplitSizeBytes = 4294901760ULL;
    cfg.maxConcurrentDownloads = 2;
    cfg.maxDownloadSpeedKbps = 0;
    cfg.workerThreads = 3;

    cfg.sfxMuted = false;
    cfg.sfxVolumePercent = 85;
    cfg.dimmerTimeoutSec = 300;

    cfg.repositories = {
        RepoEndpoint{"official_hb", "OmniLib Official Homebrew", "https://example.invalid/omnilib/repo.json", true},
        RepoEndpoint{"community_tools", "PS3 Utilities Mirror", "https://example.invalid/omnilib/tools.json", true}
    };

    cfg.rssFeeds = {
        "https://example.invalid/omnilib/news.rss"
    };

    return cfg;
}

void ConfigManager::clampAndValidateLocked(AppConfig& cfg) {
    if (cfg.language != "ar" && cfg.language != "en") {
        cfg.language = "ar";
    }
    if (cfg.theme.empty()) {
        cfg.theme = "xmb_obsidian";
    }
    cfg.manualFanSpeedPercent = std::clamp<std::uint8_t>(cfg.manualFanSpeedPercent, 20, 95);
    cfg.targetMaxTempC = std::clamp<std::uint8_t>(cfg.targetMaxTempC, 55, 80);
    cfg.sfxVolumePercent = std::clamp<std::uint8_t>(cfg.sfxVolumePercent, 0, 100);
    if (cfg.dimmerTimeoutSec > 3600U) {
        cfg.dimmerTimeoutSec = 3600U;
    }
    if (cfg.proxy.port == 0) {
        cfg.proxy.port = 8080;
    }
    if (cfg.ftpPort == 0) {
        cfg.ftpPort = 2121;
    }
    if (cfg.httpPort == 0) {
        cfg.httpPort = 8080;
    }
    if (cfg.downloadDir.empty()) {
        cfg.downloadDir = "/dev_hdd0/packages";
    }
    if (cfg.fat32SplitSizeBytes < (64ULL * 1024ULL * 1024ULL) ||
        cfg.fat32SplitSizeBytes > 4294967295ULL) {
        cfg.fat32SplitSizeBytes = 4294901760ULL;
    }
    cfg.maxConcurrentDownloads = std::clamp<std::uint8_t>(cfg.maxConcurrentDownloads, 1, 4);
    cfg.workerThreads = std::clamp<std::uint8_t>(cfg.workerThreads, 1, 6);
}

void ConfigManager::ensureParentDirectory(const std::string& filePath) {
    const std::size_t slashPos = filePath.find_last_of('/');
    if (slashPos == std::string::npos || slashPos == 0) {
        return;
    }

    const std::string dirPath = filePath.substr(0, slashPos);
    std::string accumulator;
    accumulator.reserve(dirPath.size());

    for (std::size_t i = 0; i < dirPath.size(); ++i) {
        accumulator.push_back(dirPath[i]);
        if (dirPath[i] == '/' && accumulator.size() > 1) {
#ifdef __lv2ppu__
            sysFsMkdir(accumulator.c_str(), 0777);
#else
            mkdir(accumulator.c_str(), 0777);
#endif
        }
    }

#ifdef __lv2ppu__
    sysFsMkdir(dirPath.c_str(), 0777);
#else
    mkdir(dirPath.c_str(), 0777);
#endif
}

bool ConfigManager::readFileToString(const std::string& filePath, std::string& outContent) {
    outContent.clear();

#ifdef __lv2ppu__
    sysFSStat st{};
    if (sysFsStat(filePath.c_str(), &st) != 0) {
        return false;
    }

    // Reject abnormally large configs (> 1 MB) to protect PS3 256MB RAM
    if (st.st_size == 0 || st.st_size > (1024ULL * 1024ULL)) {
        return false;
    }

    s32 fd = -1;
    if (sysFsOpen(filePath.c_str(), SYS_O_RDONLY, &fd, nullptr, 0) != 0) {
        return false;
    }

    outContent.resize(static_cast<std::size_t>(st.st_size));
    u64 totalRead = 0;
    while (totalRead < static_cast<u64>(st.st_size)) {
        u64 chunkRead = 0;
        const s32 ret = sysFsRead(
            fd,
            outContent.data() + totalRead,
            static_cast<u64>(st.st_size) - totalRead,
            &chunkRead
        );
        if (ret != 0 || chunkRead == 0) {
            break;
        }
        totalRead += chunkRead;
    }
    sysFsClose(fd);

    if (totalRead != static_cast<u64>(st.st_size)) {
        outContent.clear();
        return false;
    }
    return true;
#else
    struct stat st{};
    if (stat(filePath.c_str(), &st) != 0 || st.st_size <= 0 || st.st_size > (1024L * 1024L)) {
        return false;
    }

    FILE* fp = std::fopen(filePath.c_str(), "rb");
    if (fp == nullptr) {
        return false;
    }

    outContent.resize(static_cast<std::size_t>(st.st_size));
    const std::size_t bytesRead = std::fread(outContent.data(), 1, outContent.size(), fp);
    std::fclose(fp);

    if (bytesRead != outContent.size()) {
        outContent.clear();
        return false;
    }
    return true;
#endif
}

bool ConfigManager::writeStringAtomically(const std::string& filePath, const std::string& content) {
    ensureParentDirectory(filePath);
    const std::string tmpPath = filePath + ".tmp";

#ifdef __lv2ppu__
    s32 fd = -1;
    if (sysFsOpen(tmpPath.c_str(), SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &fd, nullptr, 0) != 0) {
        return false;
    }

    u64 totalWritten = 0;
    bool writeOk = true;
    while (totalWritten < static_cast<u64>(content.size())) {
        u64 chunkWritten = 0;
        const s32 ret = sysFsWrite(
            fd,
            content.data() + totalWritten,
            static_cast<u64>(content.size()) - totalWritten,
            &chunkWritten
        );
        if (ret != 0 || chunkWritten == 0) {
            writeOk = false;
            break;
        }
        totalWritten += chunkWritten;
    }
    sysFsClose(fd);

    if (!writeOk) {
        sysFsUnlink(tmpPath.c_str());
        return false;
    }

    sysFsChmod(tmpPath.c_str(), 0666);
    sysFsUnlink(filePath.c_str());
    if (sysLv2FsRename(tmpPath.c_str(), filePath.c_str()) != 0) {
        sysFsUnlink(tmpPath.c_str());
        return false;
    }
    return true;
#else
    FILE* fp = std::fopen(tmpPath.c_str(), "wb");
    if (fp == nullptr) {
        return false;
    }
    const std::size_t written = std::fwrite(content.data(), 1, content.size(), fp);
    std::fflush(fp);
    std::fclose(fp);
    if (written != content.size()) {
        std::remove(tmpPath.c_str());
        return false;
    }
    std::remove(filePath.c_str());
    if (std::rename(tmpPath.c_str(), filePath.c_str()) != 0) {
        std::remove(tmpPath.c_str());
        return false;
    }
    return true;
#endif
}

FanControlMode ConfigManager::fanModeFromString(const char* str) noexcept {
    if (str == nullptr) {
        return FanControlMode::Dynamic;
    }
    if (std::strcmp(str, "syscon") == 0) {
        return FanControlMode::SysconAuto;
    }
    if (std::strcmp(str, "manual") == 0) {
        return FanControlMode::Manual;
    }
    return FanControlMode::Dynamic;
}

const char* ConfigManager::fanModeToString(FanControlMode mode) noexcept {
    switch (mode) {
        case FanControlMode::SysconAuto: return "syscon";
        case FanControlMode::Manual:     return "manual";
        case FanControlMode::Dynamic:    return "dynamic";
    }
    return "dynamic";
}

std::string ConfigManager::serializeToJson(const AppConfig& cfg) {
    UniqueCJson root(cJSON_CreateObject());
    if (!root) {
        return "{}";
    }

    cJSON_AddNumberToObject(root.get(), "schemaVersion", static_cast<double>(cfg.schemaVersion));
    cJSON_AddStringToObject(root.get(), "language", cfg.language.c_str());
    cJSON_AddStringToObject(root.get(), "theme", cfg.theme.c_str());
    cJSON_AddBoolToObject(root.get(), "rtlEnabled", cfg.rtlEnabled ? 1 : 0);

    cJSON* hw = cJSON_AddObjectToObject(root.get(), "hardware");
    if (hw != nullptr) {
        cJSON_AddStringToObject(hw, "fanMode", fanModeToString(cfg.fanMode));
        cJSON_AddNumberToObject(hw, "manualFanSpeedPercent", cfg.manualFanSpeedPercent);
        cJSON_AddNumberToObject(hw, "targetMaxTempC", cfg.targetMaxTempC);
    }

    cJSON* proxy = cJSON_AddObjectToObject(root.get(), "proxy");
    if (proxy != nullptr) {
        cJSON_AddBoolToObject(proxy, "enabled", cfg.proxy.enabled ? 1 : 0);
        cJSON_AddStringToObject(proxy, "host", cfg.proxy.host.c_str());
        cJSON_AddNumberToObject(proxy, "port", cfg.proxy.port);
        cJSON_AddStringToObject(proxy, "username", cfg.proxy.username.c_str());
        cJSON_AddStringToObject(proxy, "password", cfg.proxy.password.c_str());
    }

    cJSON* network = cJSON_AddObjectToObject(root.get(), "network");
    if (network != nullptr) {
        cJSON_AddNumberToObject(network, "ftpPort", cfg.ftpPort);
        cJSON_AddNumberToObject(network, "httpPort", cfg.httpPort);
        cJSON_AddBoolToObject(network, "ftpAutoStart", cfg.ftpAutoStart ? 1 : 0);
        cJSON_AddBoolToObject(network, "httpAutoStart", cfg.httpAutoStart ? 1 : 0);
    }

    cJSON* downloads = cJSON_AddObjectToObject(root.get(), "downloads");
    if (downloads != nullptr) {
        cJSON_AddStringToObject(downloads, "downloadDir", cfg.downloadDir.c_str());
        cJSON_AddNumberToObject(downloads, "fat32SplitSizeBytes", static_cast<double>(cfg.fat32SplitSizeBytes));
        cJSON_AddNumberToObject(downloads, "maxConcurrentDownloads", cfg.maxConcurrentDownloads);
        cJSON_AddNumberToObject(downloads, "maxDownloadSpeedKbps", cfg.maxDownloadSpeedKbps);
        cJSON_AddNumberToObject(downloads, "workerThreads", cfg.workerThreads);
    }

    cJSON* ui = cJSON_AddObjectToObject(root.get(), "ui");
    if (ui != nullptr) {
        cJSON_AddBoolToObject(ui, "sfxMuted", cfg.sfxMuted ? 1 : 0);
        cJSON_AddNumberToObject(ui, "sfxVolumePercent", cfg.sfxVolumePercent);
        cJSON_AddNumberToObject(ui, "dimmerTimeoutSec", cfg.dimmerTimeoutSec);
    }

    cJSON* repos = cJSON_AddArrayToObject(root.get(), "repositories");
    if (repos != nullptr) {
        for (const auto& repo : cfg.repositories) {
            cJSON* item = cJSON_CreateObject();
            if (item != nullptr) {
                cJSON_AddStringToObject(item, "id", repo.id.c_str());
                cJSON_AddStringToObject(item, "name", repo.name.c_str());
                cJSON_AddStringToObject(item, "url", repo.url.c_str());
                cJSON_AddBoolToObject(item, "enabled", repo.enabled ? 1 : 0);
                cJSON_AddItemToArray(repos, item);
            }
        }
    }

    cJSON* feeds = cJSON_AddArrayToObject(root.get(), "rssFeeds");
    if (feeds != nullptr) {
        for (const auto& feed : cfg.rssFeeds) {
            cJSON* item = cJSON_CreateString(feed.c_str());
            if (item != nullptr) {
                cJSON_AddItemToArray(feeds, item);
            }
        }
    }

    UniqueCJsonString printed(cJSON_Print(root.get()));
    if (!printed) {
        return "{}";
    }
    return std::string(printed.get());
}

bool ConfigManager::deserializeFromJson(const std::string& jsonText, AppConfig& outCfg) {
    UniqueCJson root(cJSON_Parse(jsonText.c_str()));
    if (!root || !cJSON_IsObject(root.get())) {
        return false;
    }

    AppConfig parsed = makeDefaultConfig();

    if (const cJSON* ver = cJSON_GetObjectItemCaseSensitive(root.get(), "schemaVersion");
        cJSON_IsNumber(ver)) {
        parsed.schemaVersion = static_cast<std::uint32_t>(ver->valuedouble);
    }
    if (const cJSON* lang = cJSON_GetObjectItemCaseSensitive(root.get(), "language");
        cJSON_IsString(lang) && lang->valuestring != nullptr) {
        parsed.language = lang->valuestring;
    }
    if (const cJSON* theme = cJSON_GetObjectItemCaseSensitive(root.get(), "theme");
        cJSON_IsString(theme) && theme->valuestring != nullptr) {
        parsed.theme = theme->valuestring;
    }
    if (const cJSON* rtl = cJSON_GetObjectItemCaseSensitive(root.get(), "rtlEnabled");
        cJSON_IsBool(rtl)) {
        parsed.rtlEnabled = cJSON_IsTrue(rtl) != 0;
    }

    if (const cJSON* hw = cJSON_GetObjectItemCaseSensitive(root.get(), "hardware");
        cJSON_IsObject(hw)) {
        if (const cJSON* mode = cJSON_GetObjectItemCaseSensitive(hw, "fanMode");
            cJSON_IsString(mode)) {
            parsed.fanMode = fanModeFromString(mode->valuestring);
        }
        if (const cJSON* pct = cJSON_GetObjectItemCaseSensitive(hw, "manualFanSpeedPercent");
            cJSON_IsNumber(pct)) {
            parsed.manualFanSpeedPercent = static_cast<std::uint8_t>(pct->valueint);
        }
        if (const cJSON* temp = cJSON_GetObjectItemCaseSensitive(hw, "targetMaxTempC");
            cJSON_IsNumber(temp)) {
            parsed.targetMaxTempC = static_cast<std::uint8_t>(temp->valueint);
        }
    }

    if (const cJSON* proxy = cJSON_GetObjectItemCaseSensitive(root.get(), "proxy");
        cJSON_IsObject(proxy)) {
        if (const cJSON* en = cJSON_GetObjectItemCaseSensitive(proxy, "enabled");
            cJSON_IsBool(en)) {
            parsed.proxy.enabled = cJSON_IsTrue(en) != 0;
        }
        if (const cJSON* host = cJSON_GetObjectItemCaseSensitive(proxy, "host");
            cJSON_IsString(host) && host->valuestring != nullptr) {
            parsed.proxy.host = host->valuestring;
        }
        if (const cJSON* port = cJSON_GetObjectItemCaseSensitive(proxy, "port");
            cJSON_IsNumber(port)) {
            parsed.proxy.port = static_cast<std::uint16_t>(port->valueint);
        }
        if (const cJSON* user = cJSON_GetObjectItemCaseSensitive(proxy, "username");
            cJSON_IsString(user) && user->valuestring != nullptr) {
            parsed.proxy.username = user->valuestring;
        }
        if (const cJSON* pass = cJSON_GetObjectItemCaseSensitive(proxy, "password");
            cJSON_IsString(pass) && pass->valuestring != nullptr) {
            parsed.proxy.password = pass->valuestring;
        }
    }

    if (const cJSON* net = cJSON_GetObjectItemCaseSensitive(root.get(), "network");
        cJSON_IsObject(net)) {
        if (const cJSON* ftp = cJSON_GetObjectItemCaseSensitive(net, "ftpPort");
            cJSON_IsNumber(ftp)) {
            parsed.ftpPort = static_cast<std::uint16_t>(ftp->valueint);
        }
        if (const cJSON* http = cJSON_GetObjectItemCaseSensitive(net, "httpPort");
            cJSON_IsNumber(http)) {
            parsed.httpPort = static_cast<std::uint16_t>(http->valueint);
        }
        if (const cJSON* ftpAuto = cJSON_GetObjectItemCaseSensitive(net, "ftpAutoStart");
            cJSON_IsBool(ftpAuto)) {
            parsed.ftpAutoStart = cJSON_IsTrue(ftpAuto) != 0;
        }
        if (const cJSON* httpAuto = cJSON_GetObjectItemCaseSensitive(net, "httpAutoStart");
            cJSON_IsBool(httpAuto)) {
            parsed.httpAutoStart = cJSON_IsTrue(httpAuto) != 0;
        }
    }

    if (const cJSON* dl = cJSON_GetObjectItemCaseSensitive(root.get(), "downloads");
        cJSON_IsObject(dl)) {
        if (const cJSON* dir = cJSON_GetObjectItemCaseSensitive(dl, "downloadDir");
            cJSON_IsString(dir) && dir->valuestring != nullptr) {
            parsed.downloadDir = dir->valuestring;
        }
        if (const cJSON* split = cJSON_GetObjectItemCaseSensitive(dl, "fat32SplitSizeBytes");
            cJSON_IsNumber(split)) {
            parsed.fat32SplitSizeBytes = static_cast<std::uint64_t>(split->valuedouble);
        }
        if (const cJSON* conc = cJSON_GetObjectItemCaseSensitive(dl, "maxConcurrentDownloads");
            cJSON_IsNumber(conc)) {
            parsed.maxConcurrentDownloads = static_cast<std::uint8_t>(conc->valueint);
        }
        if (const cJSON* speed = cJSON_GetObjectItemCaseSensitive(dl, "maxDownloadSpeedKbps");
            cJSON_IsNumber(speed) && speed->valueint >= 0) {
            parsed.maxDownloadSpeedKbps = static_cast<std::uint32_t>(speed->valueint);
        }
        if (const cJSON* workers = cJSON_GetObjectItemCaseSensitive(dl, "workerThreads");
            cJSON_IsNumber(workers)) {
            parsed.workerThreads = static_cast<std::uint8_t>(workers->valueint);
        }
    }

    if (const cJSON* ui = cJSON_GetObjectItemCaseSensitive(root.get(), "ui");
        cJSON_IsObject(ui)) {
        if (const cJSON* muted = cJSON_GetObjectItemCaseSensitive(ui, "sfxMuted");
            cJSON_IsBool(muted)) {
            parsed.sfxMuted = cJSON_IsTrue(muted) != 0;
        }
        if (const cJSON* vol = cJSON_GetObjectItemCaseSensitive(ui, "sfxVolumePercent");
            cJSON_IsNumber(vol)) {
            parsed.sfxVolumePercent = static_cast<std::uint8_t>(std::clamp(vol->valueint, 0, 100));
        }
        if (const cJSON* dim = cJSON_GetObjectItemCaseSensitive(ui, "dimmerTimeoutSec");
            cJSON_IsNumber(dim) && dim->valueint >= 0) {
            parsed.dimmerTimeoutSec = static_cast<std::uint32_t>(dim->valueint);
        }
    }

    if (const cJSON* repos = cJSON_GetObjectItemCaseSensitive(root.get(), "repositories");
        cJSON_IsArray(repos)) {
        parsed.repositories.clear();
        const int count = cJSON_GetArraySize(repos);
        parsed.repositories.reserve(static_cast<std::size_t>(std::max(0, count)));
        for (int i = 0; i < count; ++i) {
            const cJSON* item = cJSON_GetArrayItem(repos, i);
            if (!cJSON_IsObject(item)) {
                continue;
            }
            RepoEndpoint repo;
            if (const cJSON* id = cJSON_GetObjectItemCaseSensitive(item, "id");
                cJSON_IsString(id) && id->valuestring != nullptr) {
                repo.id = id->valuestring;
            }
            if (const cJSON* name = cJSON_GetObjectItemCaseSensitive(item, "name");
                cJSON_IsString(name) && name->valuestring != nullptr) {
                repo.name = name->valuestring;
            }
            if (const cJSON* url = cJSON_GetObjectItemCaseSensitive(item, "url");
                cJSON_IsString(url) && url->valuestring != nullptr) {
                repo.url = url->valuestring;
            }
            if (const cJSON* enabled = cJSON_GetObjectItemCaseSensitive(item, "enabled");
                cJSON_IsBool(enabled)) {
                repo.enabled = cJSON_IsTrue(enabled) != 0;
            }
            if (!repo.url.empty()) {
                parsed.repositories.push_back(std::move(repo));
            }
        }
    }

    if (const cJSON* feeds = cJSON_GetObjectItemCaseSensitive(root.get(), "rssFeeds");
        cJSON_IsArray(feeds)) {
        parsed.rssFeeds.clear();
        const int count = cJSON_GetArraySize(feeds);
        parsed.rssFeeds.reserve(static_cast<std::size_t>(std::max(0, count)));
        for (int i = 0; i < count; ++i) {
            const cJSON* item = cJSON_GetArrayItem(feeds, i);
            if (cJSON_IsString(item) && item->valuestring != nullptr && item->valuestring[0] != '\0') {
                parsed.rssFeeds.emplace_back(item->valuestring);
            }
        }
    }

    clampAndValidateLocked(parsed);
    outCfg = std::move(parsed);
    return true;
}

bool ConfigManager::initialize(const std::string& configPath) {
    lockMutex();
    m_configPath = configPath.empty() ? std::string(kDefaultConfigPath) : configPath;
    unlockMutex();

    if (!load()) {
        OMNI_LOG_WARN("Config", "Creating default config at %s", m_configPath.c_str());
        resetToDefaults();
        return save();
    }
    return true;
}

bool ConfigManager::load() {
    lockMutex();
    const std::string path = m_configPath;
    unlockMutex();

    std::string rawJson;
    if (!readFileToString(path, rawJson)) {
        return false;
    }

    AppConfig parsed;
    if (!deserializeFromJson(rawJson, parsed)) {
        OMNI_LOG_ERROR("Config", "Malformed JSON in %s; keeping active config", path.c_str());
        return false;
    }

    lockMutex();
    m_config = std::move(parsed);
    m_loaded = true;
    unlockMutex();

    OMNI_LOG_INFO("Config", "Loaded configuration from %s", path.c_str());
    EventBus::instance().enqueue(
        EventType::ConfigReloaded,
        std::make_shared<StringEventPayload>(path)
    );
    return true;
}

bool ConfigManager::save() {
    AppConfig snapshot;
    std::string path;

    lockMutex();
    clampAndValidateLocked(m_config);
    snapshot = m_config;
    path = m_configPath;
    unlockMutex();

    const std::string json = serializeToJson(snapshot);
    if (!writeStringAtomically(path, json)) {
        OMNI_LOG_ERROR("Config", "Failed to save config atomically to %s", path.c_str());
        return false;
    }

    lockMutex();
    m_loaded = true;
    unlockMutex();

    OMNI_LOG_INFO("Config", "Saved configuration to %s", path.c_str());
    EventBus::instance().enqueue(
        EventType::ConfigSaved,
        std::make_shared<StringEventPayload>(path)
    );
    return true;
}

void ConfigManager::resetToDefaults() {
    lockMutex();
    m_config = makeDefaultConfig();
    clampAndValidateLocked(m_config);
    unlockMutex();
}

AppConfig ConfigManager::getSnapshot() const {
    lockMutex();
    AppConfig copy = m_config;
    unlockMutex();
    return copy;
}

void ConfigManager::updateConfig(const AppConfig& nextConfig, bool persistImmediately) {
    lockMutex();
    m_config = nextConfig;
    clampAndValidateLocked(m_config);
    unlockMutex();

    if (persistImmediately) {
        save();
    }
}

std::string ConfigManager::getLanguage() const {
    lockMutex();
    const std::string lang = m_config.language;
    unlockMutex();
    return lang;
}

void ConfigManager::setLanguage(const std::string& lang, bool persist) {
    lockMutex();
    m_config.language = lang;
    m_config.rtlEnabled = (lang == "ar");
    clampAndValidateLocked(m_config);
    const std::string resolved = m_config.language;
    unlockMutex();

    EventBus::instance().enqueue(
        EventType::LanguageChanged,
        std::make_shared<StringEventPayload>(resolved)
    );

    if (persist) {
        save();
    }
}

std::string ConfigManager::getTheme() const {
    lockMutex();
    const std::string theme = m_config.theme;
    unlockMutex();
    return theme;
}

void ConfigManager::setTheme(const std::string& themeName, bool persist) {
    lockMutex();
    m_config.theme = themeName;
    clampAndValidateLocked(m_config);
    const std::string resolved = m_config.theme;
    unlockMutex();

    EventBus::instance().enqueue(
        EventType::ThemeChanged,
        std::make_shared<StringEventPayload>(resolved)
    );

    if (persist) {
        save();
    }
}

std::uint8_t ConfigManager::getFanSpeedPercent() const {
    lockMutex();
    const std::uint8_t speed = m_config.manualFanSpeedPercent;
    unlockMutex();
    return speed;
}

void ConfigManager::setFanSettings(FanControlMode mode, std::uint8_t percent, std::uint8_t targetTempC, bool persist) {
    lockMutex();
    m_config.fanMode = mode;
    m_config.manualFanSpeedPercent = percent;
    m_config.targetMaxTempC = targetTempC;
    clampAndValidateLocked(m_config);
    unlockMutex();

    if (persist) {
        save();
    }
}

ProxyConfig ConfigManager::getProxyConfig() const {
    lockMutex();
    ProxyConfig copy = m_config.proxy;
    unlockMutex();
    return copy;
}

void ConfigManager::setProxyConfig(const ProxyConfig& proxy, bool persist) {
    lockMutex();
    m_config.proxy = proxy;
    clampAndValidateLocked(m_config);
    unlockMutex();

    if (persist) {
        save();
    }
}

std::vector<RepoEndpoint> ConfigManager::getRepositories() const {
    lockMutex();
    std::vector<RepoEndpoint> copy = m_config.repositories;
    unlockMutex();
    return copy;
}

void ConfigManager::setRepositories(const std::vector<RepoEndpoint>& repos, bool persist) {
    lockMutex();
    m_config.repositories = repos;
    clampAndValidateLocked(m_config);
    unlockMutex();

    if (persist) {
        save();
    }
}

bool ConfigManager::isSfxMuted() const {
    lockMutex();
    const bool muted = m_config.sfxMuted;
    unlockMutex();
    return muted;
}

void ConfigManager::setSfxMuted(bool muted, bool persist) {
    lockMutex();
    m_config.sfxMuted = muted;
    unlockMutex();
    if (persist) {
        save();
    }
}

std::uint8_t ConfigManager::getSfxVolumePercent() const {
    lockMutex();
    const std::uint8_t vol = m_config.sfxVolumePercent;
    unlockMutex();
    return vol;
}

void ConfigManager::setSfxVolumePercent(std::uint8_t volumePercent, bool persist) {
    lockMutex();
    m_config.sfxVolumePercent = std::clamp<std::uint8_t>(volumePercent, 0, 100);
    unlockMutex();
    if (persist) {
        save();
    }
}

std::uint32_t ConfigManager::getDimmerTimeoutSec() const {
    lockMutex();
    const std::uint32_t sec = m_config.dimmerTimeoutSec;
    unlockMutex();
    return sec;
}

void ConfigManager::setDimmerTimeoutSec(std::uint32_t seconds, bool persist) {
    lockMutex();
    m_config.dimmerTimeoutSec = std::min<std::uint32_t>(seconds, 3600U);
    unlockMutex();
    if (persist) {
        save();
    }
}

std::string ConfigManager::getConfigPath() const {
    lockMutex();
    const std::string path = m_configPath;
    unlockMutex();
    return path;
}

bool ConfigManager::isLoaded() const {
    lockMutex();
    const bool loaded = m_loaded;
    unlockMutex();
    return loaded;
}

} // namespace omnilib::core
