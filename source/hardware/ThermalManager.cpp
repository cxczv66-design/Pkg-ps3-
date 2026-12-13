#include "hardware/ThermalManager.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdio.h>

#ifdef __lv2ppu__
#include <ppu-lv2.h>
#include <sys/file.h>
#include <sys/systime.h>
#include <unistd.h>
#else
#include <thread>
#endif

namespace omnilib::hardware {

namespace {

constexpr const char* kThermalTag       = "ThermalManager";
constexpr const char* kWebManTempUrl    = "http://127.0.0.1/cpursx.ps3";
constexpr std::uint64_t kWarnCooldownMs = 15000ULL;

size_t curlWriteStringCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    const size_t total = size * nmemb;
    auto* out = static_cast<std::string*>(userp);
    if (out != nullptr && contents != nullptr && out->size() + total <= 131072U) {
        out->append(static_cast<const char*>(contents), total);
    }
    return total;
}

bool fileExists(const char* path) noexcept {
#ifdef __lv2ppu__
    sysFSStat st{};
    return sysFsStat(path, &st) == 0;
#else
    (void)path;
    return false;
#endif
}

bool extractFirstFloatAfterKeyword(const std::string& lowerBody,
                                   const char* keyword,
                                   float minValid,
                                   float maxValid,
                                   float& outValue) noexcept {
    std::size_t pos = lowerBody.find(keyword);
    while (pos != std::string::npos) {
        const std::size_t searchEnd = std::min(lowerBody.size(), pos + 48U);
        std::size_t i = pos + std::strlen(keyword);
        while (i < searchEnd && !std::isdigit(static_cast<unsigned char>(lowerBody[i]))) {
            ++i;
        }
        if (i < searchEnd) {
            char* endPtr = nullptr;
            const float parsed = std::strtof(lowerBody.c_str() + i, &endPtr);
            if (endPtr != (lowerBody.c_str() + i) && parsed >= minValid && parsed <= maxValid) {
                outValue = parsed;
                return true;
            }
        }
        pos = lowerBody.find(keyword, pos + 1);
    }
    return false;
}

#ifdef __lv2ppu__
inline s32 lv2GetTemperature(u32 sensorId, u32* rawTemp) noexcept {
    lv2syscall2(383, static_cast<u64>(sensorId), reinterpret_cast<u64>(rawTemp));
    return_to_user_prog(s32);
}

inline s32 lv2GetFanPolicy(u8 id, u8* policy, u8* mode, u8* speed) noexcept {
    lv2syscall4(389,
                static_cast<u64>(id),
                reinterpret_cast<u64>(policy),
                reinterpret_cast<u64>(mode),
                reinterpret_cast<u64>(speed));
    return_to_user_prog(s32);
}

inline s32 lv2SetFanPolicy(u8 id, u8 policy, u8 speed) noexcept {
    // LV2 syscall 390: sys_sm_set_fan_policy(id, policy, speed) on CFW/LV2-patched kernels
    lv2syscall3(390,
                static_cast<u64>(id),
                static_cast<u64>(policy),
                static_cast<u64>(speed));
    return_to_user_prog(s32);
}
#endif

} // namespace

ThermalManager::ThermalManager() {
#ifdef __lv2ppu__
    sys_mutex_attr_t attr;
    sysMutexAttrInitialize(attr);
    attr.attr_protocol = SYS_MUTEX_PROTOCOL_FIFO;
    attr.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;
    if (sysMutexCreate(&m_mutex, &attr) == 0) {
        m_mutexCreated = true;
    }
#endif
}

ThermalManager::~ThermalManager() {
    shutdown();
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void ThermalManager::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void ThermalManager::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

std::uint64_t ThermalManager::monotonicMillis() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now).count()
    );
}

float ThermalManager::celsiusToFahrenheit(float celsius) noexcept {
    return (celsius * 9.0f / 5.0f) + 32.0f;
}

std::uint8_t ThermalManager::computeDynamicFanPercent(float maxTempC,
                                                      std::uint8_t targetMaxTempC,
                                                      std::uint8_t previousPercent) noexcept {
    const float target = static_cast<float>(std::clamp<std::uint8_t>(targetMaxTempC, 55, 80));
    const float delta  = maxTempC - target;

    std::uint8_t desired = previousPercent;
    if (delta >= 6.0f) {
        desired = 90;
    } else if (delta >= 3.0f) {
        desired = 75;
    } else if (delta >= 1.0f) {
        desired = 60;
    } else if (delta >= -1.5f) {
        desired = 48;
    } else if (delta >= -5.0f) {
        desired = 36;
    } else {
        desired = 28;
    }

    // Apply gentle step limiting to avoid abrupt fan acoustic spikes
    const int diff = static_cast<int>(desired) - static_cast<int>(previousPercent);
    int nextVal = static_cast<int>(previousPercent);
    if (diff > 10) {
        nextVal += 10;
    } else if (diff < -6) {
        nextVal -= 6;
    } else {
        nextVal = desired;
    }

    return static_cast<std::uint8_t>(
        std::clamp<int>(nextVal, kMinSafeFanPercent, kMaxSafeFanPercent)
    );
}

bool ThermalManager::parseWebManTempHtml(const std::string& body,
                                         float& outCellC,
                                         float& outRsxC,
                                         std::uint8_t& outFanPercent) noexcept {
    if (body.empty()) {
        return false;
    }
    std::string lower;
    lower.resize(body.size());
    for (std::size_t i = 0; i < body.size(); ++i) {
        lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(body[i])));
    }

    float cell = 0.0f;
    float rsx  = 0.0f;
    const bool hasCell =
        extractFirstFloatAfterKeyword(lower, "cpu:", 15.0f, 115.0f, cell) ||
        extractFirstFloatAfterKeyword(lower, "cell:", 15.0f, 115.0f, cell);
    const bool hasRsx =
        extractFirstFloatAfterKeyword(lower, "rsx:", 15.0f, 115.0f, rsx);

    float fan = 0.0f;
    if (extractFirstFloatAfterKeyword(lower, "fan:", 15.0f, 100.0f, fan) ||
        extractFirstFloatAfterKeyword(lower, "fan speed:", 15.0f, 100.0f, fan)) {
        outFanPercent = static_cast<std::uint8_t>(
            std::clamp<int>(static_cast<int>(std::lround(fan)), 20, 100)
        );
    }

    if (!hasCell && !hasRsx) {
        return false;
    }
    outCellC = hasCell ? cell : rsx;
    outRsxC  = hasRsx ? rsx : cell;
    return true;
}

bool ThermalManager::detectHenRestrictedEnvironment() const noexcept {
    // On PS3HEN, unpatched LV2 SM syscalls may fail or destabilize the kernel; prefer webMAN HTTP.
    if (fileExists("/dev_hdd0/HENplugin.sprx") ||
        fileExists("/dev_flash/hen/HENplugin.sprx") ||
        fileExists("/dev_rewrite/hen/HENplugin.sprx")) {
        return true;
    }
    return false;
}

bool ThermalManager::readViaLv2Syscall(float& outCellC, float& outRsxC) noexcept {
#ifdef __lv2ppu__
    if (m_syscallUnsafe.load(std::memory_order_acquire)) {
        return false;
    }

    u32 rawCell = 0;
    u32 rawRsx  = 0;
    const s32 rcCell = lv2GetTemperature(0, &rawCell);
    const s32 rcRsx  = lv2GetTemperature(1, &rawRsx);
    if (rcCell != 0 || rcRsx != 0) {
        // Latch syscall unsafe flag so we stop probing restricted LV2 syscalls repeatedly
        m_syscallUnsafe.store(true, std::memory_order_release);
        return false;
    }

    const float cellC = static_cast<float>(rawCell >> 24U) +
                        (static_cast<float>((rawCell >> 16U) & 0xFFU) / 256.0f);
    const float rsxC  = static_cast<float>(rawRsx >> 24U) +
                        (static_cast<float>((rawRsx >> 16U) & 0xFFU) / 256.0f);

    if (cellC < 15.0f || cellC > 115.0f || rsxC < 15.0f || rsxC > 115.0f) {
        m_syscallUnsafe.store(true, std::memory_order_release);
        return false;
    }

    outCellC = cellC;
    outRsxC  = rsxC;
    return true;
#else
    (void)outCellC;
    (void)outRsxC;
    return false;
#endif
}

bool ThermalManager::readViaWebManHttp(float& outCellC,
                                       float& outRsxC,
                                       std::uint8_t& outFanPercent) const {
    CURL* curl = curl_easy_init();
    if (curl == nullptr) {
        return false;
    }

    std::string response;
    curl_easy_setopt(curl, CURLOPT_URL, kWebManTempUrl);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteStringCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 1000L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 2000L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    const CURLcode res = curl_easy_perform(curl);
    long statusCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &statusCode);
    curl_easy_cleanup(curl);

    if (res != CURLE_OK || statusCode < 200 || statusCode >= 400) {
        return false;
    }
    return parseWebManTempHtml(response, outCellC, outRsxC, outFanPercent);
}

bool ThermalManager::writeFanViaLv2Syscall(omnilib::core::FanControlMode mode,
                                           std::uint8_t percent) noexcept {
#ifdef __lv2ppu__
    if (m_syscallUnsafe.load(std::memory_order_acquire)) {
        return false;
    }
    if (mode == omnilib::core::FanControlMode::SysconAuto) {
        return lv2SetFanPolicy(0, 1, 0) == 0;
    }
    const std::uint8_t clamped = std::clamp<std::uint8_t>(percent, kMinSafeFanPercent, kMaxSafeFanPercent);
    const std::uint8_t pwmByte = static_cast<std::uint8_t>((static_cast<unsigned int>(clamped) * 255U) / 100U);
    return lv2SetFanPolicy(0, 2, pwmByte) == 0;
#else
    (void)mode;
    (void)percent;
    return false;
#endif
}

bool ThermalManager::writeFanViaWebManHttp(omnilib::core::FanControlMode mode,
                                           std::uint8_t percent) const {
    CURL* curl = curl_easy_init();
    if (curl == nullptr) {
        return false;
    }

    char url[128]{};
    if (mode == omnilib::core::FanControlMode::SysconAuto) {
        snprintf(url, sizeof(url), "http://127.0.0.1/cpursx.ps3?auto");
    } else {
        const std::uint8_t clamped = std::clamp<std::uint8_t>(percent, kMinSafeFanPercent, kMaxSafeFanPercent);
        snprintf(url, sizeof(url), "http://127.0.0.1/cpursx.ps3?fan=%u", static_cast<unsigned int>(clamped));
    }

    std::string discard;
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteStringCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &discard);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 1000L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 2000L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    const CURLcode res = curl_easy_perform(curl);
    long statusCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &statusCode);
    curl_easy_cleanup(curl);

    return res == CURLE_OK && statusCode >= 200 && statusCode < 400;
}

bool ThermalManager::initialize() {
    const bool henSafe = detectHenRestrictedEnvironment();
    if (henSafe) {
        m_syscallUnsafe.store(true, std::memory_order_release);
    }

    const auto cfg = omnilib::core::ConfigManager::instance().getSnapshot();
    lockMutex();
    m_snapshot.fan_mode          = cfg.fanMode;
    m_snapshot.fan_speed_percent = std::clamp<std::uint8_t>(cfg.manualFanSpeedPercent, kMinSafeFanPercent, kMaxSafeFanPercent);
    m_snapshot.is_hen_safe_mode  = henSafe;
    m_snapshot.status_detail     = henSafe ? "HEN Safe Mode (webMAN HTTP)" : "CFW Direct LV2 + webMAN Fallback";
    unlockMutex();

    m_initialized.store(true, std::memory_order_release);
    OMNI_LOG_INFO(kThermalTag, "ThermalManager initialized (%s)",
                  henSafe ? "HEN Safe Mode" : "CFW/Fallback Mode");
    sampleNow();
    return true;
}

void ThermalManager::shutdown() {
    stopMonitoring();
    m_initialized.store(false, std::memory_order_release);
}

ThermalSnapshot ThermalManager::sampleNow() {
    const auto cfg = omnilib::core::ConfigManager::instance().getSnapshot();

    float cellC = 0.0f;
    float rsxC  = 0.0f;
    std::uint8_t polledFan = 0;
    ThermalSource usedSource = ThermalSource::Unavailable;
    std::string detail;

    const bool henSafe = m_syscallUnsafe.load(std::memory_order_acquire);
    if (!henSafe && readViaLv2Syscall(cellC, rsxC)) {
        usedSource = ThermalSource::Lv2Syscall;
        detail = "LV2 sys_sm_get_temperature (syscall 383)";
#ifdef __lv2ppu__
        u8 pol = 0, mode = 0, spd = 0;
        if (lv2GetFanPolicy(0, &pol, &mode, &spd) == 0 && spd > 0) {
            polledFan = static_cast<std::uint8_t>((static_cast<unsigned int>(spd) * 100U) / 255U);
        }
#endif
    } else if (readViaWebManHttp(cellC, rsxC, polledFan)) {
        usedSource = ThermalSource::WebManHttp;
        detail = "webMAN MOD HTTP (127.0.0.1/cpursx.ps3)";
    } else {
        usedSource = ThermalSource::Unavailable;
        detail = henSafe ? "Awaiting webMAN MOD local endpoint" : "Thermal sensors unavailable on host/kernel";
    }

    const std::uint64_t nowMs = monotonicMillis();
    bool triggerDangerAlert = false;
    ThermalSnapshot out;

    {
        lockMutex();
        m_snapshot.fan_mode         = cfg.fanMode;
        m_snapshot.is_hen_safe_mode = m_syscallUnsafe.load(std::memory_order_acquire);
        m_snapshot.source           = usedSource;
        m_snapshot.updated_at_ms    = nowMs;
        m_snapshot.status_detail    = detail;

        if (usedSource != ThermalSource::Unavailable) {
            m_snapshot.cell_temp_c = cellC;
            m_snapshot.rsx_temp_c  = rsxC;
            m_snapshot.cell_temp_f = celsiusToFahrenheit(cellC);
            m_snapshot.rsx_temp_f  = celsiusToFahrenheit(rsxC);
            if (polledFan >= 20) {
                m_snapshot.fan_speed_percent = polledFan;
            }
            m_snapshot.valid = true;

            const float hottest = std::max(cellC, rsxC);
            m_snapshot.thermal_warning_active = (hottest >= m_dangerTempC);
            if (m_snapshot.thermal_warning_active &&
                (m_lastWarningEmitMs == 0 || (nowMs - m_lastWarningEmitMs) >= kWarnCooldownMs)) {
                m_lastWarningEmitMs = nowMs;
                triggerDangerAlert = true;
            }
        } else {
            m_snapshot.valid = false;
            m_snapshot.thermal_warning_active = false;
        }
        out = m_snapshot;
        unlockMutex();
    }

    // Apply Dynamic fan curve automatically if configured and valid temps were read
    if (out.valid && cfg.fanMode == omnilib::core::FanControlMode::Dynamic) {
        const std::uint8_t nextFan = computeDynamicFanPercent(
            std::max(out.cell_temp_c, out.rsx_temp_c),
            cfg.targetMaxTempC,
            out.fan_speed_percent
        );
        if (nextFan != out.fan_speed_percent) {
            if (writeFanViaLv2Syscall(omnilib::core::FanControlMode::Dynamic, nextFan) ||
                writeFanViaWebManHttp(omnilib::core::FanControlMode::Dynamic, nextFan)) {
                lockMutex();
                m_snapshot.fan_speed_percent = nextFan;
                out.fan_speed_percent = nextFan;
                unlockMutex();
            }
        }
    }

    auto telem = std::make_shared<omnilib::core::TelemetryEventPayload>();
    telem->cellTempC  = static_cast<std::int32_t>(std::lround(out.cell_temp_c));
    telem->rsxTempC   = static_cast<std::int32_t>(std::lround(out.rsx_temp_c));
    telem->fanPercent = out.fan_speed_percent;
    omnilib::core::EventBus::instance().enqueue(
        omnilib::core::EventType::HardwareTelemetryUpdated,
        telem
    );

    if (triggerDangerAlert) {
        OMNI_LOG_WARN(kThermalTag, "THERMAL ALERT: CELL=%.1fC RSX=%.1fC (limit=%.1fC)",
                      out.cell_temp_c, out.rsx_temp_c, m_dangerTempC);
        omnilib::core::EventBus::instance().enqueue(
            omnilib::core::EventType::ThermalWarning,
            telem
        );
    }

    return out;
}

ThermalSnapshot ThermalManager::getSnapshot() const {
    lockMutex();
    const ThermalSnapshot copy = m_snapshot;
    unlockMutex();
    return copy;
}

bool ThermalManager::setManualFanSpeed(std::uint8_t percent) {
    const std::uint8_t clamped = std::clamp<std::uint8_t>(percent, kMinSafeFanPercent, kMaxSafeFanPercent);
    auto& cfgMgr = omnilib::core::ConfigManager::instance();
    const auto cfg = cfgMgr.getSnapshot();
    cfgMgr.setFanSettings(omnilib::core::FanControlMode::Manual, clamped, cfg.targetMaxTempC, true);

    const bool applied = writeFanViaLv2Syscall(omnilib::core::FanControlMode::Manual, clamped) ||
                         writeFanViaWebManHttp(omnilib::core::FanControlMode::Manual, clamped);

    lockMutex();
    m_snapshot.fan_mode = omnilib::core::FanControlMode::Manual;
    m_snapshot.fan_speed_percent = clamped;
    unlockMutex();

    OMNI_LOG_INFO(kThermalTag, "Manual fan set to %u%% (hw_applied=%s)",
                  static_cast<unsigned int>(clamped), applied ? "yes" : "no");
    return applied;
}

bool ThermalManager::setDynamicFanTarget(std::uint8_t targetTempC) {
    const std::uint8_t clampedTarget = std::clamp<std::uint8_t>(targetTempC, 55, 80);
    auto& cfgMgr = omnilib::core::ConfigManager::instance();
    const auto cfg = cfgMgr.getSnapshot();
    cfgMgr.setFanSettings(omnilib::core::FanControlMode::Dynamic, cfg.manualFanSpeedPercent, clampedTarget, true);

    const ThermalSnapshot cur = getSnapshot();
    const std::uint8_t nextFan = computeDynamicFanPercent(
        cur.valid ? std::max(cur.cell_temp_c, cur.rsx_temp_c) : static_cast<float>(clampedTarget),
        clampedTarget,
        cur.fan_speed_percent
    );

    const bool applied = writeFanViaLv2Syscall(omnilib::core::FanControlMode::Dynamic, nextFan) ||
                         writeFanViaWebManHttp(omnilib::core::FanControlMode::Dynamic, nextFan);

    lockMutex();
    m_snapshot.fan_mode = omnilib::core::FanControlMode::Dynamic;
    m_snapshot.fan_speed_percent = nextFan;
    unlockMutex();

    OMNI_LOG_INFO(kThermalTag, "Dynamic fan target set to %uC -> %u%%",
                  static_cast<unsigned int>(clampedTarget),
                  static_cast<unsigned int>(nextFan));
    return applied;
}

bool ThermalManager::setSysconAutoFan() {
    auto& cfgMgr = omnilib::core::ConfigManager::instance();
    const auto cfg = cfgMgr.getSnapshot();
    cfgMgr.setFanSettings(omnilib::core::FanControlMode::SysconAuto, cfg.manualFanSpeedPercent, cfg.targetMaxTempC, true);

    const bool applied = writeFanViaLv2Syscall(omnilib::core::FanControlMode::SysconAuto, 0) ||
                         writeFanViaWebManHttp(omnilib::core::FanControlMode::SysconAuto, 0);

    lockMutex();
    m_snapshot.fan_mode = omnilib::core::FanControlMode::SysconAuto;
    unlockMutex();

    OMNI_LOG_INFO(kThermalTag, "Fan control returned to SYSCON Auto (hw_applied=%s)", applied ? "yes" : "no");
    return applied;
}

bool ThermalManager::applyConfiguredFanPolicy() {
    const auto cfg = omnilib::core::ConfigManager::instance().getSnapshot();
    switch (cfg.fanMode) {
        case omnilib::core::FanControlMode::Manual:
            return setManualFanSpeed(cfg.manualFanSpeedPercent);
        case omnilib::core::FanControlMode::Dynamic:
            return setDynamicFanTarget(cfg.targetMaxTempC);
        case omnilib::core::FanControlMode::SysconAuto:
        default:
            return setSysconAutoFan();
    }
}

bool ThermalManager::startMonitoring(omnilib::core::ThreadPool& pool, std::uint32_t intervalMs) {
    if (m_monitoring.exchange(true, std::memory_order_acq_rel)) {
        return true;
    }
    m_stopMonitor.store(false, std::memory_order_release);
    const std::uint32_t safeInterval = std::max<std::uint32_t>(500U, intervalMs);

    m_monitorFuture = pool.submit([this, safeInterval]() {
        OMNI_LOG_INFO(kThermalTag, "Started thermal polling loop (%u ms)", static_cast<unsigned int>(safeInterval));
        while (!m_stopMonitor.load(std::memory_order_acquire)) {
            sampleNow();
            const std::uint32_t stepMs = 100U;
            std::uint32_t waited = 0;
            while (waited < safeInterval && !m_stopMonitor.load(std::memory_order_acquire)) {
#ifdef __lv2ppu__
                usleep(stepMs * 1000U);
#else
                std::this_thread::sleep_for(std::chrono::milliseconds(stepMs));
#endif
                waited += stepMs;
            }
        }
        m_monitoring.store(false, std::memory_order_release);
    });
    return true;
}

void ThermalManager::stopMonitoring() {
    if (!m_monitoring.load(std::memory_order_acquire) && !m_monitorFuture.valid()) {
        return;
    }
    m_stopMonitor.store(true, std::memory_order_release);
    if (m_monitorFuture.valid()) {
        m_monitorFuture.wait();
    }
    m_monitoring.store(false, std::memory_order_release);
}

bool ThermalManager::isMonitoring() const noexcept {
    return m_monitoring.load(std::memory_order_acquire);
}

void ThermalManager::setDangerThresholdC(float tempC) noexcept {
    m_dangerTempC = std::clamp(tempC, 60.0f, 95.0f);
}

float ThermalManager::getDangerThresholdC() const noexcept {
    return m_dangerTempC;
}

} // namespace omnilib::hardware
