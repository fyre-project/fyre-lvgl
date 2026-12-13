#include "fyre/lvgl/tab_session.h"

#include "fyre/lvgl/engine.h"
#include "fyre/lvgl/safe_attributes.h"

#include <lvgl.h>

namespace fyre::lvgl {

FyreTabSession::FyreTabSession(FyreEngine& engine, bridge::TabId tabId)
    : m_engine(engine)
    , m_tabId(tabId)
    , m_reconciler(
          engine.registry(),
          engine.modifierParser(),
          engine.fontRegistry(),
          engine.imageLoader(),
          engine.diagnostics()) {
    ReconcilerCallbacks cbs;
    cbs.onInputEvent = [this](const bridge::InputEvent& ev) {
        if (ev.tag == bridge::InputEvent::Tag::Activate) {
            // Check for zero-JS lifecycle button action or navigation link href
            if (const FyreNode* node = m_store.findNode(ev.nodeId)) {
                if (const auto act = node->attribute("action"); act.has_value()
                    && (*act == "retry" || *act == "reload" || *act == "back")) {
                    triggerLifecycleAction(*act);
                    return;
                }
                if (node->tagName == "NavigationLink" || node->tagName == "Link") {
                    const auto href = node->attribute("href").has_value()
                        ? node->attribute("href")
                        : node->attribute("destination");
                    if (href.has_value() && !href->empty()) {
                        navigate(*href);
                        return;
                    }
                }
            }
        }
        dispatchInputGuarded(ev, ev.nodeId);
    };
    cbs.onLifecycleAction = [this](std::string_view action) {
        triggerLifecycleAction(action);
    };
    cbs.onNavigateLink = [this](std::string_view href) {
        navigate(href);
    };
    m_reconciler.setCallbacks(std::move(cbs));
    m_reconciler.setReducedMotion(m_engine.preferences().reducedMotion);
}

FyreTabSession::~FyreTabSession() {
    cancelAllPendingDialogs();
    dismissDialogWidget();
    clearLifecycleOverlay();
    m_reconciler.unmount();
}

void FyreTabSession::mount(lv_obj_t* container, lv_group_t* focusGroup) {
    m_mountContainer = container;
    m_reconciler.mount(container, focusGroup);
    if (m_frozenSnapshot.has_value()) {
        m_reconciler.renderSnapshot(*m_frozenSnapshot);
    } else if (m_store.rootId().has_value()) {
        CommitApplyResult resetDiff;
        resetDiff.applied = true;
        resetDiff.documentReset = true;
        m_reconciler.reconcile(m_store, resetDiff);
    }
    presentActiveDialogOnLvgl();
}

void FyreTabSession::unmount() {
    dismissDialogWidget();
    clearLifecycleOverlay();
    m_reconciler.unmount();
    m_mountContainer = nullptr;
}

void FyreTabSession::navigate(std::string_view url) {
    // Capture frozen snapshot of outgoing tree before pushing new navigation entry (`SPEC.md` §9.1)
    if (const HistoryEntry* cur = m_navigation.currentEntry(); cur != nullptr && m_store.rootId().has_value()) {
        m_navigation.captureFrozenSnapshot(
            cur->entryKey,
            m_store.createSnapshot(cur->url, cur->title));
    }
    m_errorBanner.visible = false;
    m_engine.host().navigate(m_tabId, url);
}

void FyreTabSession::reload() {
    m_errorBanner.visible = false;
    m_engine.host().reload(m_tabId);
}

void FyreTabSession::goBack() {
    goHistory(-1);
}

void FyreTabSession::goForward() {
    goHistory(1);
}

void FyreTabSession::goHistory(int64_t delta) {
    const auto clamped = NavigationCoordinator::clampHistoryDelta(delta);
    if (!clamped.has_value()) {
        return;
    }
    m_engine.host().goHistory(m_tabId, *clamped);
}

void FyreTabSession::popToRoot() {
    if (const auto delta = m_navigation.popToRootDelta(); delta.has_value()) {
        m_engine.host().goHistory(m_tabId, *delta);
    }
}

void FyreTabSession::dispatchInputGuarded(const bridge::InputEvent& ev, bridge::NodeId nodeId) {
    if (m_frozenSnapshot.has_value()) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Info,
            DiagnosticCategory::Event,
            DiagCode::kEvtSuppressed,
            "Suppressed interactive input while rendering frozen navigation snapshot",
            "#" + std::to_string(nodeId));
        return;
    }
    m_engine.host().dispatchInput(m_tabId, ev);
}

void FyreTabSession::dispatchActivate(bridge::NodeId nodeId) {
    dispatchInputGuarded(bridge::InputEvent::activate(nodeId), nodeId);
}

void FyreTabSession::dispatchEditControl(bridge::NodeId nodeId, const bridge::ControlState& state) {
    dispatchInputGuarded(bridge::InputEvent::editControl(nodeId, state), nodeId);
}

void FyreTabSession::dispatchKey(
    std::optional<bridge::NodeId> nodeId,
    std::string key,
    std::string code,
    bool isDown,
    uint32_t modifiers) {
    dispatchInputGuarded(
        bridge::InputEvent::keyEvent(nodeId, std::move(key), std::move(code), isDown, modifiers),
        nodeId.value_or(bridge::kInvalidNodeId));
}

void FyreTabSession::dispatchIme(bridge::NodeId nodeId, bridge::ImePhase phase, std::string text) {
    dispatchInputGuarded(bridge::InputEvent::ime(nodeId, phase, std::move(text)), nodeId);
}

void FyreTabSession::dispatchFocus(std::optional<bridge::NodeId> nodeId) {
    m_store.setLocalFocus(nodeId);
    dispatchInputGuarded(bridge::InputEvent::focus(nodeId), nodeId.value_or(bridge::kInvalidNodeId));
}

void FyreTabSession::dispatchHover(bridge::NodeId nodeId, bool isHovering) {
    dispatchInputGuarded(bridge::InputEvent::hover(nodeId, isHovering), nodeId);
}

bool FyreTabSession::dispatchCustomEvent(
    bridge::NodeId nodeId,
    std::string name,
    std::optional<std::string> detailJson) {
    if (m_frozenSnapshot.has_value()) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Info,
            DiagnosticCategory::Event,
            DiagCode::kEvtSuppressed,
            "Suppressed CustomEvent '" + name + "' inside frozen snapshot",
            "#" + std::to_string(nodeId));
        return false;
    }
    if (detailJson.has_value()) {
        if (!SafeAttributes::validateCustomEventJson(
                *detailJson, &m_engine.diagnostics(), "#" + std::to_string(nodeId))) {
            return false;
        }
    }
    m_engine.host().dispatchInput(
        m_tabId, bridge::InputEvent::customEvent(nodeId, std::move(name), std::move(detailJson)));
    return true;
}

bool FyreTabSession::mutateBoundAttribute(
    bridge::NodeId nodeId,
    std::string attrName,
    std::optional<std::string> value,
    std::optional<std::string> detailJson) {
    if (m_frozenSnapshot.has_value()) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Info,
            DiagnosticCategory::Event,
            DiagCode::kEvtSuppressed,
            "Suppressed $binding AttributeMutation inside frozen snapshot",
            "#" + std::to_string(nodeId));
        return false;
    }
    std::string payload = detailJson.has_value()
        ? *detailJson
        : (value.has_value() ? ("{\"value\":\"" + *value + "\"}") : std::string("{\"value\":null}"));
    if (!SafeAttributes::validateCustomEventJson(
            payload, &m_engine.diagnostics(), "#" + std::to_string(nodeId))) {
        return false;
    }
    if (value.has_value()) {
        m_store.setOptimisticAttribute(nodeId, attrName, *value);
    }
    const std::string eventName = attrName + "Changed";
    m_engine.host().dispatchInput(
        m_tabId,
        bridge::InputEvent::attributeMutation(
            nodeId, std::move(attrName), std::move(value), eventName, std::move(payload)));
    return true;
}

bool FyreTabSession::respondToDialog(
    uint64_t requestId,
    bool accepted,
    std::optional<std::string> text) {
    if (m_pendingDialogs.empty() || m_pendingDialogs.front().id != requestId) {
        return false;
    }
    m_pendingDialogs.pop_front();
    dismissDialogWidget();
    m_engine.host().respondDialog(requestId, bridge::DialogResponse{accepted, std::move(text)});
    presentActiveDialogOnLvgl();
    return true;
}

void FyreTabSession::cancelAllPendingDialogs() {
    while (!m_pendingDialogs.empty()) {
        const uint64_t reqId = m_pendingDialogs.front().id;
        m_pendingDialogs.pop_front();
        m_engine.host().respondDialog(reqId, bridge::DialogResponse{false, std::nullopt});
    }
    dismissDialogWidget();
}

void FyreTabSession::dismissErrorBanner() {
    m_errorBanner.visible = false;
    clearLifecycleOverlay();
}

void FyreTabSession::retryLastFailure() {
    if (!m_lastFailedUrl.empty()) {
        const std::string target = m_lastFailedUrl;
        m_errorBanner.visible = false;
        clearLifecycleOverlay();
        navigate(target);
    } else {
        reload();
    }
}

void FyreTabSession::triggerLifecycleAction(std::string_view action) {
    if (action == "retry") {
        retryLastFailure();
    } else if (action == "reload") {
        m_errorBanner.visible = false;
        clearLifecycleOverlay();
        reload();
    } else if (action == "back") {
        if (hasRenderedBody() && (m_activeLifecycleTemplate.has_value() || m_errorBanner.visible)) {
            // Dismiss uncommitted failure cover over intact live <body> (`SPEC.md` §9.4)
            m_errorBanner.visible = false;
            clearLifecycleOverlay();
        } else if (m_navigation.canGoBack()) {
            goBack();
        }
    }
}

void FyreTabSession::setFrozenSnapshotPreview(std::optional<FyreNodeSnapshot> snapshot) {
    m_frozenSnapshot = std::move(snapshot);
    m_reconciler.setFrozenSnapshotMode(m_frozenSnapshot.has_value());
    if (m_mountContainer != nullptr) {
        if (m_frozenSnapshot.has_value()) {
            m_reconciler.renderSnapshot(*m_frozenSnapshot);
        } else if (m_store.rootId().has_value()) {
            CommitApplyResult diff;
            diff.applied = true;
            diff.documentReset = true;
            m_reconciler.reconcile(m_store, diff);
        }
    }
}

void FyreTabSession::syncGeometry() {
    m_reconciler.syncGeometry(m_store, m_engine.host().geometrySnapshot(m_tabId));
    m_engine.host().notifyLayoutUpdated(m_tabId);
}

void FyreTabSession::handleMemoryPressure(uint8_t level) {
    (void)level;
    m_navigation.clearFrozenSnapshots();
    m_store.shrinkIfNeeded();
}

FyreRestorableSessionState FyreTabSession::captureRestorableState() const {
    FyreRestorableSessionState st;
    st.schemaVersion = FyreRestorableSessionState::kSchemaVersion;
    if (const HistoryEntry* cur = m_navigation.currentEntry()) {
        st.url = cur->url;
        st.title = cur->title;
    }
    return st;
}

bool FyreTabSession::restoreFromState(const FyreRestorableSessionState& state) {
    if (state.schemaVersion != FyreRestorableSessionState::kSchemaVersion || state.url.empty()) {
        return false;
    }
    navigate(state.url);
    return true;
}

void FyreTabSession::handleRenderCommit(const bridge::RenderCommit& commit) {
    const CommitApplyResult res = m_store.applyCommit(commit, &m_engine.diagnostics());
    if (res.needsResync) {
        m_engine.host().requestResync(m_tabId);
        return;
    }
    if (!res.applied) {
        return;
    }
    // Clear active lifecycle overlay once live body commits cleanly
    if (res.documentReset) {
        m_connectionState = bridge::ConnectionState::connected();
        m_errorBanner.visible = false;
        clearLifecycleOverlay();
    }
    m_reconciler.setReducedMotion(m_engine.preferences().reducedMotion);
    if (!m_frozenSnapshot.has_value()) {
        m_reconciler.reconcile(m_store, res);
    }
}

void FyreTabSession::handleNavigation(const bridge::NavigationEvent& event) {
    m_navigation.applyNavigationEvent(event);
    m_connectionState = bridge::ConnectionState::connected();
    m_errorBanner.visible = false;
}

void FyreTabSession::handleDialogRequest(const bridge::DialogRequest& request) {
    const bool wasEmpty = m_pendingDialogs.empty();
    m_pendingDialogs.push_back(request);
    if (wasEmpty) {
        presentActiveDialogOnLvgl();
    }
}

void FyreTabSession::handleNavigationFailure(const bridge::NavigationFailure& failure) {
    m_lastFailedUrl = failure.url;
    m_connectionState = bridge::ConnectionState::error(failure);
    m_reconciler.setLifecycleContext(LifecycleContextValues{
        failure.message,
        failure.statusCode,
        failure.url,
    });
    m_engine.diagnostics().emit(
        DiagnosticSeverity::Warning,
        DiagnosticCategory::Navigation,
        DiagCode::kNavFailureOrDeepLink,
        "Navigation failed for '" + failure.url + "': " + failure.message);

    if (hasRenderedBody()) {
        // Preserve existing healthy <body> and surface non-blocking error banner (`SPEC.md` §9.1)
        m_errorBanner.visible = true;
        m_errorBanner.url = failure.url;
        m_errorBanner.message = failure.message;
        m_errorBanner.statusCode = failure.statusCode;
        m_errorBanner.isOffline = failure.isOffline;
    }
    updateLifecycleOverlay(
        failure.isOffline ? bridge::LifecycleTemplateKind::Disconnected
                          : bridge::LifecycleTemplateKind::Error);
}

void FyreTabSession::handleConnectionState(const bridge::ConnectionState& state) {
    m_connectionState = state;
    switch (state.kind) {
    case bridge::ConnectionStateKind::Launch:
        updateLifecycleOverlay(bridge::LifecycleTemplateKind::Launch);
        break;
    case bridge::ConnectionStateKind::Connecting:
        updateLifecycleOverlay(bridge::LifecycleTemplateKind::Connecting);
        break;
    case bridge::ConnectionStateKind::Connected:
        clearLifecycleOverlay();
        break;
    case bridge::ConnectionStateKind::Disconnected:
        m_reconciler.setLifecycleContext(LifecycleContextValues{
            state.reason.value_or("Disconnected"),
            std::nullopt,
            std::nullopt,
        });
        updateLifecycleOverlay(bridge::LifecycleTemplateKind::Disconnected);
        break;
    case bridge::ConnectionStateKind::Error:
        handleNavigationFailure(state.failure);
        break;
    }
}

void FyreTabSession::presentActiveDialogOnLvgl() {
    dismissDialogWidget();
    if (m_pendingDialogs.empty() || m_mountContainer == nullptr || !lv_is_initialized()) {
        return;
    }
    const bridge::DialogRequest& req = m_pendingDialogs.front();
    lv_obj_t* mbox = lv_msgbox_create(lv_layer_top());
    const char* title = (req.kind == bridge::DialogKind::Alert) ? "Alert"
        : (req.kind == bridge::DialogKind::Confirm) ? "Confirm" : "Prompt";
    lv_msgbox_add_title(mbox, title);
    lv_msgbox_add_text(mbox, req.message.c_str());
    lv_obj_t* okBtn = lv_msgbox_add_footer_button(mbox, "OK");
    if (req.kind != bridge::DialogKind::Alert) {
        lv_obj_t* cancelBtn = lv_msgbox_add_footer_button(mbox, "Cancel");
        lv_obj_add_event_cb(
            cancelBtn,
            [](lv_event_t* e) {
                auto* self = static_cast<FyreTabSession*>(lv_event_get_user_data(e));
                if (self != nullptr && !self->m_pendingDialogs.empty()) {
                    self->respondToDialog(self->m_pendingDialogs.front().id, false, std::nullopt);
                }
            },
            LV_EVENT_CLICKED,
            this);
    }
    lv_obj_add_event_cb(
        okBtn,
        [](lv_event_t* e) {
            auto* self = static_cast<FyreTabSession*>(lv_event_get_user_data(e));
            if (self != nullptr && !self->m_pendingDialogs.empty()) {
                const auto& front = self->m_pendingDialogs.front();
                self->respondToDialog(
                    front.id,
                    true,
                    front.kind == bridge::DialogKind::Prompt
                        ? std::optional<std::string>(front.defaultText)
                        : std::nullopt);
            }
        },
        LV_EVENT_CLICKED,
        this);
    m_dialogObj = mbox;
}

void FyreTabSession::dismissDialogWidget() {
    if (m_dialogObj != nullptr && lv_is_initialized()) {
        lv_msgbox_close(m_dialogObj);
    }
    m_dialogObj = nullptr;
}

void FyreTabSession::updateLifecycleOverlay(bridge::LifecycleTemplateKind kind) {
    const std::string originUrl = (m_navigation.currentEntry() != nullptr)
        ? m_navigation.currentEntry()->url
        : (!m_lastFailedUrl.empty() ? m_lastFailedUrl : std::string("https://fyre.local/"));

    ResolvedLifecycleTemplate tmpl = m_engine.lifecycleStore().resolve(
        kind, originUrl, &m_engine.diagnostics());
    m_activeLifecycleTemplate = tmpl;

    // `replace` renders an opaque cover while keeping FyreNodeStore alive underneath (`SPEC.md` §9.4)
    m_showingLifecycleReplace = !hasRenderedBody()
        || (tmpl.presentation == bridge::LifecyclePresentation::Replace);
}

void FyreTabSession::clearLifecycleOverlay() {
    m_activeLifecycleTemplate.reset();
    m_showingLifecycleReplace = false;
    if (m_lifecycleContainer != nullptr && lv_is_initialized()) {
        lv_obj_delete(m_lifecycleContainer);
        m_lifecycleContainer = nullptr;
    }
}

} // namespace fyre::lvgl
