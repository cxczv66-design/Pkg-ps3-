#include "network/FeedManager.hpp"
#include "core/ConfigManager.hpp"
#include "core/Logger.hpp"

#include <cJSON.h>
#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sys/stat.h>

#ifdef __lv2ppu__
#include <sys/file.h>
#endif

namespace omnilib::network {
namespace {

constexpr const char* kFeedTag = "FeedManager";

struct ScopedJson {
    cJSON* ptr{nullptr};
    explicit ScopedJson(cJSON* p = nullptr) noexcept : ptr(p) {}
    ~ScopedJson() {
        if (ptr != nullptr) {
            cJSON_Delete(ptr);
        }
    }
    ScopedJson(const ScopedJson&) = delete;
    ScopedJson& operator=(const ScopedJson&) = delete;
};

std::size_t curlFeedWriteCb(void* contents, std::size_t size, std::size_t nmemb, void* userp) {
    const std::size_t chunk = size * nmemb;
    auto* dst = static_cast<std::string*>(userp);
    if (dst == nullptr || dst->size() + chunk > FeedManager::kMaxFeedBytes) {
        return 0;
    }
    dst->append(static_cast<const char*>(contents), chunk);
    return chunk;
}

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string trimWhitespace(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) {
        ++a;
    }
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) {
        --b;
    }
    return s.substr(a, b - a);
}

std::string extractXmlTagValue(const std::string& block, const std::string& tagName) {
    const std::string lowerBlock = toLowerAscii(block);
    const std::string openPrefix = "<" + toLowerAscii(tagName);
    std::size_t pos = lowerBlock.find(openPrefix);
    while (pos != std::string::npos) {
        const std::size_t after = pos + openPrefix.size();
        if (after < lowerBlock.size() &&
            (lowerBlock[after] == '>' || std::isspace(static_cast<unsigned char>(lowerBlock[after])) ||
             lowerBlock[after] == '/')) {
            const std::size_t gt = block.find('>', after);
            if (gt == std::string::npos) {
                return {};
            }
            // Handle Atom <link href="..."/>
            if (gt > pos && block[gt - 1] == '/') {
                const std::string attrs = block.substr(pos, gt - pos);
                const std::size_t hrefPos = toLowerAscii(attrs).find("href=\"");
                if (hrefPos != std::string::npos) {
                    const std::size_t q1 = hrefPos + 6;
                    const std::size_t q2 = attrs.find('"', q1);
                    if (q2 != std::string::npos) {
                        return attrs.substr(q1, q2 - q1);
                    }
                }
                return {};
            }
            const std::string closeTag = "</" + toLowerAscii(tagName) + ">";
            const std::size_t closePos = lowerBlock.find(closeTag, gt + 1);
            if (closePos == std::string::npos) {
                return {};
            }
            return FeedManager::stripCdataAndTags(block.substr(gt + 1, closePos - (gt + 1)));
        }
        pos = lowerBlock.find(openPrefix, after);
    }
    return {};
}

void replaceAllInPlace(std::string& str, const std::string& from, const std::string& to) {
    std::size_t pos = 0;
    while ((pos = str.find(from, pos)) != std::string::npos) {
        str.replace(pos, from.size(), to);
        pos += to.size();
    }
}

} // namespace

FeedManager::FeedManager() {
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

FeedManager::~FeedManager() {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void FeedManager::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void FeedManager::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

void FeedManager::ensureDirectory(const std::string& dirPath) {
    if (dirPath.empty()) {
        return;
    }
    std::string cur;
    for (std::size_t i = 0; i < dirPath.size(); ++i) {
        cur.push_back(dirPath[i]);
        if (dirPath[i] == '/' && cur.size() > 1) {
#ifdef __lv2ppu__
            sysFsMkdir(cur.c_str(), 0777);
#else
            ::mkdir(cur.c_str(), 0755);
#endif
        }
    }
#ifdef __lv2ppu__
    sysFsMkdir(dirPath.c_str(), 0777);
#else
    ::mkdir(dirPath.c_str(), 0755);
#endif
}

bool FeedManager::readTextFile(const std::string& path, std::string& outText, std::size_t maxBytes) {
    outText.clear();
    std::FILE* fp = std::fopen(path.c_str(), "rb");
    if (fp == nullptr) {
        return false;
    }
    char buf[8192];
    while (outText.size() < maxBytes) {
        const std::size_t n = std::fread(buf, 1, sizeof(buf), fp);
        if (n == 0) {
            break;
        }
        outText.append(buf, n);
    }
    std::fclose(fp);
    return true;
}

bool FeedManager::writeTextFileAtomic(const std::string& path, const std::string& content) {
    const std::size_t slash = path.find_last_of('/');
    if (slash != std::string::npos) {
        ensureDirectory(path.substr(0, slash));
    }
    const std::string tmpPath = path + ".tmp";
    std::FILE* fp = std::fopen(tmpPath.c_str(), "wb");
    if (fp == nullptr) {
        return false;
    }
    const std::size_t written = content.empty() ? 0 : std::fwrite(content.data(), 1, content.size(), fp);
    std::fflush(fp);
    std::fclose(fp);
    if (written != content.size()) {
        std::remove(tmpPath.c_str());
        return false;
    }
#ifdef __lv2ppu__
    sysFsUnlink(path.c_str());
    return sysFsRename(tmpPath.c_str(), path.c_str()) == 0;
#else
    return std::rename(tmpPath.c_str(), path.c_str()) == 0;
#endif
}

bool FeedManager::initialize(std::string usrDir, std::string cachePath) {
    lockMutex();
    m_usrDir = usrDir.empty() ? std::string(kDefaultUsrDir) : std::move(usrDir);
    m_cachePath = cachePath.empty() ? (m_usrDir + "/cache/feeds.json") : std::move(cachePath);
    unlockMutex();

    ensureDirectory(m_usrDir);
    loadCachedFeeds();
    return true;
}

std::string FeedManager::stripCdataAndTags(const std::string& raw) {
    std::string text = raw;
    const std::size_t cdataStart = text.find("<![CDATA[");
    if (cdataStart != std::string::npos) {
        const std::size_t cdataEnd = text.rfind("]]>");
        if (cdataEnd != std::string::npos && cdataEnd > cdataStart + 9) {
            text = text.substr(cdataStart + 9, cdataEnd - (cdataStart + 9));
        }
    }

    replaceAllInPlace(text, "&lt;", "<");
    replaceAllInPlace(text, "&gt;", ">");
    replaceAllInPlace(text, "&quot;", "\"");
    replaceAllInPlace(text, "&apos;", "'");
    replaceAllInPlace(text, "&nbsp;", " ");
    replaceAllInPlace(text, "&amp;", "&");

    std::string cleaned;
    cleaned.reserve(text.size());
    bool inTag = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (!inTag && ch == '<' && i + 1 < text.size()) {
            const unsigned char next = static_cast<unsigned char>(text[i + 1]);
            if (std::isalpha(next) || next == '/' || next == '!' || next == '?') {
                inTag = true;
                continue;
            }
        }
        if (inTag) {
            if (ch == '>') {
                inTag = false;
            }
            continue;
        }
        cleaned.push_back(ch);
    }

    return trimWhitespace(cleaned);
}

std::vector<FeedArticle> FeedManager::parseRssOrAtomXml(const std::string& xmlText,
                                                        const std::string& sourceUrl) {
    std::vector<FeedArticle> results;
    const std::string lower = toLowerAscii(xmlText);

    const bool isAtom = (lower.find("<entry") != std::string::npos && lower.find("<item") == std::string::npos);
    const std::string openToken = isAtom ? "<entry" : "<item";
    const std::string closeToken = isAtom ? "</entry>" : "</item>";

    std::size_t pos = 0;
    std::size_t index = 0;
    while ((pos = lower.find(openToken, pos)) != std::string::npos) {
        const std::size_t closePos = lower.find(closeToken, pos);
        if (closePos == std::string::npos) {
            break;
        }
        const std::string block = xmlText.substr(pos, closePos - pos + closeToken.size());
        FeedArticle art;
        art.title = extractXmlTagValue(block, "title");
        art.link = extractXmlTagValue(block, "link");
        art.summary = extractXmlTagValue(block, isAtom ? "summary" : "description");
        art.published_at = extractXmlTagValue(block, isAtom ? "updated" : "pubDate");
        art.source_feed = sourceUrl;
        art.id = sourceUrl + "#" + std::to_string(index++);

        if (!art.title.empty()) {
            results.push_back(std::move(art));
        }
        pos = closePos + closeToken.size();
    }
    return results;
}

std::vector<FeedArticle> FeedManager::parseJsonFeed(const std::string& jsonText,
                                                    const std::string& sourceUrl) {
    std::vector<FeedArticle> results;
    ScopedJson root(cJSON_Parse(jsonText.c_str()));
    if (!root.ptr) {
        return results;
    }

    const cJSON* items = cJSON_IsArray(root.ptr)
        ? root.ptr
        : cJSON_GetObjectItemCaseSensitive(root.ptr, "items");
    if (!cJSON_IsArray(items)) {
        return results;
    }

    std::size_t index = 0;
    cJSON* el = nullptr;
    cJSON_ArrayForEach(el, items) {
        if (!cJSON_IsObject(el)) {
            continue;
        }
        FeedArticle art;
        if (const cJSON* t = cJSON_GetObjectItemCaseSensitive(el, "title"); cJSON_IsString(t) && t->valuestring) {
            art.title = t->valuestring;
        }
        if (const cJSON* u = cJSON_GetObjectItemCaseSensitive(el, "url"); cJSON_IsString(u) && u->valuestring) {
            art.link = u->valuestring;
        } else if (const cJSON* l = cJSON_GetObjectItemCaseSensitive(el, "link"); cJSON_IsString(l) && l->valuestring) {
            art.link = l->valuestring;
        }
        if (const cJSON* s = cJSON_GetObjectItemCaseSensitive(el, "summary"); cJSON_IsString(s) && s->valuestring) {
            art.summary = s->valuestring;
        } else if (const cJSON* d = cJSON_GetObjectItemCaseSensitive(el, "description"); cJSON_IsString(d) && d->valuestring) {
            art.summary = d->valuestring;
        }
        if (const cJSON* p = cJSON_GetObjectItemCaseSensitive(el, "published_at"); cJSON_IsString(p) && p->valuestring) {
            art.published_at = p->valuestring;
        } else if (const cJSON* dp = cJSON_GetObjectItemCaseSensitive(el, "date_published"); cJSON_IsString(dp) && dp->valuestring) {
            art.published_at = dp->valuestring;
        }
        art.source_feed = sourceUrl;
        art.id = sourceUrl + "#" + std::to_string(index++);
        if (!art.title.empty()) {
            results.push_back(std::move(art));
        }
    }
    return results;
}

bool FeedManager::httpGetToString(const std::string& url, std::string& outBody, std::string& outError) const {
    outBody.clear();
    outError.clear();
    CURL* curl = curl_easy_init();
    if (curl == nullptr) {
        outError = "curl_easy_init failed";
        return false;
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, &curlFeedWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &outBody);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 5000L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 12000L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "OmniLibXMBPro/1.0 (PS3)");
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);

    const CURLcode rc = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK || (status >= 400 && status != 0)) {
        outError = curl_easy_strerror(rc);
        return false;
    }
    return !outBody.empty();
}

std::size_t FeedManager::fetchFeed(const std::string& url) {
    std::string body;
    std::string err;
    if (!httpGetToString(url, body, err)) {
        OMNI_LOG_WARN(kFeedTag, "Failed fetching feed %s: %s", url.c_str(), err.c_str());
        return 0;
    }

    const std::string trimmed = trimWhitespace(body);
    std::vector<FeedArticle> parsed = (!trimmed.empty() && (trimmed[0] == '{' || trimmed[0] == '['))
        ? parseJsonFeed(trimmed, url)
        : parseRssOrAtomXml(trimmed, url);

    if (parsed.empty()) {
        return 0;
    }

    lockMutex();
    m_articles.erase(
        std::remove_if(m_articles.begin(), m_articles.end(),
                       [&](const FeedArticle& a) { return a.source_feed == url; }),
        m_articles.end()
    );
    m_articles.insert(m_articles.end(), parsed.begin(), parsed.end());
    unlockMutex();

    saveCachedFeeds();
    return parsed.size();
}

std::size_t FeedManager::fetchAllConfiguredFeeds() {
    const auto feeds = omnilib::core::ConfigManager::instance().getSnapshot().rssFeeds;
    std::size_t total = 0;
    for (const auto& url : feeds) {
        if (!url.empty()) {
            total += fetchFeed(url);
        }
    }
    return total;
}

std::future<std::size_t> FeedManager::fetchAllAsync(omnilib::core::ThreadPool& pool) {
    return pool.submit([this]() { return fetchAllConfiguredFeeds(); });
}

std::vector<FeedArticle> FeedManager::getArticles() const {
    lockMutex();
    auto copy = m_articles;
    unlockMutex();
    return copy;
}

bool FeedManager::loadCachedFeeds() {
    std::string cachePath;
    lockMutex();
    cachePath = m_cachePath;
    unlockMutex();

    std::string text;
    if (!readTextFile(cachePath, text, kMaxFeedBytes)) {
        return false;
    }

    auto parsed = parseJsonFeed(text, "cache");
    lockMutex();
    m_articles = std::move(parsed);
    unlockMutex();
    return true;
}

bool FeedManager::saveCachedFeeds() const {
    std::string cachePath;
    std::vector<FeedArticle> snapshot;
    lockMutex();
    cachePath = m_cachePath;
    snapshot = m_articles;
    unlockMutex();

    ScopedJson arr(cJSON_CreateArray());
    for (const auto& art : snapshot) {
        cJSON* obj = cJSON_CreateObject();
        cJSON_AddStringToObject(obj, "title", art.title.c_str());
        cJSON_AddStringToObject(obj, "url", art.link.c_str());
        cJSON_AddStringToObject(obj, "summary", art.summary.c_str());
        cJSON_AddStringToObject(obj, "published_at", art.published_at.c_str());
        cJSON_AddStringToObject(obj, "source_feed", art.source_feed.c_str());
        cJSON_AddItemToArray(arr.ptr, obj);
    }

    char* printed = cJSON_Print(arr.ptr);
    if (printed == nullptr) {
        return false;
    }
    const std::string jsonStr(printed);
    cJSON_free(printed);
    return writeTextFileAtomic(cachePath, jsonStr);
}

ProfileBundleResult FeedManager::exportProfileBundle(const std::string& destPath) const {
    ProfileBundleResult res;
    res.bundle_path = destPath;

    std::string usrDir;
    lockMutex();
    usrDir = m_usrDir;
    unlockMutex();

    ScopedJson root(cJSON_CreateObject());
    cJSON_AddNumberToObject(root.ptr, "bundleVersion", 1);

    const char* files[3] = {"config.json", "favorites.json", "repos.json"};
    for (const char* name : files) {
        std::string raw;
        if (readTextFile(usrDir + "/" + name, raw, kMaxFeedBytes)) {
            cJSON_AddStringToObject(root.ptr, name, raw.c_str());
            ++res.files_included;
        }
    }

    if (res.files_included == 0) {
        res.error_message = "No profile configuration files found in USRDIR";
        return res;
    }

    char* printed = cJSON_Print(root.ptr);
    if (printed == nullptr) {
        res.error_message = "Failed to serialize profile bundle";
        return res;
    }
    const std::string outJson(printed);
    cJSON_free(printed);

    res.success = writeTextFileAtomic(destPath, outJson);
    if (!res.success) {
        res.error_message = "Failed writing bundle to " + destPath;
    }
    return res;
}

ProfileBundleResult FeedManager::importProfileBundle(const std::string& bundlePath) const {
    ProfileBundleResult res;
    res.bundle_path = bundlePath;

    std::string raw;
    if (!readTextFile(bundlePath, raw, kMaxFeedBytes)) {
        res.error_message = "Cannot read profile bundle: " + bundlePath;
        return res;
    }

    ScopedJson root(cJSON_Parse(raw.c_str()));
    if (!root.ptr || !cJSON_IsObject(root.ptr)) {
        res.error_message = "Invalid JSON profile bundle";
        return res;
    }

    std::string usrDir;
    lockMutex();
    usrDir = m_usrDir;
    unlockMutex();
    ensureDirectory(usrDir);

    const char* files[3] = {"config.json", "favorites.json", "repos.json"};
    for (const char* name : files) {
        if (const cJSON* item = cJSON_GetObjectItemCaseSensitive(root.ptr, name);
            cJSON_IsString(item) && item->valuestring != nullptr) {
            if (writeTextFileAtomic(usrDir + "/" + name, item->valuestring)) {
                ++res.files_included;
            }
        }
    }

    if (res.files_included > 0) {
        omnilib::core::ConfigManager::instance().load();
        res.success = true;
    } else {
        res.error_message = "Profile bundle contained no valid files";
    }
    return res;
}

ProfileBundleResult FeedManager::importProfileFromUrl(const std::string& url) const {
    ProfileBundleResult res;
    res.bundle_path = url;

    std::string body;
    std::string err;
    if (!httpGetToString(url, body, err)) {
        res.error_message = "HTTP download failed: " + err;
        return res;
    }

    std::string usrDir;
    lockMutex();
    usrDir = m_usrDir;
    unlockMutex();

    const std::string tmpBundle = usrDir + "/cache/remote_bundle.json";
    if (!writeTextFileAtomic(tmpBundle, body)) {
        res.error_message = "Failed writing temporary remote bundle";
        return res;
    }
    return importProfileBundle(tmpBundle);
}

} // namespace omnilib::network
