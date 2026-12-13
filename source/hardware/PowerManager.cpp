#include "hardware/PowerManager.hpp"
#include "core/ConfigManager.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"

#include <curl/curl.h>

#ifdef __lv2ppu__
#include <ppu-lv2.h>
#include <sys/file.h>
#include <sys/process.h>
#endif

namespace omnilib::hardware {

namespace {

constexpr const char* kPowerTag = "PowerManager";

size_t powerDiscardCallback(void* ptr, size_t size, size_t nmemb, void* userdata) {
    (void)ptr;
    (void)userdata;
    return size * nmemb;
}

bool statExists(const char* path) noexcept {
#ifdef __lv2ppu__
    sysFSStat st{};
    return sysFsStat(path, &st) == 0;
#else
    (void)path;
    return false;
#endif
}

} // namespace

const char* PowerManager::actionToString(PowerAction action) noexcept {
    switch (action) {
        case PowerAction::ReturnToXmb: return "Return to XMB";
        case PowerAction::SoftReboot:  return "Soft Reboot";
        case PowerAction::HardReboot:  return "Hard Reboot";
        case PowerAction::Shutdown:    return "Power Shutdown";
        default:                       return "Unknown";
    }
}

bool PowerManager::isHenEnvironment() noexcept {
    return statExists("/dev_hdd0/HENplugin.sprx") ||
           statExists("/dev_flash/hen/HENplugin.sprx") ||
           statExists("/dev_rewrite/hen/HENplugin.sprx");
}

bool PowerManager::invokeLv2ShutdownSyscall(std::uint16_t modeFlags) noexcept {
#ifdef __lv2ppu__
    // LV2 syscall 379: sys_sm_shutdown(flags, lpar_param, size)
    lv2syscall3(379, static_cast<u64>(modeFlags), 0ULL, 0ULL);
    return return_to_user_prog(s32) == 0;
#else
    (void)modeFlags;
    return false;
#endif
}

bool PowerManager::invokeWebManPowerCommand(const char* endpointPath) {
    if (endpointPath == nullptr) {
        return false;
    }
    CURL* curl = curl_easy_init();
    if (curl == nullptr) {
        return false;
    }
    const std::string url = std::string("http://127.0.0.1") + endpointPath;
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, powerDiscardCallback);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 1000L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 2000L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    const CURLcode rc = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(curl);

    return rc == CURLE_OK && code >= 200 && code < 400;
}

PowerActionResult PowerManager::executePowerAction(PowerAction action,
                                                     bool userConfirmed,
                                                     PreShutdownCallback cleanupHook) {
    PowerActionResult result;
    result.action         = action;
    result.user_confirmed = userConfirmed;

    if (!userConfirmed) {
        result.executed = false;
        result.message  = "Power action rejected: explicit user confirmation is required";
        OMNI_LOG_WARN(kPowerTag, "Ignored unconfirmed power request: %s", actionToString(action));
        return result;
    }

    OMNI_LOG_INFO(kPowerTag, "User confirmed power action: %s — flushing state", actionToString(action));

    omnilib::core::EventBus::instance().publishImmediate(
        omnilib::core::EventType::SystemShutdownRequested,
        std::make_shared<omnilib::core::StringEventPayload>(actionToString(action), "CONFIRMED")
    );

    // 1. Run caller cleanup (stop DownloadManager, ThreadPool, network servers)
    if (cleanupHook) {
        cleanupHook();
    }

    // 2. Persist configuration and flush diagnostic logs before power transition
    omnilib::core::ConfigManager::instance().save();
    omnilib::core::Logger::instance().flush();
    omnilib::core::Logger::instance().shutdown();

    const bool henMode = isHenEnvironment();

    switch (action) {
        case PowerAction::ReturnToXmb: {
            result.backend_used = "sysProcessExit(0)";
#ifdef __lv2ppu__
            result.executed = true;
            result.message  = "Exiting to XMB";
            sysProcessExit(0);
#else
            result.executed = true;
            result.message  = "Host dry-run: sysProcessExit(0) prepared cleanly";
#endif
            return result;
        }

        case PowerAction::SoftReboot: {
            if (!henMode && invokeLv2ShutdownSyscall(0x0200U)) {
                result.executed     = true;
                result.backend_used = "LV2 sys_sm_shutdown(0x0200)";
                result.message      = "Soft reboot initiated";
                return result;
            }
            if (invokeWebManPowerCommand("/reboot.ps3")) {
                result.executed     = true;
                result.backend_used = "webMAN MOD /reboot.ps3";
                result.message      = "Soft reboot requested via webMAN";
                return result;
            }
            result.backend_used = henMode ? "HEN webMAN fallback" : "LV2/webMAN";
            result.message      = "Soft reboot endpoint unavailable on this host/kernel";
            return result;
        }

        case PowerAction::HardReboot: {
            if (!henMode && invokeLv2ShutdownSyscall(0x1200U)) {
                result.executed     = true;
                result.backend_used = "LV2 sys_sm_shutdown(0x1200)";
                result.message      = "Hard reboot initiated";
                return result;
            }
            if (invokeWebManPowerCommand("/restart.ps3")) {
                result.executed     = true;
                result.backend_used = "webMAN MOD /restart.ps3";
                result.message      = "Hard reboot requested via webMAN";
                return result;
            }
            result.backend_used = henMode ? "HEN webMAN fallback" : "LV2/webMAN";
            result.message      = "Hard reboot endpoint unavailable on this host/kernel";
            return result;
        }

        case PowerAction::Shutdown: {
            if (!henMode && invokeLv2ShutdownSyscall(0x1100U)) {
                result.executed     = true;
                result.backend_used = "LV2 sys_sm_shutdown(0x1100)";
                result.message      = "System shutdown initiated";
                return result;
            }
            if (invokeWebManPowerCommand("/shutdown.ps3")) {
                result.executed     = true;
                result.backend_used = "webMAN MOD /shutdown.ps3";
                result.message      = "System shutdown requested via webMAN";
                return result;
            }
            result.backend_used = henMode ? "HEN webMAN fallback" : "LV2/webMAN";
            result.message      = "Shutdown endpoint unavailable on this host/kernel";
            return result;
        }
    }

    return result;
}

} // namespace omnilib::hardware
