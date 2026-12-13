#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace omnilib::hardware {

enum class PowerAction : std::uint8_t {
    ReturnToXmb = 0,
    SoftReboot  = 1,
    HardReboot  = 2,
    Shutdown    = 3
};

struct PowerActionResult {
    bool executed{false};
    bool user_confirmed{false};
    PowerAction action{PowerAction::ReturnToXmb};
    std::string backend_used;
    std::string message;
};

class PowerManager final {
public:
    using PreShutdownCallback = std::function<void()>;

    PowerManager() = default;
    ~PowerManager() = default;

    PowerManager(const PowerManager&) = delete;
    PowerManager& operator=(const PowerManager&) = delete;

    // Executes clean shutdown sequence: cleanup hook -> ConfigManager::save -> Logger::flush -> power action.
    // Refuses execution if userConfirmed == false.
    PowerActionResult executePowerAction(PowerAction action,
                                           bool userConfirmed,
                                           PreShutdownCallback cleanupHook = nullptr);

    static const char* actionToString(PowerAction action) noexcept;

private:
    static bool isHenEnvironment() noexcept;
    static bool invokeLv2ShutdownSyscall(std::uint16_t modeFlags) noexcept;
    static bool invokeWebManPowerCommand(const char* endpointPath);
};

} // namespace omnilib::hardware
