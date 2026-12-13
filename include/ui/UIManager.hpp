#pragma once

#include "core/EventBus.hpp"
#include "core/ThreadPool.hpp"
#include "fs/FileManager.hpp"
#include "fs/ImageViewer.hpp"
#include "fs/TextEditor.hpp"
#include "hardware/ControllerTester.hpp"
#include "hardware/NetworkDiag.hpp"
#include "hardware/PowerManager.hpp"
#include "hardware/SystemAnalyzer.hpp"
#include "hardware/ThermalManager.hpp"
#include "network/DownloadManager.hpp"
#include "store/RepoManager.hpp"
#include "ui/Renderer.hpp"
#include "ui/SoundEngine.hpp"
#include "ui/SystemOSK.hpp"
#include "ui/TextureCache.hpp"
#include "ui/ThemeEngine.hpp"

#include <SDL2/SDL.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace omnilib::ui {

enum class ScreenTab : std::uint8_t {
    Store       = 0,
    Downloads   = 1,
    FileManager = 2,
    Hardware    = 3,
    Settings    = 4,
    Count       = 5
};

enum class StoreViewMode : std::uint8_t {
    Grid     = 0,
    List     = 1,
    Showcase = 2
};

enum class UiAction : std::uint8_t {
    Up = 0,
    Down,
    Left,
    Right,
    Cross,
    Circle,
    Square,
    Triangle,
    L1,
    R1,
    L2,
    R2,
    Start,
    Select
};

struct UiSubsystemRefs {
    omnilib::core::ThreadPool* threadPool{nullptr};
    omnilib::store::RepoManager* repoManager{nullptr};
    omnilib::network::DownloadManager* downloadManager{nullptr};
    omnilib::fs::FileManager* fileManager{nullptr};
    omnilib::hardware::ThermalManager* thermalManager{nullptr};
    omnilib::hardware::SystemAnalyzer* systemAnalyzer{nullptr};
    omnilib::hardware::ControllerTester* controllerTester{nullptr};
    omnilib::hardware::NetworkDiag* networkDiag{nullptr};
    omnilib::hardware::PowerManager* powerManager{nullptr};

    Renderer* renderer{nullptr};
    ThemeEngine* themeEngine{nullptr};
    TextureCache* textureCache{nullptr};
    SystemOSK* osk{nullptr};
    SoundEngine* soundEngine{nullptr};
    std::function<void()> onExitRequested;
};

class UIManager final {
public:
    UIManager() = default;
    ~UIManager();

    UIManager(const UIManager&) = delete;
    UIManager& operator=(const UIManager&) = delete;

    bool initialize(const UiSubsystemRefs& refs);
    void shutdown();

    void handleSdlEvent(const SDL_Event& event);
    void handleAction(UiAction action);

    void update(float deltaSec);
    void render(float deltaSec);

    void setActiveTab(ScreenTab tab) noexcept;
    ScreenTab activeTab() const noexcept { return m_activeTab; }
    void navigateTab(int delta) noexcept;

    void setStoreViewMode(StoreViewMode mode) noexcept;
    StoreViewMode storeViewMode() const noexcept { return m_storeViewMode; }
    void cycleStoreViewMode() noexcept;

    bool isStoreModalOpen() const noexcept { return m_storeDetailsOpen; }
    bool isPowerModalOpen() const noexcept { return m_powerModalOpen; }
    bool isTextModalOpen() const noexcept { return m_textEditor.isOpen(); }
    bool isImageModalOpen() const noexcept { return m_imageModalOpen; }

    void refreshStoreResults();

private:
    enum class HardwareRow : std::uint8_t {
        FanPolicy   = 0,
        FanPercent  = 1,
        RumbleTest  = 2,
        NetworkPing = 3,
        PowerDialog = 4,
        Count       = 5
    };

    enum class SettingsRow : std::uint8_t {
        Language      = 0,
        ThemePreset   = 1,
        NightMode     = 2,
        CardOpacity   = 3,
        SfxMute       = 4,
        SfxVolume     = 5,
        DimmerTimeout = 6,
        AddRepoUrl    = 7,
        SyncAllRepos  = 8,
        Count         = 9
    };

    void subscribeEvents();
    void unsubscribeEvents();

    bool isRtl() const noexcept;
    std::string tr(const char* ar, const char* en) const;

    void handleOskFallbackAction(UiAction action);
    void handleTextModalAction(UiAction action);
    void handleImageModalAction(UiAction action);
    void handlePowerModalAction(UiAction action);
    void handleStoreAction(UiAction action);
    void handleDownloadsAction(UiAction action);
    void handleFileManagerAction(UiAction action);
    void handleHardwareAction(UiAction action);
    void handleSettingsAction(UiAction action);

    void renderTopStatusBar(const ThemePalette& palette, bool rtl);
    void renderBottomControlBar(const ThemePalette& palette, bool rtl);

    void renderStoreView(const ThemePalette& palette, bool rtl);
    void renderStoreDetailsModal(const ThemePalette& palette, bool rtl);
    void renderDownloadsView(const ThemePalette& palette, bool rtl);
    void renderFileManagerView(const ThemePalette& palette, bool rtl);
    void renderHardwareView(const ThemePalette& palette, bool rtl);
    void renderSettingsView(const ThemePalette& palette, bool rtl);

    void renderTextEditorModal(const ThemePalette& palette, bool rtl);
    void renderImageViewerModal(const ThemePalette& palette, bool rtl);
    void renderPowerConfirmModal(const ThemePalette& palette, bool rtl);
    void renderFallbackOskModal(const ThemePalette& palette, bool rtl);

    void playSfx(SoundEffect sfx) const;
    static std::string formatSize(std::uint64_t bytes);
    static std::string formatClockHHMM();

    UiSubsystemRefs m_refs;
    bool m_initialized{false};
    float m_elapsedSec{0.0f};
    float m_telemetryPollAccum{0.0f};

    ScreenTab m_activeTab{ScreenTab::Store};
    StoreViewMode m_storeViewMode{StoreViewMode::Grid};

    // Store state
    std::vector<omnilib::store::CatalogItem> m_storeItems;
    std::size_t m_storeSelectedIdx{0};
    std::size_t m_storeCategoryIdx{0};
    std::string m_storeSearchQuery;
    bool m_storeDetailsOpen{false};
    std::size_t m_storeScreenshotIdx{0};

    // Downloads state
    std::vector<omnilib::network::DownloadTask> m_downloadSnapshot;
    std::size_t m_downloadSelectedIdx{0};

    // FileManager & integrated viewer/editor overlays
    omnilib::fs::PaneSide m_activePane{omnilib::fs::PaneSide::Left};
    omnilib::fs::TextEditor m_textEditor;
    std::size_t m_textCursorLine{0};
    std::size_t m_textPageStart{0};
    omnilib::fs::ImageViewer m_imageViewer;
    bool m_imageModalOpen{false};

    // Hardware state
    std::size_t m_hardwareRow{0};
    omnilib::hardware::ThermalSnapshot m_cachedThermal;
    omnilib::hardware::MemorySnapshot m_cachedMemory;
    omnilib::hardware::SystemInfoSnapshot m_cachedSysInfo;
    omnilib::hardware::NetworkInfoSnapshot m_cachedNet;
    omnilib::hardware::ControllerSnapshot m_cachedPad;
    bool m_powerModalOpen{false};
    std::size_t m_powerActionIdx{0};

    // Settings state
    std::size_t m_settingsRow{0};

    std::vector<omnilib::core::EventBus::ScopedSubscription> m_subscriptions;
};

} // namespace omnilib::ui
