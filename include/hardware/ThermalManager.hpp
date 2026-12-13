#pragma once

#include "core/ConfigManager.hpp"
#include "core/ThreadPool.hpp"

#include <atomic>
#include <cstdint>
#include <future>
#include <string>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::hardware {

enum class ThermalSource : std::uint8_t {
    Unavailable = 0,
    Lv2Syscall  = 1,
    WebManHttp  = 2,
    Simulated   = 3
};

struct ThermalSnapshot {
    float cell_temp_c{0.0f};
    float rsx_temp_c{0.0f};
    float cell_temp_f{32.0f};
    float rsx_temp_f{32.0f};
    std::uint8_t fan_speed_percent{40};
    omnilib::core::FanControlMode fan_mode{omnilib::core::FanControlMode::Dynamic};
    ThermalSource source{ThermalSource::Unavailable};
    bool is_hen_safe_mode{false};
    bool thermal_warning_active{false};
    bool valid{false};
    std::uint64_t updated_at_ms{0};
    std::string status_detail;
};

class ThermalManager final {
public:
    static constexpr std::uint8_t kMinSafeFanPercent = 25;
    static constexpr std::uint8_t kMaxSafeFanPercent = 95;
    static constexpr float kDefaultDangerTempC       = 75.0f;
    static constexpr std::uint32_t kDefaultPollMs    = 2000;

    ThermalManager();
    ~ThermalManager();

    ThermalManager(const ThermalManager&) = delete;
    ThermalManager& operator=(const ThermalManager&) = delete;
    ThermalManager(ThermalManager&&) = delete;
    ThermalManager& operator=(ThermalManager&&) = delete;

    bool initialize();
    void shutdown();

    // Poll sensors safely (LV2 syscall 383 on CFW, webMAN MOD HTTP fallback on HEN/restricted kernels)
    ThermalSnapshot sampleNow();
    ThermalSnapshot getSnapshot() const;

    // Fan control (Manual 25-95% or Dynamic target curve from ConfigManager)
    bool setManualFanSpeed(std::uint8_t percent);
    bool setDynamicFanTarget(std::uint8_t targetTempC);
    bool setSysconAutoFan();
    bool applyConfiguredFanPolicy();

    // Background periodic monitoring (every ~2s) with Mutex + EventBus updates
    bool startMonitoring(omnilib::core::ThreadPool& pool,
                         std::uint32_t intervalMs = kDefaultPollMs);
    void stopMonitoring();
    bool isMonitoring() const noexcept;

    void setDangerThresholdC(float tempC) noexcept;
    float getDangerThresholdC() const noexcept;

    // Pure testable helpers
    static float celsiusToFahrenheit(float celsius) noexcept;
    static std::uint8_t computeDynamicFanPercent(float maxTempC,
                                                 std::uint8_t targetMaxTempC,
                                                 std::uint8_t previousPercent) noexcept;
    static bool parseWebManTempHtml(const std::string& body,
                                    float& outCellC,
                                    float& outRsxC,
                                    std::uint8_t& outFanPercent) noexcept;

private:
    void lockMutex() const;
    void unlockMutex() const;

    bool detectHenRestrictedEnvironment() const noexcept;
    bool readViaLv2Syscall(float& outCellC, float& outRsxC) noexcept;
    bool readViaWebManHttp(float& outCellC, float& outRsxC, std::uint8_t& outFanPercent) const;
    bool writeFanViaLv2Syscall(omnilib::core::FanControlMode mode, std::uint8_t percent) noexcept;
    bool writeFanViaWebManHttp(omnilib::core::FanControlMode mode, std::uint8_t percent) const;
    static std::uint64_t monotonicMillis() noexcept;

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    ThermalSnapshot m_snapshot;
    std::atomic<bool> m_initialized{false};
    std::atomic<bool> m_monitoring{false};
    std::atomic<bool> m_stopMonitor{false};
    std::atomic<bool> m_syscallUnsafe{false};
    std::future<void> m_monitorFuture;
    float m_dangerTempC{kDefaultDangerTempC};
    std::uint64_t m_lastWarningEmitMs{0};
};

} // namespace omnilib::hardware
