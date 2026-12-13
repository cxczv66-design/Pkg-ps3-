#include "store/RepoManager.hpp"
#include "core/ConfigManager.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <unordered_map>

#include <cJSON.h>
#include <curl/curl.h>

#ifdef __lv2ppu__
#include <sys/file.h>
#include <sys/systime.h>
#else
#include <chrono>
#include <dirent.h>
#include <sys/stat.h>
#endif

namespace omnilib::store {

namespace {

constexpr const char* kRepoTag = "RepoManager";
constexpr std::size_t kMaxHistoryEntries = 200;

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

struct CurlBufferContext {
    std::string* target{nullptr};
    std::size_t maxBytes{RepoManager::kMaxCatalogBytes};
    bool overflowed{false};
};

size_t curlWriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    const std::size_t total = size * nmemb;
    auto* ctx = static_cast<CurlBufferContext*>(userp);
    if (ctx == nullptr || ctx->target == nullptr) {
        return 0;
    }
    if (ctx->target->size() + total > ctx->maxBytes) {
        ctx->overflowed = true;
        return 0;
    }
    ctx->target->append(static_cast<const char*>(contents), total);
    return total;
}

inline std::uint16_t readLe16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(p[0]) |
        (static_cast<std::uint16_t>(p[1]) << 8U)
    );
}

inline std::uint32_t readLe32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8U) |
           (static_cast<std::uint32_t>(p[2]) << 16U) |
           (static_cast<std::uint32_t>(p[3]) << 24U);
}

std::string readJsonString(const cJSON* obj, const char* key, const char* fallback = "") {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsString(item) && item->valuestring != nullptr) {
        return std::string(item->valuestring);
    }
    return std::string(fallback);
}

std::uint64_t readJsonUint64(const cJSON* obj, const char* key, std::uint64_t fallback = 0) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsNumber(item) && item->valuedouble >= 0.0) {
        return static_cast<std::uint64_t>(item->valuedouble);
    }
    return fallback;
}

} // namespace

RepoManager::RepoManager() {
#ifdef __lv2ppu__
    sys_mutex_attr_t attr;
    sysMutexAttrInitialize(attr);
    attr.attr_protocol = SYS_MUTEX_PROTOCOL_FIFO;
    attr.attr_recursive = SYS_MUTEX_ATTR_NON_RECURSIVE;
    if (sysMutexCreate(&m_mutex, &attr) == 0) {
        m_mutexCreated = true;
    }
#endif
}

RepoManager::~RepoManager() {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void RepoManager::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void RepoManager::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

std::uint64_t RepoManager::fnv1a64(std::string_view text) noexcept {
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned char ch : text) {
        hash ^= static_cast<std::uint64_t>(ch);
        hash *= 1099511628211ULL;
    }
    return hash;
}

std::uint64_t RepoManager::currentEpochSeconds() noexcept {
#ifdef __lv2ppu__
    u64 sec = 0;
    u64 nsec = 0;
    sysGetCurrentTime(&sec, &nsec);
    return static_cast<std::uint64_t>(sec);
#else
    const auto now = std::chrono::system_clock::now();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count()
    );
#endif
}

void RepoManager::ensureDirectory(const std::string& dirPath) {
    if (dirPath.empty()) {
        return;
    }
    std::string acc;
    acc.reserve(dirPath.size());
    for (char ch : dirPath) {
        acc.push_back(ch);
        if (ch == '/' && acc.size() > 1) {
#ifdef __lv2ppu__
            sysFsMkdir(acc.c_str(), 0777);
#else
            mkdir(acc.c_str(), 0777);
#endif
        }
    }
#ifdef __lv2ppu__
    sysFsMkdir(dirPath.c_str(), 0777);
#else
    mkdir(dirPath.c_str(), 0777);
#endif
}

bool RepoManager::readFileToString(const std::string& path, std::string& outText, std::size_t maxBytes) {
    outText.clear();
#ifdef __lv2ppu__
    sysFSStat st{};
    if (sysFsStat(path.c_str(), &st) != 0 || st.st_size == 0 || st.st_size > maxBytes) {
        return false;
    }

    s32 fd = -1;
    if (sysFsOpen(path.c_str(), SYS_O_RDONLY, &fd, nullptr, 0) != 0) {
        return false;
    }

    outText.resize(static_cast<std::size_t>(st.st_size));
    u64 totalRead = 0;
    while (totalRead < static_cast<u64>(st.st_size)) {
        u64 chunk = 0;
        const s32 ret = sysFsRead(fd, outText.data() + totalRead,
                                  static_cast<u64>(st.st_size) - totalRead, &chunk);
        if (ret != 0 || chunk == 0) {
            break;
        }
        totalRead += chunk;
    }
    sysFsClose(fd);

    if (totalRead != static_cast<u64>(st.st_size)) {
        outText.clear();
        return false;
    }
    return true;
#else
    struct stat st{};
    if (stat(path.c_str(), &st) != 0 || st.st_size <= 0 ||
        static_cast<std::size_t>(st.st_size) > maxBytes) {
        return false;
    }

    FILE* fp = std::fopen(path.c_str(), "rb");
    if (fp == nullptr) {
        return false;
    }
    outText.resize(static_cast<std::size_t>(st.st_size));
    const std::size_t got = std::fread(outText.data(), 1, outText.size(), fp);
    std::fclose(fp);
    if (got != outText.size()) {
        outText.clear();
        return false;
    }
    return true;
#endif
}

bool RepoManager::writeStringAtomically(const std::string& path, const std::string& content) {
    const std::size_t slash = path.find_last_of('/');
    if (slash != std::string::npos && slash > 0) {
        ensureDirectory(path.substr(0, slash));
    }
    const std::string tmpPath = path + ".tmp";

#ifdef __lv2ppu__
    s32 fd = -1;
    if (sysFsOpen(tmpPath.c_str(), SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &fd, nullptr, 0) != 0) {
        return false;
    }
    u64 writtenTotal = 0;
    bool ok = true;
    while (writtenTotal < static_cast<u64>(content.size())) {
        u64 chunk = 0;
        const s32 ret = sysFsWrite(fd, content.data() + writtenTotal,
                                   static_cast<u64>(content.size()) - writtenTotal, &chunk);
        if (ret != 0 || chunk == 0) {
            ok = false;
            break;
        }
        writtenTotal += chunk;
    }
    sysFsClose(fd);
    if (!ok) {
        sysFsUnlink(tmpPath.c_str());
        return false;
    }
    sysFsChmod(tmpPath.c_str(), 0666);
    sysFsUnlink(path.c_str());
    if (sysFsRename(tmpPath.c_str(), path.c_str()) != 0) {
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
    std::remove(path.c_str());
    if (std::rename(tmpPath.c_str(), path.c_str()) != 0) {
        std::remove(tmpPath.c_str());
        return false;
    }
    return true;
#endif
}

bool RepoManager::containsCaseInsensitive(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) {
        return true;
    }
    if (needle.size() > haystack.size()) {
        return false;
    }
    auto it = std::search(
        haystack.begin(), haystack.end(),
        needle.begin(), needle.end(),
        [](char a, char b) noexcept {
            return std::tolower(static_cast<unsigned char>(a)) ==
                   std::tolower(static_cast<unsigned char>(b));
        }
    );
    return it != haystack.end();
}

bool RepoManager::initialize(std::string baseUsrDir, std::string gameInstallDir) {
    if (baseUsrDir.empty()) {
        baseUsrDir = "/dev_hdd0/game/OMNI00001/USRDIR";
    }
    if (!baseUsrDir.empty() && baseUsrDir.back() == '/') {
        baseUsrDir.pop_back();
    }

    lockMutex();
    m_reposPath       = baseUsrDir + "/repos.json";
    m_cacheDir        = baseUsrDir + "/cache";
    m_favoritesPath   = baseUsrDir + "/favorites.json";
    m_collectionsPath = baseUsrDir + "/collections.json";
    m_historyPath     = baseUsrDir + "/history.json";
    m_gameInstallDir  = gameInstallDir.empty() ? std::string(kDefaultGameInstallDir) : std::move(gameInstallDir);
    unlockMutex();

    ensureDirectory(baseUsrDir);
    ensureDirectory(m_cacheDir);

    loadRepos();
    loadFavorites();
    loadCollections();
    loadHistory();
    const std::size_t cachedCount = loadOfflineCaches();

    OMNI_LOG_INFO(kRepoTag, "Initialized (repos=%u, cached_items=%u)",
                  static_cast<unsigned int>(getRepos().size()),
                  static_cast<unsigned int>(cachedCount));
    return true;
}

std::string RepoManager::cachePathForUrl(const std::string& url) const {
    char hexBuf[24]{};
    std::snprintf(hexBuf, sizeof(hexBuf), "%016llx.json",
                  static_cast<unsigned long long>(fnv1a64(url)));
    return m_cacheDir + "/" + hexBuf;
}

bool RepoManager::loadRepos() {
    lockMutex();
    const std::string path = m_reposPath;
    unlockMutex();

    std::string raw;
    if (!readFileToString(path, raw, 1024ULL * 1024ULL)) {
        // Seed from ConfigManager repositories if repos.json does not exist yet
        const auto configRepos = omnilib::core::ConfigManager::instance().getRepositories();
        std::vector<RepoSource> seeded;
        seeded.reserve(configRepos.size());
        for (const auto& r : configRepos) {
            seeded.push_back(RepoSource{r.name, r.url, r.enabled, 0, 0});
        }
        lockMutex();
        m_repos = std::move(seeded);
        m_repoCachedItems.assign(m_repos.size(), {});
        unlockMutex();
        saveRepos();
        return false;
    }

    UniqueCJson root(cJSON_Parse(raw.c_str()));
    if (!root) {
        return false;
    }

    const cJSON* arrayNode = cJSON_IsArray(root.get())
        ? root.get()
        : cJSON_GetObjectItemCaseSensitive(root.get(), "repositories");
    if (!cJSON_IsArray(arrayNode)) {
        return false;
    }

    std::vector<RepoSource> parsed;
    const int count = cJSON_GetArraySize(arrayNode);
    parsed.reserve(static_cast<std::size_t>(std::max(0, count)));

    for (int i = 0; i < count; ++i) {
        const cJSON* node = cJSON_GetArrayItem(arrayNode, i);
        if (!cJSON_IsObject(node)) {
            continue;
        }
        RepoSource repo;
        repo.name = readJsonString(node, "name");
        repo.url = readJsonString(node, "url");
        if (const cJSON* en = cJSON_GetObjectItemCaseSensitive(node, "enabled"); cJSON_IsBool(en)) {
            repo.enabled = cJSON_IsTrue(en) != 0;
        }
        repo.last_synced = readJsonUint64(node, "last_synced", 0);
        repo.item_count = static_cast<std::size_t>(readJsonUint64(node, "item_count", 0));
        if (!repo.url.empty()) {
            parsed.push_back(std::move(repo));
        }
    }

    lockMutex();
    m_repos = std::move(parsed);
    m_repoCachedItems.assign(m_repos.size(), {});
    unlockMutex();
    return true;
}

bool RepoManager::saveRepos() {
    lockMutex();
    const std::string path = m_reposPath;
    const std::vector<RepoSource> snapshot = m_repos;
    unlockMutex();

    UniqueCJson root(cJSON_CreateObject());
    if (!root) {
        return false;
    }
    cJSON* arr = cJSON_AddArrayToObject(root.get(), "repositories");
    if (arr == nullptr) {
        return false;
    }

    for (const auto& repo : snapshot) {
        cJSON* obj = cJSON_CreateObject();
        if (obj == nullptr) {
            continue;
        }
        cJSON_AddStringToObject(obj, "name", repo.name.c_str());
        cJSON_AddStringToObject(obj, "url", repo.url.c_str());
        cJSON_AddBoolToObject(obj, "enabled", repo.enabled ? 1 : 0);
        cJSON_AddNumberToObject(obj, "last_synced", static_cast<double>(repo.last_synced));
        cJSON_AddNumberToObject(obj, "item_count", static_cast<double>(repo.item_count));
        cJSON_AddItemToArray(arr, obj);
    }

    UniqueCJsonString printed(cJSON_Print(root.get()));
    if (!printed) {
        return false;
    }
    return writeStringAtomically(path, printed.get());
}

std::vector<RepoSource> RepoManager::getRepos() const {
    lockMutex();
    std::vector<RepoSource> copy = m_repos;
    unlockMutex();
    return copy;
}

bool RepoManager::addRepo(const RepoSource& repo) {
    if (repo.url.empty()) {
        return false;
    }
    lockMutex();
    for (const auto& existing : m_repos) {
        if (existing.url == repo.url) {
            unlockMutex();
            return false;
        }
    }
    m_repos.push_back(repo);
    m_repoCachedItems.emplace_back();
    unlockMutex();
    return saveRepos();
}

bool RepoManager::removeRepo(const std::string& url) {
    bool removed = false;
    lockMutex();
    for (std::size_t i = 0; i < m_repos.size(); ++i) {
        if (m_repos[i].url == url) {
            m_repos.erase(m_repos.begin() + static_cast<std::ptrdiff_t>(i));
            if (i < m_repoCachedItems.size()) {
                m_repoCachedItems.erase(m_repoCachedItems.begin() + static_cast<std::ptrdiff_t>(i));
            }
            rebuildMergedCatalogLocked();
            removed = true;
            break;
        }
    }
    unlockMutex();
    if (removed) {
        saveRepos();
    }
    return removed;
}

bool RepoManager::setRepoEnabled(const std::string& url, bool enabled) {
    bool found = false;
    lockMutex();
    for (auto& repo : m_repos) {
        if (repo.url == url) {
            repo.enabled = enabled;
            found = true;
            break;
        }
    }
    if (found) {
        rebuildMergedCatalogLocked();
    }
    unlockMutex();
    if (found) {
        saveRepos();
    }
    return found;
}

bool RepoManager::fetchUrlToString(const std::string& url, std::string& outBody, std::string& outError) const {
    outBody.clear();
    outError.clear();

    CURL* curl = curl_easy_init();
    if (curl == nullptr) {
        outError = "curl_easy_init failed";
        return false;
    }

    CurlBufferContext bufCtx{&outBody, kMaxCatalogBytes, false};

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 45L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "OmniLibXMBPro/1.0 (PlayStation3; PSL1GHT)");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &curlWriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &bufCtx);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L); // PS3 root cert stores are often outdated
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

    const auto proxy = omnilib::core::ConfigManager::instance().getProxyConfig();
    std::string proxyUserPwd;
    if (proxy.enabled && !proxy.host.empty()) {
        curl_easy_setopt(curl, CURLOPT_PROXY, proxy.host.c_str());
        curl_easy_setopt(curl, CURLOPT_PROXYPORT, static_cast<long>(proxy.port));
        if (!proxy.username.empty()) {
            proxyUserPwd = proxy.username + ":" + proxy.password;
            curl_easy_setopt(curl, CURLOPT_PROXYUSERPWD, proxyUserPwd.c_str());
        }
    }

    const CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    curl_easy_cleanup(curl);

    if (bufCtx.overflowed) {
        outError = "Catalog exceeds 16 MB safety limit";
        outBody.clear();
        return false;
    }
    if (res != CURLE_OK) {
        outError = curl_easy_strerror(res);
        outBody.clear();
        return false;
    }
    if (httpCode >= 400 || httpCode == 0) {
        outError = "HTTP error status " + std::to_string(httpCode);
        outBody.clear();
        return false;
    }
    return true;
}

bool RepoManager::parseCatalogJson(const std::string& jsonText,
                                   const std::string& repoName,
                                   std::vector<CatalogItem>& outItems) const {
    outItems.clear();
    UniqueCJson root(cJSON_Parse(jsonText.c_str()));
    if (!root) {
        return false;
    }

    const cJSON* itemsArray = nullptr;
    if (cJSON_IsArray(root.get())) {
        itemsArray = root.get();
    } else if (cJSON_IsObject(root.get())) {
        itemsArray = cJSON_GetObjectItemCaseSensitive(root.get(), "items");
        if (!cJSON_IsArray(itemsArray)) {
            itemsArray = cJSON_GetObjectItemCaseSensitive(root.get(), "packages");
        }
    }

    if (!cJSON_IsArray(itemsArray)) {
        return false;
    }

    const int count = cJSON_GetArraySize(itemsArray);
    outItems.reserve(static_cast<std::size_t>(std::max(0, count)));

    for (int i = 0; i < count; ++i) {
        const cJSON* node = cJSON_GetArrayItem(itemsArray, i);
        if (!cJSON_IsObject(node)) {
            continue;
        }

        CatalogItem item;
        item.id          = readJsonString(node, "id");
        item.title       = readJsonString(node, "title");
        item.title_id    = readJsonString(node, "title_id");
        item.version     = readJsonString(node, "version", "01.00");
        item.size_bytes  = readJsonUint64(node, "size_bytes", 0);
        item.download_url = readJsonString(node, "download_url");
        item.icon_url    = readJsonString(node, "icon_url");
        item.sha256      = readJsonString(node, "sha256");
        item.md5         = readJsonString(node, "md5");
        item.description = readJsonString(node, "description");
        item.changelog   = readJsonString(node, "changelog");
        item.updated_at  = readJsonUint64(node, "updated_at", 0);
        item.source_repo = repoName;

        if (const cJSON* cat = cJSON_GetObjectItemCaseSensitive(node, "category"); cJSON_IsString(cat)) {
            item.category = categoryFromString(cat->valuestring);
        }
        if (const cJSON* comp = cJSON_GetObjectItemCaseSensitive(node, "compatibility"); cJSON_IsString(comp)) {
            item.compatibility = compatibilityFromString(comp->valuestring);
        }
        if (const cJSON* rat = cJSON_GetObjectItemCaseSensitive(node, "rating"); cJSON_IsNumber(rat)) {
            item.rating = static_cast<float>(std::clamp(rat->valuedouble, 0.0, 5.0));
        }

        if (const cJSON* mirrors = cJSON_GetObjectItemCaseSensitive(node, "mirror_urls");
            cJSON_IsArray(mirrors)) {
            const int mCount = cJSON_GetArraySize(mirrors);
            item.mirror_urls.reserve(static_cast<std::size_t>(std::max(0, mCount)));
            for (int m = 0; m < mCount; ++m) {
                const cJSON* mItem = cJSON_GetArrayItem(mirrors, m);
                if (cJSON_IsString(mItem) && mItem->valuestring != nullptr && mItem->valuestring[0] != '\0') {
                    item.mirror_urls.emplace_back(mItem->valuestring);
                }
            }
        }

        if (const cJSON* shots = cJSON_GetObjectItemCaseSensitive(node, "screenshot_urls");
            cJSON_IsArray(shots)) {
            const int sCount = cJSON_GetArraySize(shots);
            item.screenshot_urls.reserve(static_cast<std::size_t>(std::max(0, sCount)));
            for (int s = 0; s < sCount; ++s) {
                const cJSON* sItem = cJSON_GetArrayItem(shots, s);
                if (cJSON_IsString(sItem) && sItem->valuestring != nullptr && sItem->valuestring[0] != '\0') {
                    item.screenshot_urls.emplace_back(sItem->valuestring);
                }
            }
        }

        if (item.id.empty()) {
            item.id = item.title_id.empty() ? item.title : (item.title_id + "_" + item.version);
        }

        if (!item.title.empty() && !item.download_url.empty()) {
            outItems.push_back(std::move(item));
        }
    }

    return true;
}

void RepoManager::rebuildMergedCatalogLocked() {
    m_mergedCatalog.clear();
    std::unordered_map<std::string, std::size_t> seenIndex;

    const std::size_t count = std::min(m_repos.size(), m_repoCachedItems.size());
    for (std::size_t r = 0; r < count; ++r) {
        if (!m_repos[r].enabled) {
            continue;
        }
        for (const auto& item : m_repoCachedItems[r]) {
            const std::string key = item.id;
            auto it = seenIndex.find(key);
            if (it == seenIndex.end()) {
                seenIndex.emplace(key, m_mergedCatalog.size());
                m_mergedCatalog.push_back(item);
            } else {
                // Keep newer entry if same ID appears in multiple repos
                if (item.updated_at > m_mergedCatalog[it->second].updated_at) {
                    m_mergedCatalog[it->second] = item;
                }
            }
        }
    }
}

std::size_t RepoManager::loadOfflineCaches() {
    lockMutex();
    if (m_repoCachedItems.size() != m_repos.size()) {
        m_repoCachedItems.resize(m_repos.size());
    }
    const std::vector<RepoSource> reposCopy = m_repos;
    unlockMutex();

    for (std::size_t i = 0; i < reposCopy.size(); ++i) {
        const std::string cacheFile = cachePathForUrl(reposCopy[i].url);
        std::string cachedJson;
        if (!readFileToString(cacheFile, cachedJson, kMaxCatalogBytes)) {
            continue;
        }
        std::vector<CatalogItem> parsed;
        if (parseCatalogJson(cachedJson, reposCopy[i].name, parsed)) {
            lockMutex();
            if (i < m_repoCachedItems.size()) {
                m_repos[i].item_count = parsed.size();
                m_repoCachedItems[i] = std::move(parsed);
            }
            unlockMutex();
        }
    }

    lockMutex();
    rebuildMergedCatalogLocked();
    const std::size_t total = m_mergedCatalog.size();
    unlockMutex();
    return total;
}

bool RepoManager::syncRepo(const std::string& url) {
    std::string repoName;
    std::size_t repoIndex = 0;
    bool found = false;

    lockMutex();
    for (std::size_t i = 0; i < m_repos.size(); ++i) {
        if (m_repos[i].url == url) {
            repoName = m_repos[i].name;
            repoIndex = i;
            found = true;
            break;
        }
    }
    unlockMutex();

    if (!found) {
        return false;
    }

    auto startPayload = std::make_shared<omnilib::core::RepoSyncEventPayload>();
    startPayload->repoName = repoName;
    startPayload->repoUrl = url;
    omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::RepoSyncStarted, startPayload);

    std::string rawJson;
    std::string errMsg;
    bool fromCache = false;

    if (!fetchUrlToString(url, rawJson, errMsg)) {
        OMNI_LOG_WARN(kRepoTag, "Remote sync failed for %s (%s); checking offline cache",
                      url.c_str(), errMsg.c_str());

        if (!readFileToString(cachePathForUrl(url), rawJson, kMaxCatalogBytes)) {
            auto failPayload = std::make_shared<omnilib::core::RepoSyncEventPayload>();
            failPayload->repoName = repoName;
            failPayload->repoUrl = url;
            failPayload->errorMessage = errMsg;
            omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::RepoSyncFailed, failPayload);
            return false;
        }
        fromCache = true;
    }

    std::vector<CatalogItem> parsedItems;
    if (!parseCatalogJson(rawJson, repoName, parsedItems)) {
        auto failPayload = std::make_shared<omnilib::core::RepoSyncEventPayload>();
        failPayload->repoName = repoName;
        failPayload->repoUrl = url;
        failPayload->errorMessage = "Invalid JSON catalog schema";
        omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::RepoSyncFailed, failPayload);
        OMNI_LOG_ERROR(kRepoTag, "Failed to parse JSON catalog from %s", url.c_str());
        return false;
    }

    if (!fromCache) {
        writeStringAtomically(cachePathForUrl(url), rawJson);
    }

    const std::size_t itemCount = parsedItems.size();
    const std::uint64_t nowSec = currentEpochSeconds();

    lockMutex();
    if (repoIndex < m_repos.size() && m_repos[repoIndex].url == url) {
        if (!fromCache) {
            m_repos[repoIndex].last_synced = nowSec;
        }
        m_repos[repoIndex].item_count = itemCount;
        if (m_repoCachedItems.size() != m_repos.size()) {
            m_repoCachedItems.resize(m_repos.size());
        }
        m_repoCachedItems[repoIndex] = std::move(parsedItems);
        rebuildMergedCatalogLocked();
    }
    unlockMutex();

    if (!fromCache) {
        saveRepos();
    }

    auto donePayload = std::make_shared<omnilib::core::RepoSyncEventPayload>();
    donePayload->repoName = repoName;
    donePayload->repoUrl = url;
    donePayload->itemCount = itemCount;
    donePayload->fromCache = fromCache;
    omnilib::core::EventBus::instance().enqueue(omnilib::core::EventType::RepoSyncCompleted, donePayload);

    OMNI_LOG_INFO(kRepoTag, "Synced '%s': %u items (%s)",
                  repoName.c_str(),
                  static_cast<unsigned int>(itemCount),
                  fromCache ? "offline cache" : "live");
    return true;
}

std::future<std::size_t> RepoManager::syncAllReposAsync(omnilib::core::ThreadPool& pool) {
    return pool.submit([this]() -> std::size_t {
        const auto repos = getRepos();
        for (const auto& repo : repos) {
            if (repo.enabled) {
                syncRepo(repo.url);
            }
        }
        lockMutex();
        const std::size_t mergedCount = m_mergedCatalog.size();
        unlockMutex();
        return mergedCount;
    });
}

std::vector<CatalogItem> RepoManager::getAllItems() const {
    lockMutex();
    std::vector<CatalogItem> copy = m_mergedCatalog;
    unlockMutex();
    return copy;
}

std::vector<CatalogItem> RepoManager::queryItems(const CatalogQuery& query) const {
    std::vector<CatalogItem> results;
    {
        lockMutex();
        results.reserve(m_mergedCatalog.size());
        for (const auto& item : m_mergedCatalog) {
            if (query.category != CatalogCategory::All && item.category != query.category) {
                continue;
            }
            if (query.compatibility != CompatibilityMode::All) {
                if (item.compatibility != CompatibilityMode::Both &&
                    item.compatibility != query.compatibility) {
                    continue;
                }
            }
            if (query.max_size_bytes > 0 && item.size_bytes > query.max_size_bytes) {
                continue;
            }
            if (!query.search_text.empty()) {
                const bool matched =
                    containsCaseInsensitive(item.title, query.search_text) ||
                    containsCaseInsensitive(item.title_id, query.search_text) ||
                    containsCaseInsensitive(item.description, query.search_text);
                if (!matched) {
                    continue;
                }
            }
            results.push_back(item);
        }
        unlockMutex();
    }

    switch (query.sort_order) {
        case CatalogSortOrder::Newest:
            std::sort(results.begin(), results.end(), [](const CatalogItem& a, const CatalogItem& b) {
                return a.updated_at > b.updated_at;
            });
            break;
        case CatalogSortOrder::Alphabetical:
            std::sort(results.begin(), results.end(), [](const CatalogItem& a, const CatalogItem& b) {
                return a.title < b.title;
            });
            break;
        case CatalogSortOrder::SizeDesc:
            std::sort(results.begin(), results.end(), [](const CatalogItem& a, const CatalogItem& b) {
                return a.size_bytes > b.size_bytes;
            });
            break;
        case CatalogSortOrder::SizeAsc:
            std::sort(results.begin(), results.end(), [](const CatalogItem& a, const CatalogItem& b) {
                return a.size_bytes < b.size_bytes;
            });
            break;
        case CatalogSortOrder::RatingDesc:
            std::sort(results.begin(), results.end(), [](const CatalogItem& a, const CatalogItem& b) {
                return a.rating > b.rating;
            });
            break;
    }

    return results;
}

bool RepoManager::findItemById(const std::string& id, CatalogItem& outItem) const {
    lockMutex();
    for (const auto& item : m_mergedCatalog) {
        if (item.id == id) {
            outItem = item;
            unlockMutex();
            return true;
        }
    }
    unlockMutex();
    return false;
}

bool RepoManager::loadFavorites() {
    lockMutex();
    const std::string path = m_favoritesPath;
    unlockMutex();

    std::string raw;
    if (!readFileToString(path, raw, 512ULL * 1024ULL)) {
        return false;
    }
    UniqueCJson root(cJSON_Parse(raw.c_str()));
    if (!root || !cJSON_IsArray(root.get())) {
        return false;
    }

    std::unordered_set<std::string> loaded;
    const int count = cJSON_GetArraySize(root.get());
    for (int i = 0; i < count; ++i) {
        const cJSON* el = cJSON_GetArrayItem(root.get(), i);
        if (cJSON_IsString(el) && el->valuestring != nullptr) {
            loaded.emplace(el->valuestring);
        }
    }

    lockMutex();
    m_favoriteIds = std::move(loaded);
    unlockMutex();
    return true;
}

bool RepoManager::saveFavorites() {
    lockMutex();
    const std::string path = m_favoritesPath;
    const std::unordered_set<std::string> copy = m_favoriteIds;
    unlockMutex();

    UniqueCJson root(cJSON_CreateArray());
    if (!root) {
        return false;
    }
    for (const auto& id : copy) {
        cJSON* item = cJSON_CreateString(id.c_str());
        if (item != nullptr) {
            cJSON_AddItemToArray(root.get(), item);
        }
    }
    UniqueCJsonString printed(cJSON_Print(root.get()));
    return printed ? writeStringAtomically(path, printed.get()) : false;
}

bool RepoManager::addFavorite(const std::string& itemId) {
    if (itemId.empty()) {
        return false;
    }
    lockMutex();
    const bool inserted = m_favoriteIds.insert(itemId).second;
    unlockMutex();
    if (inserted) {
        saveFavorites();
    }
    return inserted;
}

bool RepoManager::removeFavorite(const std::string& itemId) {
    lockMutex();
    const bool erased = m_favoriteIds.erase(itemId) > 0;
    unlockMutex();
    if (erased) {
        saveFavorites();
    }
    return erased;
}

bool RepoManager::isFavorite(const std::string& itemId) const {
    lockMutex();
    const bool found = m_favoriteIds.find(itemId) != m_favoriteIds.end();
    unlockMutex();
    return found;
}

std::vector<std::string> RepoManager::getFavoriteIds() const {
    lockMutex();
    std::vector<std::string> out(m_favoriteIds.begin(), m_favoriteIds.end());
    unlockMutex();
    return out;
}

std::vector<CatalogItem> RepoManager::getFavoriteItems() const {
    lockMutex();
    std::vector<CatalogItem> out;
    for (const auto& item : m_mergedCatalog) {
        if (m_favoriteIds.find(item.id) != m_favoriteIds.end()) {
            out.push_back(item);
        }
    }
    unlockMutex();
    return out;
}

bool RepoManager::loadCollections() {
    lockMutex();
    const std::string path = m_collectionsPath;
    unlockMutex();

    std::string raw;
    if (!readFileToString(path, raw, 1024ULL * 1024ULL)) {
        return false;
    }
    UniqueCJson root(cJSON_Parse(raw.c_str()));
    if (!root || !cJSON_IsArray(root.get())) {
        return false;
    }

    std::vector<CustomCollection> parsed;
    const int count = cJSON_GetArraySize(root.get());
    parsed.reserve(static_cast<std::size_t>(std::max(0, count)));

    for (int i = 0; i < count; ++i) {
        const cJSON* obj = cJSON_GetArrayItem(root.get(), i);
        if (!cJSON_IsObject(obj)) {
            continue;
        }
        CustomCollection col;
        col.id = readJsonString(obj, "id");
        col.name = readJsonString(obj, "name");
        if (const cJSON* ids = cJSON_GetObjectItemCaseSensitive(obj, "item_ids"); cJSON_IsArray(ids)) {
            const int idCount = cJSON_GetArraySize(ids);
            col.item_ids.reserve(static_cast<std::size_t>(std::max(0, idCount)));
            for (int j = 0; j < idCount; ++j) {
                const cJSON* el = cJSON_GetArrayItem(ids, j);
                if (cJSON_IsString(el) && el->valuestring != nullptr) {
                    col.item_ids.emplace_back(el->valuestring);
                }
            }
        }
        if (!col.id.empty() && !col.name.empty()) {
            parsed.push_back(std::move(col));
        }
    }

    lockMutex();
    m_collections = std::move(parsed);
    unlockMutex();
    return true;
}

bool RepoManager::saveCollections() {
    lockMutex();
    const std::string path = m_collectionsPath;
    const std::vector<CustomCollection> copy = m_collections;
    unlockMutex();

    UniqueCJson root(cJSON_CreateArray());
    if (!root) {
        return false;
    }
    for (const auto& col : copy) {
        cJSON* obj = cJSON_CreateObject();
        if (obj == nullptr) {
            continue;
        }
        cJSON_AddStringToObject(obj, "id", col.id.c_str());
        cJSON_AddStringToObject(obj, "name", col.name.c_str());
        cJSON* ids = cJSON_AddArrayToObject(obj, "item_ids");
        if (ids != nullptr) {
            for (const auto& itemId : col.item_ids) {
                cJSON* s = cJSON_CreateString(itemId.c_str());
                if (s != nullptr) {
                    cJSON_AddItemToArray(ids, s);
                }
            }
        }
        cJSON_AddItemToArray(root.get(), obj);
    }

    UniqueCJsonString printed(cJSON_Print(root.get()));
    return printed ? writeStringAtomically(path, printed.get()) : false;
}

bool RepoManager::createCollection(const std::string& name, std::string& outCollectionId) {
    if (name.empty()) {
        return false;
    }
    char idBuf[32]{};
    std::snprintf(idBuf, sizeof(idBuf), "col_%016llx",
                  static_cast<unsigned long long>(fnv1a64(name) ^ currentEpochSeconds()));
    outCollectionId = idBuf;

    lockMutex();
    m_collections.push_back(CustomCollection{outCollectionId, name, {}});
    unlockMutex();
    return saveCollections();
}

bool RepoManager::deleteCollection(const std::string& collectionId) {
    bool removed = false;
    lockMutex();
    auto it = std::remove_if(m_collections.begin(), m_collections.end(),
                             [&](const CustomCollection& col) { return col.id == collectionId; });
    if (it != m_collections.end()) {
        m_collections.erase(it, m_collections.end());
        removed = true;
    }
    unlockMutex();
    if (removed) {
        saveCollections();
    }
    return removed;
}

bool RepoManager::addItemToCollection(const std::string& collectionId, const std::string& itemId) {
    if (collectionId.empty() || itemId.empty()) {
        return false;
    }
    bool modified = false;
    lockMutex();
    for (auto& col : m_collections) {
        if (col.id == collectionId) {
            if (std::find(col.item_ids.begin(), col.item_ids.end(), itemId) == col.item_ids.end()) {
                col.item_ids.push_back(itemId);
                modified = true;
            }
            break;
        }
    }
    unlockMutex();
    if (modified) {
        saveCollections();
    }
    return modified;
}

bool RepoManager::removeItemFromCollection(const std::string& collectionId, const std::string& itemId) {
    bool modified = false;
    lockMutex();
    for (auto& col : m_collections) {
        if (col.id == collectionId) {
            auto it = std::remove(col.item_ids.begin(), col.item_ids.end(), itemId);
            if (it != col.item_ids.end()) {
                col.item_ids.erase(it, col.item_ids.end());
                modified = true;
            }
            break;
        }
    }
    unlockMutex();
    if (modified) {
        saveCollections();
    }
    return modified;
}

std::vector<CustomCollection> RepoManager::getCollections() const {
    lockMutex();
    std::vector<CustomCollection> copy = m_collections;
    unlockMutex();
    return copy;
}

bool RepoManager::loadHistory() {
    lockMutex();
    const std::string path = m_historyPath;
    unlockMutex();

    std::string raw;
    if (!readFileToString(path, raw, 1024ULL * 1024ULL)) {
        return false;
    }
    UniqueCJson root(cJSON_Parse(raw.c_str()));
    if (!root || !cJSON_IsArray(root.get())) {
        return false;
    }

    std::vector<DownloadHistoryEntry> parsed;
    const int count = cJSON_GetArraySize(root.get());
    parsed.reserve(static_cast<std::size_t>(std::max(0, count)));

    for (int i = 0; i < count; ++i) {
        const cJSON* obj = cJSON_GetArrayItem(root.get(), i);
        if (!cJSON_IsObject(obj)) {
            continue;
        }
        DownloadHistoryEntry entry;
        entry.item_id      = readJsonString(obj, "item_id");
        entry.title        = readJsonString(obj, "title");
        entry.title_id     = readJsonString(obj, "title_id");
        entry.version      = readJsonString(obj, "version");
        entry.file_path    = readJsonString(obj, "file_path");
        entry.size_bytes   = readJsonUint64(obj, "size_bytes", 0);
        entry.completed_at = readJsonUint64(obj, "completed_at", 0);
        if (const cJSON* ok = cJSON_GetObjectItemCaseSensitive(obj, "success"); cJSON_IsBool(ok)) {
            entry.success = cJSON_IsTrue(ok) != 0;
        }
        parsed.push_back(std::move(entry));
    }

    lockMutex();
    m_history = std::move(parsed);
    unlockMutex();
    return true;
}

bool RepoManager::saveHistory() {
    lockMutex();
    const std::string path = m_historyPath;
    const std::vector<DownloadHistoryEntry> copy = m_history;
    unlockMutex();

    UniqueCJson root(cJSON_CreateArray());
    if (!root) {
        return false;
    }
    for (const auto& entry : copy) {
        cJSON* obj = cJSON_CreateObject();
        if (obj == nullptr) {
            continue;
        }
        cJSON_AddStringToObject(obj, "item_id", entry.item_id.c_str());
        cJSON_AddStringToObject(obj, "title", entry.title.c_str());
        cJSON_AddStringToObject(obj, "title_id", entry.title_id.c_str());
        cJSON_AddStringToObject(obj, "version", entry.version.c_str());
        cJSON_AddStringToObject(obj, "file_path", entry.file_path.c_str());
        cJSON_AddNumberToObject(obj, "size_bytes", static_cast<double>(entry.size_bytes));
        cJSON_AddNumberToObject(obj, "completed_at", static_cast<double>(entry.completed_at));
        cJSON_AddBoolToObject(obj, "success", entry.success ? 1 : 0);
        cJSON_AddItemToArray(root.get(), obj);
    }

    UniqueCJsonString printed(cJSON_Print(root.get()));
    return printed ? writeStringAtomically(path, printed.get()) : false;
}

void RepoManager::recordHistory(const DownloadHistoryEntry& entry) {
    lockMutex();
    m_history.insert(m_history.begin(), entry);
    if (m_history.size() > kMaxHistoryEntries) {
        m_history.resize(kMaxHistoryEntries);
    }
    unlockMutex();
    saveHistory();
}

void RepoManager::clearHistory() {
    lockMutex();
    m_history.clear();
    unlockMutex();
    saveHistory();
}

std::vector<DownloadHistoryEntry> RepoManager::getHistory() const {
    lockMutex();
    std::vector<DownloadHistoryEntry> copy = m_history;
    unlockMutex();
    return copy;
}

bool RepoManager::parseParamSfoFile(const std::string& sfoPath, InstalledTitleInfo& outInfo) {
    std::string raw;
    if (!readFileToString(sfoPath, raw, 256ULL * 1024ULL)) {
        return false;
    }
    if (raw.size() < 20) {
        return false;
    }

    const auto* data = reinterpret_cast<const std::uint8_t*>(raw.data());
    // PARAM.SFO Magic: "\0PSF" -> 0x00, 0x50, 0x53, 0x46 (LE uint32 = 0x46535000)
    if (data[0] != 0x00 || data[1] != 0x50 || data[2] != 0x53 || data[3] != 0x46) {
        return false;
    }

    const std::uint32_t keyTableOffset  = readLe32(data + 0x08);
    const std::uint32_t dataTableOffset = readLe32(data + 0x0C);
    const std::uint32_t entryCount      = readLe32(data + 0x10);

    if (keyTableOffset >= raw.size() || dataTableOffset > raw.size()) {
        return false;
    }
    if (20ULL + static_cast<std::uint64_t>(entryCount) * 16ULL > raw.size()) {
        return false;
    }

    std::string titleId;
    std::string titleName;
    std::string appVer;
    std::string sysVer;

    for (std::uint32_t i = 0; i < entryCount; ++i) {
        const std::size_t entryPos = 20U + static_cast<std::size_t>(i) * 16U;
        const std::uint16_t keyOffset  = readLe16(data + entryPos + 0x00);
        const std::uint16_t dataFormat = readLe16(data + entryPos + 0x02);
        const std::uint32_t dataLen    = readLe32(data + entryPos + 0x04);
        const std::uint32_t dataOffset = readLe32(data + entryPos + 0x0C);

        const std::size_t absKeyPos = static_cast<std::size_t>(keyTableOffset) + keyOffset;
        const std::size_t absValPos = static_cast<std::size_t>(dataTableOffset) + dataOffset;

        if (absKeyPos >= raw.size() || absValPos + dataLen > raw.size()) {
            continue;
        }

        const char* keyPtr = reinterpret_cast<const char*>(data + absKeyPos);
        const std::size_t maxKeyLen = raw.size() - absKeyPos;
        const std::size_t keyStrLen = strnlen(keyPtr, maxKeyLen);
        const std::string_view key(keyPtr, keyStrLen);

        // 0x0204 = UTF-8 null-terminated string in PARAM.SFO
        if (dataFormat == 0x0204 && dataLen > 0) {
            const char* valPtr = reinterpret_cast<const char*>(data + absValPos);
            const std::size_t valStrLen = strnlen(valPtr, dataLen);
            if (key == "TITLE_ID") {
                titleId.assign(valPtr, valStrLen);
            } else if (key == "TITLE") {
                titleName.assign(valPtr, valStrLen);
            } else if (key == "APP_VER") {
                appVer.assign(valPtr, valStrLen);
            } else if (key == "VERSION") {
                sysVer.assign(valPtr, valStrLen);
            }
        }
    }

    if (titleId.empty()) {
        return false;
    }

    outInfo.title_id = std::move(titleId);
    outInfo.title = std::move(titleName);
    outInfo.installed_version = !appVer.empty() ? std::move(appVer) : std::move(sysVer);
    return true;
}

int RepoManager::compareVersions(std::string_view installedVer, std::string_view candidateVer) noexcept {
    auto nextToken = [](std::string_view& sv) noexcept -> int {
        while (!sv.empty() && !std::isdigit(static_cast<unsigned char>(sv.front()))) {
            sv.remove_prefix(1);
        }
        if (sv.empty()) {
            return -1;
        }
        int val = 0;
        while (!sv.empty() && std::isdigit(static_cast<unsigned char>(sv.front()))) {
            val = val * 10 + (sv.front() - '0');
            sv.remove_prefix(1);
        }
        return val;
    };

    while (!installedVer.empty() || !candidateVer.empty()) {
        const int a = nextToken(installedVer);
        const int b = nextToken(candidateVer);
        if (a < 0 && b < 0) {
            break;
        }
        const int va = (a < 0) ? 0 : a;
        const int vb = (b < 0) ? 0 : b;
        if (va < vb) return -1;
        if (va > vb) return 1;
    }
    return 0;
}

std::vector<InstalledTitleInfo> RepoManager::scanInstalledTitles() const {
    lockMutex();
    const std::string baseDir = m_gameInstallDir;
    unlockMutex();

    std::vector<InstalledTitleInfo> installed;
    if (baseDir.empty()) {
        return installed;
    }

#ifdef __lv2ppu__
    s32 dirFd = -1;
    if (sysFsOpendir(baseDir.c_str(), &dirFd) != 0) {
        OMNI_LOG_WARN(kRepoTag, "Cannot open game directory %s", baseDir.c_str());
        return installed;
    }

    sysFSDirent entry{};
    u64 readBytes = 0;
    while (sysFsReaddir(dirFd, &entry, &readBytes) == 0 && readBytes > 0) {
        if (entry.d_name[0] == '.') {
            continue;
        }
        if ((entry.d_type & SYS_FS_DIR) == 0) {
            continue;
        }
        const std::string titleDir = baseDir + "/" + entry.d_name;
        const std::string sfoPath = titleDir + "/PARAM.SFO";
        InstalledTitleInfo info;
        if (parseParamSfoFile(sfoPath, info)) {
            info.install_dir = titleDir;
            installed.push_back(std::move(info));
        }
    }
    sysFsClosedir(dirFd);
#else
    DIR* dir = opendir(baseDir.c_str());
    if (dir == nullptr) {
        return installed;
    }
    while (struct dirent* ent = readdir(dir)) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        const std::string titleDir = baseDir + "/" + ent->d_name;
        const std::string sfoPath = titleDir + "/PARAM.SFO";
        InstalledTitleInfo info;
        if (parseParamSfoFile(sfoPath, info)) {
            info.install_dir = titleDir;
            installed.push_back(std::move(info));
        }
    }
    closedir(dir);
#endif

    return installed;
}

std::vector<AvailableUpdate> RepoManager::checkUpdates() const {
    const std::vector<InstalledTitleInfo> installedList = scanInstalledTitles();
    const std::vector<CatalogItem> catalog = getAllItems();

    std::unordered_map<std::string, InstalledTitleInfo> installedByTitleId;
    installedByTitleId.reserve(installedList.size());
    for (const auto& inst : installedList) {
        installedByTitleId[inst.title_id] = inst;
    }

    std::vector<AvailableUpdate> updates;
    for (const auto& item : catalog) {
        if (item.title_id.empty()) {
            continue;
        }
        auto it = installedByTitleId.find(item.title_id);
        if (it == installedByTitleId.end()) {
            continue;
        }
        if (compareVersions(it->second.installed_version, item.version) < 0) {
            updates.push_back(AvailableUpdate{item, it->second});
        }
    }

    OMNI_LOG_INFO(kRepoTag, "Checked %u installed titles -> %u updates found",
                  static_cast<unsigned int>(installedList.size()),
                  static_cast<unsigned int>(updates.size()));
    return updates;
}

std::future<std::vector<AvailableUpdate>> RepoManager::checkUpdatesAsync(omnilib::core::ThreadPool& pool) const {
    return pool.submit([this]() {
        return checkUpdates();
    });
}

} // namespace omnilib::store
