#pragma once

#include "core/ThreadPool.hpp"

#include <cstdint>
#include <future>
#include <string>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::hardware {

enum class NetworkLinkType : std::uint8_t {
    Disconnected = 0,
    Ethernet     = 1,
    WiFi         = 2
};

struct NetworkInfoSnapshot {
    bool connected{false};
    NetworkLinkType link_type{NetworkLinkType::Disconnected};
    std::string link_label{"Disconnected"};
    std::string ip_address{"0.0.0.0"};
    std::string netmask{"0.0.0.0"};
    std::string gateway{"0.0.0.0"};
    std::string primary_dns{"0.0.0.0"};
    std::string ssid;
    std::uint8_t rssi_percent{0};
    std::string mac_address{"00:00:00:00:00:00"};
    double last_latency_ms{-1.0};
    std::string last_ping_target;
};

struct LatencyResult {
    bool reachable{false};
    std::string target;
    double connect_ms{0.0};
    double total_ms{0.0};
    long http_status{0};
    std::string error_message;
};

class NetworkDiag final {
public:
    NetworkDiag();
    ~NetworkDiag();

    NetworkDiag(const NetworkDiag&) = delete;
    NetworkDiag& operator=(const NetworkDiag&) = delete;
    NetworkDiag(NetworkDiag&&) = delete;
    NetworkDiag& operator=(NetworkDiag&&) = delete;

    NetworkInfoSnapshot inspectNetwork();
    NetworkInfoSnapshot getSnapshot() const;

    LatencyResult measureLatency(const std::string& targetUrlOrIp, std::uint32_t timeoutMs = 3000);
    std::future<LatencyResult> measureLatencyAsync(omnilib::core::ThreadPool& pool,
                                                   const std::string& targetUrlOrIp,
                                                   std::uint32_t timeoutMs = 3000);

    static std::string normalizeProbeUrl(const std::string& targetUrlOrIp);

private:
    void lockMutex() const;
    void unlockMutex() const;

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    NetworkInfoSnapshot m_snapshot;
};

} // namespace omnilib::hardware
