#pragma once

#include "backup/BackupManager.hpp"
#include "backup/GameVerifier.hpp"
#include "hardware/NetworkDiag.hpp"
#include "hardware/SystemAnalyzer.hpp"
#include "hardware/ThermalManager.hpp"
#include "store/RepoManager.hpp"

#include <string>

namespace omnilib::backup {

struct ReportSources {
    omnilib::hardware::ThermalManager* thermalManager{nullptr};
    omnilib::hardware::SystemAnalyzer* systemAnalyzer{nullptr};
    omnilib::hardware::NetworkDiag* networkDiag{nullptr};
    omnilib::store::RepoManager* repoManager{nullptr};
    BackupManager* backupManager{nullptr};
    GameVerifier* gameVerifier{nullptr};
};

struct ReportExportResult {
    bool success{false};
    std::string json_path;
    std::string text_path;
    std::string error_message;
};

class ReportExporter final {
public:
    static constexpr const char* kDefaultUsbDir    = "/dev_usb000";
    static constexpr const char* kDefaultUsrDir    = "/dev_hdd0/game/OMNI00001/USRDIR";

    ReportExportResult exportReports(const ReportSources& sources,
                                     const std::string& preferredDir = "") const;

    static std::string resolveBestOutputDirectory(const std::string& preferredDir = "");
    static std::string buildJsonReport(const ReportSources& sources);
    static std::string buildTextReport(const ReportSources& sources);

private:
    static bool directoryExists(const std::string& path);
    static bool writeAtomicFile(const std::string& path, const std::string& content);
};

} // namespace omnilib::backup
