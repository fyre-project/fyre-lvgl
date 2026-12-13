#pragma once

#include "fyre/bridge/engine_host.h"
#include "fyre/bridge/types.h"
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
// FIFO pendingDialogs, ConnectionState, and lifecycle presentation (`SPEC.md` §4.1 & §9).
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

    void navigate(std::string_view url);
    void reload();
    void goBack();
    void goForward();
    void goHistory(int64_t delta);
    void popToRoot();

    // User input dispatch (with frozen-snapshot suppression FYRE-EVT-002 & JSON check FYRE-EVT-001).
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
    bool mutateBoundAttribute(
        bridge::NodeId nodeId,
        std::string attrName,
        std::optional<std::string> value,
        std::optional<std::string> detailJson = std::nullopt);

    // FIFO Pending Dialog Queue (`SPEC.md` §9.2)
    [[nodiscard]] const std::deque<bridge::DialogRequest>& pendingDialogs() const noexcept {
        return m_pendingDialogs;
    }
    [[nodiscard]] const bridge::DialogRequest* activeDialog() const noexcept {
        return m_pendingDialogs.empty() ? nullptr : &m_pendingDialogs.front();
    }
    bool respondToDialog(uint64_t requestId, bool accepted, std::optional<std::string> text = std::nullopt);
    void cancelAllPendingDialogs();

    // Connection state, error banner, lifecycle overlays & frozen snapshots
    [[nodiscard]] const bridge::ConnectionState& connectionState() const noexcept { return m_connectionState; }
    [[nodiscard]] bool hasRenderedBody() const noexcept { return m_store.rootId().has_value(); }
    [[nodiscard]] const ErrorBannerState& errorBanner() const noexcept { return m_errorBanner; }
    void dismissErrorBanner();
    void retryLastFailure();

    [[nodiscard]] const std::optional<ResolvedLifecycleTemplate>& activeLifecycleTemplate() const noexcept {
        return m_activeLifecycleTemplate;
    }
    [[nodiscard]] bool isShowingLifecycleReplace() const noexcept { return m_showingLifecycleReplace; }
    void triggerLifecycleAction(std::string_view action);

    void setFrozenSnapshotPreview(std::optional<FyreNodeSnapshot> snapshot);
    [[nodiscard]] bool isRenderingFrozenSnapshot() const noexcept { return m_frozenSnapshot.has_value(); }

    void syncGeometry();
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
    void dispatchInputGuarded(const bridge::InputEvent& ev, bridge::NodeId nodeId);
    void presentActiveDialogOnLvgl();
    void dismissDialogWidget();
    void updateLifecycleOverlay(bridge::LifecycleTemplateKind kind);
    void clearLifecycleOverlay();

    FyreEngine& m_engine;
    bridge::TabId m_tabId = 0;
    FyreNodeStore m_store;
    NavigationCoordinator m_navigation;
    LvglReconciler m_reconciler;

    lv_obj_t* m_mountContainer = nullptr;
    lv_obj_t* m_dialogObj = nullptr;
    lv_obj_t* m_lifecycleContainer = nullptr;

    std::deque<bridge::DialogRequest> m_pendingDialogs;
    bridge::ConnectionState m_connectionState = bridge::ConnectionState::launch();
    ErrorBannerState m_errorBanner;
    std::string m_lastFailedUrl;
    std::optional<ResolvedLifecycleTemplate> m_activeLifecycleTemplate;
    bool m_showingLifecycleReplace = false;
    std::optional<FyreNodeSnapshot> m_frozenSnapshot;
};

} // namespace fyre::lvgl
