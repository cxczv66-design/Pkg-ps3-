#pragma once

#include "core/ThreadPool.hpp"

#include <SDL2/SDL.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <list>
#include <string>
#include <unordered_map>
#include <unordered_set>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::ui {

struct TextureCacheStats {
    std::size_t ram_entries{0};
    std::size_t max_entries{45};
    std::uint64_t ram_bytes{0};
    std::uint64_t max_ram_bytes{40ULL * 1024ULL * 1024ULL};
    std::size_t pending_downloads{0};
    std::size_t pending_uploads{0};
};

class TextureCache final {
public:
    static constexpr const char* kDefaultCacheDir     = "/dev_hdd0/game/OMNI00001/USRDIR/cache";
    static constexpr std::size_t kDefaultMaxEntries    = 45;
    static constexpr std::uint64_t kDefaultMaxRamBytes = 40ULL * 1024ULL * 1024ULL; // 40 MB RSX VRAM cap
    static constexpr std::size_t kMaxDownloadBytes     = 4ULL * 1024ULL * 1024ULL;  // 4 MB cover cap

    TextureCache();
    ~TextureCache();

    TextureCache(const TextureCache&) = delete;
    TextureCache& operator=(const TextureCache&) = delete;
    TextureCache(TextureCache&&) = delete;
    TextureCache& operator=(TextureCache&&) = delete;

    bool initialize(std::string cacheDir = kDefaultCacheDir,
                    std::size_t maxEntries = kDefaultMaxEntries,
                    std::uint64_t maxRamBytes = kDefaultMaxRamBytes);

    // Must be called strictly on the Main Render Thread before SDL_DestroyRenderer!
    void shutdown();
    void clear();

    // Non-blocking lookup (Main Thread): returns SDL_Texture* if cached in RAM LRU;
    // otherwise schedules disk load or background libcurl download via ThreadPool.
    SDL_Texture* requestTexture(const std::string& urlOrPath, omnilib::core::ThreadPool& pool);

    // Must be called ONLY on Main Render Thread: converts downloaded/disk images to SDL_Texture*.
    std::size_t processPendingUploads(SDL_Renderer* renderer, std::size_t maxPerFrame = 2);

    // Insert pre-built texture on Main Thread (useful for testing LRU eviction bounds cleanly)
    void insertMainThreadTextureForTest(const std::string& key,
                                      SDL_Texture* texture,
                                      std::uint64_t estimatedBytes);

    TextureCacheStats getStats() const;
    std::string diskCachePathForUrl(const std::string& url) const;
    static std::uint64_t fnv1a64(const std::string& text) noexcept;

private:
    struct LruEntry {
        std::string key;
        SDL_Texture* texture{nullptr};
        int width{0};
        int height{0};
        std::uint64_t bytes{0};
    };

    struct ReadyImageFile {
        std::string key;
        std::string filePath;
    };

    void lockMutex() const;
    void unlockMutex() const;
    void evictIfNeededMainThread();
    bool downloadToDisk(const std::string& url, const std::string& destPath) const;
    static bool fileExists(const std::string& path) noexcept;

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    std::string m_cacheDir{kDefaultCacheDir};
    std::size_t m_maxEntries{kDefaultMaxEntries};
    std::uint64_t m_maxRamBytes{kDefaultMaxRamBytes};
    std::uint64_t m_currentRamBytes{0};

    // Main-thread owned LRU structures
    std::list<LruEntry> m_lruList;
    std::unordered_map<std::string, std::list<LruEntry>::iterator> m_lruMap;

    // Cross-thread download/upload queues guarded by m_mutex
    std::unordered_set<std::string> m_inFlightKeys;
    std::unordered_set<std::string> m_failedKeys;
    std::deque<ReadyImageFile> m_readyForUpload;
    bool m_shuttingDown{false};
};

} // namespace omnilib::ui
