#pragma once

#include "core/ThreadPool.hpp"

#include <cstdint>
#include <future>
#include <string>
#include <vector>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::network {

struct FeedArticle {
    std::string id;
    std::string title;
    std::string link;
    std::string summary;
    std::string published_at;
    std::string source_feed;
};

struct ProfileBundleResult {
    bool success{false};
    std::string bundle_path;
    std::size_t files_included{0};
    std::string error_message;
};

class FeedManager final {
public:
    static constexpr const char* kDefaultUsrDir    = "/dev_hdd0/game/OMNI00001/USRDIR";
    static constexpr const char* kDefaultCacheFile = "/dev_hdd0/game/OMNI00001/USRDIR/cache/feeds.json";
    static constexpr std::size_t kMaxFeedBytes     = 2ULL * 1024ULL * 1024ULL;

    FeedManager();
    ~FeedManager();

    FeedManager(const FeedManager&) = delete;
    FeedManager& operator=(const FeedManager&) = delete;

    bool initialize(std::string usrDir = kDefaultUsrDir,
                    std::string cachePath = kDefaultCacheFile);

    std::size_t fetchFeed(const std::string& url);
    std::size_t fetchAllConfiguredFeeds();
    std::future<std::size_t> fetchAllAsync(omnilib::core::ThreadPool& pool);

    std::vector<FeedArticle> getArticles() const;
    bool loadCachedFeeds();
    bool saveCachedFeeds() const;

    // Profile bundle export / import (config.json, favorites.json, repos.json)
    ProfileBundleResult exportProfileBundle(const std::string& destPath) const;
    ProfileBundleResult importProfileBundle(const std::string& bundlePath) const;
    ProfileBundleResult importProfileFromUrl(const std::string& url) const;

    // Pure testable parsers
    static std::vector<FeedArticle> parseRssOrAtomXml(const std::string& xmlText,
                                                      const std::string& sourceUrl);
    static std::vector<FeedArticle> parseJsonFeed(const std::string& jsonText,
                                                  const std::string& sourceUrl);
    static std::string stripCdataAndTags(const std::string& raw);

private:
    void lockMutex() const;
    void unlockMutex() const;

    bool httpGetToString(const std::string& url, std::string& outBody, std::string& outError) const;
    static bool readTextFile(const std::string& path, std::string& outText, std::size_t maxBytes);
    static bool writeTextFileAtomic(const std::string& path, const std::string& content);
    static void ensureDirectory(const std::string& dirPath);

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    std::string m_usrDir{kDefaultUsrDir};
    std::string m_cachePath{kDefaultCacheFile};
    std::vector<FeedArticle> m_articles;
};

} // namespace omnilib::network
