#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <unistd.h>
#include <utility>
#include <vector>

#ifdef __lv2ppu__
#include <ppu-lv2.h>
#include <lv2/syscall.h>
#include <sys/cond.h>
#include <sys/mutex.h>
#include <sys/thread.h>
#else
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

namespace omnilib::core {

template <typename T>
struct TaskSharedState {
    std::atomic<bool> ready{false};
    T value{};
};

template <>
struct TaskSharedState<void> {
    std::atomic<bool> ready{false};
};

template <typename T>
class TaskFuture {
public:
    TaskFuture() = default;
    explicit TaskFuture(std::shared_ptr<TaskSharedState<T>> state)
        : m_state(std::move(state)) {}

    bool valid() const noexcept {
        return static_cast<bool>(m_state);
    }

    bool isReady() const noexcept {
        return m_state && m_state->ready.load(std::memory_order_acquire);
    }

    void wait() const {
        if (!m_state) {
            return;
        }
        while (!m_state->ready.load(std::memory_order_acquire)) {
#ifdef __lv2ppu__
            sysThreadYield();
            usleep(1000);
#else
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
#endif
        }
    }

    T get() {
        wait();
        if constexpr (!std::is_void_v<T>) {
            return std::move(m_state->value);
        }
    }

private:
    std::shared_ptr<TaskSharedState<T>> m_state;
};

class ThreadPool final {
public:
    static constexpr std::size_t kDefaultWorkers   = 3;
    static constexpr std::size_t kMaxWorkers       = 6;
    static constexpr std::size_t kDefaultStackSize = 128ULL * 1024ULL; // 128 KB per PPU worker thread
    static constexpr std::int32_t kDefaultPriority = 1500;
    static constexpr std::size_t kMaxQueueDepth    = 256;

    explicit ThreadPool(std::size_t workerCount = kDefaultWorkers,
                        std::size_t stackSizeBytes = kDefaultStackSize,
                        std::int32_t threadPriority = kDefaultPriority);
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;
    ThreadPool(ThreadPool&&) = delete;
    ThreadPool& operator=(ThreadPool&&) = delete;

    bool start();
    void shutdown();

    template <typename Fn, typename... Args>
    auto submit(Fn&& fn, Args&&... args)
        -> TaskFuture<std::invoke_result_t<Fn, Args...>> {
        using ReturnType = std::invoke_result_t<Fn, Args...>;

        auto state = std::make_shared<TaskSharedState<ReturnType>>();
        auto bound = std::bind(std::forward<Fn>(fn), std::forward<Args>(args)...);

        enqueueTask([state, bound = std::move(bound)]() mutable {
            if constexpr (std::is_void_v<ReturnType>) {
                bound();
            } else {
                state->value = bound();
            }
            state->ready.store(true, std::memory_order_release);
        });

        return TaskFuture<ReturnType>(state);
    }

    bool enqueueDetached(std::function<void()> task);

    std::size_t workerCount() const noexcept { return m_workerCount; }
    std::size_t pendingTasks() const;
    std::size_t activeTasks() const;
    bool isRunning() const;

private:
    bool enqueueTask(std::function<void()> task);
    void workerLoop(std::size_t workerIndex);

#ifdef __lv2ppu__
    struct WorkerArg {
        ThreadPool* pool{nullptr};
        std::size_t index{0};
    };
    static void ppuThreadEntry(void* arg);

    mutable sys_mutex_t m_mutex{};
    sys_cond_t m_cond{};
    bool m_syncInitialized{false};
    std::vector<sys_ppu_thread_t> m_threads;
    std::vector<std::unique_ptr<WorkerArg>> m_workerArgs;
#else
    mutable std::mutex m_mutex;
    std::condition_variable m_cond;
    std::vector<std::thread> m_threads;
#endif

    std::size_t m_workerCount{kDefaultWorkers};
    std::size_t m_stackSizeBytes{kDefaultStackSize};
    std::int32_t m_threadPriority{kDefaultPriority};
    std::deque<std::function<void()>> m_tasks;
    std::size_t m_activeCount{0};
    bool m_running{false};
    bool m_stopping{false};
};

} // namespace omnilib::core
