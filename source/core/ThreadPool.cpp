#include "core/ThreadPool.hpp"
#include "core/Logger.hpp"

#include <algorithm>
#include <cstdio>
#include <stdio.h>

namespace omnilib::core {

ThreadPool::ThreadPool(std::size_t workerCount,
                       std::size_t stackSizeBytes,
                       std::int32_t threadPriority)
    : m_workerCount(std::clamp<std::size_t>(workerCount, 1, kMaxWorkers)),
      m_stackSizeBytes(std::max<std::size_t>(stackSizeBytes, 64ULL * 1024ULL)),
      m_threadPriority(threadPriority) {
#ifdef __lv2ppu__
    sys_mutex_attr_t mutexAttr;
    sysMutexAttrInitialize(mutexAttr);
    mutexAttr.attr_protocol = SYS_MUTEX_PROTOCOL_FIFO;
    mutexAttr.attr_recursive = SYS_MUTEX_ATTR_NOT_RECURSIVE;

    if (sysMutexCreate(&m_mutex, &mutexAttr) == 0) {
        sys_cond_attr_t condAttr;
        sysCondAttrInitialize(condAttr);
        if (sysCondCreate(&m_cond, m_mutex, &condAttr) == 0) {
            m_syncInitialized = true;
        } else {
            sysMutexDestroy(m_mutex);
        }
    }
#endif
}

ThreadPool::~ThreadPool() {
    shutdown();
#ifdef __lv2ppu__
    if (m_syncInitialized) {
        sysCondDestroy(m_cond);
        sysMutexDestroy(m_mutex);
        m_syncInitialized = false;
    }
#endif
}

#ifdef __lv2ppu__
void ThreadPool::ppuThreadEntry(void* arg) {
    auto* workerArg = static_cast<WorkerArg*>(arg);
    if (workerArg != nullptr && workerArg->pool != nullptr) {
        workerArg->pool->workerLoop(workerArg->index);
    }
    sysThreadExit(0);
}
#endif

bool ThreadPool::start() {
#ifdef __lv2ppu__
    if (!m_syncInitialized) {
        OMNI_LOG_ERROR("ThreadPool", "Failed to start: sync primitives not initialized");
        return false;
    }

    sysMutexLock(m_mutex, 0);
    if (m_running) {
        sysMutexUnlock(m_mutex);
        return true;
    }
    m_stopping = false;
    m_running = true;
    m_threads.reserve(m_workerCount);
    m_workerArgs.reserve(m_workerCount);

    for (std::size_t i = 0; i < m_workerCount; ++i) {
        auto arg = std::make_unique<WorkerArg>();
        arg->pool = this;
        arg->index = i;

        char threadName[28]{};
        snprintf(threadName, sizeof(threadName), "omni_worker_%u", static_cast<unsigned int>(i));

        sys_ppu_thread_t tid = 0;
        const s32 ret = sysThreadCreate(
            &tid,
            &ThreadPool::ppuThreadEntry,
            arg.get(),
            static_cast<s32>(m_threadPriority),
            static_cast<u64>(m_stackSizeBytes),
            THREAD_JOINABLE,
            threadName
        );

        if (ret != 0) {
            OMNI_LOG_ERROR("ThreadPool", "sysThreadCreate failed for worker %u (err=0x%08X)",
                           static_cast<unsigned int>(i), static_cast<unsigned int>(ret));
            m_stopping = true;
            sysCondSignalAll(m_cond);
            sysMutexUnlock(m_mutex);
            shutdown();
            return false;
        }

        m_threads.push_back(tid);
        m_workerArgs.push_back(std::move(arg));
    }

    sysMutexUnlock(m_mutex);
#else
    std::unique_lock<std::mutex> lock(m_mutex);
    if (m_running) {
        return true;
    }
    m_stopping = false;
    m_running = true;
    m_threads.reserve(m_workerCount);
    for (std::size_t i = 0; i < m_workerCount; ++i) {
        m_threads.emplace_back([this, i]() {
            workerLoop(i);
        });
    }
#endif

    OMNI_LOG_INFO("ThreadPool", "Started %u worker threads (stack=%u KB)",
                  static_cast<unsigned int>(m_workerCount),
                  static_cast<unsigned int>(m_stackSizeBytes / 1024));
    return true;
}

void ThreadPool::shutdown() {
#ifdef __lv2ppu__
    if (!m_syncInitialized) {
        return;
    }

    sysMutexLock(m_mutex, 0);
    if (!m_running && m_threads.empty()) {
        sysMutexUnlock(m_mutex);
        return;
    }
    m_stopping = true;
    sysCondSignalAll(m_cond);
    std::vector<sys_ppu_thread_t> threadsToJoin;
    threadsToJoin.swap(m_threads);
    sysMutexUnlock(m_mutex);

    for (sys_ppu_thread_t tid : threadsToJoin) {
        u64 retval = 0;
        sysThreadJoin(tid, &retval);
    }

    sysMutexLock(m_mutex, 0);
    m_tasks.clear();
    m_workerArgs.clear();
    m_running = false;
    m_stopping = false;
    sysMutexUnlock(m_mutex);
#else
    std::vector<std::thread> threadsToJoin;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (!m_running && m_threads.empty()) {
            return;
        }
        m_stopping = true;
        m_cond.notify_all();
        threadsToJoin.swap(m_threads);
    }

    for (auto& t : threadsToJoin) {
        if (t.joinable()) {
            t.join();
        }
    }

    std::unique_lock<std::mutex> lock(m_mutex);
    m_tasks.clear();
    m_running = false;
    m_stopping = false;
#endif

    OMNI_LOG_INFO("ThreadPool", "Shutdown completed cleanly");
}

bool ThreadPool::enqueueTask(std::function<void()> task) {
    if (!task) {
        return false;
    }

#ifdef __lv2ppu__
    if (!m_syncInitialized) {
        return false;
    }
    sysMutexLock(m_mutex, 0);
    if (!m_running || m_stopping || m_tasks.size() >= kMaxQueueDepth) {
        sysMutexUnlock(m_mutex);
        OMNI_LOG_WARN("ThreadPool", "Task rejected (running=%d stopping=%d queue=%u)",
                      m_running ? 1 : 0, m_stopping ? 1 : 0,
                      static_cast<unsigned int>(m_tasks.size()));
        return false;
    }
    m_tasks.push_back(std::move(task));
    sysCondSignal(m_cond);
    sysMutexUnlock(m_mutex);
    return true;
#else
    std::unique_lock<std::mutex> lock(m_mutex);
    if (!m_running || m_stopping || m_tasks.size() >= kMaxQueueDepth) {
        return false;
    }
    m_tasks.push_back(std::move(task));
    m_cond.notify_one();
    return true;
#endif
}

bool ThreadPool::enqueueDetached(std::function<void()> task) {
    return enqueueTask(std::move(task));
}

void ThreadPool::workerLoop(std::size_t workerIndex) {
    (void)workerIndex;

    while (true) {
        std::function<void()> task;

#ifdef __lv2ppu__
        sysMutexLock(m_mutex, 0);
        while (!m_stopping && m_tasks.empty()) {
            sysCondWait(m_cond, 0);
        }

        if (m_stopping && m_tasks.empty()) {
            sysMutexUnlock(m_mutex);
            break;
        }

        task = std::move(m_tasks.front());
        m_tasks.pop_front();
        ++m_activeCount;
        sysMutexUnlock(m_mutex);
#else
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cond.wait(lock, [this]() {
                return m_stopping || !m_tasks.empty();
            });

            if (m_stopping && m_tasks.empty()) {
                break;
            }

            task = std::move(m_tasks.front());
            m_tasks.pop_front();
            ++m_activeCount;
        }
#endif

        if (task) {
            try {
                task();
            } catch (const std::exception& ex) {
                OMNI_LOG_ERROR("ThreadPool", "Unhandled exception in worker: %s", ex.what());
            } catch (...) {
                OMNI_LOG_ERROR("ThreadPool", "Unhandled unknown exception in worker");
            }
        }

#ifdef __lv2ppu__
        sysMutexLock(m_mutex, 0);
        if (m_activeCount > 0) {
            --m_activeCount;
        }
        sysMutexUnlock(m_mutex);
#else
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            if (m_activeCount > 0) {
                --m_activeCount;
            }
        }
#endif
    }
}

std::size_t ThreadPool::pendingTasks() const {
#ifdef __lv2ppu__
    if (!m_syncInitialized) {
        return 0;
    }
    sysMutexLock(m_mutex, 0);
    const std::size_t count = m_tasks.size();
    sysMutexUnlock(m_mutex);
    return count;
#else
    std::unique_lock<std::mutex> lock(m_mutex);
    return m_tasks.size();
#endif
}

std::size_t ThreadPool::activeTasks() const {
#ifdef __lv2ppu__
    if (!m_syncInitialized) {
        return 0;
    }
    sysMutexLock(m_mutex, 0);
    const std::size_t count = m_activeCount;
    sysMutexUnlock(m_mutex);
    return count;
#else
    std::unique_lock<std::mutex> lock(m_mutex);
    return m_activeCount;
#endif
}

bool ThreadPool::isRunning() const {
#ifdef __lv2ppu__
    if (!m_syncInitialized) {
        return false;
    }
    sysMutexLock(m_mutex, 0);
    const bool state = m_running;
    sysMutexUnlock(m_mutex);
    return state;
#else
    std::unique_lock<std::mutex> lock(m_mutex);
    return m_running;
#endif
}

} // namespace omnilib::core
