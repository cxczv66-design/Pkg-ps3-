#include "backup/GameVerifier.hpp"
#include "core/Logger.hpp"
#include "fs/FileManager.hpp"
#include "fs/SfoParser.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <unordered_set>
#include <unistd.h>

#ifdef __lv2ppu__
#include <sys/file.h>
#endif

namespace omnilib::backup {
namespace {

constexpr const char* kVerifyTag = "GameVerifier";

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool endsWithIgnoreCase(const std::string& s, const char* suffix) {
    const std::size_t slen = std::strlen(suffix);
    if (s.size() < slen) {
        return false;
    }
    return toLowerAscii(s.substr(s.size() - slen)) == toLowerAscii(suffix);
}

} // namespace

void GameVerifier::initialize(std::string gamesDir, std::string isoDir, std::string packagesDir) {
    m_gamesDir = gamesDir.empty() ? std::string(kDefaultGamesDir) : std::move(gamesDir);
    m_isoDir = isoDir.empty() ? std::string(kDefaultIsoDir) : std::move(isoDir);
    m_packagesDir = packagesDir.empty() ? std::string(kDefaultPackagesDir) : std::move(packagesDir);
}

std::uint64_t GameVerifier::computeFolderSize(const std::string& dirPath) {
    std::vector<omnilib::fs::FileEntry> entries;
    if (!omnilib::fs::FileManager::listDirectory(dirPath, entries, false)) {
        return 0;
    }
    std::uint64_t total = 0;
    for (const auto& e : entries) {
        if (e.is_dir) {
            total += computeFolderSize(e.full_path);
        } else {
            total += e.size_bytes;
        }
    }
    return total;
}

bool GameVerifier::hasIso9660Cd001Header(const std::uint8_t* sectorBytes, std::size_t len) noexcept {
    if (sectorBytes == nullptr || len < 6U) {
        return false;
    }
    return std::memcmp(sectorBytes + 1U, "CD001", 5U) == 0;
}

GameVerificationEntry GameVerifier::verifyJbGameFolder(const std::string& folderPath) {
    GameVerificationEntry out;
    out.path = folderPath;
    out.format = GameFormat::JbFolder;
    out.title = omnilib::fs::FileManager::baseName(folderPath);

    const std::string sfoPath = folderPath + "/PS3_GAME/PARAM.SFO";
    const std::string ebootPath = folderPath + "/PS3_GAME/USRDIR/EBOOT.BIN";

    omnilib::fs::SfoParser sfo;
    if (sfo.load(sfoPath)) {
        out.has_param_sfo = true;
        const auto sum = sfo.getSummary();
        if (!sum.title.empty()) {
            out.title = sum.title;
        }
        out.title_id = sum.title_id;
    }

    omnilib::fs::FileEntry ebootEntry;
    if (omnilib::fs::FileManager::statPath(ebootPath, ebootEntry) && !ebootEntry.is_dir && ebootEntry.size_bytes > 0) {
        out.has_eboot_bin = true;
    }

    out.size_bytes = computeFolderSize(folderPath);
    out.valid = out.has_param_sfo && out.has_eboot_bin;
    if (out.valid) {
        out.status_message = "Valid JB Folder (PARAM.SFO + EBOOT.BIN)";
    } else if (!out.has_param_sfo && !out.has_eboot_bin) {
        out.status_message = "Corrupted: missing PS3_GAME/PARAM.SFO and EBOOT.BIN";
    } else if (!out.has_param_sfo) {
        out.status_message = "Corrupted: missing PS3_GAME/PARAM.SFO";
    } else {
        out.status_message = "Corrupted: missing or empty PS3_GAME/USRDIR/EBOOT.BIN";
    }
    return out;
}

GameVerificationEntry GameVerifier::verifyPs3IsoFile(const std::string& isoPath) {
    GameVerificationEntry out;
    out.path = isoPath;
    out.format = GameFormat::Ps3Iso;
    out.title = omnilib::fs::FileManager::baseName(isoPath);

    omnilib::fs::FileEntry entry;
    if (!omnilib::fs::FileManager::statPath(isoPath, entry) || entry.is_dir) {
        out.status_message = "ISO file unreadable";
        return out;
    }
    out.size_bytes = entry.size_bytes;

    std::FILE* fp = std::fopen(isoPath.c_str(), "rb");
    if (fp == nullptr) {
        out.status_message = "Failed opening ISO file";
        return out;
    }

    // Check Primary Volume Descriptor at offset 0x8000 (Sector 16)
    std::array<std::uint8_t, 8> pvd{};
    if (std::fseek(fp, 0x8000L, SEEK_SET) == 0 &&
        std::fread(pvd.data(), 1, pvd.size(), fp) == pvd.size()) {
        out.valid_iso9660_cd001 = hasIso9660Cd001Header(pvd.data(), pvd.size());
    }
    std::fclose(fp);

    out.valid = out.valid_iso9660_cd001 && entry.size_bytes >= 0x8800ULL;
    out.status_message = out.valid
        ? "Valid PS3 ISO9660 (CD001)"
        : "Corrupted ISO: missing CD001 primary volume descriptor";
    return out;
}

std::vector<GameVerificationEntry> GameVerifier::verifyAllGames() const {
    std::vector<GameVerificationEntry> results;

    std::vector<omnilib::fs::FileEntry> jbEntries;
    if (omnilib::fs::FileManager::listDirectory(m_gamesDir, jbEntries, true)) {
        for (const auto& entry : jbEntries) {
            if (entry.is_dir) {
                results.push_back(verifyJbGameFolder(entry.full_path));
            }
        }
    }

    std::vector<omnilib::fs::FileEntry> isoEntries;
    if (omnilib::fs::FileManager::listDirectory(m_isoDir, isoEntries, true)) {
        for (const auto& entry : isoEntries) {
            if (!entry.is_dir && endsWithIgnoreCase(entry.name, ".iso")) {
                results.push_back(verifyPs3IsoFile(entry.full_path));
            }
        }
    }

    return results;
}

std::future<std::vector<GameVerificationEntry>> GameVerifier::verifyAllGamesAsync(omnilib::core::ThreadPool& pool) const {
    return pool.submit([this]() { return verifyAllGames(); });
}

std::vector<PkgPackageEntry> GameVerifier::inspectPackagesFolder() const {
    std::vector<PkgPackageEntry> packages;
    std::vector<omnilib::fs::FileEntry> entries;
    if (!omnilib::fs::FileManager::listDirectory(m_packagesDir, entries, true)) {
        return packages;
    }

    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        return a.name < b.name;
    });

    std::unordered_set<std::string> seenFingerprints;
    for (const auto& entry : entries) {
        if (entry.is_dir || !endsWithIgnoreCase(entry.name, ".pkg")) {
            continue;
        }
        PkgPackageEntry pkg;
        pkg.file_path = entry.full_path;
        pkg.file_name = entry.name;
        pkg.header = omnilib::store::PkgInspector::inspectFile(entry.full_path);
        pkg.valid = pkg.header.validMagic && pkg.header.integrityOk;

        if (pkg.valid && !pkg.header.contentId.empty()) {
            const std::string key = pkg.header.contentId + "#" + std::to_string(pkg.header.actualFileSize);
            if (!seenFingerprints.insert(key).second) {
                pkg.is_duplicate = true;
            }
        }
        packages.push_back(std::move(pkg));
    }
    return packages;
}

PkgCleanupSummary GameVerifier::cleanupPackages(bool removeCorrupted, bool removeDuplicates) const {
    PkgCleanupSummary summary;
    const auto list = inspectPackagesFolder();
    summary.scanned_count = list.size();

    for (const auto& pkg : list) {
        const bool shouldDelete = (removeCorrupted && !pkg.valid) || (removeDuplicates && pkg.is_duplicate);
        if (!shouldDelete) {
            continue;
        }
        if (omnilib::fs::FileManager::isProtectedSystemPath(pkg.file_path)) {
            continue;
        }
#ifdef __lv2ppu__
        const bool removed = (sysFsUnlink(pkg.file_path.c_str()) == 0);
#else
        const bool removed = (::unlink(pkg.file_path.c_str()) == 0);
#endif
        if (removed) {
            if (!pkg.valid) {
                ++summary.corrupted_removed;
            } else {
                ++summary.duplicates_removed;
            }
            summary.bytes_reclaimed += pkg.header.actualFileSize;
            summary.removed_paths.push_back(pkg.file_path);
        }
    }

    OMNI_LOG_INFO(kVerifyTag, "Packages cleanup: scanned=%zu corrupted=%zu duplicates=%zu reclaimed=%llu bytes",
                  summary.scanned_count, summary.corrupted_removed, summary.duplicates_removed,
                  static_cast<unsigned long long>(summary.bytes_reclaimed));
    return summary;
}

} // namespace omnilib::backup
