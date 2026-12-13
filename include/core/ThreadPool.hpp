#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#ifdef __lv2ppu__
#include <sys/cond.h>
#include <sys/mutex.h>
#include <sys/thread.h>
#else
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

namespace omnilib::core {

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
        -> std::future<std::invoke_result_t<Fn, Args...>> {
        using ReturnType = std::invoke_result_t<Fn, Args...>;

        auto packaged = std::make_shared<std::packaged_task<ReturnType()>>(
            std::bind(std::forward<Fn>(fn), std::forward<Args>(args)...)
        );
        std::future<ReturnType> result = packaged->get_future();

        enqueueTask([packaged]() {
            (*packaged)();
        });

        return result;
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
