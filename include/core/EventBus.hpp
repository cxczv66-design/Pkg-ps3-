#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef __lv2ppu__
#include <sys/mutex.h>
#else
#include <mutex>
#endif

namespace omnilib::core {

enum class EventType : std::uint16_t {
    SystemStartup = 1,
    SystemShutdownRequested = 2,
    ConfigReloaded = 3,
    ConfigSaved = 4,

    // Store & Repo Events (Module 1)
    RepoSyncStarted = 100,
    RepoSyncCompleted = 101,
    RepoSyncFailed = 102,

    // Download Engine Events (Module 2)
    DownloadQueued = 200,
    DownloadProgress = 201,
    DownloadPaused = 202,
    DownloadCompleted = 203,
    DownloadFailed = 204,

    // FileSystem & Archive Events (Module 3)
    FileOperationStarted = 300,
    FileOperationProgress = 301,
    FileOperationCompleted = 302,

    // Hardware Monitor Events (Module 4)
    HardwareTelemetryUpdated = 400,
    ThermalWarning = 401,
    ControllerInputChanged = 402,
    NetworkStatusChanged = 403,

    // UI & Notification Events (Module 5)
    ToastNotification = 500,
    ThemeChanged = 501,
    LanguageChanged = 502,

    // Network Servers Events (Module 6)
    FtpServerStateChanged = 600,
    HttpServerStateChanged = 601,

    // Backup Events (Module 7)
    BackupStarted = 700,
    BackupCompleted = 701,
    BackupFailed = 702
};

struct EventPayload {
    virtual ~EventPayload() = default;
};

struct StringEventPayload final : public EventPayload {
    std::string message;
    std::string detail;

    StringEventPayload(std::string msg, std::string det = {})
        : message(std::move(msg)), detail(std::move(det)) {}
};

struct ProgressEventPayload final : public EventPayload {
    std::string taskId;
    std::string title;
    std::string stateLabel;
    std::uint64_t bytesDone{0};
    std::uint64_t bytesTotal{0};
    double speedBps{0.0};
    float speedKbps{0.0f};
    float progressPercent{0.0f};
    std::uint32_t etaSeconds{0};
};

struct RepoSyncEventPayload final : public EventPayload {
    std::string repoName;
    std::string repoUrl;
    std::size_t itemCount{0};
    bool fromCache{false};
    std::string errorMessage;
};

struct TelemetryEventPayload final : public EventPayload {
    std::int32_t cellTempC{0};
    std::int32_t rsxTempC{0};
    std::uint8_t fanPercent{0};
    std::uint32_t freeRamKb{0};
};

struct EventMessage {
    EventType type{EventType::SystemStartup};
    std::uint64_t timestampMs{0};
    std::shared_ptr<const EventPayload> payload;
};

class EventBus final {
public:
    using SubscriptionId = std::uint64_t;
    using Handler = std::function<void(const EventMessage&)>;

    static constexpr std::size_t kMaxQueuedEvents = 256;

    class ScopedSubscription final {
    public:
        ScopedSubscription() = default;
        ScopedSubscription(EventBus* bus, EventType type, SubscriptionId id) noexcept
            : m_bus(bus), m_type(type), m_id(id) {}

        ~ScopedSubscription() {
            reset();
        }

        ScopedSubscription(const ScopedSubscription&) = delete;
        ScopedSubscription& operator=(const ScopedSubscription&) = delete;

        ScopedSubscription(ScopedSubscription&& other) noexcept
            : m_bus(other.m_bus), m_type(other.m_type), m_id(other.m_id) {
            other.m_bus = nullptr;
            other.m_id = 0;
        }

        ScopedSubscription& operator=(ScopedSubscription&& other) noexcept {
            if (this != &other) {
                reset();
                m_bus = other.m_bus;
                m_type = other.m_type;
                m_id = other.m_id;
                other.m_bus = nullptr;
                other.m_id = 0;
            }
            return *this;
        }

        void reset() {
            if (m_bus != nullptr && m_id != 0) {
                m_bus->unsubscribe(m_type, m_id);
                m_bus = nullptr;
                m_id = 0;
            }
        }

        SubscriptionId id() const noexcept { return m_id; }

    private:
        EventBus* m_bus{nullptr};
        EventType m_type{EventType::SystemStartup};
        SubscriptionId m_id{0};
    };

    static EventBus& instance() {
        static EventBus bus;
        return bus;
    }

    EventBus(const EventBus&) = delete;
    EventBus& operator=(const EventBus&) = delete;
    EventBus(EventBus&&) = delete;
    EventBus& operator=(EventBus&&) = delete;

    SubscriptionId subscribe(EventType type, Handler handler) {
        if (!handler) {
            return 0;
        }

        lockMutex();
        const SubscriptionId id = m_nextId++;
        const auto key = static_cast<std::uint16_t>(type);
        m_subscribers[key].push_back(ListenerEntry{id, std::move(handler)});
        unlockMutex();
        return id;
    }

    ScopedSubscription subscribeScoped(EventType type, Handler handler) {
        const SubscriptionId id = subscribe(type, std::move(handler));
        return ScopedSubscription(this, type, id);
    }

    void unsubscribe(EventType type, SubscriptionId id) {
        if (id == 0) {
            return;
        }

        lockMutex();
        const auto key = static_cast<std::uint16_t>(type);
        auto it = m_subscribers.find(key);
        if (it != m_subscribers.end()) {
            auto& list = it->second;
            list.erase(
                std::remove_if(list.begin(), list.end(), [id](const ListenerEntry& entry) {
                    return entry.id == id;
                }),
                list.end()
            );
            if (list.empty()) {
                m_subscribers.erase(it);
            }
        }
        unlockMutex();
    }

    void publishImmediate(EventType type, std::shared_ptr<const EventPayload> payload = nullptr) {
        const EventMessage msg{type, 0, std::move(payload)};
        dispatchMessage(msg);
    }

    void enqueue(EventType type, std::shared_ptr<const EventPayload> payload = nullptr) {
        lockMutex();
        if (m_queue.size() >= kMaxQueuedEvents) {
            m_queue.pop_front();
        }
        m_queue.push_back(EventMessage{type, 0, std::move(payload)});
        unlockMutex();
    }

    std::size_t dispatchPending(std::size_t maxEventsPerFrame = 32) {
        std::vector<EventMessage> batch;
        lockMutex();
        const std::size_t count = std::min(maxEventsPerFrame, m_queue.size());
        batch.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            batch.push_back(std::move(m_queue.front()));
            m_queue.pop_front();
        }
        unlockMutex();

        for (const auto& msg : batch) {
            dispatchMessage(msg);
        }
        return batch.size();
    }

    void clearPending() {
        lockMutex();
        m_queue.clear();
        unlockMutex();
    }

    std::size_t subscriberCount(EventType type) const {
        lockMutex();
        const auto it = m_subscribers.find(static_cast<std::uint16_t>(type));
        const std::size_t count = (it != m_subscribers.end()) ? it->second.size() : 0;
        unlockMutex();
        return count;
    }

private:
    struct ListenerEntry {
        SubscriptionId id{0};
        Handler callback;
    };

    EventBus() {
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

    ~EventBus() {
        clearPending();
        lockMutex();
        m_subscribers.clear();
        unlockMutex();
#ifdef __lv2ppu__
        if (m_mutexCreated) {
            sysMutexDestroy(m_mutex);
            m_mutexCreated = false;
        }
#endif
    }

    void dispatchMessage(const EventMessage& msg) {
        std::vector<Handler> snapshot;
        lockMutex();
        const auto it = m_subscribers.find(static_cast<std::uint16_t>(msg.type));
        if (it != m_subscribers.end()) {
            snapshot.reserve(it->second.size());
            for (const auto& entry : it->second) {
                snapshot.push_back(entry.callback);
            }
        }
        unlockMutex();

        for (const auto& callback : snapshot) {
            if (callback) {
                callback(msg);
            }
        }
    }

    void lockMutex() const {
#ifdef __lv2ppu__
        if (m_mutexCreated) {
            sysMutexLock(m_mutex, 0);
        }
#else
        m_mutex.lock();
#endif
    }

    void unlockMutex() const {
#ifdef __lv2ppu__
        if (m_mutexCreated) {
            sysMutexUnlock(m_mutex);
        }
#else
        m_mutex.unlock();
#endif
    }

#ifdef __lv2ppu__
    mutable sys_mutex_t m_mutex{};
    bool m_mutexCreated{false};
#else
    mutable std::mutex m_mutex;
#endif

    SubscriptionId m_nextId{1};
    std::unordered_map<std::uint16_t, std::vector<ListenerEntry>> m_subscribers;
    std::deque<EventMessage> m_queue;
};

} // namespace omnilib::core
