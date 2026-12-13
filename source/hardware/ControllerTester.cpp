#include "hardware/ControllerTester.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

#ifdef __lv2ppu__
#include <io/pad.h>
#endif

namespace omnilib::hardware {

namespace {

constexpr const char* kPadTag = "ControllerTester";

inline float normalizeAxis8(std::uint8_t raw, std::uint8_t center) noexcept {
    const float delta = static_cast<float>(raw) - static_cast<float>(center);
    const float scale = (delta >= 0.0f) ? (255.0f - static_cast<float>(center))
                                        : static_cast<float>(std::max<std::uint8_t>(1, center));
    return std::clamp(delta / scale, -1.0f, 1.0f);
}

} // namespace

ControllerTester::ControllerTester() {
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

ControllerTester::~ControllerTester() {
    shutdown();
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void ControllerTester::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void ControllerTester::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

AnalogStickState ControllerTester::evaluateStick(std::uint8_t rawX,
                                                 std::uint8_t rawY,
                                                 std::uint8_t centerX,
                                                 std::uint8_t centerY) noexcept {
    AnalogStickState st;
    st.raw_x = rawX;
    st.raw_y = rawY;
    st.norm_x = normalizeAxis8(rawX, centerX);
    st.norm_y = normalizeAxis8(rawY, centerY);
    st.magnitude = std::min(1.0f, std::sqrt((st.norm_x * st.norm_x) + (st.norm_y * st.norm_y)));

    // Drift from factory nominal center (128, 128)
    const float offX = std::abs(static_cast<float>(rawX) - 128.0f) / 127.0f;
    const float offY = std::abs(static_cast<float>(rawY) - 128.0f) / 127.0f;
    const float radialDrift = std::min(1.0f, std::sqrt((offX * offX) + (offY * offY)));
    st.drift_percent  = radialDrift * 100.0f;
    st.drift_detected = (radialDrift >= kDriftWarningThreshold);
    return st;
}

SixaxisState ControllerTester::normalizeSixaxis(std::uint16_t accelX,
                                                std::uint16_t accelY,
                                                std::uint16_t accelZ,
                                                std::uint16_t gyro) noexcept {
    SixaxisState sx;
    sx.raw_accel_x = accelX;
    sx.raw_accel_y = accelY;
    sx.raw_accel_z = accelZ;
    sx.raw_gyro    = gyro;

    // DualShock 3 Sixaxis reports 10-bit values centered near 512 (~113 counts per 1G)
    constexpr float kCountsPerG = 113.0f;
    sx.tilt_x_g     = (static_cast<float>(accelX) - 512.0f) / kCountsPerG;
    sx.tilt_y_g     = (static_cast<float>(accelY) - 512.0f) / kCountsPerG;
    sx.tilt_z_g     = (static_cast<float>(accelZ) - 512.0f) / kCountsPerG;
    sx.gyro_deg_sec = (static_cast<float>(gyro) - 512.0f) * 0.35f;
    return sx;
}

bool ControllerTester::initialize(std::uint32_t maxPorts) {
    if (m_padInitialized) {
        return true;
    }
#ifdef __lv2ppu__
    const u32 clampedPorts = std::clamp<u32>(maxPorts, 1, kMaxPorts);
    if (ioPadInit(clampedPorts) != 0) {
        OMNI_LOG_WARN(kPadTag, "ioPadInit returned non-zero (possibly initialized by SDL2)");
    }
#else
    (void)maxPorts;
#endif
    m_padInitialized = true;
    OMNI_LOG_INFO(kPadTag, "ControllerTester initialized");
    return true;
}

void ControllerTester::shutdown() {
    if (!m_padInitialized) {
        return;
    }
    stopRumble(0);
#ifdef __lv2ppu__
    ioPadEnd();
#endif
    m_padInitialized = false;
}

void ControllerTester::resetStickDriftBaseline() {
    lockMutex();
    if (m_snapshot.connected) {
        m_leftCenterX  = m_snapshot.left_stick.raw_x;
        m_leftCenterY  = m_snapshot.left_stick.raw_y;
        m_rightCenterX = m_snapshot.right_stick.raw_x;
        m_rightCenterY = m_snapshot.right_stick.raw_y;
    } else {
        m_leftCenterX = m_leftCenterY = m_rightCenterX = m_rightCenterY = 128;
    }
    m_maxLeftRestingDrift  = 0.0f;
    m_maxRightRestingDrift = 0.0f;
    unlockMutex();
}

ControllerSnapshot ControllerTester::pollPort(std::uint32_t port) {
    ControllerSnapshot next;
    next.port = port;

#ifdef __lv2ppu__
    padInfo2 padInfo{};
    if (ioPadGetInfo2(&padInfo) == 0 && port < kMaxPorts && (padInfo.port_status[port] & 1U) != 0U) {
        padData data{};
        if (ioPadGetData(port, &data) == 0 && data.len > 0) {
            next.connected = true;

            next.buttons.up       = (data.BTN_UP != 0);
            next.buttons.down     = (data.BTN_DOWN != 0);
            next.buttons.left     = (data.BTN_LEFT != 0);
            next.buttons.right    = (data.BTN_RIGHT != 0);
            next.buttons.cross    = (data.BTN_CROSS != 0);
            next.buttons.circle   = (data.BTN_CIRCLE != 0);
            next.buttons.square   = (data.BTN_SQUARE != 0);
            next.buttons.triangle = (data.BTN_TRIANGLE != 0);
            next.buttons.l1       = (data.BTN_L1 != 0);
            next.buttons.r1       = (data.BTN_R1 != 0);
            next.buttons.l2       = (data.BTN_L2 != 0);
            next.buttons.r2       = (data.BTN_R2 != 0);
            next.buttons.l3       = (data.BTN_L3 != 0);
            next.buttons.r3       = (data.BTN_R3 != 0);
            next.buttons.start    = (data.BTN_START != 0);
            next.buttons.select   = (data.BTN_SELECT != 0);

            next.pressure.up       = static_cast<std::uint8_t>(data.PRE_UP);
            next.pressure.down     = static_cast<std::uint8_t>(data.PRE_DOWN);
            next.pressure.left     = static_cast<std::uint8_t>(data.PRE_LEFT);
            next.pressure.right    = static_cast<std::uint8_t>(data.PRE_RIGHT);
            next.pressure.cross    = static_cast<std::uint8_t>(data.PRE_CROSS);
            next.pressure.circle   = static_cast<std::uint8_t>(data.PRE_CIRCLE);
            next.pressure.square   = static_cast<std::uint8_t>(data.PRE_SQUARE);
            next.pressure.triangle = static_cast<std::uint8_t>(data.PRE_TRIANGLE);
            next.pressure.l1       = static_cast<std::uint8_t>(data.PRE_L1);
            next.pressure.r1       = static_cast<std::uint8_t>(data.PRE_R1);
            next.pressure.l2       = static_cast<std::uint8_t>(data.PRE_L2);
            next.pressure.r2       = static_cast<std::uint8_t>(data.PRE_R2);

            next.left_stick = evaluateStick(
                static_cast<std::uint8_t>(data.ANA_L_H),
                static_cast<std::uint8_t>(data.ANA_L_V),
                m_leftCenterX,
                m_leftCenterY
            );
            next.right_stick = evaluateStick(
                static_cast<std::uint8_t>(data.ANA_R_H),
                static_cast<std::uint8_t>(data.ANA_R_V),
                m_rightCenterX,
                m_rightCenterY
            );
            next.sixaxis = normalizeSixaxis(
                static_cast<std::uint16_t>(data.SENSOR_X),
                static_cast<std::uint16_t>(data.SENSOR_Y),
                static_cast<std::uint16_t>(data.SENSOR_Z),
                static_cast<std::uint16_t>(data.SENSOR_G)
            );
        }
    }
#else
    next.connected = false;
#endif

    bool stateChanged = false;
    {
        lockMutex();
        next.rumble_small_active = m_snapshot.rumble_small_active;
        next.rumble_large_level  = m_snapshot.rumble_large_level;

        if (next.connected) {
            if (next.left_stick.magnitude < 0.25f) {
                m_maxLeftRestingDrift = std::max(m_maxLeftRestingDrift, next.left_stick.drift_percent);
            }
            if (next.right_stick.magnitude < 0.25f) {
                m_maxRightRestingDrift = std::max(m_maxRightRestingDrift, next.right_stick.drift_percent);
            }
        }
        stateChanged = (next.connected != m_snapshot.connected) ||
                       (std::memcmp(&next.buttons, &m_snapshot.buttons, sizeof(ControllerButtons)) != 0);
        m_snapshot = next;
        unlockMutex();
    }

    if (stateChanged) {
        omnilib::core::EventBus::instance().enqueue(
            omnilib::core::EventType::ControllerInputChanged,
            std::make_shared<omnilib::core::StringEventPayload>(
                "port_" + std::to_string(port),
                next.connected ? "INPUT_UPDATED" : "DISCONNECTED"
            )
        );
    }

    return next;
}

ControllerSnapshot ControllerTester::getSnapshot() const {
    lockMutex();
    const ControllerSnapshot copy = m_snapshot;
    unlockMutex();
    return copy;
}

bool ControllerTester::setRumble(std::uint32_t port,
                                 bool smallMotorHighFreq,
                                 std::uint8_t largeMotorSpeed) {
    bool ok = false;
#ifdef __lv2ppu__
    padActParam act{};
    std::memset(&act, 0, sizeof(act));
    act.small_motor = smallMotorHighFreq ? 1U : 0U;
    act.large_motor = largeMotorSpeed;
    ok = (port < kMaxPorts) && (ioPadSetActDirect(port, &act) == 0);
#else
    (void)port;
#endif

    lockMutex();
    m_snapshot.rumble_small_active = smallMotorHighFreq;
    m_snapshot.rumble_large_level  = largeMotorSpeed;
    unlockMutex();

    return ok;
}

void ControllerTester::stopRumble(std::uint32_t port) {
    setRumble(port, false, 0);
}

} // namespace omnilib::hardware
