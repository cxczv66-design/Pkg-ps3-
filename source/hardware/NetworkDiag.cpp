#include "hardware/NetworkDiag.hpp"
#include "core/ConfigManager.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <cstdio>
#include <memory>

#ifdef __lv2ppu__
#include <net/netctl.h>
#endif

namespace omnilib::hardware {

namespace {

constexpr const char* kNetDiagTag = "NetworkDiag";

size_t discardBodyCallback(void* ptr, size_t size, size_t nmemb, void* userdata) {
    (void)ptr;
    (void)userdata;
    return size * nmemb;
}

} // namespace

NetworkDiag::NetworkDiag() {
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

NetworkDiag::~NetworkDiag() {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexDestroy(m_mutex);
        m_mutexCreated = false;
    }
#endif
}

void NetworkDiag::lockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexLock(m_mutex, 0);
    }
#else
    m_mutex.lock();
#endif
}

void NetworkDiag::unlockMutex() const {
#ifdef __lv2ppu__
    if (m_mutexCreated) {
        sysMutexUnlock(m_mutex);
    }
#else
    m_mutex.unlock();
#endif
}

std::string NetworkDiag::normalizeProbeUrl(const std::string& targetUrlOrIp) {
    if (targetUrlOrIp.empty()) {
        return {};
    }
    if (targetUrlOrIp.rfind("http://", 0) == 0 || targetUrlOrIp.rfind("https://", 0) == 0) {
        return targetUrlOrIp;
    }
    return "http://" + targetUrlOrIp;
}

NetworkInfoSnapshot NetworkDiag::inspectNetwork() {
    NetworkInfoSnapshot next;

#ifdef __lv2ppu__
    s32 state = 0;
    if (netCtlGetState(&state) == 0 && state == NET_CTL_STATE_IPObtained) {
        next.connected = true;

        union net_ctl_info info{};
        if (netCtlGetInfo(NET_CTL_INFO_DEVICE, &info) == 0) {
            if (info.device == NET_CTL_DEVICE_WIRELESS) {
                next.link_type  = NetworkLinkType::WiFi;
                next.link_label = "Wi-Fi";
            } else {
                next.link_type  = NetworkLinkType::Ethernet;
                next.link_label = "Ethernet";
            }
        }
        if (netCtlGetInfo(NET_CTL_INFO_IP_ADDRESS, &info) == 0) {
            next.ip_address = info.ip_address;
        }
        if (netCtlGetInfo(NET_CTL_INFO_NETMASK, &info) == 0) {
            next.netmask = info.netmask;
        }
        if (netCtlGetInfo(NET_CTL_INFO_DEFAULT_ROUTE, &info) == 0) {
            next.gateway = info.default_route;
        }
        if (netCtlGetInfo(NET_CTL_INFO_PRIMARY_DNS, &info) == 0) {
            next.primary_dns = info.primary_dns;
        }
        if (next.link_type == NetworkLinkType::WiFi) {
            if (netCtlGetInfo(NET_CTL_INFO_SSID, &info) == 0) {
                next.ssid = info.ssid;
            }
            if (netCtlGetInfo(NET_CTL_INFO_RSSI, &info) == 0) {
                next.rssi_percent = static_cast<std::uint8_t>(std::min<unsigned int>(info.rssi, 100U));
            }
        }
        if (netCtlGetInfo(NET_CTL_INFO_ETHER_ADDR, &info) == 0) {
            char macBuf[24]{};
            std::snprintf(
                macBuf,
                sizeof(macBuf),
                "%02X:%02X:%02X:%02X:%02X:%02X",
                info.ether_addr.data[0],
                info.ether_addr.data[1],
                info.ether_addr.data[2],
                info.ether_addr.data[3],
                info.ether_addr.data[4],
                info.ether_addr.data[5]
            );
            next.mac_address = macBuf;
        }
    }
#endif

    {
        lockMutex();
        next.last_latency_ms  = m_snapshot.last_latency_ms;
        next.last_ping_target = m_snapshot.last_ping_target;
        m_snapshot = next;
        unlockMutex();
    }

    omnilib::core::EventBus::instance().enqueue(
        omnilib::core::EventType::NetworkStatusChanged,
        std::make_shared<omnilib::core::StringEventPayload>(
            next.link_label,
            next.connected ? next.ip_address : "Disconnected"
        )
    );

    return next;
}

NetworkInfoSnapshot NetworkDiag::getSnapshot() const {
    lockMutex();
    const NetworkInfoSnapshot copy = m_snapshot;
    unlockMutex();
    return copy;
}

LatencyResult NetworkDiag::measureLatency(const std::string& targetUrlOrIp, std::uint32_t timeoutMs) {
    LatencyResult res;
    res.target = targetUrlOrIp;

    const std::string url = normalizeProbeUrl(targetUrlOrIp);
    if (url.empty()) {
        res.error_message = "Empty probe target";
        return res;
    }

    CURL* curl = curl_easy_init();
    if (curl == nullptr) {
        res.error_message = "curl_easy_init failed";
        return res;
    }

    const auto proxy = omnilib::core::ConfigManager::instance().getProxyConfig();
    if (proxy.enabled && !proxy.host.empty()) {
        const std::string proxyAddr = proxy.host + ":" + std::to_string(proxy.port);
        curl_easy_setopt(curl, CURLOPT_PROXY, proxyAddr.c_str());
    }

    const long safeTimeout = static_cast<long>(std::clamp<std::uint32_t>(timeoutMs, 500U, 15000U));
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discardBodyCallback);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, safeTimeout);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, safeTimeout);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    const CURLcode rc = curl_easy_perform(curl);
    double connectSec = 0.0;
    double totalSec   = 0.0;
    long statusCode   = 0;
    curl_easy_getinfo(curl, CURLINFO_CONNECT_TIME, &connectSec);
    curl_easy_getinfo(curl, CURLINFO_TOTAL_TIME, &totalSec);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &statusCode);

    if (rc == CURLE_OK || statusCode > 0) {
        res.reachable   = true;
        res.connect_ms  = connectSec * 1000.0;
        res.total_ms    = totalSec * 1000.0;
        res.http_status = statusCode;
    } else {
        res.error_message = curl_easy_strerror(rc);
    }

    curl_easy_cleanup(curl);

    {
        lockMutex();
        m_snapshot.last_latency_ms  = res.reachable ? res.connect_ms : -1.0;
        m_snapshot.last_ping_target = targetUrlOrIp;
        unlockMutex();
    }

    OMNI_LOG_INFO(kNetDiagTag, "Latency probe %s -> reachable=%s connect=%.1fms status=%ld",
                  targetUrlOrIp.c_str(), res.reachable ? "yes" : "no", res.connect_ms, res.http_status);
    return res;
}

std::future<LatencyResult> NetworkDiag::measureLatencyAsync(omnilib::core::ThreadPool& pool,
                                                            const std::string& targetUrlOrIp,
                                                            std::uint32_t timeoutMs) {
    return pool.submit([this, targetUrlOrIp, timeoutMs]() {
        return measureLatency(targetUrlOrIp, timeoutMs);
    });
}

} // namespace omnilib::hardware
