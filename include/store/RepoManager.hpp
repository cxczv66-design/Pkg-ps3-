#pragma once

#include "core/ThreadPool.hpp"
#include "store/CatalogTypes.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::store {

class RepoManager final {
public:
    static constexpr const char* kDefaultReposPath       = "/dev_hdd0/game/OMNI00001/USRDIR/repos.json";
    static constexpr const char* kDefaultCacheDir        = "/dev_hdd0/game/OMNI00001/USRDIR/cache";
    static constexpr const char* kDefaultFavoritesPath   = "/dev_hdd0/game/OMNI00001/USRDIR/favorites.json";
    static constexpr const char* kDefaultCollectionsPath = "/dev_hdd0/game/OMNI00001/USRDIR/collections.json";
    static constexpr const char* kDefaultHistoryPath     = "/dev_hdd0/game/OMNI00001/USRDIR/history.json";
    static constexpr const char* kDefaultGameInstallDir  = "/dev_hdd0/game";
    static constexpr std::size_t kMaxCatalogBytes        = 16ULL * 1024ULL * 1024ULL; // 16 MB RAM safety cap

    RepoManager();
    ~RepoManager();

    RepoManager(const RepoManager&) = delete;
    RepoManager& operator=(const RepoManager&) = delete;
    RepoManager(RepoManager&&) = delete;
    RepoManager& operator=(RepoManager&&) = delete;

    bool initialize(std::string baseUsrDir = "/dev_hdd0/game/OMNI00001/USRDIR",
                    std::string gameInstallDir = kDefaultGameInstallDir);

    // Repository management
    bool loadRepos();
    bool saveRepos();
    std::vector<RepoSource> getRepos() const;
    bool addRepo(const RepoSource& repo);
    bool removeRepo(const std::string& url);
    bool setRepoEnabled(const std::string& url, bool enabled);

    // Remote sync + Offline cache
    omnilib::core::TaskFuture<std::size_t> syncAllReposAsync(omnilib::core::ThreadPool& pool);
    bool syncRepo(const std::string& url);
    std::size_t loadOfflineCaches();

    // Catalog search, filter, sort
    std::vector<CatalogItem> getAllItems() const;
    std::vector<CatalogItem> queryItems(const CatalogQuery& query) const;
    bool findItemById(const std::string& id, CatalogItem& outItem) const;

    // Favorites
    bool loadFavorites();
    bool saveFavorites();
    bool addFavorite(const std::string& itemId);
    bool removeFavorite(const std::string& itemId);
    bool isFavorite(const std::string& itemId) const;
    std::vector<std::string> getFavoriteIds() const;
    std::vector<CatalogItem> getFavoriteItems() const;

    // Custom Collections
    bool loadCollections();
    bool saveCollections();
    bool createCollection(const std::string& name, std::string& outCollectionId);
    bool deleteCollection(const std::string& collectionId);
    bool addItemToCollection(const std::string& collectionId, const std::string& itemId);
    bool removeItemFromCollection(const std::string& collectionId, const std::string& itemId);
    std::vector<CustomCollection> getCollections() const;

    // Download History
    bool loadHistory();
    bool saveHistory();
    void recordHistory(const DownloadHistoryEntry& entry);
    void clearHistory();
    std::vector<DownloadHistoryEntry> getHistory() const;

    // Installed Title Update Checker (/dev_hdd0/game/*/PARAM.SFO)
    std::vector<InstalledTitleInfo> scanInstalledTitles() const;
    std::vector<AvailableUpdate> checkUpdates() const;
    omnilib::core::TaskFuture<std::vector<AvailableUpdate>> checkUpdatesAsync(omnilib::core::ThreadPool& pool) const;

    static bool parseParamSfoFile(const std::string& sfoPath, InstalledTitleInfo& outInfo);
    static int compareVersions(std::string_view installedVer, std::string_view candidateVer) noexcept;

private:
    void lockMutex() const;
    void unlockMutex() const;

    std::string cachePathForUrl(const std::string& url) const;
    bool fetchUrlToString(const std::string& url, std::string& outBody, std::string& outError) const;
    bool parseCatalogJson(const std::string& jsonText,
                          const std::string& repoName,
                          std::vector<CatalogItem>& outItems) const;
    void rebuildMergedCatalogLocked();

    static bool readFileToString(const std::string& path, std::string& outText, std::size_t maxBytes);
    static bool writeStringAtomically(const std::string& path, const std::string& content);
    static void ensureDirectory(const std::string& dirPath);
    static bool containsCaseInsensitive(std::string_view haystack, std::string_view needle) noexcept;
    static std::uint64_t fnv1a64(std::string_view text) noexcept;
    static std::uint64_t currentEpochSeconds() noexcept;

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    std::string m_reposPath{kDefaultReposPath};
    std::string m_cacheDir{kDefaultCacheDir};
    std::string m_favoritesPath{kDefaultFavoritesPath};
    std::string m_collectionsPath{kDefaultCollectionsPath};
    std::string m_historyPath{kDefaultHistoryPath};
    std::string m_gameInstallDir{kDefaultGameInstallDir};

    std::vector<RepoSource> m_repos;
    std::vector<std::vector<CatalogItem>> m_repoCachedItems;
    std::vector<CatalogItem> m_mergedCatalog;

    std::unordered_set<std::string> m_favoriteIds;
    std::vector<CustomCollection> m_collections;
    std::vector<DownloadHistoryEntry> m_history;
};

} // namespace omnilib::store
