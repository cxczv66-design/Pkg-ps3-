#include "ui/TextureCache.hpp"
#include "core/ConfigManager.hpp"
#include "core/Logger.hpp"

#include <SDL2/SDL_image.h>
#include <curl/curl.h>

#include <algorithm>
#include <cstdio>

#ifdef __lv2ppu__
#include <sys/file.h>
#else
#include <sys/stat.h>
#endif

namespace omnilib::ui {

namespace {

constexpr const char* kCacheTag = "TextureCache";

struct DiskWriteCtx {
#ifdef __lv2ppu__
    s32 fd{-1};
#else
    FILE* fp{nullptr};
#endif
    std::size_t written{0};
    bool overflowed{false};
};

size_t writeCacheChunkCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    const size_t total = size * nmemb;
    auto* ctx = static_cast<DiskWriteCtx*>(userp);
    if (ctx == nullptr || contents == nullptr) {
        return 0;
    }
    if (ctx->written + total > TextureCache::kMaxDownloadBytes) {
        ctx->overflowed = true;
        return 0;
    }
#ifdef __lv2ppu__
    if (ctx->fd < 0) return 0;
    u64 done = 0;
    if (sysFsWrite(ctx->fd, contents, static_cast<u64>(total), &done) != 0 || done != total) {
        return 0;
    }
#else
    if (ctx->fp == nullptr) return 0;
    if (std::fwrite(contents, 1, total, ctx->fp) != total) {
        return 0;
    }
#endif
    ctx->written += total;
    return total;
}

void ensureDirExists(const std::string& dir) {
    if (dir.empty()) {
        return;
    }
    std::string cur;
    for (std::size_t i = 0; i < dir.size(); ++i) {
        cur.push_back(dir[i]);
        if ((dir[i] == '/' && cur.size() > 1) || i + 1 == dir.size()) {
            std::string clean = cur;
            if (clean.size() > 1 && clean.back() == '/') {
                clean.pop_back();
            }
#ifdef __lv2ppu__
            sysFsMkdir(clean.c_str(), 0777);
#else
            mkdir(clean.c_str(), 0777);
#endif
        }
    }
}

} // namespace

TextureCache::TextureCache() {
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

TextureCache::~TextureCache() {
    shutdown();
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void TextureCache::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void TextureCache::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

std::uint64_t TextureCache::fnv1a64(const std::string& text) noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char ch : text) {
        h ^= static_cast<std::uint64_t>(ch);
        h *= 1099511628211ULL;
    }
    return h;
}

bool TextureCache::fileExists(const std::string& path) noexcept {
#ifdef __lv2ppu__
    sysFSStat st{};
    return sysFsStat(path.c_str(), &st) == 0 && st.st_size > 0;
#else
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && st.st_size > 0;
#endif
}

std::string TextureCache::diskCachePathForUrl(const std::string& url) const {
    char nameBuf[48]{};
    std::snprintf(nameBuf, sizeof(nameBuf), "cov_%016llX.img",
                  static_cast<unsigned long long>(fnv1a64(url)));
    if (m_cacheDir.empty() || m_cacheDir.back() == '/') {
        return m_cacheDir + nameBuf;
    }
    return m_cacheDir + "/" + nameBuf;
}

bool TextureCache::initialize(std::string cacheDir,
                              std::size_t maxEntries,
                              std::uint64_t maxRamBytes) {
    m_cacheDir    = cacheDir.empty() ? std::string(kDefaultCacheDir) : std::move(cacheDir);
    m_maxEntries  = std::clamp<std::size_t>(maxEntries, 8, 128);
    m_maxRamBytes = std::max<std::uint64_t>(maxRamBytes, 4ULL * 1024ULL * 1024ULL);
    m_shuttingDown = false;
    ensureDirExists(m_cacheDir);
    OMNI_LOG_INFO(kCacheTag, "TextureCache initialized (maxEntries=%zu, maxRam=%llu MB)",
                  m_maxEntries,
                  static_cast<unsigned long long>(m_maxRamBytes / (1024ULL * 1024ULL)));
    return true;
}

void TextureCache::clear() {
    for (auto& entry : m_lruList) {
        if (entry.texture != nullptr) {
            SDL_DestroyTexture(entry.texture);
            entry.texture = nullptr;
        }
    }
    m_lruList.clear();
    m_lruMap.clear();
    m_currentRamBytes = 0;

    lockMutex();
    m_readyForUpload.clear();
    m_failedKeys.clear();
    unlockMutex();
}

void TextureCache::shutdown() {
    lockMutex();
    m_shuttingDown = true;
    m_inFlightKeys.clear();
    m_readyForUpload.clear();
    unlockMutex();
    clear();
}

void TextureCache::evictIfNeededMainThread() {
    while (!m_lruList.empty() &&
           (m_lruList.size() > m_maxEntries || m_currentRamBytes > m_maxRamBytes)) {
        LruEntry& oldest = m_lruList.back();
        if (oldest.texture != nullptr) {
            SDL_DestroyTexture(oldest.texture);
        }
        if (m_currentRamBytes >= oldest.bytes) {
            m_currentRamBytes -= oldest.bytes;
        } else {
            m_currentRamBytes = 0;
        }
        m_lruMap.erase(oldest.key);
        m_lruList.pop_back();
    }
}

bool TextureCache::downloadToDisk(const std::string& url, const std::string& destPath) const {
    CURL* curl = curl_easy_init();
    if (curl == nullptr) {
        return false;
    }

    const std::string tmpPath = destPath + ".tmp";
    DiskWriteCtx ctx;
#ifdef __lv2ppu__
    if (sysFsOpen(tmpPath.c_str(), SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC, &ctx.fd, nullptr, 0) != 0) {
        curl_easy_cleanup(curl);
        return false;
    }
#else
    ctx.fp = std::fopen(tmpPath.c_str(), "wb");
    if (ctx.fp == nullptr) {
        curl_easy_cleanup(curl);
        return false;
    }
#endif

    const auto proxy = omnilib::core::ConfigManager::instance().getProxyConfig();
    if (proxy.enabled && !proxy.host.empty()) {
        const std::string proxyAddr = proxy.host + ":" + std::to_string(proxy.port);
        curl_easy_setopt(curl, CURLOPT_PROXY, proxyAddr.c_str());
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCacheChunkCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 4000L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 10000L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    const CURLcode rc = curl_easy_perform(curl);
    long statusCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &statusCode);
    curl_easy_cleanup(curl);

#ifdef __lv2ppu__
    sysFsClose(ctx.fd);
    const bool ok = (rc == CURLE_OK && statusCode >= 200 && statusCode < 400 && ctx.written > 0 && !ctx.overflowed);
    if (ok) {
        sysFsChmod(tmpPath.c_str(), 0666);
        sysFsUnlink(destPath.c_str());
        return sysFsRename(tmpPath.c_str(), destPath.c_str()) == 0;
    }
    sysFsUnlink(tmpPath.c_str());
    return false;
#else
    std::fclose(ctx.fp);
    const bool ok = (rc == CURLE_OK && statusCode >= 200 && statusCode < 400 && ctx.written > 0 && !ctx.overflowed);
    if (ok) {
        std::remove(destPath.c_str());
        return std::rename(tmpPath.c_str(), destPath.c_str()) == 0;
    }
    std::remove(tmpPath.c_str());
    return false;
#endif
}

SDL_Texture* TextureCache::requestTexture(const std::string& urlOrPath,
                                          omnilib::core::ThreadPool& pool) {
    if (urlOrPath.empty()) {
        return nullptr;
    }

    // 1. RAM LRU hit (Main Thread)
    auto it = m_lruMap.find(urlOrPath);
    if (it != m_lruMap.end()) {
        m_lruList.splice(m_lruList.begin(), m_lruList, it->second);
        return it->second->texture;
    }

    // 2. Check if already in-flight or known failed
    {
        lockMutex();
        if (m_shuttingDown ||
            m_inFlightKeys.count(urlOrPath) > 0 ||
            m_failedKeys.count(urlOrPath) > 0) {
            unlockMutex();
            return nullptr;
        }
        m_inFlightKeys.insert(urlOrPath);
        unlockMutex();
    }

    // 3. Check local file path or disk cache first
    const bool isHttp = (urlOrPath.rfind("http://", 0) == 0 || urlOrPath.rfind("https://", 0) == 0);
    const std::string diskPath = isHttp ? diskCachePathForUrl(urlOrPath) : urlOrPath;

    if (fileExists(diskPath)) {
        lockMutex();
        m_readyForUpload.push_back(ReadyImageFile{urlOrPath, diskPath});
        unlockMutex();
        return nullptr;
    }

    if (!isHttp) {
        lockMutex();
        m_inFlightKeys.erase(urlOrPath);
        m_failedKeys.insert(urlOrPath);
        unlockMutex();
        return nullptr;
    }

    // 4. Download on ThreadPool worker -> queue for Main Thread SDL_CreateTextureFromSurface
    pool.enqueueDetached([this, urlOrPath, diskPath]() {
        const bool ok = downloadToDisk(urlOrPath, diskPath);
        lockMutex();
        if (!m_shuttingDown) {
            if (ok) {
                m_readyForUpload.push_back(ReadyImageFile{urlOrPath, diskPath});
            } else {
                m_inFlightKeys.erase(urlOrPath);
                m_failedKeys.insert(urlOrPath);
            }
        }
        unlockMutex();
    });

    return nullptr;
}

std::size_t TextureCache::processPendingUploads(SDL_Renderer* renderer, std::size_t maxPerFrame) {
    if (renderer == nullptr || maxPerFrame == 0) {
        return 0;
    }

    std::size_t uploaded = 0;
    while (uploaded < maxPerFrame) {
        ReadyImageFile item;
        {
            lockMutex();
            if (m_readyForUpload.empty()) {
                unlockMutex();
                break;
            }
            item = std::move(m_readyForUpload.front());
            m_readyForUpload.pop_front();
            unlockMutex();
        }

        SDL_Surface* surf = IMG_Load(item.filePath.c_str());
        if (surf != nullptr) {
            SDL_Texture* tex = SDL_CreateTextureFromSurface(renderer, surf);
            const int w = surf->w;
            const int h = surf->h;
            SDL_FreeSurface(surf);

            if (tex != nullptr) {
                SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
                const std::uint64_t estBytes = static_cast<std::uint64_t>(std::max(1, w)) *
                                               static_cast<std::uint64_t>(std::max(1, h)) * 4ULL;

                auto existing = m_lruMap.find(item.key);
                if (existing != m_lruMap.end()) {
                    if (existing->second->texture != nullptr) {
                        SDL_DestroyTexture(existing->second->texture);
                    }
                    m_currentRamBytes -= existing->second->bytes;
                    m_lruList.erase(existing->second);
                    m_lruMap.erase(existing);
                }

                m_lruList.push_front(LruEntry{item.key, tex, w, h, estBytes});
                m_lruMap[item.key] = m_lruList.begin();
                m_currentRamBytes += estBytes;
                evictIfNeededMainThread();
                ++uploaded;
            } else {
                lockMutex();
                m_failedKeys.insert(item.key);
                unlockMutex();
            }
        } else {
            lockMutex();
            m_failedKeys.insert(item.key);
            unlockMutex();
        }

        lockMutex();
        m_inFlightKeys.erase(item.key);
        unlockMutex();
    }

    return uploaded;
}

void TextureCache::insertMainThreadTextureForTest(const std::string& key,
                                                SDL_Texture* texture,
                                                std::uint64_t estimatedBytes) {
    auto existing = m_lruMap.find(key);
    if (existing != m_lruMap.end()) {
        if (existing->second->texture != nullptr) {
            SDL_DestroyTexture(existing->second->texture);
        }
        m_currentRamBytes -= existing->second->bytes;
        m_lruList.erase(existing->second);
        m_lruMap.erase(existing);
    }

    m_lruList.push_front(LruEntry{key, texture, 256, 256, estimatedBytes});
    m_lruMap[key] = m_lruList.begin();
    m_currentRamBytes += estimatedBytes;
    evictIfNeededMainThread();
}

TextureCacheStats TextureCache::getStats() const {
    TextureCacheStats st;
    st.ram_entries   = m_lruList.size();
    st.max_entries   = m_maxEntries;
    st.ram_bytes     = m_currentRamBytes;
    st.max_ram_bytes = m_maxRamBytes;

    lockMutex();
    st.pending_downloads = m_inFlightKeys.size();
    st.pending_uploads   = m_readyForUpload.size();
    unlockMutex();

    return st;
}

} // namespace omnilib::ui
