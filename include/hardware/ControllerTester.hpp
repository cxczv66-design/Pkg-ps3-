#pragma once

#include <cstdint>
#include <string>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::hardware {

struct ControllerButtons {
    bool up{false};
    bool down{false};
    bool left{false};
    bool right{false};
    bool cross{false};
    bool circle{false};
    bool square{false};
    bool triangle{false};
    bool l1{false};
    bool r1{false};
    bool l2{false};
    bool r2{false};
    bool l3{false};
    bool r3{false};
    bool start{false};
    bool select{false};
};

struct ControllerPressure {
    std::uint8_t up{0};
    std::uint8_t down{0};
    std::uint8_t left{0};
    std::uint8_t right{0};
    std::uint8_t cross{0};
    std::uint8_t circle{0};
    std::uint8_t square{0};
    std::uint8_t triangle{0};
    std::uint8_t l1{0};
    std::uint8_t r1{0};
    std::uint8_t l2{0};
    std::uint8_t r2{0};
};

struct AnalogStickState {
    std::uint8_t raw_x{128};
    std::uint8_t raw_y{128};
    float norm_x{0.0f};
    float norm_y{0.0f};
    float magnitude{0.0f};
    float drift_percent{0.0f};
    bool drift_detected{false};
};

struct SixaxisState {
    std::uint16_t raw_accel_x{512};
    std::uint16_t raw_accel_y{512};
    std::uint16_t raw_accel_z{512};
    std::uint16_t raw_gyro{512};
    float tilt_x_g{0.0f};
    float tilt_y_g{0.0f};
    float tilt_z_g{0.0f};
    float gyro_deg_sec{0.0f};
};

struct ControllerSnapshot {
    std::uint32_t port{0};
    bool connected{false};
    ControllerButtons buttons;
    ControllerPressure pressure;
    AnalogStickState left_stick;
    AnalogStickState right_stick;
    SixaxisState sixaxis;
    bool rumble_small_active{false};
    std::uint8_t rumble_large_level{0};
};

class ControllerTester final {
public:
    static constexpr std::uint32_t kMaxPorts       = 7;
    static constexpr float kDriftWarningThreshold  = 0.12f; // 12% resting offset from 128

    ControllerTester();
    ~ControllerTester();

    ControllerTester(const ControllerTester&) = delete;
    ControllerTester& operator=(const ControllerTester&) = delete;
    ControllerTester(ControllerTester&&) = delete;
    ControllerTester& operator=(ControllerTester&&) = delete;

    bool initialize(std::uint32_t maxPorts = kMaxPorts);
    void shutdown();

    ControllerSnapshot pollPort(std::uint32_t port = 0);
    ControllerSnapshot getSnapshot() const;

    // Calibration & DualShock 3 dual-motor rumble actuator test
    void resetStickDriftBaseline();
    bool setRumble(std::uint32_t port, bool smallMotorHighFreq, std::uint8_t largeMotorSpeed);
    void stopRumble(std::uint32_t port = 0);

    // Pure testable helpers (usable on host and target)
    static AnalogStickState evaluateStick(std::uint8_t rawX,
                                          std::uint8_t rawY,
                                          std::uint8_t centerX = 128,
                                          std::uint8_t centerY = 128) noexcept;
    static SixaxisState normalizeSixaxis(std::uint16_t accelX,
                                         std::uint16_t accelY,
                                         std::uint16_t accelZ,
                                         std::uint16_t gyro) noexcept;

private:
    void lockMutex() const;
    void unlockMutex() const;

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    bool m_padInitialized{false};
    std::uint8_t m_leftCenterX{128};
    std::uint8_t m_leftCenterY{128};
    std::uint8_t m_rightCenterX{128};
    std::uint8_t m_rightCenterY{128};
    float m_maxLeftRestingDrift{0.0f};
    float m_maxRightRestingDrift{0.0f};
    ControllerSnapshot m_snapshot;
};

} // namespace omnilib::hardware
