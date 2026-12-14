#pragma once

#include "fyre/bridge/engine_host.hpp"
#include "fyre/bridge/types.hpp"
#include "fyre/lvgl/diagnostics.h"
#include "fyre/lvgl/lifecycle.h"
#include "fyre/lvgl/lvgl_reconciler.h"
#include "fyre/lvgl/navigation.h"
#include "fyre/lvgl/node_store.h"

#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

struct _lv_obj_t;
typedef struct _lv_obj_t lv_obj_t;
struct _lv_group_t;
typedef struct _lv_group_t lv_group_t;

namespace fyre::lvgl {

class FyreEngine;

struct ErrorBannerState {
    bool visible = false;
    std::string url;
    std::string message;
    std::optional<int32_t> statusCode;
    bool isOffline = false;
};

// Per-tab session state owning FyreNodeStore, NavigationCoordinator, LvglReconciler,
// FIFO pendingDialogs, ConnectionState, modals, and lifecycle presentation (`SPEC.md` §4.1 & §9).
// Strictly unidirectional: user interactions flow upward via EditControl/Activate/CustomEvent ONLY.
class FyreTabSession {
public:
    FyreTabSession(FyreEngine& engine, bridge::TabId tabId);
    ~FyreTabSession();

    FyreTabSession(const FyreTabSession&) = delete;
    FyreTabSession& operator=(const FyreTabSession&) = delete;

    [[nodiscard]] bridge::TabId tabId() const noexcept { return m_tabId; }
    [[nodiscard]] FyreNodeStore& nodeStore() noexcept { return m_store; }
    [[nodiscard]] const FyreNodeStore& nodeStore() const noexcept { return m_store; }
    [[nodiscard]] NavigationCoordinator& navigation() noexcept { return m_navigation; }
    [[nodiscard]] const NavigationCoordinator& navigation() const noexcept { return m_navigation; }
    [[nodiscard]] LvglReconciler& reconciler() noexcept { return m_reconciler; }
    [[nodiscard]] const LvglReconciler& reconciler() const noexcept { return m_reconciler; }

    void mount(lv_obj_t* container, lv_group_t* focusGroup = nullptr);
    void unmount();

    void setOnNavigationCallback(std::function<void(const bridge::NavigationEvent&)> cb);
    void setDarkMode(bool darkMode);
    void setDisplayScaleFactor(double scaleFactor) noexcept { m_scaleFactor = scaleFactor; }
    void setSafeAreaInsets(const bridge::CSSEnv& env);
    [[nodiscard]] const bridge::CSSEnv& cssEnv() const noexcept { return m_cssEnv; }

    void navigate(std::string_view url);
    void reload();
    void goBack();
    void goForward();
    void goHistory(int64_t delta);
    void popToRoot();

    // Modal sheet & full-screen cover presentations (`SPEC.md` §9.1)
    void presentSheet(std::string url, std::string title = "Sheet");
    void presentFullScreenCover(std::string url, std::string title = "Full Screen Cover");
    void dismissSheet(bool async = false);
    void dismissFullScreenCover(bool async = false);

    // Strictly unidirectional upward input dispatch (with frozen-snapshot suppression FYRE-EVT-002
    // and strict RFC 8259 JSON validation FYRE-EVT-001).
    void dispatchActivate(bridge::NodeId nodeId);
    void dispatchEditControl(bridge::NodeId nodeId, const bridge::ControlState& state);
    void dispatchKey(
        std::optional<bridge::NodeId> nodeId,
        std::string key,
        std::string code,
        bool isDown,
        uint32_t modifiers = 0);
    void dispatchIme(bridge::NodeId nodeId, bridge::ImePhase phase, std::string text);
    void dispatchFocus(std::optional<bridge::NodeId> nodeId);
    void dispatchHover(bridge::NodeId nodeId, bool isHovering);
    bool dispatchCustomEvent(
        bridge::NodeId nodeId,
        std::string name,
        std::optional<std::string> detailJson = std::nullopt);

    // FIFO Pending Dialog Queue (`SPEC.md` §9.2)
    [[nodiscard]] const std::deque<bridge::DialogRequest>& pendingDialogs() const noexcept {
        return m_pendingDialogs;
    }
    [[nodiscard]] const bridge::DialogRequest* activeDialog() const noexcept {
        return m_pendingDialogs.empty() ? nullptr : &m_pendingDialogs.front();
    }
    bool respondToDialog(
        uint64_t requestId,
        bool accepted,
        std::optional<std::string> text = std::nullopt,
        bool asyncWidgetClose = false);
    void cancelAllPendingDialogs();

    // Connection state, error banner, lifecycle overlays & frozen snapshots
    [[nodiscard]] const bridge::ConnectionState& connectionState() const noexcept { return m_connectionState; }
    [[nodiscard]] bool hasRenderedBody() const noexcept { return m_store.rootId().has_value(); }
    [[nodiscard]] const ErrorBannerState& errorBanner() const noexcept { return m_errorBanner; }
    void dismissErrorBanner(bool async = false);
    void retryLastFailure(bool async = false);

    [[nodiscard]] const std::optional<ResolvedLifecycleTemplate>& activeLifecycleTemplate() const noexcept {
        return m_activeLifecycleTemplate;
    }
    [[nodiscard]] bool isShowingLifecycleReplace() const noexcept { return m_showingLifecycleReplace; }
    void triggerLifecycleAction(std::string_view action, bool async = false);

    // Live mounted overlay widget accessors (for inspection & interactive tests)
    [[nodiscard]] lv_obj_t* lifecycleOverlayObject() const noexcept { return m_lifecycleContainer; }
    [[nodiscard]] lv_obj_t* errorBannerObject() const noexcept { return m_errorBannerObj; }
    [[nodiscard]] lv_obj_t* dialogObject() const noexcept { return m_dialogObj; }
    [[nodiscard]] lv_obj_t* dialogPromptInput() const noexcept { return m_dialogPromptInput; }
    [[nodiscard]] lv_obj_t* sheetModalObject() const noexcept { return m_sheetModalObj; }
    [[nodiscard]] lv_obj_t* coverModalObject() const noexcept { return m_coverModalObj; }

    void setFrozenSnapshotPreview(std::optional<FyreNodeSnapshot> snapshot);
    [[nodiscard]] bool isRenderingFrozenSnapshot() const noexcept { return m_frozenSnapshot.has_value(); }

    void syncGeometry();
    size_t pollAsyncMedia();
    void handleMemoryPressure(uint8_t level);

    // Restorable session state (`SPEC.md` §4.4)
    [[nodiscard]] FyreRestorableSessionState captureRestorableState() const;
    bool restoreFromState(const FyreRestorableSessionState& state);

    // Host event handlers (invoked by FyreEngine)
    void handleRenderCommit(const bridge::RenderCommit& commit);
    void handleNavigation(const bridge::NavigationEvent& event);
    void handleDialogRequest(const bridge::DialogRequest& request);
    void handleNavigationFailure(const bridge::NavigationFailure& failure);
    void handleConnectionState(const bridge::ConnectionState& state);

private:
    struct CallbackToken {
        std::weak_ptr<bool> alive;
        FyreTabSession* session = nullptr;
    };

    void attachSafeClickCallback(lv_obj_t* btn, void (*handler)(FyreTabSession*));
    void scheduleDeleteObject(lv_obj_t*& slot, bool async, bool isMsgbox = false);
    void cancelAndFlushPendingAsyncDeletes();
    void dispatchInputGuarded(const bridge::InputEvent& ev, bridge::NodeId nodeId);
    std::string resolveNavigationUrl(std::string_view url) const;
    void presentActiveDialogOnLvgl();
    void dismissDialogWidget(bool async = false);
    void presentModalsOnLvgl();
    void dismissModalWidgets(bool async = false);
    void updateLifecycleOverlay(bridge::LifecycleKind kind);
    void renderLifecycleOverlayOnLvgl();
    void clearLifecycleOverlay(bool async = false);
    void renderErrorBannerOnLvgl();
    void clearErrorBannerWidget(bool async = false);

    FyreEngine& m_engine;
    bridge::TabId m_tabId = 0;
    FyreNodeStore m_store;
    NavigationCoordinator m_navigation;
    LvglReconciler m_reconciler;

    lv_obj_t* m_mountContainer = nullptr;
    lv_group_t* m_focusGroup = nullptr;
    lv_obj_t* m_dialogObj = nullptr;
    lv_obj_t* m_dialogPromptInput = nullptr;
    lv_obj_t* m_lifecycleContainer = nullptr;
    lv_obj_t* m_errorBannerObj = nullptr;
    lv_obj_t* m_sheetModalObj = nullptr;
    lv_obj_t* m_coverModalObj = nullptr;

    std::shared_ptr<bool> m_aliveToken = std::make_shared<bool>(true);
    std::unordered_set<lv_obj_t*> m_pendingAsyncDeletes;

    std::function<void(const bridge::NavigationEvent&)> m_onNavigationCb;
    std::deque<bridge::DialogRequest> m_pendingDialogs;
    bridge::ConnectionState m_connectionState = bridge::ConnectionState::launch();
    ErrorBannerState m_errorBanner;
    std::string m_lastFailedUrl;
    std::optional<ResolvedLifecycleTemplate> m_activeLifecycleTemplate;
    bool m_showingLifecycleReplace = false;
    std::optional<FyreNodeSnapshot> m_frozenSnapshot;
    double m_scaleFactor = 1.0;
    bridge::CSSEnv m_cssEnv;
    bool m_cssEnvDirty = true;
};

} // namespace fyre::lvgl
