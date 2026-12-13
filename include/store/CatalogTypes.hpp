#pragma once

#include <cctype>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace omnilib::store {

enum class CatalogCategory : std::uint8_t {
    All       = 0,
    Games     = 1,
    Homebrew  = 2,
    Emulators = 3,
    Themes    = 4,
    Plugins   = 5,
    Savedata  = 6,
    Tools     = 7
};

enum class CompatibilityMode : std::uint8_t {
    All  = 0,
    HEN  = 1,
    CFW  = 2,
    Both = 3
};

enum class CatalogSortOrder : std::uint8_t {
    Newest       = 0,
    Alphabetical = 1,
    SizeDesc     = 2,
    SizeAsc      = 3,
    RatingDesc   = 4
};

struct CatalogItem {
    std::string id;
    std::string title;
    std::string title_id; // e.g., BLES01807 / NPUB30001 / OMNI00001
    CatalogCategory category{CatalogCategory::Homebrew};
    std::string version{"01.00"};
    std::uint64_t size_bytes{0};
    CompatibilityMode compatibility{CompatibilityMode::Both};

    std::string download_url;
    std::vector<std::string> mirror_urls;
    std::string icon_url;
    std::vector<std::string> screenshot_urls;

    std::string sha256;
    std::string md5;
    std::string description;
    std::string changelog;
    float rating{0.0f};
    std::uint64_t updated_at{0}; // Unix timestamp in seconds

    std::string source_repo;
};

struct RepoSource {
    std::string name;
    std::string url;
    bool enabled{true};
    std::uint64_t last_synced{0};
    std::size_t item_count{0};
};

struct CatalogQuery {
    std::string search_text;
    CatalogCategory category{CatalogCategory::All};
    CompatibilityMode compatibility{CompatibilityMode::All};
    std::uint64_t max_size_bytes{0}; // 0 = no limit
    CatalogSortOrder sort_order{CatalogSortOrder::Newest};
};

struct CustomCollection {
    std::string id;
    std::string name;
    std::vector<std::string> item_ids;
};

struct DownloadHistoryEntry {
    std::string item_id;
    std::string title;
    std::string title_id;
    std::string version;
    std::string file_path;
    std::uint64_t size_bytes{0};
    std::uint64_t completed_at{0};
    bool success{false};
};

struct InstalledTitleInfo {
    std::string title_id;
    std::string title;
    std::string installed_version;
    std::string install_dir;
};

struct AvailableUpdate {
    CatalogItem catalog_item;
    InstalledTitleInfo installed;
};

inline const char* categoryToString(CatalogCategory category) noexcept {
    switch (category) {
        case CatalogCategory::All:       return "All";
        case CatalogCategory::Games:     return "Games";
        case CatalogCategory::Homebrew:  return "Homebrew";
        case CatalogCategory::Emulators: return "Emulators";
        case CatalogCategory::Themes:    return "Themes";
        case CatalogCategory::Plugins:   return "Plugins";
        case CatalogCategory::Savedata:  return "Savedata";
        case CatalogCategory::Tools:     return "Tools";
    }
    return "Homebrew";
}

inline CatalogCategory categoryFromString(const char* raw) noexcept {
    if (raw == nullptr) {
        return CatalogCategory::Homebrew;
    }
    auto iequals = [](const char* a, const char* b) noexcept -> bool {
        while (*a != '\0' && *b != '\0') {
            if (std::tolower(static_cast<unsigned char>(*a)) !=
                std::tolower(static_cast<unsigned char>(*b))) {
                return false;
            }
            ++a;
            ++b;
        }
        return *a == '\0' && *b == '\0';
    };

    if (iequals(raw, "Games"))     return CatalogCategory::Games;
    if (iequals(raw, "Homebrew"))  return CatalogCategory::Homebrew;
    if (iequals(raw, "Emulators")) return CatalogCategory::Emulators;
    if (iequals(raw, "Themes"))    return CatalogCategory::Themes;
    if (iequals(raw, "Plugins"))   return CatalogCategory::Plugins;
    if (iequals(raw, "Savedata"))  return CatalogCategory::Savedata;
    if (iequals(raw, "Tools"))     return CatalogCategory::Tools;
    return CatalogCategory::Homebrew;
}

inline const char* compatibilityToString(CompatibilityMode mode) noexcept {
    switch (mode) {
        case CompatibilityMode::All:  return "All";
        case CompatibilityMode::HEN:  return "HEN";
        case CompatibilityMode::CFW:  return "CFW";
        case CompatibilityMode::Both: return "Both";
    }
    return "Both";
}

inline CompatibilityMode compatibilityFromString(const char* raw) noexcept {
    if (raw == nullptr) {
        return CompatibilityMode::Both;
    }
    auto iequals = [](const char* a, const char* b) noexcept -> bool {
        while (*a != '\0' && *b != '\0') {
            if (std::tolower(static_cast<unsigned char>(*a)) !=
                std::tolower(static_cast<unsigned char>(*b))) {
                return false;
            }
            ++a;
            ++b;
        }
        return *a == '\0' && *b == '\0';
    };

    if (iequals(raw, "HEN"))  return CompatibilityMode::HEN;
    if (iequals(raw, "CFW"))  return CompatibilityMode::CFW;
    if (iequals(raw, "Both")) return CompatibilityMode::Both;
    if (iequals(raw, "All"))  return CompatibilityMode::Both;
    return CompatibilityMode::Both;
}

} // namespace omnilib::store
