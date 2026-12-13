#include "backup/BackupModule.hpp"
#include "core/ConfigManager.hpp"
#include "core/EventBus.hpp"
#include "core/Logger.hpp"
#include "core/ThreadPool.hpp"
#include "fs/FileManager.hpp"
#include "hardware/ControllerTester.hpp"
#include "hardware/NetworkDiag.hpp"
#include "hardware/PowerManager.hpp"
#include "hardware/SystemAnalyzer.hpp"
#include "hardware/ThermalManager.hpp"
#include "network/NetworkModule.hpp"
#include "store/RepoManager.hpp"
#include "ui/UiModule.hpp"

#include <atomic>
#include <cstdint>
#include <ctime>
#include <memory>
#include <string>

#include <SDL2/SDL.h>
#include <curl/curl.h>

#ifdef __lv2ppu__
#include <net/net.h>
#include <net/netctl.h>
#include <sys/memory.h>
#include <sys/process.h>
#include <sys/systime.h>
#include <sysmodule/sysmodule.h>
#include <sysutil/sysutil.h>
#include <unistd.h>
#endif

namespace {

constexpr const char* kAppTag     = "Main";
constexpr const char* kAppTitle   = "OmniLib XMB Pro (OMNI00001)";
constexpr int kTargetWidth        = 1280;
constexpr int kTargetHeight       = 720;
constexpr std::uint32_t kFrameMs  = 16; // ~60 FPS pacing

struct RuntimeContext {
    std::atomic<bool> running{true};
    std::atomic<bool> xmbMenuOpen{false};
    bool netInitialized{false};
    bool netCtlInitialized{false};
    bool curlInitialized{false};
    bool sysModulesLoaded{false};
    bool sdlInitialized{false};
    SDL_Window* window{nullptr};
    SDL_Renderer* renderer{nullptr};
    std::unique_ptr<omnilib::core::ThreadPool> threadPool;
    std::unique_ptr<omnilib::store::RepoManager> repoManager;
    std::unique_ptr<omnilib::network::DownloadManager> downloadManager;
    std::unique_ptr<omnilib::network::FtpServer> ftpServer;
    std::unique_ptr<omnilib::network::HttpServer> httpServer;
    std::unique_ptr<omnilib::network::FeedManager> feedManager;
    std::unique_ptr<omnilib::fs::FileManager> fileManager;
    std::unique_ptr<omnilib::hardware::ThermalManager> thermalManager;
    std::unique_ptr<omnilib::hardware::SystemAnalyzer> systemAnalyzer;
    std::unique_ptr<omnilib::hardware::ControllerTester> controllerTester;
    std::unique_ptr<omnilib::hardware::NetworkDiag> networkDiag;
    std::unique_ptr<omnilib::hardware::PowerManager> powerManager;
    std::unique_ptr<omnilib::backup::BackupManager> backupManager;
    std::unique_ptr<omnilib::backup::GameVerifier> gameVerifier;
    std::unique_ptr<omnilib::backup::ReportExporter> reportExporter;
    std::unique_ptr<omnilib::ui::ThemeEngine> themeEngine;
    std::unique_ptr<omnilib::ui::TextureCache> textureCache;
    std::unique_ptr<omnilib::ui::SoundEngine> soundEngine;
    std::unique_ptr<omnilib::ui::SystemOSK> osk;
    std::unique_ptr<omnilib::ui::Renderer> uiRenderer;
    std::unique_ptr<omnilib::ui::UIManager> uiManager;
};

#ifdef __lv2ppu__
SYS_PROCESS_PARAM(1001, 0x100000); // Priority 1001, 1 MB primary stack for PPU main thread

void onSysUtilEvent(u64 status, u64 param, void* userdata) {
    (void)param;
    auto* ctx = static_cast<RuntimeContext*>(userdata);
    if (ctx == nullptr) {
        return;
    }

    switch (status) {
        case SYSUTIL_EXIT_GAME:
            OMNI_LOG_INFO(kAppTag, "SYSUTIL_EXIT_GAME received; initiating safe shutdown");
            ctx->running.store(false, std::memory_order_release);
            omnilib::core::EventBus::instance().enqueue(
                omnilib::core::EventType::SystemShutdownRequested
            );
            break;

        case SYSUTIL_MENU_OPEN:
            ctx->xmbMenuOpen.store(true, std::memory_order_release);
            OMNI_LOG_DEBUG(kAppTag, "In-game XMB menu opened");
            break;

        case SYSUTIL_MENU_CLOSE:
            ctx->xmbMenuOpen.store(false, std::memory_order_release);
            OMNI_LOG_DEBUG(kAppTag, "In-game XMB menu closed");
            break;

        default:
            break;
    }
}
#endif

bool initializePs3Subsystems(RuntimeContext& ctx) {
#ifdef __lv2ppu__
    if (sysModuleLoad(SYSMODULE_FS) != 0) {
        return false;
    }
    if (sysModuleLoad(SYSMODULE_NET) != 0) {
        sysModuleUnload(SYSMODULE_FS);
        return false;
    }
    if (sysModuleLoad(SYSMODULE_PNGDEC) != 0) {
        sysModuleUnload(SYSMODULE_NET);
        sysModuleUnload(SYSMODULE_FS);
        return false;
    }
    if (sysModuleLoad(SYSMODULE_JPGDEC) != 0) {
        sysModuleUnload(SYSMODULE_PNGDEC);
        sysModuleUnload(SYSMODULE_NET);
        sysModuleUnload(SYSMODULE_FS);
        return false;
    }
    ctx.sysModulesLoaded = true;

    if (netInitialize() == 0) {
        ctx.netInitialized = true;
        if (netCtlInit() == 0) {
            ctx.netCtlInitialized = true;
        }
    }

    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, &onSysUtilEvent, &ctx);
#else
    (void)ctx;
#endif
    return true;
}

void shutdownPs3Subsystems(RuntimeContext& ctx) {
#ifdef __lv2ppu__
    sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);

    if (ctx.netCtlInitialized) {
        netCtlTerm();
        ctx.netCtlInitialized = false;
    }
    if (ctx.netInitialized) {
        netDeinitialize();
        ctx.netInitialized = false;
    }
    if (ctx.sysModulesLoaded) {
        sysModuleUnload(SYSMODULE_JPGDEC);
        sysModuleUnload(SYSMODULE_PNGDEC);
        sysModuleUnload(SYSMODULE_NET);
        sysModuleUnload(SYSMODULE_FS);
        ctx.sysModulesLoaded = false;
    }
#else
    (void)ctx;
#endif
}

bool initializeVideo(RuntimeContext& ctx) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        OMNI_LOG_FATAL(kAppTag, "SDL_Init failed: %s", SDL_GetError());
        return false;
    }
    ctx.sdlInitialized = true;

    ctx.window = SDL_CreateWindow(
        kAppTitle,
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        kTargetWidth,
        kTargetHeight,
        SDL_WINDOW_SHOWN
    );
    if (ctx.window == nullptr) {
        OMNI_LOG_FATAL(kAppTag, "SDL_CreateWindow failed: %s", SDL_GetError());
        return false;
    }

    ctx.renderer = SDL_CreateRenderer(
        ctx.window,
        -1,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC
    );
    if (ctx.renderer == nullptr) {
        ctx.renderer = SDL_CreateRenderer(ctx.window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (ctx.renderer == nullptr) {
        OMNI_LOG_FATAL(kAppTag, "SDL_CreateRenderer failed: %s", SDL_GetError());
        return false;
    }

    SDL_SetRenderDrawBlendMode(ctx.renderer, SDL_BLENDMODE_BLEND);
    OMNI_LOG_INFO(kAppTag, "Video initialized (%dx%d)", kTargetWidth, kTargetHeight);
    return true;
}

void shutdownVideo(RuntimeContext& ctx) {
    if (ctx.renderer != nullptr) {
        SDL_DestroyRenderer(ctx.renderer);
        ctx.renderer = nullptr;
    }
    if (ctx.window != nullptr) {
        SDL_DestroyWindow(ctx.window);
        ctx.window = nullptr;
    }
    if (ctx.sdlInitialized) {
        SDL_Quit();
        ctx.sdlInitialized = false;
    }
}

} // namespace

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    RuntimeContext ctx;

    if (!initializePs3Subsystems(ctx)) {
        return 1;
    }

    auto& logger = omnilib::core::Logger::instance();
    logger.initialize(omnilib::core::Logger::kDefaultLogPath, omnilib::core::LogLevel::Debug);
    OMNI_LOG_INFO(kAppTag, "Booting %s", kAppTitle);

    auto& config = omnilib::core::ConfigManager::instance();
    config.initialize(omnilib::core::ConfigManager::kDefaultConfigPath);
    const omnilib::core::AppConfig snapshot = config.getSnapshot();

    auto& eventBus = omnilib::core::EventBus::instance();
    auto shutdownSub = eventBus.subscribeScoped(
        omnilib::core::EventType::SystemShutdownRequested,
        [&ctx](const omnilib::core::EventMessage&) {
            ctx.running.store(false, std::memory_order_release);
        }
    );

    if (curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK) {
        ctx.curlInitialized = true;
    } else {
        OMNI_LOG_WARN(kAppTag, "curl_global_init failed; HTTP operations may be degraded");
    }

    // Ensure sufficient worker threads for background FTP/HTTP + ThermalMonitor + DownloadManager + Sync
    const std::uint8_t workerCount = (snapshot.workerThreads < 5) ? 5 : snapshot.workerThreads;
    ctx.threadPool = std::make_unique<omnilib::core::ThreadPool>(workerCount);
    if (!ctx.threadPool->start()) {
        OMNI_LOG_FATAL(kAppTag, "ThreadPool failed to start");
        if (ctx.curlInitialized) {
            curl_global_cleanup();
            ctx.curlInitialized = false;
        }
        shutdownSub.reset();
        logger.shutdown();
        shutdownPs3Subsystems(ctx);
        return 1;
    }

    ctx.repoManager = std::make_unique<omnilib::store::RepoManager>();
    ctx.repoManager->initialize("/dev_hdd0/game/OMNI00001/USRDIR", "/dev_hdd0/game");

    ctx.downloadManager = std::make_unique<omnilib::network::DownloadManager>(*ctx.threadPool);

    ctx.fileManager = std::make_unique<omnilib::fs::FileManager>();
    ctx.fileManager->initialize("/dev_hdd0", "/dev_usb000");

    ctx.thermalManager = std::make_unique<omnilib::hardware::ThermalManager>();
    ctx.thermalManager->initialize();
    ctx.thermalManager->startMonitoring(*ctx.threadPool);

    ctx.systemAnalyzer = std::make_unique<omnilib::hardware::SystemAnalyzer>();
    ctx.controllerTester = std::make_unique<omnilib::hardware::ControllerTester>();
    ctx.controllerTester->initialize();

    ctx.networkDiag = std::make_unique<omnilib::hardware::NetworkDiag>();
    const auto netInfo = ctx.networkDiag->inspectNetwork();
    ctx.powerManager = std::make_unique<omnilib::hardware::PowerManager>();

    ctx.feedManager = std::make_unique<omnilib::network::FeedManager>();
    ctx.feedManager->initialize("/dev_hdd0/game/OMNI00001/USRDIR");

    ctx.ftpServer = std::make_unique<omnilib::network::FtpServer>();
    ctx.ftpServer->setAdvertiseIp(netInfo.ip_address);
    if (snapshot.ftpAutoStart) {
        ctx.ftpServer->start(*ctx.threadPool, snapshot.ftpPort);
    }

    ctx.httpServer = std::make_unique<omnilib::network::HttpServer>();
    omnilib::network::HttpTelemetryRefs httpRefs;
    httpRefs.thermalManager = ctx.thermalManager.get();
    httpRefs.systemAnalyzer = ctx.systemAnalyzer.get();
    httpRefs.downloadManager = ctx.downloadManager.get();
    httpRefs.fileManager = ctx.fileManager.get();
    httpRefs.uploadDir = snapshot.downloadDir;
    ctx.httpServer->setTelemetryRefs(httpRefs);
    if (snapshot.httpAutoStart) {
        ctx.httpServer->start(*ctx.threadPool, snapshot.httpPort);
    }

    ctx.backupManager = std::make_unique<omnilib::backup::BackupManager>();
    ctx.backupManager->initialize("/dev_hdd0/home", "/dev_usb000/OMNI_BACKUP");

    ctx.gameVerifier = std::make_unique<omnilib::backup::GameVerifier>();
    ctx.gameVerifier->initialize("/dev_hdd0/GAMES", "/dev_hdd0/PS3ISO", snapshot.downloadDir);

    ctx.reportExporter = std::make_unique<omnilib::backup::ReportExporter>();

    auto downloadDoneSub = eventBus.subscribeScoped(
        omnilib::core::EventType::DownloadCompleted,
        [&ctx](const omnilib::core::EventMessage& msg) {
            if (msg.type != omnilib::core::EventType::DownloadCompleted || !msg.payload) {
                return;
            }
            const auto payload = std::static_pointer_cast<const omnilib::core::ProgressEventPayload>(msg.payload);
            if (!payload || !ctx.repoManager || !ctx.downloadManager) {
                return;
            }
            omnilib::network::DownloadTask task;
            if (ctx.downloadManager->getTaskSnapshot(payload->taskId, task)) {
                omnilib::store::DownloadHistoryEntry hist;
                hist.item_id      = task.item_id;
                hist.title        = task.title;
                hist.title_id     = task.title_id;
                hist.version      = task.version;
                hist.file_path    = task.destination_path;
                hist.size_bytes   = task.bytes_downloaded;
                hist.completed_at = task.completed_at;
                hist.success      = true;
                ctx.repoManager->recordHistory(hist);
            }
        }
    );

    if (!initializeVideo(ctx)) {
        downloadDoneSub.reset();
        ctx.thermalManager->shutdown();
        ctx.controllerTester->shutdown();
        ctx.downloadManager->shutdown();
        ctx.downloadManager.reset();
        ctx.repoManager.reset();
        ctx.threadPool->shutdown();
        ctx.threadPool.reset();
        if (ctx.curlInitialized) {
            curl_global_cleanup();
            ctx.curlInitialized = false;
        }
        shutdownSub.reset();
        logger.shutdown();
        shutdownPs3Subsystems(ctx);
        return 1;
    }

    ctx.themeEngine = std::make_unique<omnilib::ui::ThemeEngine>();
    ctx.themeEngine->initialize();

    ctx.textureCache = std::make_unique<omnilib::ui::TextureCache>();
    ctx.textureCache->initialize();

    ctx.soundEngine = std::make_unique<omnilib::ui::SoundEngine>();
    ctx.soundEngine->initialize();

    ctx.osk = std::make_unique<omnilib::ui::SystemOSK>();

    ctx.uiRenderer = std::make_unique<omnilib::ui::Renderer>();
    ctx.uiRenderer->initialize(ctx.window, ctx.renderer);

    ctx.uiManager = std::make_unique<omnilib::ui::UIManager>();
    omnilib::ui::UiSubsystemRefs uiRefs;
    uiRefs.threadPool       = ctx.threadPool.get();
    uiRefs.repoManager      = ctx.repoManager.get();
    uiRefs.downloadManager  = ctx.downloadManager.get();
    uiRefs.fileManager      = ctx.fileManager.get();
    uiRefs.thermalManager   = ctx.thermalManager.get();
    uiRefs.systemAnalyzer   = ctx.systemAnalyzer.get();
    uiRefs.controllerTester = ctx.controllerTester.get();
    uiRefs.networkDiag      = ctx.networkDiag.get();
    uiRefs.powerManager     = ctx.powerManager.get();
    uiRefs.renderer         = ctx.uiRenderer.get();
    uiRefs.themeEngine      = ctx.themeEngine.get();
    uiRefs.textureCache     = ctx.textureCache.get();
    uiRefs.osk              = ctx.osk.get();
    uiRefs.soundEngine      = ctx.soundEngine.get();
    uiRefs.onExitRequested  = [&ctx]() {
        ctx.running.store(false, std::memory_order_release);
    };
    ctx.uiManager->initialize(uiRefs);

    eventBus.publishImmediate(
        omnilib::core::EventType::SystemStartup,
        std::make_shared<omnilib::core::StringEventPayload>(kAppTitle, snapshot.language)
    );

    // Kick off non-blocking background catalog & RSS feed sync during startup
    auto syncFuture = ctx.repoManager->syncAllReposAsync(*ctx.threadPool);
    (void)syncFuture;
    auto feedFuture = ctx.feedManager->fetchAllAsync(*ctx.threadPool);
    (void)feedFuture;

    std::uint32_t lastTicksMs = SDL_GetTicks();
    SDL_Event sdlEvent{};
    while (ctx.running.load(std::memory_order_acquire)) {
        const std::uint32_t frameStartMs = SDL_GetTicks();
        const float deltaSec = static_cast<float>(frameStartMs - lastTicksMs) / 1000.0f;
        lastTicksMs = frameStartMs;

#ifdef __lv2ppu__
        sysUtilCheckCallback();
#endif

        while (SDL_PollEvent(&sdlEvent) != 0) {
            if (sdlEvent.type == SDL_QUIT) {
                ctx.running.store(false, std::memory_order_release);
            } else if (sdlEvent.type == SDL_CONTROLLERBUTTONDOWN &&
                       sdlEvent.cbutton.button == SDL_CONTROLLER_BUTTON_START &&
                       SDL_GameControllerGetButton(nullptr, SDL_CONTROLLER_BUTTON_BACK) == 1) {
                ctx.running.store(false, std::memory_order_release);
            } else if (ctx.uiManager) {
                ctx.uiManager->handleSdlEvent(sdlEvent);
            }
        }

        // Dispatch queued cross-module events on the main UI thread
        eventBus.dispatchPending(32);

        if (ctx.uiManager) {
            ctx.uiManager->update(deltaSec);
            if (!ctx.xmbMenuOpen.load(std::memory_order_acquire)) {
                ctx.uiManager->render(deltaSec);
            }
        }

        const std::uint32_t elapsedMs = SDL_GetTicks() - frameStartMs;
        if (elapsedMs < kFrameMs) {
            SDL_Delay(kFrameMs - elapsedMs);
        }
    }

    OMNI_LOG_INFO(kAppTag, "Shutting down OmniLib XMB Pro...");

    config.save();

    // Destroy Main-Thread SDL textures/fonts/audio before SDL_DestroyRenderer
    if (ctx.uiManager) {
        ctx.uiManager->shutdown();
        ctx.uiManager.reset();
    }
    if (ctx.textureCache) {
        ctx.textureCache->shutdown();
        ctx.textureCache.reset();
    }
    if (ctx.uiRenderer) {
        ctx.uiRenderer->shutdown();
        ctx.uiRenderer.reset();
    }
    if (ctx.soundEngine) {
        ctx.soundEngine->shutdown();
        ctx.soundEngine.reset();
    }
    ctx.osk.reset();
    ctx.themeEngine.reset();

    shutdownVideo(ctx);

    downloadDoneSub.reset();

    if (ctx.httpServer) {
        ctx.httpServer->stop();
        ctx.httpServer.reset();
    }
    if (ctx.ftpServer) {
        ctx.ftpServer->stop();
        ctx.ftpServer.reset();
    }
    if (ctx.thermalManager) {
        ctx.thermalManager->shutdown();
        ctx.thermalManager.reset();
    }
    if (ctx.controllerTester) {
        ctx.controllerTester->shutdown();
        ctx.controllerTester.reset();
    }
    if (ctx.downloadManager) {
        ctx.downloadManager->shutdown();
        ctx.downloadManager.reset();
    }

    ctx.reportExporter.reset();
    ctx.gameVerifier.reset();
    ctx.backupManager.reset();
    ctx.feedManager.reset();
    ctx.powerManager.reset();
    ctx.networkDiag.reset();
    ctx.systemAnalyzer.reset();
    ctx.fileManager.reset();
    ctx.repoManager.reset();

    if (ctx.threadPool) {
        ctx.threadPool->shutdown();
        ctx.threadPool.reset();
    }

    if (ctx.curlInitialized) {
        curl_global_cleanup();
        ctx.curlInitialized = false;
    }

    shutdownSub.reset();
    eventBus.clearPending();
    logger.flush();
    logger.shutdown();
    shutdownPs3Subsystems(ctx);

    return 0;
}
