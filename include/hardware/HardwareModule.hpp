#pragma once

#include "hardware/ThermalManager.hpp"
#include "hardware/SystemAnalyzer.hpp"
#include "hardware/ControllerTester.hpp"
#include "hardware/NetworkDiag.hpp"
#include "hardware/PowerManager.hpp"

// Phase 4 Complete: Module 4 — Thermal/Fan Control, RAM/Storage Analyzer, DualShock 3, Network Diag, Power
namespace omnilib::hardware {
struct ModuleDescriptor {
    static constexpr const char* kName = "Hardware Monitor";
    static constexpr int kImplementedFeatures = 8;
};
} // namespace omnilib::hardware
