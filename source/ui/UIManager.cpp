#include "ui/UIManager.hpp"
#include "core/ConfigManager.hpp"
#include "core/Logger.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <ctime>

namespace omnilib::ui {
namespace {

constexpr const char* kUiTag = "UIManager";

constexpr std::array<omnilib::store::CatalogCategory, 9> kCategoryCycle = {
    omnilib::store::CatalogCategory::All,
    omnilib::store::CatalogCategory::Games,
    omnilib::store::CatalogCategory::Homebrew,
    omnilib::store::CatalogCategory::Emulators,
    omnilib::store::CatalogCategory::Themes,
    omnilib::store::CatalogCategory::Plugins,
    omnilib::store::CatalogCategory::Savedata,
    omnilib::store::CatalogCategory::Tools,
    omnilib::store::CatalogCategory::All
};

constexpr std::array<std::uint32_t, 5> kDimmerPresetsSec = {0, 60, 180, 300, 600};

} // namespace

UIManager::~UIManager() {
    shutdown();
}

bool UIManager::initialize(const UiSubsystemRefs& refs) {
    shutdown();

    m_refs = refs;
    if (m_refs.renderer == nullptr || m_refs.themeEngine == nullptr) {
        OMNI_LOG_ERROR(kUiTag, "UIManager requires Renderer and ThemeEngine");
        return false;
    }

    m_imageViewer.init();
    subscribeEvents();
    refreshStoreResults();

    if (m_refs.systemAnalyzer != nullptr) {
        m_cachedMemory = m_refs.systemAnalyzer->sampleMemory();
        m_cachedSysInfo = m_refs.systemAnalyzer->inspectSystemInfo();
    }
    if (m_refs.thermalManager != nullptr) {
        m_cachedThermal = m_refs.thermalManager->getSnapshot();
    }
    if (m_refs.networkDiag != nullptr) {
        m_cachedNet = m_refs.networkDiag->getSnapshot();
    }

    m_initialized = true;
    OMNI_LOG_INFO(kUiTag, "UIManager initialized (5 screens, RTL=%s)", isRtl() ? "true" : "false");
    return true;
}

void UIManager::shutdown() {
    unsubscribeEvents();
    m_textEditor.close();
    m_imageViewer.shutdown();
    m_imageModalOpen = false;
    m_storeDetailsOpen = false;
    m_powerModalOpen = false;
    m_initialized = false;
}

void UIManager::handleSdlEvent(const SDL_Event& event) {
    if (!m_initialized) {
        return;
    }

    if (event.type == SDL_KEYDOWN) {
        switch (event.key.keysym.sym) {
            case SDLK_UP:        handleAction(UiAction::Up); break;
            case SDLK_DOWN:      handleAction(UiAction::Down); break;
            case SDLK_LEFT:      handleAction(UiAction::Left); break;
            case SDLK_RIGHT:     handleAction(UiAction::Right); break;
            case SDLK_RETURN:
            case SDLK_KP_ENTER:  handleAction(UiAction::Cross); break;
            case SDLK_BACKSPACE:
            case SDLK_ESCAPE:    handleAction(UiAction::Circle); break;
            case SDLK_x:         handleAction(UiAction::Square); break;
            case SDLK_y:         handleAction(UiAction::Triangle); break;
            case SDLK_q:         handleAction(UiAction::L1); break;
            case SDLK_e:         handleAction(UiAction::R1); break;
            case SDLK_1:         handleAction(UiAction::L2); break;
            case SDLK_2:         handleAction(UiAction::R2); break;
            case SDLK_TAB:       handleAction(UiAction::Select); break;
            case SDLK_SPACE:     handleAction(UiAction::Start); break;
            default: break;
        }
    } else if (event.type == SDL_CONTROLLERBUTTONDOWN) {
        switch (event.cbutton.button) {
            case SDL_CONTROLLER_BUTTON_DPAD_UP:       handleAction(UiAction::Up); break;
            case SDL_CONTROLLER_BUTTON_DPAD_DOWN:     handleAction(UiAction::Down); break;
            case SDL_CONTROLLER_BUTTON_DPAD_LEFT:     handleAction(UiAction::Left); break;
            case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:    handleAction(UiAction::Right); break;
            case SDL_CONTROLLER_BUTTON_A:             handleAction(UiAction::Cross); break;
            case SDL_CONTROLLER_BUTTON_B:             handleAction(UiAction::Circle); break;
            case SDL_CONTROLLER_BUTTON_X:             handleAction(UiAction::Square); break;
            case SDL_CONTROLLER_BUTTON_Y:             handleAction(UiAction::Triangle); break;
            case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:  handleAction(UiAction::L1); break;
            case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: handleAction(UiAction::R1); break;
            case SDL_CONTROLLER_BUTTON_START:         handleAction(UiAction::Start); break;
            case SDL_CONTROLLER_BUTTON_BACK:          handleAction(UiAction::Select); break;
            default: break;
        }
    }
}

void UIManager::handleAction(UiAction action) {
    if (!m_initialized) {
        return;
    }

    if (m_refs.renderer != nullptr) {
        m_refs.renderer->recordUserActivity();
    }

    // Priority routing: OSK -> Power Confirm -> ImageViewer -> TextEditor -> Tab Switch -> Active Screen
    if (m_refs.osk != nullptr && m_refs.osk->isUsingFallbackUi()) {
        handleOskFallbackAction(action);
        return;
    }
    if (m_powerModalOpen) {
        handlePowerModalAction(action);
        return;
    }
    if (m_imageModalOpen) {
        handleImageModalAction(action);
        return;
    }
    if (m_textEditor.isOpen()) {
        handleTextModalAction(action);
        return;
    }

    if (action == UiAction::L1 && !m_storeDetailsOpen) {
        navigateTab(-1);
        return;
    }
    if (action == UiAction::R1 && !m_storeDetailsOpen) {
        navigateTab(+1);
        return;
    }

    switch (m_activeTab) {
        case ScreenTab::Store:       handleStoreAction(action); break;
        case ScreenTab::Downloads:   handleDownloadsAction(action); break;
        case ScreenTab::FileManager: handleFileManagerAction(action); break;
        case ScreenTab::Hardware:    handleHardwareAction(action); break;
        case ScreenTab::Settings:    handleSettingsAction(action); break;
        default: break;
    }
}

void UIManager::update(float deltaSec) {
    if (!m_initialized) {
        return;
    }

    m_elapsedSec += std::max(0.0f, deltaSec);
    m_telemetryPollAccum += std::max(0.0f, deltaSec);

    if (m_refs.osk != nullptr) {
        m_refs.osk->update();
    }

    // Main-thread non-blocking texture upload queue drain (strictly max 2 per frame for 60FPS)
    if (m_refs.textureCache != nullptr && m_refs.renderer != nullptr) {
        m_refs.textureCache->processPendingUploads(m_refs.renderer->sdlRenderer(), 2);
    }

    if (m_refs.renderer != nullptr) {
        const auto dimmerSec = omnilib::core::ConfigManager::instance().getDimmerTimeoutSec();
        m_refs.renderer->updateIdleState(deltaSec, dimmerSec);
    }

    if (m_telemetryPollAccum >= 0.5f) {
        m_telemetryPollAccum = 0.0f;
        if (m_refs.downloadManager != nullptr) {
            m_downloadSnapshot = m_refs.downloadManager->getQueueSnapshot();
            if (m_downloadSelectedIdx >= m_downloadSnapshot.size() && !m_downloadSnapshot.empty()) {
                m_downloadSelectedIdx = m_downloadSnapshot.size() - 1;
            }
        }
        if (m_refs.thermalManager != nullptr) {
            m_cachedThermal = m_refs.thermalManager->getSnapshot();
        }
        if (m_refs.systemAnalyzer != nullptr) {
            m_cachedMemory = m_refs.systemAnalyzer->sampleMemory();
        }
        if (m_refs.networkDiag != nullptr) {
            m_cachedNet = m_refs.networkDiag->getSnapshot();
        }
        if (m_refs.controllerTester != nullptr && m_activeTab == ScreenTab::Hardware) {
            m_cachedPad = m_refs.controllerTester->pollPort(0);
        }
    }
}

void UIManager::render(float deltaSec) {
    if (!m_initialized || m_refs.renderer == nullptr || m_refs.themeEngine == nullptr) {
        return;
    }

    const ThemePalette& palette = m_refs.themeEngine->activePalette();
    const bool rtl = isRtl();

    m_refs.renderer->beginFrame(palette, m_elapsedSec);

    renderTopStatusBar(palette, rtl);

    switch (m_activeTab) {
        case ScreenTab::Store:       renderStoreView(palette, rtl); break;
        case ScreenTab::Downloads:   renderDownloadsView(palette, rtl); break;
        case ScreenTab::FileManager: renderFileManagerView(palette, rtl); break;
        case ScreenTab::Hardware:    renderHardwareView(palette, rtl); break;
        case ScreenTab::Settings:    renderSettingsView(palette, rtl); break;
        default: break;
    }

    if (m_storeDetailsOpen) {
        renderStoreDetailsModal(palette, rtl);
    }
    if (m_textEditor.isOpen()) {
        renderTextEditorModal(palette, rtl);
    }
    if (m_imageModalOpen) {
        renderImageViewerModal(palette, rtl);
    }
    if (m_powerModalOpen) {
        renderPowerConfirmModal(palette, rtl);
    }
    if (m_refs.osk != nullptr && m_refs.osk->isUsingFallbackUi()) {
        renderFallbackOskModal(palette, rtl);
    }

    renderBottomControlBar(palette, rtl);

    m_refs.renderer->endFrame(palette, deltaSec, rtl);
}

void UIManager::setActiveTab(ScreenTab tab) noexcept {
    if (static_cast<std::uint8_t>(tab) < static_cast<std::uint8_t>(ScreenTab::Count)) {
        m_activeTab = tab;
        if (m_activeTab == ScreenTab::Store) {
            refreshStoreResults();
        } else if (m_activeTab == ScreenTab::FileManager && m_refs.fileManager != nullptr) {
            m_refs.fileManager->refreshAllPanes();
        }
    }
}

void UIManager::navigateTab(int delta) noexcept {
    const int count = static_cast<int>(ScreenTab::Count);
    int next = (static_cast<int>(m_activeTab) + delta) % count;
    if (next < 0) {
        next += count;
    }
    setActiveTab(static_cast<ScreenTab>(next));
    playSfx(SoundEffect::Navigate);
}

void UIManager::setStoreViewMode(StoreViewMode mode) noexcept {
    m_storeViewMode = mode;
}

void UIManager::cycleStoreViewMode() noexcept {
    const int next = (static_cast<int>(m_storeViewMode) + 1) % 3;
    m_storeViewMode = static_cast<StoreViewMode>(next);
    playSfx(SoundEffect::Navigate);
}

void UIManager::refreshStoreResults() {
    if (m_refs.repoManager == nullptr) {
        m_storeItems.clear();
        return;
    }
    omnilib::store::CatalogQuery q;
    q.search_text = m_storeSearchQuery;
    q.category = kCategoryCycle[m_storeCategoryIdx % 8];
    m_storeItems = m_refs.repoManager->queryItems(q);
    if (m_storeSelectedIdx >= m_storeItems.size()) {
        m_storeSelectedIdx = m_storeItems.empty() ? 0 : (m_storeItems.size() - 1);
    }
}

void UIManager::subscribeEvents() {
    auto& bus = omnilib::core::EventBus::instance();

    m_subscriptions.push_back(bus.subscribeScoped(
        omnilib::core::EventType::DownloadCompleted,
        [this](const omnilib::core::EventMessage& msg) {
            const auto p = std::dynamic_pointer_cast<const omnilib::core::ProgressEventPayload>(msg.payload);
            const std::string title = p ? p->title : tr("اكتمل التحميل", "Download Complete");
            if (m_refs.renderer != nullptr) {
                m_refs.renderer->pushToast(tr("اكتمل التحميل", "Download Completed"), title, ToastLevel::Success, 4.0f);
            }
            playSfx(SoundEffect::DownloadComplete);
        }
    ));

    m_subscriptions.push_back(bus.subscribeScoped(
        omnilib::core::EventType::DownloadFailed,
        [this](const omnilib::core::EventMessage& msg) {
            const auto p = std::dynamic_pointer_cast<const omnilib::core::ProgressEventPayload>(msg.payload);
            if (m_refs.renderer != nullptr) {
                m_refs.renderer->pushToast(tr("فشل التحميل", "Download Failed"), p ? p->title : "", ToastLevel::Error, 4.5f);
            }
            playSfx(SoundEffect::Error);
        }
    ));

    m_subscriptions.push_back(bus.subscribeScoped(
        omnilib::core::EventType::ThermalWarning,
        [this](const omnilib::core::EventMessage& msg) {
            const auto p = std::dynamic_pointer_cast<const omnilib::core::TelemetryEventPayload>(msg.payload);
            char buf[96];
            if (p) {
                std::snprintf(buf, sizeof(buf), "CELL: %dC | RSX: %dC | Fan: %u%%",
                              p->cellTempC, p->rsxTempC, static_cast<unsigned>(p->fanPercent));
            } else {
                std::snprintf(buf, sizeof(buf), "High console temperature detected");
            }
            if (m_refs.renderer != nullptr) {
                m_refs.renderer->pushToast(tr("تحذير حراري", "Thermal Alert"), buf, ToastLevel::Warning, 5.0f);
            }
            playSfx(SoundEffect::Alert);
        }
    ));

    m_subscriptions.push_back(bus.subscribeScoped(
        omnilib::core::EventType::ToastNotification,
        [this](const omnilib::core::EventMessage& msg) {
            const auto p = std::dynamic_pointer_cast<const omnilib::core::StringEventPayload>(msg.payload);
            if (p && m_refs.renderer != nullptr) {
                m_refs.renderer->pushToast(p->message, p->detail, ToastLevel::Info, 3.5f);
            }
        }
    ));

    m_subscriptions.push_back(bus.subscribeScoped(
        omnilib::core::EventType::RepoSyncCompleted,
        [this](const omnilib::core::EventMessage&) {
            refreshStoreResults();
        }
    ));
}

void UIManager::unsubscribeEvents() {
    m_subscriptions.clear();
}

bool UIManager::isRtl() const noexcept {
    return omnilib::core::ConfigManager::instance().getLanguage() != "en";
}

std::string UIManager::tr(const char* ar, const char* en) const {
    return isRtl() ? std::string(ar) : std::string(en);
}

void UIManager::handleOskFallbackAction(UiAction action) {
    if (m_refs.osk == nullptr) {
        return;
    }
    switch (action) {
        case UiAction::Up:       m_refs.osk->moveCursor(-1, 0); playSfx(SoundEffect::Navigate); break;
        case UiAction::Down:     m_refs.osk->moveCursor(+1, 0); playSfx(SoundEffect::Navigate); break;
        case UiAction::Left:     m_refs.osk->moveCursor(0, -1); playSfx(SoundEffect::Navigate); break;
        case UiAction::Right:    m_refs.osk->moveCursor(0, +1); playSfx(SoundEffect::Navigate); break;
        case UiAction::Cross:    m_refs.osk->pressSelectedKey(); playSfx(SoundEffect::Confirm); break;
        case UiAction::Square:   m_refs.osk->backspace(); playSfx(SoundEffect::Back); break;
        case UiAction::Triangle: m_refs.osk->insertSpace(); playSfx(SoundEffect::Navigate); break;
        case UiAction::Select:   m_refs.osk->cycleLayout(); playSfx(SoundEffect::Navigate); break;
        case UiAction::Start:    m_refs.osk->confirmFallback(); playSfx(SoundEffect::Confirm); break;
        case UiAction::Circle:   m_refs.osk->cancel(); playSfx(SoundEffect::Back); break;
        default: break;
    }
}

void UIManager::handleTextModalAction(UiAction action) {
    const std::size_t totalLines = m_textEditor.lineCount();
    switch (action) {
        case UiAction::Up:
            if (m_textCursorLine > 0) {
                --m_textCursorLine;
                if (m_textCursorLine < m_textPageStart) {
                    m_textPageStart = m_textCursorLine;
                }
                playSfx(SoundEffect::Navigate);
            }
            break;
        case UiAction::Down:
            if (m_textCursorLine + 1 < totalLines) {
                ++m_textCursorLine;
                if (m_textCursorLine >= m_textPageStart + 18) {
                    m_textPageStart = m_textCursorLine - 17;
                }
                playSfx(SoundEffect::Navigate);
            }
            break;
        case UiAction::Cross:
            if (m_refs.osk != nullptr && m_textCursorLine < totalLines) {
                std::string line;
                m_textEditor.getLine(m_textCursorLine, line);
                const std::size_t targetLine = m_textCursorLine;
                m_refs.osk->open(tr("تعديل السطر", "Edit Line"), line, [this, targetLine](const OskSessionResult& res) {
                    if (res.confirmed) {
                        m_textEditor.setLine(targetLine, res.text);
                    }
                });
                playSfx(SoundEffect::Confirm);
            }
            break;
        case UiAction::Start:
            if (m_textEditor.save()) {
                if (m_refs.renderer != nullptr) {
                    m_refs.renderer->pushToast(tr("تم الحفظ", "Saved"), m_textEditor.getMetadata().file_path, ToastLevel::Success);
                }
                playSfx(SoundEffect::Confirm);
            } else {
                playSfx(SoundEffect::Error);
            }
            break;
        case UiAction::Circle:
            m_textEditor.close();
            playSfx(SoundEffect::Back);
            break;
        default:
            break;
    }
}

void UIManager::handleImageModalAction(UiAction action) {
    switch (action) {
        case UiAction::Up:       m_imageViewer.panBy(0.0f, 36.0f); break;
        case UiAction::Down:     m_imageViewer.panBy(0.0f, -36.0f); break;
        case UiAction::Left:     m_imageViewer.panBy(36.0f, 0.0f); break;
        case UiAction::Right:    m_imageViewer.panBy(-36.0f, 0.0f); break;
        case UiAction::Square:   m_imageViewer.zoomIn(0.25f); playSfx(SoundEffect::Navigate); break;
        case UiAction::Triangle: m_imageViewer.zoomOut(0.25f); playSfx(SoundEffect::Navigate); break;
        case UiAction::Start:    m_imageViewer.resetView(); playSfx(SoundEffect::Confirm); break;
        case UiAction::Circle:
            m_imageViewer.unload();
            m_imageModalOpen = false;
            playSfx(SoundEffect::Back);
            break;
        default:
            break;
    }
}

void UIManager::handlePowerModalAction(UiAction action) {
    switch (action) {
        case UiAction::Up:
        case UiAction::Left:
            m_powerActionIdx = (m_powerActionIdx == 0) ? 3 : (m_powerActionIdx - 1);
            playSfx(SoundEffect::Navigate);
            break;
        case UiAction::Down:
        case UiAction::Right:
            m_powerActionIdx = (m_powerActionIdx + 1) % 4;
            playSfx(SoundEffect::Navigate);
            break;
        case UiAction::Cross:
            if (m_refs.powerManager != nullptr) {
                const auto act = static_cast<omnilib::hardware::PowerAction>(m_powerActionIdx);
                m_powerModalOpen = false;
                playSfx(SoundEffect::Confirm);
                auto res = m_refs.powerManager->executePowerAction(act, true, m_refs.onExitRequested);
                if (m_refs.renderer != nullptr) {
                    m_refs.renderer->pushToast(
                        tr("إجراء الطاقة", "Power Action"),
                        res.message,
                        res.executed ? ToastLevel::Info : ToastLevel::Warning
                    );
                }
            }
            break;
        case UiAction::Circle:
            m_powerModalOpen = false;
            playSfx(SoundEffect::Back);
            break;
        default:
            break;
    }
}

void UIManager::handleStoreAction(UiAction action) {
    if (m_storeDetailsOpen) {
        if (m_storeItems.empty()) {
            m_storeDetailsOpen = false;
            return;
        }
        const auto& item = m_storeItems[m_storeSelectedIdx];
        switch (action) {
            case UiAction::Left:
                if (!item.screenshot_urls.empty()) {
                    m_storeScreenshotIdx = (m_storeScreenshotIdx == 0)
                        ? (item.screenshot_urls.size() - 1)
                        : (m_storeScreenshotIdx - 1);
                    playSfx(SoundEffect::Navigate);
                }
                break;
            case UiAction::Right:
                if (!item.screenshot_urls.empty()) {
                    m_storeScreenshotIdx = (m_storeScreenshotIdx + 1) % item.screenshot_urls.size();
                    playSfx(SoundEffect::Navigate);
                }
                break;
            case UiAction::Cross:
                if (m_refs.downloadManager != nullptr) {
                    const std::string taskId = m_refs.downloadManager->enqueueCatalogItem(item);
                    if (!taskId.empty() && m_refs.renderer != nullptr) {
                        m_refs.renderer->pushToast(tr("تمت الإضافة للطابور", "Queued Download"), item.title, ToastLevel::Success);
                    }
                    playSfx(SoundEffect::Confirm);
                }
                break;
            case UiAction::Square:
                if (m_refs.repoManager != nullptr) {
                    if (m_refs.repoManager->isFavorite(item.id)) {
                        m_refs.repoManager->removeFavorite(item.id);
                    } else {
                        m_refs.repoManager->addFavorite(item.id);
                    }
                    playSfx(SoundEffect::Confirm);
                }
                break;
            case UiAction::Circle:
                m_storeDetailsOpen = false;
                playSfx(SoundEffect::Back);
                break;
            default:
                break;
        }
        return;
    }

    switch (action) {
        case UiAction::Up:
            if (!m_storeItems.empty()) {
                const std::size_t step = (m_storeViewMode == StoreViewMode::Grid) ? 4 : 1;
                m_storeSelectedIdx = (m_storeSelectedIdx >= step) ? (m_storeSelectedIdx - step) : 0;
                playSfx(SoundEffect::Navigate);
            }
            break;
        case UiAction::Down:
            if (!m_storeItems.empty()) {
                const std::size_t step = (m_storeViewMode == StoreViewMode::Grid) ? 4 : 1;
                m_storeSelectedIdx = std::min(m_storeItems.size() - 1, m_storeSelectedIdx + step);
                playSfx(SoundEffect::Navigate);
            }
            break;
        case UiAction::Left:
            if (!m_storeItems.empty() && m_storeSelectedIdx > 0) {
                --m_storeSelectedIdx;
                playSfx(SoundEffect::Navigate);
            }
            break;
        case UiAction::Right:
            if (!m_storeItems.empty() && m_storeSelectedIdx + 1 < m_storeItems.size()) {
                ++m_storeSelectedIdx;
                playSfx(SoundEffect::Navigate);
            }
            break;
        case UiAction::Cross:
            if (!m_storeItems.empty()) {
                m_storeDetailsOpen = true;
                m_storeScreenshotIdx = 0;
                playSfx(SoundEffect::Confirm);
            }
            break;
        case UiAction::Square:
            m_storeCategoryIdx = (m_storeCategoryIdx + 1) % 8;
            refreshStoreResults();
            playSfx(SoundEffect::Navigate);
            break;
        case UiAction::Triangle:
            if (m_refs.osk != nullptr) {
                m_refs.osk->open(tr("بحث في المتجر", "Store Search"), m_storeSearchQuery,
                                 [this](const OskSessionResult& res) {
                                     if (res.confirmed) {
                                         m_storeSearchQuery = res.text;
                                         refreshStoreResults();
                                     }
                                 });
                playSfx(SoundEffect::Confirm);
            }
            break;
        case UiAction::L2:
            cycleStoreViewMode();
            break;
        default:
            break;
    }
}

void UIManager::handleDownloadsAction(UiAction action) {
    if (m_downloadSnapshot.empty()) {
        return;
    }
    const auto& task = m_downloadSnapshot[m_downloadSelectedIdx];
    switch (action) {
        case UiAction::Up:
            if (m_downloadSelectedIdx > 0) {
                --m_downloadSelectedIdx;
                playSfx(SoundEffect::Navigate);
            }
            break;
        case UiAction::Down:
            if (m_downloadSelectedIdx + 1 < m_downloadSnapshot.size()) {
                ++m_downloadSelectedIdx;
                playSfx(SoundEffect::Navigate);
            }
            break;
        case UiAction::Cross:
            if (m_refs.downloadManager != nullptr) {
                if (task.state == omnilib::network::DownloadState::PAUSED) {
                    m_refs.downloadManager->resumeTask(task.task_id);
                } else if (task.state == omnilib::network::DownloadState::FAILED) {
                    m_refs.downloadManager->retryTask(task.task_id);
                } else {
                    m_refs.downloadManager->pauseTask(task.task_id);
                }
                playSfx(SoundEffect::Confirm);
            }
            break;
        case UiAction::Square:
            if (m_refs.downloadManager != nullptr) {
                m_refs.downloadManager->cancelTask(task.task_id, true);
                playSfx(SoundEffect::Back);
            }
            break;
        case UiAction::Triangle:
            if (m_refs.downloadManager != nullptr) {
                m_refs.downloadManager->clearFinished();
                playSfx(SoundEffect::Confirm);
            }
            break;
        default:
            break;
    }
}

void UIManager::handleFileManagerAction(UiAction action) {
    if (m_refs.fileManager == nullptr) {
        return;
    }

    auto pane = m_refs.fileManager->getPaneSnapshot(m_activePane);
    switch (action) {
        case UiAction::Left:
            m_activePane = omnilib::fs::PaneSide::Left;
            playSfx(SoundEffect::Navigate);
            break;
        case UiAction::Right:
            m_activePane = omnilib::fs::PaneSide::Right;
            playSfx(SoundEffect::Navigate);
            break;
        case UiAction::Up:
            if (!pane.entries.empty() && pane.selected_index > 0) {
                m_refs.fileManager->setSelection(m_activePane, pane.selected_index - 1);
                playSfx(SoundEffect::Navigate);
            }
            break;
        case UiAction::Down:
            if (!pane.entries.empty() && pane.selected_index + 1 < pane.entries.size()) {
                m_refs.fileManager->setSelection(m_activePane, pane.selected_index + 1);
                playSfx(SoundEffect::Navigate);
            }
            break;
        case UiAction::Cross:
            if (pane.selected_index < pane.entries.size()) {
                const auto& entry = pane.entries[pane.selected_index];
                if (entry.is_dir) {
                    m_refs.fileManager->navigateTo(m_activePane, entry.full_path);
                    playSfx(SoundEffect::Confirm);
                } else if (omnilib::fs::TextEditor::isSupportedExtension(entry.full_path)) {
                    if (m_textEditor.openFile(entry.full_path)) {
                        m_textCursorLine = 0;
                        m_textPageStart = 0;
                        playSfx(SoundEffect::Confirm);
                    }
                } else if (omnilib::fs::ImageViewer::isSupportedExtension(entry.full_path) && m_refs.renderer != nullptr) {
                    if (m_imageViewer.loadImage(m_refs.renderer->sdlRenderer(), entry.full_path)) {
                        m_imageViewer.fitToViewport(Renderer::kLogicalWidth - 160, Renderer::kLogicalHeight - 160);
                        m_imageModalOpen = true;
                        playSfx(SoundEffect::Confirm);
                    }
                }
            }
            break;
        case UiAction::Circle:
            m_refs.fileManager->navigateUp(m_activePane);
            playSfx(SoundEffect::Back);
            break;
        case UiAction::Square:
            if (pane.selected_index < pane.entries.size() && m_refs.threadPool != nullptr) {
                const auto otherPane = (m_activePane == omnilib::fs::PaneSide::Left)
                    ? omnilib::fs::PaneSide::Right
                    : omnilib::fs::PaneSide::Left;
                const auto dst = m_refs.fileManager->getPaneSnapshot(otherPane).current_path;
                m_refs.fileManager->copyAsync(*m_refs.threadPool, pane.entries[pane.selected_index].full_path, dst, true);
                if (m_refs.renderer != nullptr) {
                    m_refs.renderer->pushToast(tr("نسخ بالخلفية", "Copy Started"), pane.entries[pane.selected_index].name, ToastLevel::Info);
                }
                playSfx(SoundEffect::Confirm);
            }
            break;
        case UiAction::Triangle:
            if (pane.selected_index < pane.entries.size() && m_refs.threadPool != nullptr) {
                const auto& path = pane.entries[pane.selected_index].full_path;
                if (!omnilib::fs::FileManager::isProtectedSystemPath(path)) {
                    m_refs.fileManager->deleteAsync(*m_refs.threadPool, path);
                    playSfx(SoundEffect::Alert);
                } else {
                    playSfx(SoundEffect::Error);
                }
            }
            break;
        default:
            break;
    }
}

void UIManager::handleHardwareAction(UiAction action) {
    const std::size_t rowCount = static_cast<std::size_t>(HardwareRow::Count);
    auto& cfg = omnilib::core::ConfigManager::instance();
    const auto snap = cfg.getSnapshot();

    switch (action) {
        case UiAction::Up:
            m_hardwareRow = (m_hardwareRow == 0) ? (rowCount - 1) : (m_hardwareRow - 1);
            playSfx(SoundEffect::Navigate);
            break;
        case UiAction::Down:
            m_hardwareRow = (m_hardwareRow + 1) % rowCount;
            playSfx(SoundEffect::Navigate);
            break;
        case UiAction::Left:
        case UiAction::Right: {
            const int dir = (action == UiAction::Right) ? 1 : -1;
            if (m_hardwareRow == static_cast<std::size_t>(HardwareRow::FanPolicy) && m_refs.thermalManager != nullptr) {
                const int nextMode = (static_cast<int>(snap.fanMode) + dir + 3) % 3;
                cfg.setFanSettings(static_cast<omnilib::core::FanControlMode>(nextMode),
                                   snap.manualFanSpeedPercent, snap.targetMaxTempC, true);
                m_refs.thermalManager->applyConfiguredFanPolicy();
                playSfx(SoundEffect::Navigate);
            } else if (m_hardwareRow == static_cast<std::size_t>(HardwareRow::FanPercent) && m_refs.thermalManager != nullptr) {
                if (snap.fanMode == omnilib::core::FanControlMode::Manual) {
                    const int nextPct = std::max(25, std::min(95, static_cast<int>(snap.manualFanSpeedPercent) + dir * 5));
                    m_refs.thermalManager->setManualFanSpeed(static_cast<std::uint8_t>(nextPct));
                } else {
                    const int nextTemp = std::max(55, std::min(78, static_cast<int>(snap.targetMaxTempC) + dir));
                    m_refs.thermalManager->setDynamicFanTarget(static_cast<std::uint8_t>(nextTemp));
                }
                playSfx(SoundEffect::Navigate);
            }
            break;
        }
        case UiAction::Cross:
            if (m_hardwareRow == static_cast<std::size_t>(HardwareRow::RumbleTest) && m_refs.controllerTester != nullptr) {
                m_refs.controllerTester->setRumble(0, true, 160);
                playSfx(SoundEffect::Confirm);
            } else if (m_hardwareRow == static_cast<std::size_t>(HardwareRow::NetworkPing) &&
                       m_refs.networkDiag != nullptr && m_refs.threadPool != nullptr) {
                m_refs.networkDiag->measureLatencyAsync(*m_refs.threadPool, "https://github.com");
                if (m_refs.renderer != nullptr) {
                    m_refs.renderer->pushToast(tr("فحص الشبكة", "Network Probe"), "github.com", ToastLevel::Info);
                }
                playSfx(SoundEffect::Confirm);
            } else if (m_hardwareRow == static_cast<std::size_t>(HardwareRow::PowerDialog)) {
                m_powerModalOpen = true;
                m_powerActionIdx = 0;
                playSfx(SoundEffect::Confirm);
            }
            break;
        default:
            break;
    }
}

void UIManager::handleSettingsAction(UiAction action) {
    const std::size_t rowCount = static_cast<std::size_t>(SettingsRow::Count);
    auto& cfg = omnilib::core::ConfigManager::instance();

    switch (action) {
        case UiAction::Up:
            m_settingsRow = (m_settingsRow == 0) ? (rowCount - 1) : (m_settingsRow - 1);
            playSfx(SoundEffect::Navigate);
            break;
        case UiAction::Down:
            m_settingsRow = (m_settingsRow + 1) % rowCount;
            playSfx(SoundEffect::Navigate);
            break;
        case UiAction::Left:
        case UiAction::Right:
        case UiAction::Cross: {
            const int dir = (action == UiAction::Left) ? -1 : 1;
            const auto row = static_cast<SettingsRow>(m_settingsRow);

            if (row == SettingsRow::Language) {
                const std::string nextLang = (cfg.getLanguage() == "ar") ? "en" : "ar";
                cfg.setLanguage(nextLang, true);
                omnilib::core::EventBus::instance().enqueue(
                    omnilib::core::EventType::LanguageChanged,
                    std::make_shared<omnilib::core::StringEventPayload>(nextLang)
                );
                playSfx(SoundEffect::Confirm);
            } else if (row == SettingsRow::ThemePreset && m_refs.themeEngine != nullptr) {
                m_refs.themeEngine->cycleNextTheme();
                const auto& p = m_refs.themeEngine->activePalette();
                cfg.setTheme(p.id, true);
                omnilib::core::EventBus::instance().enqueue(
                    omnilib::core::EventType::ThemeChanged,
                    std::make_shared<omnilib::core::StringEventPayload>(p.id, p.display_name)
                );
                playSfx(SoundEffect::Confirm);
            } else if (row == SettingsRow::NightMode && m_refs.themeEngine != nullptr) {
                const bool nextNight = !m_refs.themeEngine->activePalette().is_dark;
                m_refs.themeEngine->setNightMode(nextNight);
                playSfx(SoundEffect::Confirm);
            } else if (row == SettingsRow::CardOpacity && m_refs.themeEngine != nullptr) {
                const int cur = static_cast<int>(m_refs.themeEngine->activePalette().card_opacity);
                const int next = std::max(120, std::min(250, cur + dir * 10));
                m_refs.themeEngine->setCardOpacity(static_cast<std::uint8_t>(next));
                playSfx(SoundEffect::Navigate);
            } else if (row == SettingsRow::SfxMute && m_refs.soundEngine != nullptr) {
                m_refs.soundEngine->setMuted(!m_refs.soundEngine->isMuted());
                playSfx(SoundEffect::Confirm);
            } else if (row == SettingsRow::SfxVolume && m_refs.soundEngine != nullptr) {
                const int cur = static_cast<int>(m_refs.soundEngine->volumePercent());
                const int next = std::max(0, std::min(100, cur + dir * 5));
                m_refs.soundEngine->setVolumePercent(static_cast<std::uint8_t>(next));
                playSfx(SoundEffect::Navigate);
            } else if (row == SettingsRow::DimmerTimeout) {
                const auto cur = cfg.getDimmerTimeoutSec();
                std::size_t idx = 0;
                for (std::size_t i = 0; i < kDimmerPresetsSec.size(); ++i) {
                    if (kDimmerPresetsSec[i] == cur) {
                        idx = i;
                        break;
                    }
                }
                idx = (idx + kDimmerPresetsSec.size() + static_cast<std::size_t>(dir)) % kDimmerPresetsSec.size();
                cfg.setDimmerTimeoutSec(kDimmerPresetsSec[idx], true);
                playSfx(SoundEffect::Navigate);
            } else if (row == SettingsRow::AddRepoUrl && action == UiAction::Cross && m_refs.osk != nullptr && m_refs.repoManager != nullptr) {
                m_refs.osk->open(tr("إضافة رابط مستودع JSON", "Add Repository JSON URL"), "https://",
                                 [this](const OskSessionResult& res) {
                                     if (res.confirmed && !res.text.empty()) {
                                         omnilib::store::RepoSource repo;
                                         repo.name = "Custom Repo";
                                         repo.url = res.text;
                                         repo.enabled = true;
                                         m_refs.repoManager->addRepo(repo);
                                         if (m_refs.threadPool != nullptr) {
                                             m_refs.repoManager->syncAllReposAsync(*m_refs.threadPool);
                                         }
                                     }
                                 });
                playSfx(SoundEffect::Confirm);
            } else if (row == SettingsRow::SyncAllRepos && action == UiAction::Cross &&
                       m_refs.repoManager != nullptr && m_refs.threadPool != nullptr) {
                m_refs.repoManager->syncAllReposAsync(*m_refs.threadPool);
                if (m_refs.renderer != nullptr) {
                    m_refs.renderer->pushToast(tr("مزامنة المستودعات", "Syncing Repositories"), tr("جاري التحديث بالخلفية", "Updating in background"), ToastLevel::Info);
                }
                playSfx(SoundEffect::Confirm);
            }
            break;
        }
        default:
            break;
    }
}

void UIManager::renderTopStatusBar(const ThemePalette& palette, bool rtl) {
    auto* r = m_refs.renderer;
    r->drawFilledRect(0, 0, Renderer::kLogicalWidth, 56, RgbaColor{0, 0, 0, 145});
    r->drawFilledRect(0, 55, Renderer::kLogicalWidth, 1, palette.card_border);

    const std::array<std::string, 5> tabNames = {
        tr("المتجر", "Store"),
        tr("التحميلات", "Downloads"),
        tr("الملفات", "Files"),
        tr("العتاد", "Hardware"),
        tr("الإعدادات", "Settings")
    };

    constexpr int tabW = 126;
    const int tabsStartX = rtl ? (Renderer::kLogicalWidth - 24 - 5 * (tabW + 8)) : 24;
    for (int i = 0; i < 5; ++i) {
        const int drawSlot = rtl ? (4 - i) : i;
        const int tx = tabsStartX + drawSlot * (tabW + 8);
        const bool active = (static_cast<int>(m_activeTab) == i);
        r->drawRoundedPanel(tx, 10, tabW, 36,
                            active ? RgbaColor{palette.accent_glow.r, palette.accent_glow.g, palette.accent_glow.b, 55} : palette.card_bg,
                            palette.card_border, active, palette.accent_glow);
        r->drawTextAligned(tabNames[static_cast<std::size_t>(i)], tx + 6, 17, tabW - 12,
                           FontRole::Regular, active ? palette.text_primary : palette.text_secondary,
                           TextAlign::Center, rtl);
    }

    char statusBuf[160];
    const float hddFreeGb = static_cast<float>(m_cachedMemory.user_available_bytes) / (1024.0f * 1024.0f);
    std::snprintf(statusBuf, sizeof(statusBuf), "CELL %.0fC | RSX %.0fC | RAM %.0fMB | %s | %s",
                  m_cachedThermal.valid ? m_cachedThermal.cell_temp_c : 0.0f,
                  m_cachedThermal.valid ? m_cachedThermal.rsx_temp_c : 0.0f,
                  hddFreeGb,
                  m_cachedNet.ip_address.c_str(),
                  formatClockHHMM().c_str());

    const int statusX = rtl ? 24 : 710;
    const int statusW = 540;
    r->drawTextAligned(statusBuf, statusX, 18, statusW, FontRole::Small,
                       palette.text_secondary, rtl ? TextAlign::Left : TextAlign::Right, false);
}

void UIManager::renderBottomControlBar(const ThemePalette& palette, bool rtl) {
    auto* r = m_refs.renderer;
    r->drawFilledRect(0, Renderer::kLogicalHeight - 44, Renderer::kLogicalWidth, 44, RgbaColor{0, 0, 0, 155});
    r->drawFilledRect(0, Renderer::kLogicalHeight - 44, Renderer::kLogicalWidth, 1, palette.card_border);

    std::string legend;
    if (m_activeTab == ScreenTab::Store) {
        legend = tr("[L1/R1] التبويب   [X] التفاصيل   [□] التصنيف   [Δ] البحث   [L2] نمط العرض",
                    "[L1/R1] Tab   [X] Details   [Square] Category   [Triangle] Search   [L2] View");
    } else if (m_activeTab == ScreenTab::Downloads) {
        legend = tr("[L1/R1] التبويب   [X] إيقاف/استئناف   [□] إلغاء   [Δ] تنظيف المكتمل",
                    "[L1/R1] Tab   [X] Pause/Resume   [Square] Cancel   [Triangle] Clear Done");
    } else if (m_activeTab == ScreenTab::FileManager) {
        legend = tr("[←/→] تبديل اللوحة   [X] فتح/تحرير   [O] للأعلى   [□] نسخ للوحة الأخرى   [Δ] حذف",
                    "[L/R] Switch Pane   [X] Open/Edit   [O] Up   [Square] Copy Across   [Triangle] Delete");
    } else if (m_activeTab == ScreenTab::Hardware) {
        legend = tr("[↑/↓] اختيار   [←/→] تعديل المروحة   [X] تنفيذ الاختبار / قائمة الطاقة",
                    "[Up/Down] Select   [L/R] Adjust Fan   [X] Run Test / Power Menu");
    } else {
        legend = tr("[↑/↓] اختيار   [←/→/X] تغيير القيمة   [L1/R1] التنقل بين الشاشات",
                    "[Up/Down] Select   [L/R/X] Change Value   [L1/R1] Switch Screen");
    }

    r->drawTextAligned(legend, 28, Renderer::kLogicalHeight - 33, Renderer::kLogicalWidth - 56,
                       FontRole::Small, palette.text_secondary, TextAlign::Center, rtl);
}

void UIManager::renderStoreView(const ThemePalette& palette, bool rtl) {
    auto* r = m_refs.renderer;

    // Header filter strip
    const auto cat = kCategoryCycle[m_storeCategoryIdx % 8];
    const std::string catText = tr("التصنيف: ", "Category: ") + omnilib::store::categoryToString(cat);
    const std::string searchText = m_storeSearchQuery.empty()
        ? tr("البحث: الكل (اضغط Δ)", "Search: All (Press Triangle)")
        : (tr("البحث: ", "Search: ") + m_storeSearchQuery);

    r->drawRoundedPanel(28, 70, Renderer::kLogicalWidth - 56, 44, palette.card_bg, palette.card_border, false);
    r->drawTextAligned(catText + "   |   " + searchText, 44, 81, Renderer::kLogicalWidth - 88,
                       FontRole::Regular, palette.text_primary, rtl ? TextAlign::Right : TextAlign::Left, rtl);

    if (m_storeItems.empty()) {
        r->drawRoundedPanel(180, 240, Renderer::kLogicalWidth - 360, 140, palette.card_bg, palette.card_border, false);
        r->drawTextAligned(tr("لا توجد عناصر مطابقة في المستودعات المحلية", "No matching items in local repositories"),
                           200, 294, Renderer::kLogicalWidth - 400, FontRole::Bold, palette.text_secondary, TextAlign::Center, rtl);
        return;
    }

    if (m_storeViewMode == StoreViewMode::Grid) {
        constexpr int cols = 4;
        constexpr int cardW = 286;
        constexpr int cardH = 236;
        constexpr int gap = 18;
        const std::size_t pageStart = (m_storeSelectedIdx / 8) * 8;

        for (std::size_t i = 0; i < 8 && (pageStart + i) < m_storeItems.size(); ++i) {
            const std::size_t idx = pageStart + i;
            const auto& item = m_storeItems[idx];
            const int row = static_cast<int>(i / cols);
            const int col = static_cast<int>(i % cols);
            const int cx = 34 + (rtl ? (cols - 1 - col) : col) * (cardW + gap);
            const int cy = 128 + row * (cardH + gap);
            const bool selected = (idx == m_storeSelectedIdx);

            r->drawRoundedPanel(cx, cy, cardW, cardH, palette.card_bg, palette.card_border, selected, palette.accent_glow);

            if (m_refs.textureCache != nullptr && m_refs.threadPool != nullptr && !item.icon_url.empty()) {
                SDL_Texture* cover = m_refs.textureCache->requestTexture(item.icon_url, *m_refs.threadPool);
                if (cover != nullptr) {
                    r->drawTextureRect(cover, cx + 12, cy + 12, cardW - 24, 132, true);
                } else {
                    r->drawFilledRect(cx + 12, cy + 12, cardW - 24, 132, RgbaColor{255, 255, 255, 16});
                }
            } else {
                r->drawFilledRect(cx + 12, cy + 12, cardW - 24, 132, RgbaColor{255, 255, 255, 16});
            }

            r->drawTextAligned(item.title, cx + 12, cy + 154, cardW - 24, FontRole::Bold,
                               palette.text_primary, rtl ? TextAlign::Right : TextAlign::Left, rtl);
            const std::string meta = item.title_id + "  •  " + formatSize(item.size_bytes);
            r->drawTextAligned(meta, cx + 12, cy + 190, cardW - 24, FontRole::Small,
                               palette.text_secondary, rtl ? TextAlign::Right : TextAlign::Left, false);
        }
    } else if (m_storeViewMode == StoreViewMode::List) {
        const std::size_t pageStart = (m_storeSelectedIdx / 7) * 7;
        for (std::size_t i = 0; i < 7 && (pageStart + i) < m_storeItems.size(); ++i) {
            const std::size_t idx = pageStart + i;
            const auto& item = m_storeItems[idx];
            const int ry = 130 + static_cast<int>(i) * 72;
            const bool selected = (idx == m_storeSelectedIdx);
            r->drawRoundedPanel(32, ry, Renderer::kLogicalWidth - 64, 62, palette.card_bg, palette.card_border, selected, palette.accent_glow);
            r->drawTextAligned(item.title, 52, ry + 10, 740, FontRole::Bold, palette.text_primary,
                               rtl ? TextAlign::Right : TextAlign::Left, rtl);
            r->drawTextAligned(item.title_id + " | v" + item.version + " | " + formatSize(item.size_bytes),
                               810, ry + 18, 410, FontRole::Small, palette.text_secondary, TextAlign::Right, false);
        }
    } else {
        // Showcase mode
        const auto& item = m_storeItems[m_storeSelectedIdx];
        r->drawRoundedPanel(44, 134, Renderer::kLogicalWidth - 88, 500, palette.card_bg, palette.card_border, true, palette.accent_glow);
        if (m_refs.textureCache != nullptr && m_refs.threadPool != nullptr && !item.icon_url.empty()) {
            SDL_Texture* cover = m_refs.textureCache->requestTexture(item.icon_url, *m_refs.threadPool);
            r->drawTextureRect(cover, 72, 166, 360, 420, true);
        }
        r->drawTextAligned(item.title, 464, 174, 720, FontRole::Title, palette.text_primary,
                           rtl ? TextAlign::Right : TextAlign::Left, rtl);
        r->drawTextAligned(item.title_id + "  |  " + formatSize(item.size_bytes) + "  |  " +
                           omnilib::store::compatibilityToString(item.compatibility),
                           464, 226, 720, FontRole::Regular, palette.accent_glow,
                           rtl ? TextAlign::Right : TextAlign::Left, false);
        r->drawTextAligned(item.description.empty() ? tr("لا يوجد وصف إضافي.", "No description provided.") : item.description,
                           464, 276, 720, FontRole::Regular, palette.text_secondary,
                           rtl ? TextAlign::Right : TextAlign::Left, rtl);
    }
}

void UIManager::renderStoreDetailsModal(const ThemePalette& palette, bool rtl) {
    if (m_storeSelectedIdx >= m_storeItems.size()) {
        return;
    }
    auto* r = m_refs.renderer;
    const auto& item = m_storeItems[m_storeSelectedIdx];
    r->drawFilledRect(0, 0, Renderer::kLogicalWidth, Renderer::kLogicalHeight, RgbaColor{0, 0, 0, 175});
    r->drawRoundedPanel(120, 88, Renderer::kLogicalWidth - 240, Renderer::kLogicalHeight - 176,
                        palette.card_bg, palette.accent_glow, true, palette.accent_glow);

    std::string visualUrl = item.icon_url;
    if (!item.screenshot_urls.empty()) {
        visualUrl = item.screenshot_urls[m_storeScreenshotIdx % item.screenshot_urls.size()];
    }
    if (m_refs.textureCache != nullptr && m_refs.threadPool != nullptr && !visualUrl.empty()) {
        SDL_Texture* preview = m_refs.textureCache->requestTexture(visualUrl, *m_refs.threadPool);
        r->drawTextureRect(preview, 152, 126, 380, 380, true);
    }

    r->drawTextAligned(item.title, 560, 128, 560, FontRole::Title, palette.text_primary,
                       rtl ? TextAlign::Right : TextAlign::Left, rtl);
    r->drawTextAligned("ID: " + item.title_id + "  •  v" + item.version + "  •  " + formatSize(item.size_bytes),
                       560, 182, 560, FontRole::Regular, palette.accent_glow,
                       rtl ? TextAlign::Right : TextAlign::Left, false);
    r->drawTextAligned(item.description, 560, 232, 560, FontRole::Regular, palette.text_secondary,
                       rtl ? TextAlign::Right : TextAlign::Left, rtl);
    r->drawTextAligned(tr("[X] تحميل الآن   [□] مفضلة   [←/→] لقطات الشاشة   [O] إغلاق",
                          "[X] Download   [Square] Favorite   [L/R] Screenshots   [O] Close"),
                       152, 564, Renderer::kLogicalWidth - 304, FontRole::Small, palette.text_primary, TextAlign::Center, rtl);
}

void UIManager::renderDownloadsView(const ThemePalette& palette, bool rtl) {
    auto* r = m_refs.renderer;
    if (m_downloadSnapshot.empty()) {
        r->drawRoundedPanel(200, 240, Renderer::kLogicalWidth - 400, 140, palette.card_bg, palette.card_border, false);
        r->drawTextAligned(tr("طابور التحميلات فارغ حالياً", "Download queue is currently empty"),
                           220, 294, Renderer::kLogicalWidth - 440, FontRole::Bold, palette.text_secondary, TextAlign::Center, rtl);
        return;
    }

    const std::size_t pageStart = (m_downloadSelectedIdx / 6) * 6;
    for (std::size_t i = 0; i < 6 && (pageStart + i) < m_downloadSnapshot.size(); ++i) {
        const std::size_t idx = pageStart + i;
        const auto& task = m_downloadSnapshot[idx];
        const int y = 80 + static_cast<int>(i) * 94;
        const bool selected = (idx == m_downloadSelectedIdx);

        r->drawRoundedPanel(34, y, Renderer::kLogicalWidth - 68, 82, palette.card_bg, palette.card_border, selected, palette.accent_glow);
        r->drawTextAligned(task.title, 54, y + 10, 720, FontRole::Bold, palette.text_primary,
                           rtl ? TextAlign::Right : TextAlign::Left, rtl);

        char statsBuf[128];
        std::snprintf(statsBuf, sizeof(statsBuf), "%s  •  %.1f%%  •  %.0f KB/s  •  ETA %us",
                      omnilib::network::DownloadManager::stateToString(task.state),
                      static_cast<double>(task.progress_percent),
                      task.speed_bps / 1024.0,
                      static_cast<unsigned>(task.eta_seconds));
        r->drawTextAligned(statsBuf, 780, y + 14, 440, FontRole::Small, palette.text_secondary, TextAlign::Right, false);

        r->drawProgressBar(54, y + 48, Renderer::kLogicalWidth - 108, 16,
                           task.progress_percent / 100.0f,
                           palette.accent_glow, RgbaColor{255, 255, 255, 24}, palette.card_border);
    }
}

void UIManager::renderFileManagerView(const ThemePalette& palette, bool rtl) {
    if (m_refs.fileManager == nullptr) {
        return;
    }
    auto* r = m_refs.renderer;

    const std::array<omnilib::fs::PaneSide, 2> sides = {
        omnilib::fs::PaneSide::Left,
        omnilib::fs::PaneSide::Right
    };

    constexpr int paneW = 596;
    constexpr int paneH = 574;
    for (int p = 0; p < 2; ++p) {
        const auto side = sides[static_cast<std::size_t>(p)];
        const auto snap = m_refs.fileManager->getPaneSnapshot(side);
        const bool active = (m_activePane == side);
        const int px = (p == 0) ? 34 : 650;

        r->drawRoundedPanel(px, 76, paneW, paneH, palette.card_bg, palette.card_border, active, palette.accent_glow);
        r->drawTextAligned(snap.current_path, px + 14, 88, paneW - 28, FontRole::Bold,
                           active ? palette.accent_glow : palette.text_primary, TextAlign::Left, false);

        const std::size_t pageStart = (snap.selected_index / 12) * 12;
        for (std::size_t i = 0; i < 12 && (pageStart + i) < snap.entries.size(); ++i) {
            const std::size_t idx = pageStart + i;
            const auto& entry = snap.entries[idx];
            const int ey = 128 + static_cast<int>(i) * 42;
            const bool sel = active && (idx == snap.selected_index);

            if (sel) {
                r->drawFilledRect(px + 10, ey, paneW - 20, 36,
                                  RgbaColor{palette.accent_glow.r, palette.accent_glow.g, palette.accent_glow.b, 50});
            }
            const std::string label = std::string(entry.is_dir ? "[DIR] " : "      ") + entry.name;
            r->drawTextAligned(label, px + 18, ey + 7, paneW - 140, FontRole::Small, palette.text_primary, TextAlign::Left, false);
            if (!entry.is_dir) {
                r->drawTextAligned(formatSize(entry.size_bytes), px + paneW - 122, ey + 7, 104,
                                   FontRole::Small, palette.text_secondary, TextAlign::Right, false);
            }
        }
    }
    (void)rtl;
}

void UIManager::renderHardwareView(const ThemePalette& palette, bool rtl) {
    auto* r = m_refs.renderer;
    const auto cfg = omnilib::core::ConfigManager::instance().getSnapshot();

    const std::array<std::string, 5> labels = {
        tr("سياسة المروحة", "Fan Policy"),
        tr("سرعة المروحة / الهدف", "Fan Speed / Target"),
        tr("اختبار اهتزاز DualShock 3", "DualShock 3 Rumble Test"),
        tr("اختبار زمن استجابة الشبكة", "Network Latency Ping"),
        tr("قائمة الطاقة الآمنة", "Safe Power Actions")
    };

    for (std::size_t i = 0; i < labels.size(); ++i) {
        const int y = 84 + static_cast<int>(i) * 76;
        const bool sel = (m_hardwareRow == i);
        r->drawRoundedPanel(36, y, 740, 64, palette.card_bg, palette.card_border, sel, palette.accent_glow);
        r->drawTextAligned(labels[i], 56, y + 18, 420, FontRole::Bold, palette.text_primary,
                           rtl ? TextAlign::Right : TextAlign::Left, rtl);

        std::string val;
        if (i == 0) {
            val = (cfg.fanMode == omnilib::core::FanControlMode::Dynamic) ? "Dynamic"
                : (cfg.fanMode == omnilib::core::FanControlMode::Manual ? "Manual" : "Syscon");
        } else if (i == 1) {
            val = std::to_string(cfg.manualFanSpeedPercent) + "% / " + std::to_string(cfg.targetMaxTempC) + "C";
        } else if (i == 2) {
            val = m_cachedPad.connected ? tr("متصل - اضغط X", "Connected - Press X") : tr("اضغط X للاختبار", "Press X to Test");
        } else if (i == 3) {
            val = (m_cachedNet.last_latency_ms >= 0.0)
                ? (std::to_string(static_cast<int>(m_cachedNet.last_latency_ms)) + " ms")
                : "Press X";
        } else {
            val = tr("اضغط X للفتح", "Press X to Open");
        }
        r->drawTextAligned(val, 490, y + 20, 260, FontRole::Regular, palette.accent_glow, TextAlign::Right, rtl);
    }

    // Telemetry summary card on the side
    r->drawRoundedPanel(800, 84, 444, 540, palette.card_bg, palette.card_border, false);
    r->drawTextAligned(tr("مراقب العتاد المباشر", "Live Telemetry"), 820, 102, 404, FontRole::Bold, palette.accent_glow, TextAlign::Center, rtl);

    char tbuf[128];
    std::snprintf(tbuf, sizeof(tbuf), "CELL: %.1f C (%.1f F)", m_cachedThermal.cell_temp_c, m_cachedThermal.cell_temp_f);
    r->drawTextAligned(tbuf, 824, 158, 396, FontRole::Regular, palette.text_primary, TextAlign::Left, false);

    std::snprintf(tbuf, sizeof(tbuf), "RSX : %.1f C (%.1f F)", m_cachedThermal.rsx_temp_c, m_cachedThermal.rsx_temp_f);
    r->drawTextAligned(tbuf, 824, 196, 396, FontRole::Regular, palette.text_primary, TextAlign::Left, false);

    std::snprintf(tbuf, sizeof(tbuf), "RAM Used: %.1f%% (%llu MB)",
                  static_cast<double>(m_cachedMemory.used_percent),
                  static_cast<unsigned long long>(m_cachedMemory.user_used_bytes / (1024ULL * 1024ULL)));
    r->drawTextAligned(tbuf, 824, 246, 396, FontRole::Regular, palette.text_secondary, TextAlign::Left, false);

    r->drawTextAligned("FW: " + m_cachedSysInfo.firmware_version + " (" + m_cachedSysInfo.exploit_label + ")",
                       824, 294, 396, FontRole::Small, palette.text_secondary, TextAlign::Left, false);
    r->drawTextAligned("IDPS: " + m_cachedSysInfo.masked_idps, 824, 326, 396, FontRole::Small, palette.text_secondary, TextAlign::Left, false);
    r->drawTextAligned("IP: " + m_cachedNet.ip_address + " (" + m_cachedNet.link_label + ")",
                       824, 360, 396, FontRole::Small, palette.text_secondary, TextAlign::Left, false);
}

void UIManager::renderSettingsView(const ThemePalette& palette, bool rtl) {
    auto* r = m_refs.renderer;
    const auto cfg = omnilib::core::ConfigManager::instance().getSnapshot();

    const std::array<std::string, 9> labels = {
        tr("اللغة / Language", "Language"),
        tr("الثيم النشط", "Active Theme"),
        tr("الوضع الليلي", "Night Mode"),
        tr("شفافية البطاقات", "Card Opacity"),
        tr("كتم المؤثرات الصوتية", "Mute Sound Effects"),
        tr("مستوى صوت الواجهة", "UI SFX Volume"),
        tr("مؤقت التعتيم التلقائي", "Screen Dimmer Timeout"),
        tr("إضافة مستودع JSON", "Add Repository JSON URL"),
        tr("مزامنة جميع المستودعات الآن", "Sync All Repositories Now")
    };

    const std::size_t pageStart = (m_settingsRow / 8) * 8;
    for (std::size_t i = 0; i < 8 && (pageStart + i) < labels.size(); ++i) {
        const std::size_t idx = pageStart + i;
        const int y = 78 + static_cast<int>(i) * 72;
        const bool sel = (m_settingsRow == idx);
        r->drawRoundedPanel(44, y, Renderer::kLogicalWidth - 88, 60, palette.card_bg, palette.card_border, sel, palette.accent_glow);
        r->drawTextAligned(labels[idx], 68, y + 17, 680, FontRole::Bold, palette.text_primary,
                           rtl ? TextAlign::Right : TextAlign::Left, rtl);

        std::string val;
        switch (static_cast<SettingsRow>(idx)) {
            case SettingsRow::Language:      val = (cfg.language == "ar") ? "العربية (RTL)" : "English (LTR)"; break;
            case SettingsRow::ThemePreset:   val = palette.display_name; break;
            case SettingsRow::NightMode:     val = palette.is_dark ? "ON" : "OFF"; break;
            case SettingsRow::CardOpacity:   val = std::to_string(palette.card_opacity); break;
            case SettingsRow::SfxMute:       val = (m_refs.soundEngine && m_refs.soundEngine->isMuted()) ? "Muted" : "Active"; break;
            case SettingsRow::SfxVolume:     val = std::to_string(m_refs.soundEngine ? m_refs.soundEngine->volumePercent() : cfg.sfxVolumePercent) + "%"; break;
            case SettingsRow::DimmerTimeout: val = (cfg.dimmerTimeoutSec == 0) ? "OFF" : (std::to_string(cfg.dimmerTimeoutSec) + "s"); break;
            case SettingsRow::AddRepoUrl:    val = "[X] OSK"; break;
            case SettingsRow::SyncAllRepos:  val = "[X] Sync"; break;
            default: break;
        }
        r->drawTextAligned(val, 780, y + 17, 420, FontRole::Regular, palette.accent_glow,
                           rtl ? TextAlign::Left : TextAlign::Right, rtl);
    }
}

void UIManager::renderTextEditorModal(const ThemePalette& palette, bool rtl) {
    auto* r = m_refs.renderer;
    r->drawFilledRect(0, 0, Renderer::kLogicalWidth, Renderer::kLogicalHeight, RgbaColor{0, 0, 0, 195});
    r->drawRoundedPanel(72, 64, Renderer::kLogicalWidth - 144, Renderer::kLogicalHeight - 128,
                        palette.card_bg, palette.accent_glow, true, palette.accent_glow);

    const auto meta = m_textEditor.getMetadata();
    r->drawTextAligned(meta.file_path + (meta.dirty ? " *" : ""), 96, 80, Renderer::kLogicalWidth - 192,
                       FontRole::Bold, palette.accent_glow, TextAlign::Left, false);

    const auto lines = m_textEditor.loadPage(m_textPageStart, 18);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::size_t lineNo = m_textPageStart + i;
        const int y = 122 + static_cast<int>(i) * 26;
        if (lineNo == m_textCursorLine) {
            r->drawFilledRect(88, y - 2, Renderer::kLogicalWidth - 176, 24,
                              RgbaColor{palette.accent_glow.r, palette.accent_glow.g, palette.accent_glow.b, 55});
        }
        char num[16];
        std::snprintf(num, sizeof(num), "%4zu | ", lineNo + 1);
        r->drawTextAligned(std::string(num) + lines[i], 96, y, Renderer::kLogicalWidth - 192,
                           FontRole::Small, palette.text_primary, TextAlign::Left, false);
    }
    (void)rtl;
}

void UIManager::renderImageViewerModal(const ThemePalette& palette, bool rtl) {
    auto* r = m_refs.renderer;
    r->drawFilledRect(0, 0, Renderer::kLogicalWidth, Renderer::kLogicalHeight, RgbaColor{0, 0, 0, 215});
    m_imageViewer.render(r->sdlRenderer(), Renderer::kLogicalWidth, Renderer::kLogicalHeight);
    r->drawTextAligned(m_imageViewer.info().file_path + tr("  |  [□/Δ] تكبير  [O] إغلاق", "  |  [Square/Tri] Zoom  [O] Close"),
                       40, 22, Renderer::kLogicalWidth - 80, FontRole::Small, palette.text_primary, TextAlign::Center, rtl);
}

void UIManager::renderPowerConfirmModal(const ThemePalette& palette, bool rtl) {
    auto* r = m_refs.renderer;
    r->drawFilledRect(0, 0, Renderer::kLogicalWidth, Renderer::kLogicalHeight, RgbaColor{0, 0, 0, 195});
    r->drawRoundedPanel(320, 170, 640, 340, palette.card_bg, palette.danger, true, palette.danger);
    r->drawTextAligned(tr("تأكيد إجراءات الطاقة الآمنة", "Confirm Safe Power Action"),
                       340, 196, 600, FontRole::Title, palette.text_primary, TextAlign::Center, rtl);

    const std::array<std::string, 4> actions = {
        tr("الخروج إلى XMB", "Return to XMB"),
        tr("إعادة تشغيل ناعمة", "Soft Reboot"),
        tr("إعادة تشغيل صلبة", "Hard Reboot"),
        tr("إيقاف تشغيل الجهاز", "Shutdown PS3")
    };
    for (std::size_t i = 0; i < actions.size(); ++i) {
        const int y = 258 + static_cast<int>(i) * 48;
        const bool sel = (m_powerActionIdx == i);
        r->drawRoundedPanel(370, y, 540, 40, palette.card_bg, palette.card_border, sel, palette.danger);
        r->drawTextAligned(actions[i], 386, y + 9, 508, FontRole::Regular, palette.text_primary, TextAlign::Center, rtl);
    }
}

void UIManager::renderFallbackOskModal(const ThemePalette& palette, bool rtl) {
    if (m_refs.osk == nullptr) {
        return;
    }
    auto* r = m_refs.renderer;
    r->drawFilledRect(0, 0, Renderer::kLogicalWidth, Renderer::kLogicalHeight, RgbaColor{0, 0, 0, 200});
    r->drawRoundedPanel(180, 110, 920, 480, palette.card_bg, palette.accent_glow, true, palette.accent_glow);

    r->drawTextAligned(m_refs.osk->promptTitle(), 210, 130, 860, FontRole::Bold, palette.accent_glow, TextAlign::Center, rtl);
    r->drawRoundedPanel(220, 174, 840, 50, RgbaColor{0, 0, 0, 160}, palette.card_border, false);
    r->drawTextAligned(m_refs.osk->currentText() + "_", 240, 188, 800, FontRole::Regular, palette.text_primary,
                       m_refs.osk->layoutMode() == OskLayoutMode::Arabic ? TextAlign::Right : TextAlign::Left,
                       m_refs.osk->layoutMode() == OskLayoutMode::Arabic);

    const auto& grid = m_refs.osk->activeKeyGrid();
    const int curR = m_refs.osk->cursorRow();
    const int curC = m_refs.osk->cursorCol();

    for (std::size_t row = 0; row < grid.size(); ++row) {
        for (std::size_t col = 0; col < grid[row].size(); ++col) {
            const int kx = 230 + static_cast<int>(col) * 80;
            const int ky = 248 + static_cast<int>(row) * 66;
            const bool active = (static_cast<int>(row) == curR && static_cast<int>(col) == curC);
            r->drawRoundedPanel(kx, ky, 72, 56, palette.card_bg, palette.card_border, active, palette.accent_glow);
            r->drawTextAligned(grid[row][col], kx + 4, ky + 16, 64, FontRole::Regular,
                               palette.text_primary, TextAlign::Center,
                               m_refs.osk->layoutMode() == OskLayoutMode::Arabic);
        }
    }

    r->drawTextAligned(tr("[X] إدخال  [□] حذف  [Δ] مسافة  [Select] تغيير اللغة  [Start] تأكيد  [O] إلغاء",
                          "[X] Key  [Square] Backspace  [Tri] Space  [Select] Layout  [Start] OK  [O] Cancel"),
                       200, 534, 880, FontRole::Small, palette.text_secondary, TextAlign::Center, rtl);
}

void UIManager::playSfx(SoundEffect sfx) const {
    if (m_refs.soundEngine != nullptr) {
        m_refs.soundEngine->play(sfx);
    }
}

std::string UIManager::formatSize(std::uint64_t bytes) {
    char buf[48];
    if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    return std::string(buf);
}

std::string UIManager::formatClockHHMM() {
    const std::time_t now = std::time(nullptr);
    std::tm tmBuf{};
#ifdef _WIN32
    localtime_s(&tmBuf, &now);
#else
    localtime_r(&now, &tmBuf);
#endif
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", tmBuf.tm_hour, tmBuf.tm_min);
    return std::string(buf);
}

} // namespace omnilib::ui
