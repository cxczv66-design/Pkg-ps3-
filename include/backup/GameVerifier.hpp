#pragma once

#include "core/ThreadPool.hpp"
#include "store/PkgInspector.hpp"

#include <cstdint>
#include <future>
#include <string>
#include <vector>

namespace omnilib::backup {

enum class GameFormat : std::uint8_t {
    JbFolder = 0,
    Ps3Iso   = 1
};

struct GameVerificationEntry {
    std::string path;
    std::string title;
    std::string title_id;
    GameFormat format{GameFormat::JbFolder};
    bool valid{false};
    bool has_param_sfo{false};
    bool has_eboot_bin{false};
    bool valid_iso9660_cd001{false};
    std::uint64_t size_bytes{0};
    std::string status_message;
};

struct PkgPackageEntry {
    std::string file_path;
    std::string file_name;
    omnilib::store::PkgHeaderInfo header;
    bool valid{false};
    bool is_duplicate{false};
};

struct PkgCleanupSummary {
    std::size_t scanned_count{0};
    std::size_t corrupted_removed{0};
    std::size_t duplicates_removed{0};
    std::uint64_t bytes_reclaimed{0};
    std::vector<std::string> removed_paths;
};

class GameVerifier final {
public:
    static constexpr const char* kDefaultGamesDir    = "/dev_hdd0/GAMES";
    static constexpr const char* kDefaultIsoDir      = "/dev_hdd0/PS3ISO";
    static constexpr const char* kDefaultPackagesDir = "/dev_hdd0/packages";
    static constexpr std::size_t kIso9660MagicOffset = 0x8001ULL; // Sector 16 + 1 byte type

    GameVerifier() = default;
    ~GameVerifier() = default;

    void initialize(std::string gamesDir = kDefaultGamesDir,
                    std::string isoDir = kDefaultIsoDir,
                    std::string packagesDir = kDefaultPackagesDir);

    std::vector<GameVerificationEntry> verifyAllGames() const;
    std::future<std::vector<GameVerificationEntry>> verifyAllGamesAsync(omnilib::core::ThreadPool& pool) const;

    std::vector<PkgPackageEntry> inspectPackagesFolder() const;
    PkgCleanupSummary cleanupPackages(bool removeCorrupted, bool removeDuplicates) const;

    // Pure testable validators
    static GameVerificationEntry verifyJbGameFolder(const std::string& folderPath);
    static GameVerificationEntry verifyPs3IsoFile(const std::string& isoPath);
    static bool hasIso9660Cd001Header(const std::uint8_t* sectorBytes, std::size_t len) noexcept;

private:
    static std::uint64_t computeFolderSize(const std::string& dirPath);

    std::string m_gamesDir{kDefaultGamesDir};
    std::string m_isoDir{kDefaultIsoDir};
    std::string m_packagesDir{kDefaultPackagesDir};
};

} // namespace omnilib::backup
