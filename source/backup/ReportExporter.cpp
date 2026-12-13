#include "backup/ReportExporter.hpp"
#include "core/Logger.hpp"
#include "fs/FileManager.hpp"

#include <cJSON.h>

#include <cstdio>
#include <ctime>
#include <sstream>
#include <sys/stat.h>

#ifdef __lv2ppu__
#include <sys/file.h>
#endif

namespace omnilib::backup {
namespace {

constexpr const char* kReportTag = "ReportExporter";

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

std::string currentIsoUtcTimestamp() {
    const std::time_t now = std::time(nullptr);
    std::tm tmBuf{};
    gmtime_r(&now, &tmBuf);
    char buf[40];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tmBuf);
    return std::string(buf);
}

} // namespace

bool ReportExporter::directoryExists(const std::string& path) {
    omnilib::fs::FileEntry entry;
    return omnilib::fs::FileManager::statPath(path, entry) && entry.is_dir;
}

bool ReportExporter::writeAtomicFile(const std::string& path, const std::string& content) {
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

std::string ReportExporter::resolveBestOutputDirectory(const std::string& preferredDir) {
    if (!preferredDir.empty()) {
        return preferredDir;
    }
    if (directoryExists(kDefaultUsbDir)) {
        return std::string(kDefaultUsbDir);
    }
    return std::string(kDefaultUsrDir);
}

std::string ReportExporter::buildJsonReport(const ReportSources& sources) {
    ScopedJson root(cJSON_CreateObject());
    cJSON_AddStringToObject(root.ptr, "application", "OmniLib XMB Pro (OMNI00001)");
    cJSON_AddStringToObject(root.ptr, "generatedAt", currentIsoUtcTimestamp().c_str());

    const auto thermal = sources.thermalManager ? sources.thermalManager->getSnapshot()
                                                : omnilib::hardware::ThermalSnapshot{};
    const auto mem = sources.systemAnalyzer ? sources.systemAnalyzer->sampleMemory()
                                            : omnilib::hardware::MemorySnapshot{};
    const auto sysInfo = sources.systemAnalyzer ? sources.systemAnalyzer->inspectSystemInfo()
                                                : omnilib::hardware::SystemInfoSnapshot{};
    const auto storage = sources.systemAnalyzer ? sources.systemAnalyzer->getCachedStorageMap()
                                                : omnilib::hardware::StorageMapSnapshot{};
    const auto net = sources.networkDiag ? sources.networkDiag->getSnapshot()
                                         : omnilib::hardware::NetworkInfoSnapshot{};

    cJSON* hw = cJSON_AddObjectToObject(root.ptr, "hardware");
    cJSON_AddNumberToObject(hw, "cellTempC", thermal.cell_temp_c);
    cJSON_AddNumberToObject(hw, "rsxTempC", thermal.rsx_temp_c);
    cJSON_AddNumberToObject(hw, "fanSpeedPercent", thermal.fan_speed_percent);
    cJSON_AddStringToObject(hw, "firmwareVersion", sysInfo.firmware_version.c_str());
    cJSON_AddStringToObject(hw, "exploitType", sysInfo.exploit_label.c_str());
    cJSON_AddNumberToObject(hw, "ramUsedPercent", mem.used_percent);
    cJSON_AddNumberToObject(hw, "hddFreeBytes", static_cast<double>(storage.hdd_free_bytes));
    cJSON_AddStringToObject(hw, "ipAddress", net.ip_address.c_str());

    cJSON* gamesArr = cJSON_AddArrayToObject(root.ptr, "games");
    if (sources.gameVerifier != nullptr) {
        for (const auto& g : sources.gameVerifier->verifyAllGames()) {
            cJSON* obj = cJSON_CreateObject();
            cJSON_AddStringToObject(obj, "title", g.title.c_str());
            cJSON_AddStringToObject(obj, "titleId", g.title_id.c_str());
            cJSON_AddStringToObject(obj, "path", g.path.c_str());
            cJSON_AddBoolToObject(obj, "valid", g.valid ? 1 : 0);
            cJSON_AddNumberToObject(obj, "sizeBytes", static_cast<double>(g.size_bytes));
            cJSON_AddStringToObject(obj, "status", g.status_message.c_str());
            cJSON_AddItemToArray(gamesArr, obj);
        }
    }

    cJSON* installedArr = cJSON_AddArrayToObject(root.ptr, "installedTitles");
    cJSON* historyArr = cJSON_AddArrayToObject(root.ptr, "downloadHistory");
    if (sources.repoManager != nullptr) {
        for (const auto& t : sources.repoManager->scanInstalledTitles()) {
            cJSON* obj = cJSON_CreateObject();
            cJSON_AddStringToObject(obj, "titleId", t.title_id.c_str());
            cJSON_AddStringToObject(obj, "title", t.title.c_str());
            cJSON_AddStringToObject(obj, "version", t.installed_version.c_str());
            cJSON_AddItemToArray(installedArr, obj);
        }
        for (const auto& h : sources.repoManager->getHistory()) {
            cJSON* obj = cJSON_CreateObject();
            cJSON_AddStringToObject(obj, "title", h.title.c_str());
            cJSON_AddStringToObject(obj, "titleId", h.title_id.c_str());
            cJSON_AddStringToObject(obj, "version", h.version.c_str());
            cJSON_AddNumberToObject(obj, "sizeBytes", static_cast<double>(h.size_bytes));
            cJSON_AddBoolToObject(obj, "success", h.success ? 1 : 0);
            cJSON_AddItemToArray(historyArr, obj);
        }
    }

    cJSON* usersArr = cJSON_AddArrayToObject(root.ptr, "profiles");
    if (sources.backupManager != nullptr) {
        for (const auto& u : sources.backupManager->scanUsers()) {
            cJSON* obj = cJSON_CreateObject();
            cJSON_AddStringToObject(obj, "userId", u.user_id.c_str());
            cJSON_AddStringToObject(obj, "username", u.local_username.c_str());
            cJSON_AddItemToArray(usersArr, obj);
        }
    }

    char* printed = cJSON_Print(root.ptr);
    if (printed == nullptr) {
        return "{}";
    }
    std::string json(printed);
    cJSON_free(printed);
    return json;
}

std::string ReportExporter::buildTextReport(const ReportSources& sources) {
    const auto thermal = sources.thermalManager ? sources.thermalManager->getSnapshot()
                                                : omnilib::hardware::ThermalSnapshot{};
    const auto mem = sources.systemAnalyzer ? sources.systemAnalyzer->sampleMemory()
                                            : omnilib::hardware::MemorySnapshot{};
    const auto sysInfo = sources.systemAnalyzer ? sources.systemAnalyzer->inspectSystemInfo()
                                                : omnilib::hardware::SystemInfoSnapshot{};
    const auto net = sources.networkDiag ? sources.networkDiag->getSnapshot()
                                         : omnilib::hardware::NetworkInfoSnapshot{};

    std::ostringstream txt;
    txt << "============================================================\n"
        << "  OmniLib XMB Pro (OMNI00001) - Full System Diagnostic Report\n"
        << "  Generated: " << currentIsoUtcTimestamp() << "\n"
        << "============================================================\n\n"
        << "[HARDWARE & SYSTEM]\n"
        << "  Firmware      : " << sysInfo.firmware_version << " (" << sysInfo.exploit_label << ")\n"
        << "  CELL / RSX    : " << thermal.cell_temp_c << " C / " << thermal.rsx_temp_c << " C\n"
        << "  Fan Speed     : " << static_cast<unsigned>(thermal.fan_speed_percent) << "%\n"
        << "  RAM Used      : " << mem.used_percent << "%\n"
        << "  Network       : " << net.ip_address << " (" << net.link_label << ")\n\n";

    if (sources.gameVerifier != nullptr) {
        const auto games = sources.gameVerifier->verifyAllGames();
        txt << "[VERIFIED GAMES] (" << games.size() << ")\n";
        for (const auto& g : games) {
            txt << "  - " << g.title << " [" << (g.valid ? "OK" : "CORRUPTED") << "] " << g.status_message << "\n";
        }
        txt << "\n";
    }

    if (sources.repoManager != nullptr) {
        const auto titles = sources.repoManager->scanInstalledTitles();
        const auto hist = sources.repoManager->getHistory();
        txt << "[INSTALLED TITLES] (" << titles.size() << ")\n";
        for (const auto& t : titles) {
            txt << "  - " << t.title_id << " | " << t.title << " v" << t.installed_version << "\n";
        }
        txt << "\n[DOWNLOAD HISTORY] (" << hist.size() << ")\n";
        for (const auto& h : hist) {
            txt << "  - " << h.title << " (" << (h.success ? "Completed" : "Failed") << ")\n";
        }
        txt << "\n";
    }
    return txt.str();
}

ReportExportResult ReportExporter::exportReports(const ReportSources& sources,
                                                 const std::string& preferredDir) const {
    ReportExportResult res;
    const std::string dir = resolveBestOutputDirectory(preferredDir);
    res.json_path = omnilib::fs::FileManager::joinPath(dir, "omnilib_report.json");
    res.text_path = omnilib::fs::FileManager::joinPath(dir, "omnilib_report.txt");

    const std::string jsonBody = buildJsonReport(sources);
    const std::string textBody = buildTextReport(sources);

    const bool okJson = writeAtomicFile(res.json_path, jsonBody);
    const bool okText = writeAtomicFile(res.text_path, textBody);
    res.success = okJson && okText;

    if (!res.success) {
        res.error_message = "Failed writing report files to " + dir;
    } else {
        OMNI_LOG_INFO(kReportTag, "Exported reports to %s and %s", res.json_path.c_str(), res.text_path.c_str());
    }
    return res;
}

} // namespace omnilib::backup
