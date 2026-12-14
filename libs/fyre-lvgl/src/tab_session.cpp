#include "fyre/lvgl/tab_session.h"

#include "fyre/lvgl/engine.h"
#include "fyre/lvgl/safe_attributes.h"

#include <lvgl.h>

#include <vector>

namespace fyre::lvgl {

namespace {

struct ClickHandlerToken {
    std::weak_ptr<bool> alive;
    FyreTabSession* session = nullptr;
    void (*handler)(FyreTabSession*) = nullptr;
};

struct AsyncDeleteTrackToken {
    std::weak_ptr<bool> alive;
    FyreTabSession* session = nullptr;
    lv_obj_t* target = nullptr;
    std::unordered_set<lv_obj_t*>* pendingSet = nullptr;
};

} // namespace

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
        if (ev.tag == bridge::InputEventTag::Activate) {
            if (const FyreNode* node = m_store.findNode(ev.nodeId)) {
                if (const auto act = node->attribute("action"); act.has_value()
                    && (*act == "retry" || *act == "reload" || *act == "back" || *act == "dismiss")) {
                    triggerLifecycleAction(*act, true);
                    return;
                }
                if (node->tagName == "NavigationLink" || node->tagName == "Link") {
                    const auto href = node->attribute("href").has_value()
                        ? node->attribute("href")
                        : node->attribute("destination");
                    if (href.has_value() && !href->empty()) {
                        const std::string summary = "<" + node->tagName + "#" + std::to_string(node->id) + ">";
                        const auto safe = SafeAttributes::sanitizeUrl(
                            *href, bridge::UrlContext::Link, &m_engine.diagnostics(), summary);
                        if (!safe.has_value()) {
                            return; // Blocked! FYRE-ATTR-001 emitted.
                        }
                        const auto pres = node->attribute("presentation");
                        if (pres == "sheet") {
                            presentSheet(
                                resolveNavigationUrl(*safe),
                                std::string(node->attribute("title").value_or("Sheet")));
                            return;
                        }
                        if (pres == "fullScreenCover" || pres == "full-screen-cover") {
                            presentFullScreenCover(
                                resolveNavigationUrl(*safe),
                                std::string(node->attribute("title").value_or("Full Screen Cover")));
                            return;
                        }
                        navigate(*safe);
                        return;
                    }
                }
            }
        } else if (ev.tag == bridge::InputEventTag::EditControl) {
            dispatchEditControl(ev.nodeId, ev.controlState);
            return;
        }
        dispatchInputGuarded(ev, ev.nodeId);
    };
    cbs.onLifecycleAction = [this](std::string_view action) {
        triggerLifecycleAction(action, true);
    };
    cbs.onNavigateLink = [this](std::string_view href) {
        const auto safe = SafeAttributes::sanitizeUrl(
            href, bridge::UrlContext::Link, &m_engine.diagnostics(), "<Link>");
        if (safe.has_value()) {
            navigate(*safe);
        }
    };
    m_reconciler.setCallbacks(std::move(cbs));
    m_reconciler.setReducedMotion(m_engine.preferences().reducedMotion);
    m_reconciler.setDarkMode(m_engine.preferences().colorScheme != bridge::ColorScheme::Light);
}

FyreTabSession::~FyreTabSession() {
    if (m_aliveToken) {
        *m_aliveToken = false;
    }
    cancelAllPendingDialogs();
    dismissDialogWidget(false);
    dismissModalWidgets(false);
    clearErrorBannerWidget(false);
    clearLifecycleOverlay(false);
    cancelAndFlushPendingAsyncDeletes();
    m_reconciler.unmount();
}

void FyreTabSession::attachSafeClickCallback(lv_obj_t* btn, void (*handler)(FyreTabSession*)) {
    if (btn == nullptr || handler == nullptr) {
        return;
    }
    auto* tok = new ClickHandlerToken{m_aliveToken, this, handler};
    lv_obj_add_event_cb(
        btn,
        [](lv_event_t* e) {
            auto* t = static_cast<ClickHandlerToken*>(lv_event_get_user_data(e));
            if (t == nullptr) return;
            if (auto alive = t->alive.lock(); alive && *alive && t->session != nullptr && t->handler != nullptr) {
                t->handler(t->session);
            }
        },
        LV_EVENT_CLICKED,
        tok);
    lv_obj_add_event_cb(
        btn,
        [](lv_event_t* e) {
            delete static_cast<ClickHandlerToken*>(lv_event_get_user_data(e));
        },
        LV_EVENT_DELETE,
        tok);
}

void FyreTabSession::scheduleDeleteObject(lv_obj_t*& slot, bool async, bool isMsgbox) {
    if (slot == nullptr) {
        return;
    }
    lv_obj_t* target = slot;
    slot = nullptr;
    if (!lv_is_initialized()) {
        return;
    }
    if (async) {
        m_pendingAsyncDeletes.insert(target);
        auto* tok = new AsyncDeleteTrackToken{m_aliveToken, this, target, &m_pendingAsyncDeletes};
        lv_obj_add_event_cb(
            target,
            [](lv_event_t* e) {
                auto* t = static_cast<AsyncDeleteTrackToken*>(lv_event_get_user_data(e));
                if (t != nullptr) {
                    if (auto alive = t->alive.lock(); alive && *alive && t->pendingSet != nullptr) {
                        t->pendingSet->erase(t->target);
                    }
                    delete t;
                }
            },
            LV_EVENT_DELETE,
            tok);
        if (isMsgbox) {
            lv_msgbox_close_async(target);
        } else {
            lv_obj_set_hidden(target, true);
            lv_obj_delete_async(target);
        }
    } else {
        m_pendingAsyncDeletes.erase(target);
        if (isMsgbox) {
            lv_msgbox_close(target);
        } else {
            lv_obj_delete(target);
        }
    }
}

void FyreTabSession::cancelAndFlushPendingAsyncDeletes() {
    if (!lv_is_initialized() || m_pendingAsyncDeletes.empty()) {
        m_pendingAsyncDeletes.clear();
        return;
    }
    // Synchronously deleting each pending object cancels its queued lv_async_call callback safely!
    std::vector<lv_obj_t*> victims(m_pendingAsyncDeletes.begin(), m_pendingAsyncDeletes.end());
    m_pendingAsyncDeletes.clear();
    for (lv_obj_t* obj : victims) {
        if (obj != nullptr) {
            lv_obj_delete(obj);
        }
    }
}

void FyreTabSession::setOnNavigationCallback(std::function<void(const bridge::NavigationEvent&)> cb) {
    m_onNavigationCb = std::move(cb);
}

void FyreTabSession::setDarkMode(bool darkMode) {
    m_reconciler.setDarkMode(darkMode);
    if (m_mountContainer != nullptr) {
        m_reconciler.syncAllMountedWidgets(m_store, true);
        if (m_activeLifecycleTemplate.has_value()) {
            renderLifecycleOverlayOnLvgl();
        }
        if (m_errorBanner.visible) {
            renderErrorBannerOnLvgl();
        }
        if (m_navigation.activeSheet().has_value() || m_navigation.activeFullScreenCover().has_value()) {
            presentModalsOnLvgl();
        }
    }
}

void FyreTabSession::setSafeAreaInsets(const bridge::CSSEnv& env) {
    if (m_cssEnv == env && !m_cssEnvDirty) {
        return;
    }
    m_cssEnv = env;
    m_cssEnvDirty = false;
    m_engine.setCssEnv(m_tabId, m_cssEnv);
}

void FyreTabSession::mount(lv_obj_t* container, lv_group_t* focusGroup) {
    m_mountContainer = container;
    m_focusGroup = focusGroup;
    m_reconciler.mount(container, focusGroup);
    if (m_frozenSnapshot.has_value()) {
        m_reconciler.renderSnapshot(*m_frozenSnapshot);
    } else if (m_store.rootId().has_value()) {
        CommitApplyResult resetDiff;
        resetDiff.applied = true;
        resetDiff.documentReset = true;
        m_reconciler.reconcile(m_store, resetDiff);
    }
    m_cssEnvDirty = true;
    syncGeometry();
    if (m_activeLifecycleTemplate.has_value()) {
        renderLifecycleOverlayOnLvgl();
    }
    if (m_errorBanner.visible && !m_showingLifecycleReplace) {
        renderErrorBannerOnLvgl();
    }
    presentModalsOnLvgl();
    presentActiveDialogOnLvgl();
}

void FyreTabSession::unmount() {
    dismissDialogWidget(false);
    dismissModalWidgets(false);
    clearErrorBannerWidget(false);
    clearLifecycleOverlay(false);
    cancelAndFlushPendingAsyncDeletes();
    m_reconciler.unmount();
    m_mountContainer = nullptr;
    m_focusGroup = nullptr;
}

std::string FyreTabSession::resolveNavigationUrl(std::string_view url) const {
    if (url.starts_with("/")) {
        const std::string origin = (m_navigation.currentEntry() != nullptr && !m_navigation.currentEntry()->url.empty())
            ? normalizeOrigin(m_navigation.currentEntry()->url)
            : std::string("https://fyre.local");
        return origin + std::string(url);
    }
    return std::string(url);
}

void FyreTabSession::navigate(std::string_view url) {
    const auto safe = SafeAttributes::sanitizeUrl(
        url, bridge::UrlContext::Navigation, &m_engine.diagnostics(), "navigate()");
    if (!safe.has_value()) {
        return;
    }
    const std::string resolved = resolveNavigationUrl(*safe);

    // Capture frozen snapshot of outgoing tree before pushing new navigation entry (`SPEC.md` §9.1)
    if (const HistoryEntry* cur = m_navigation.currentEntry(); cur != nullptr && m_store.rootId().has_value()) {
        m_navigation.captureFrozenSnapshot(
            cur->entryKey,
            m_store.captureSnapshot(cur->entryKey, cur->url, cur->title));
    }
    m_errorBanner.visible = false;
    clearErrorBannerWidget(false);
    m_engine.host().navigate(m_tabId, resolved);
}

void FyreTabSession::reload() {
    m_errorBanner.visible = false;
    clearErrorBannerWidget(false);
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

void FyreTabSession::presentSheet(std::string url, std::string title) {
    bridge::NavigationEvent ev;
    ev.tabId = m_tabId;
    ev.kind = bridge::NavigationKind::Committed;
    ev.url = std::move(url);
    ev.title = std::move(title);
    ev.entryIndex = m_navigation.currentIndex() + 1;
    ev.entryKey = "sheet-" + std::to_string(ev.entryIndex);
    ev.presentationHint = bridge::PresentationHint::Sheet;
    m_navigation.applyNavigationEvent(ev);
    presentModalsOnLvgl();
}

void FyreTabSession::presentFullScreenCover(std::string url, std::string title) {
    bridge::NavigationEvent ev;
    ev.tabId = m_tabId;
    ev.kind = bridge::NavigationKind::Committed;
    ev.url = std::move(url);
    ev.title = std::move(title);
    ev.entryIndex = m_navigation.currentIndex() + 1;
    ev.entryKey = "cover-" + std::to_string(ev.entryIndex);
    ev.presentationHint = bridge::PresentationHint::FullScreenCover;
    m_navigation.applyNavigationEvent(ev);
    presentModalsOnLvgl();
}

void FyreTabSession::dismissSheet(bool async) {
    m_navigation.dismissSheet();
    scheduleDeleteObject(m_sheetModalObj, async, false);
}

void FyreTabSession::dismissFullScreenCover(bool async) {
    m_navigation.dismissFullScreenCover();
    scheduleDeleteObject(m_coverModalObj, async, false);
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
    if (m_frozenSnapshot.has_value()) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Info,
            DiagnosticCategory::Event,
            DiagCode::kEvtSuppressed,
            "Suppressed EditControl while rendering frozen navigation snapshot",
            "#" + std::to_string(nodeId));
        return;
    }
    // Unidirectional local edit revision tracking (NEVER mutates DOM attributes!)
    const uint64_t editRev = m_store.recordLocalControlEdit(nodeId, state);
    m_engine.host().dispatchInput(m_tabId, bridge::InputEvent::editControl(nodeId, state, editRev));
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
    m_store.setImeComposing(
        nodeId,
        phase == bridge::ImePhase::Start || phase == bridge::ImePhase::Update);
    dispatchInputGuarded(bridge::InputEvent::imeEvent(nodeId, phase, std::move(text)), nodeId);
}

void FyreTabSession::dispatchFocus(std::optional<bridge::NodeId> nodeId) {
    m_store.setLocalFocus(nodeId);
    dispatchInputGuarded(bridge::InputEvent::focusEvent(nodeId), nodeId.value_or(bridge::kInvalidNodeId));
}

void FyreTabSession::dispatchHover(bridge::NodeId nodeId, bool isHovering) {
    dispatchInputGuarded(bridge::InputEvent::hoverEvent(nodeId, isHovering), nodeId);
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

bool FyreTabSession::respondToDialog(
    uint64_t requestId,
    bool accepted,
    std::optional<std::string> text,
    bool asyncWidgetClose) {
    if (m_pendingDialogs.empty() || m_pendingDialogs.front().id != requestId) {
        return false;
    }
    m_pendingDialogs.pop_front();
    dismissDialogWidget(asyncWidgetClose);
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
    dismissDialogWidget(false);
}

void FyreTabSession::dismissErrorBanner(bool async) {
    m_errorBanner.visible = false;
    clearErrorBannerWidget(async);
    clearLifecycleOverlay(async);
}

void FyreTabSession::retryLastFailure(bool async) {
    if (!m_lastFailedUrl.empty()) {
        const std::string target = m_lastFailedUrl;
        m_errorBanner.visible = false;
        clearErrorBannerWidget(async);
        clearLifecycleOverlay(async);
        navigate(target);
    } else {
        m_errorBanner.visible = false;
        clearErrorBannerWidget(async);
        clearLifecycleOverlay(async);
        reload();
    }
}

void FyreTabSession::triggerLifecycleAction(std::string_view action, bool async) {
    if (action == "retry") {
        retryLastFailure(async);
    } else if (action == "reload") {
        m_errorBanner.visible = false;
        m_lastFailedUrl.clear();
        clearErrorBannerWidget(async);
        clearLifecycleOverlay(async);
        reload();
    } else if (action == "back" || action == "dismiss") {
        if (hasRenderedBody() && (m_activeLifecycleTemplate.has_value() || m_errorBanner.visible)) {
            // Dismiss uncommitted failure cover over intact live <body> (`SPEC.md` §9.4)
            m_errorBanner.visible = false;
            m_lastFailedUrl.clear();
            clearErrorBannerWidget(async);
            clearLifecycleOverlay(async);
            m_connectionState = bridge::ConnectionState::connected();
        } else if (action == "back" && m_navigation.canGoBack()) {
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
        syncGeometry();
    }
}

void FyreTabSession::syncGeometry() {
    if (m_mountContainer == nullptr) {
        return;
    }
    if (auto geom = m_engine.host().geometrySnapshot(m_tabId)) {
        m_reconciler.syncGeometry(m_store, *geom, m_scaleFactor);
    }
    // Push physical TRBL CSSEnv on mount / geometry changes (`SPEC.md` §2.3)
    if (m_cssEnvDirty) {
        m_cssEnvDirty = false;
        m_engine.setCssEnv(m_tabId, m_cssEnv);
    }
    m_engine.host().notifyLayoutUpdated(m_tabId);
}

size_t FyreTabSession::pollAsyncMedia() {
    return m_reconciler.pollAsyncMedia(m_store);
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
    auto geom = m_engine.host().geometrySnapshot(m_tabId);
    const CommitApplyResult res = m_store.applyCommit(
        commit, geom.get(), m_engine.preferences().reducedMotion);

    if (!res.diagnosticCode.empty()) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Bridge,
            res.diagnosticCode,
            res.diagnosticMessage);
    }
    if (res.needsResync) {
        m_store.resetSequence();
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
        m_lastFailedUrl.clear();
        clearErrorBannerWidget(false);
        clearLifecycleOverlay(false);
    }
    m_reconciler.setReducedMotion(m_engine.preferences().reducedMotion);
    m_reconciler.setDarkMode(m_engine.preferences().colorScheme != bridge::ColorScheme::Light);
    if (!m_frozenSnapshot.has_value()) {
        m_reconciler.reconcile(m_store, res);
        if (m_mountContainer != nullptr) {
            syncGeometry();
        }
    }
}

void FyreTabSession::handleNavigation(const bridge::NavigationEvent& event) {
    m_navigation.applyNavigationEvent(event);
    m_connectionState = bridge::ConnectionState::connected();
    m_errorBanner.visible = false;
    m_lastFailedUrl.clear();
    clearErrorBannerWidget(false);
    presentModalsOnLvgl();
    if (m_onNavigationCb) {
        m_onNavigationCb(event);
    }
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
        m_errorBanner.visible = true;
        m_errorBanner.url = failure.url;
        m_errorBanner.message = failure.message;
        m_errorBanner.statusCode = failure.statusCode;
        m_errorBanner.isOffline = failure.isOffline;
    }
    updateLifecycleOverlay(
        failure.isOffline ? bridge::LifecycleKind::Disconnected
                          : bridge::LifecycleKind::Error);
    if (m_errorBanner.visible && !m_showingLifecycleReplace) {
        renderErrorBannerOnLvgl();
    }
}

void FyreTabSession::handleConnectionState(const bridge::ConnectionState& state) {
    m_connectionState = state;
    switch (state.tag) {
    case bridge::ConnectionStateTag::Launch:
        updateLifecycleOverlay(bridge::LifecycleKind::Launch);
        break;
    case bridge::ConnectionStateTag::Connecting:
        updateLifecycleOverlay(bridge::LifecycleKind::Connecting);
        break;
    case bridge::ConnectionStateTag::Connected:
        m_errorBanner.visible = false;
        clearErrorBannerWidget(false);
        clearLifecycleOverlay(false);
        break;
    case bridge::ConnectionStateTag::Disconnected:
        m_lastFailedUrl.clear();
        m_reconciler.setLifecycleContext(LifecycleContextValues{
            state.reason.value_or("Disconnected"),
            std::nullopt,
            std::nullopt,
        });
        updateLifecycleOverlay(bridge::LifecycleKind::Disconnected);
        break;
    case bridge::ConnectionStateTag::Error:
        handleNavigationFailure(state.failure);
        break;
    }
}

void FyreTabSession::presentActiveDialogOnLvgl() {
    dismissDialogWidget(false);
    if (m_pendingDialogs.empty() || m_mountContainer == nullptr || !lv_is_initialized()) {
        return;
    }
    const bridge::DialogRequest& req = m_pendingDialogs.front();
    lv_obj_t* mbox = lv_msgbox_create(nullptr);
    lv_obj_set_width(mbox, 420);
    const char* title = (req.kind == bridge::DialogKind::Alert) ? "Alert"
        : (req.kind == bridge::DialogKind::Confirm) ? "Confirm" : "Prompt";
    lv_msgbox_add_title(mbox, title);
    lv_msgbox_add_text(mbox, req.message.c_str());

    if (req.kind == bridge::DialogKind::Prompt) {
        lv_obj_t* content = lv_msgbox_get_content(mbox);
        lv_obj_t* ta = lv_textarea_create(content);
        lv_textarea_set_one_line(ta, true);
        lv_obj_set_width(ta, lv_pct(100));
        lv_textarea_set_text(ta, req.defaultText.c_str());
        lv_textarea_set_placeholder_text(ta, "Enter value...");
        if (m_focusGroup != nullptr) {
            lv_group_add_obj(m_focusGroup, ta);
            lv_group_focus_obj(ta);
        }
        m_dialogPromptInput = ta;
    }

    lv_obj_t* okBtn = lv_msgbox_add_footer_button(mbox, "OK");
    if (req.kind != bridge::DialogKind::Alert) {
        lv_obj_t* cancelBtn = lv_msgbox_add_footer_button(mbox, "Cancel");
        attachSafeClickCallback(cancelBtn, [](FyreTabSession* self) {
            if (!self->m_pendingDialogs.empty()) {
                self->respondToDialog(self->m_pendingDialogs.front().id, false, std::nullopt, true);
            }
        });
    }
    attachSafeClickCallback(okBtn, [](FyreTabSession* self) {
        if (!self->m_pendingDialogs.empty()) {
            const auto front = self->m_pendingDialogs.front();
            std::optional<std::string> promptText;
            if (front.kind == bridge::DialogKind::Prompt) {
                if (self->m_dialogPromptInput != nullptr) {
                    const char* txt = lv_textarea_get_text(self->m_dialogPromptInput);
                    promptText = txt != nullptr ? std::string(txt) : std::string{};
                } else {
                    promptText = front.defaultText;
                }
            }
            self->respondToDialog(front.id, true, std::move(promptText), true);
        }
    });
    m_dialogObj = mbox;
}

void FyreTabSession::dismissDialogWidget(bool async) {
    m_dialogPromptInput = nullptr;
    scheduleDeleteObject(m_dialogObj, async, true);
}

void FyreTabSession::presentModalsOnLvgl() {
    if (m_mountContainer == nullptr || !lv_is_initialized()) {
        return;
    }
    const bool dark = m_reconciler.isDarkMode();

    // 1. Sheet presentation on lv_layer_top()
    if (const auto& sheet = m_navigation.activeSheet(); sheet.has_value()) {
        scheduleDeleteObject(m_sheetModalObj, false, false);
        lv_obj_t* backdrop = lv_obj_create(lv_layer_top());
        lv_obj_set_size(backdrop, lv_pct(100), lv_pct(100));
        lv_obj_set_pos(backdrop, 0, 0);
        lv_obj_set_style_bg_color(backdrop, lv_color_hex(0x020617), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(backdrop, LV_OPA_60, LV_PART_MAIN);
        lv_obj_set_style_border_width(backdrop, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(backdrop, 0, LV_PART_MAIN);
        lv_obj_set_layout(backdrop, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(backdrop, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(backdrop, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_all(backdrop, 24, LV_PART_MAIN);
        lv_obj_set_clickable(backdrop, true);
        lv_obj_set_scrollable(backdrop, false);

        lv_obj_t* card = lv_obj_create(backdrop);
        lv_obj_set_size(card, lv_pct(78), lv_pct(68));
        lv_obj_set_style_max_width(card, 640, LV_PART_MAIN);
        lv_obj_set_layout(card, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_bg_color(card, lv_color_hex(dark ? 0x161F30 : 0xFFFFFF), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(card, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(card, lv_color_hex(dark ? 0x38BDF8 : 0x0284C7), LV_PART_MAIN);
        lv_obj_set_style_radius(card, 16, LV_PART_MAIN);
        lv_obj_set_style_pad_all(card, 18, LV_PART_MAIN);
        lv_obj_set_style_pad_row(card, 12, LV_PART_MAIN);

        lv_obj_t* hdr = lv_obj_create(card);
        lv_obj_set_size(hdr, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_layout(hdr, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(hdr, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(hdr, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(hdr, false);

        lv_obj_t* titleLbl = lv_label_create(hdr);
        lv_label_set_text(titleLbl, "Sheet Presentation");
        lv_obj_set_style_text_font(titleLbl, &lv_font_montserrat_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(titleLbl, lv_color_hex(dark ? 0xF8FAFC : 0x0F172A), LV_PART_MAIN);

        lv_obj_t* closeBtn = lv_button_create(hdr);
        lv_obj_set_style_bg_color(closeBtn, lv_color_hex(0x2563EB), LV_PART_MAIN);
        lv_obj_set_style_radius(closeBtn, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(closeBtn, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(closeBtn, 6, LV_PART_MAIN);
        lv_obj_t* closeLbl = lv_label_create(closeBtn);
        lv_label_set_text(closeLbl, "Close");
        lv_obj_set_style_text_color(closeLbl, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
        attachSafeClickCallback(closeBtn, [](FyreTabSession* self) {
            self->dismissSheet(true);
        });

        lv_obj_t* urlLbl = lv_label_create(card);
        const std::string bodyTxt = "Active Sheet Route: " + sheet->url
            + "\n\nDistinct from FullScreenCover per SPEC.md §9.1. Underlying page stays alive behind the dimmed backdrop.";
        lv_label_set_text(urlLbl, bodyTxt.c_str());
        lv_label_set_long_mode(urlLbl, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(urlLbl, lv_pct(100));
        lv_obj_set_style_text_color(urlLbl, lv_color_hex(dark ? 0xCBD5E1 : 0x334155), LV_PART_MAIN);

        m_sheetModalObj = backdrop;
    } else if (m_sheetModalObj != nullptr) {
        scheduleDeleteObject(m_sheetModalObj, false, false);
    }

    // 2. FullScreenCover presentation on lv_layer_top()
    if (const auto& cover = m_navigation.activeFullScreenCover(); cover.has_value()) {
        scheduleDeleteObject(m_coverModalObj, false, false);
        lv_obj_t* coverObj = lv_obj_create(lv_layer_top());
        lv_obj_set_size(coverObj, lv_pct(100), lv_pct(100));
        lv_obj_set_pos(coverObj, 0, 0);
        lv_obj_set_layout(coverObj, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(coverObj, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_bg_color(coverObj, lv_color_hex(dark ? 0x0B1120 : 0xF8FAFC), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(coverObj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(coverObj, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(coverObj, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(coverObj, 24, LV_PART_MAIN);
        lv_obj_set_style_pad_row(coverObj, 14, LV_PART_MAIN);
        lv_obj_set_clickable(coverObj, true);

        lv_obj_t* hdr = lv_obj_create(coverObj);
        lv_obj_set_size(hdr, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_layout(hdr, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(hdr, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(hdr, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(hdr, false);

        lv_obj_t* titleLbl = lv_label_create(hdr);
        lv_label_set_text(titleLbl, "FullScreenCover Presentation");
        lv_obj_set_style_text_font(titleLbl, &lv_font_montserrat_24, LV_PART_MAIN);
        lv_obj_set_style_text_color(titleLbl, lv_color_hex(dark ? 0xF8FAFC : 0x0F172A), LV_PART_MAIN);

        lv_obj_t* doneBtn = lv_button_create(hdr);
        lv_obj_set_style_bg_color(doneBtn, lv_color_hex(0x0F766E), LV_PART_MAIN);
        lv_obj_set_style_radius(doneBtn, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(doneBtn, 14, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(doneBtn, 8, LV_PART_MAIN);
        lv_obj_t* doneLbl = lv_label_create(doneBtn);
        lv_label_set_text(doneLbl, "Done");
        lv_obj_set_style_text_color(doneLbl, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
        attachSafeClickCallback(doneBtn, [](FyreTabSession* self) {
            self->dismissFullScreenCover(true);
        });

        lv_obj_t* infoCard = lv_obj_create(coverObj);
        lv_obj_set_width(infoCard, lv_pct(100));
        lv_obj_set_height(infoCard, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(infoCard, lv_color_hex(dark ? 0x161F30 : 0xFFFFFF), LV_PART_MAIN);
        lv_obj_set_style_border_width(infoCard, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(infoCard, lv_color_hex(dark ? 0x283548 : 0xCBD5E1), LV_PART_MAIN);
        lv_obj_set_style_radius(infoCard, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_all(infoCard, 18, LV_PART_MAIN);

        lv_obj_t* descLbl = lv_label_create(infoCard);
        const std::string bodyTxt = "Active FullScreenCover Route: " + cover->url
            + "\n\nOpaque full-screen modal cover mounted on lv_layer_top(). Click Done to return cleanly.";
        lv_label_set_text(descLbl, bodyTxt.c_str());
        lv_label_set_long_mode(descLbl, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(descLbl, lv_pct(100));
        lv_obj_set_style_text_color(descLbl, lv_color_hex(dark ? 0xE2E8F0 : 0x1E293B), LV_PART_MAIN);

        m_coverModalObj = coverObj;
    } else if (m_coverModalObj != nullptr) {
        scheduleDeleteObject(m_coverModalObj, false, false);
    }
}

void FyreTabSession::dismissModalWidgets(bool async) {
    scheduleDeleteObject(m_sheetModalObj, async, false);
    scheduleDeleteObject(m_coverModalObj, async, false);
}

void FyreTabSession::updateLifecycleOverlay(bridge::LifecycleKind kind) {
    const std::string originUrl = (m_navigation.currentEntry() != nullptr)
        ? m_navigation.currentEntry()->url
        : (!m_lastFailedUrl.empty() ? m_lastFailedUrl : std::string("https://fyre.local/"));

    ResolvedLifecycleTemplate tmpl = m_engine.lifecycleStore().resolve(kind, originUrl);
    m_activeLifecycleTemplate = tmpl;

    m_showingLifecycleReplace = !hasRenderedBody()
        || (tmpl.presentation == bridge::LifecyclePresentation::Replace);

    renderLifecycleOverlayOnLvgl();
}

void FyreTabSession::renderLifecycleOverlayOnLvgl() {
    scheduleDeleteObject(m_lifecycleContainer, false, false);
    if (!m_activeLifecycleTemplate.has_value() || m_mountContainer == nullptr || !lv_is_initialized()) {
        return;
    }

    const bool dark = m_reconciler.isDarkMode();
    const ResolvedLifecycleTemplate& tmpl = *m_activeLifecycleTemplate;

    lv_obj_t* cover = lv_obj_create(m_mountContainer);
    lv_obj_set_floating(cover, true);
    lv_obj_set_size(cover, lv_pct(100), lv_pct(100));
    lv_obj_align(cover, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_layout(cover, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(cover, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cover, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_border_width(cover, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(cover, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(cover, 24, LV_PART_MAIN);
    lv_obj_set_clickable(cover, true);
    lv_obj_set_scrollable(cover, false);

    if (m_showingLifecycleReplace) {
        lv_obj_set_style_bg_color(cover, lv_color_hex(dark ? 0x0B1120 : 0xF1F5F9), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(cover, LV_OPA_COVER, LV_PART_MAIN);
    } else {
        lv_obj_set_style_bg_color(cover, lv_color_hex(0x020617), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(cover, LV_OPA_70, LV_PART_MAIN);
    }

    lv_obj_t* card = lv_obj_create(cover);
    lv_obj_set_width(card, lv_pct(86));
    lv_obj_set_style_max_width(card, 520, LV_PART_MAIN);
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_layout(card, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_bg_color(card, lv_color_hex(dark ? 0x161F30 : 0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 2, LV_PART_MAIN);
    const uint32_t accentBorder = (tmpl.kind == bridge::LifecycleKind::Error)
        ? 0xEF4444u
        : (tmpl.kind == bridge::LifecycleKind::Disconnected ? 0xF59E0Bu : 0x38BDF8u);
    lv_obj_set_style_border_color(card, lv_color_hex(accentBorder), LV_PART_MAIN);
    lv_obj_set_style_radius(card, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, 10, LV_PART_MAIN);
    lv_obj_set_scrollable(card, false);

    lv_obj_t* metaLbl = lv_label_create(card);
    std::string meta = std::string("LIFECYCLE TIER ") + std::to_string(static_cast<int>(tmpl.tier))
        + (m_showingLifecycleReplace ? "  |  REPLACE MODE" : "  |  OVERLAY MODE");
    lv_label_set_text(metaLbl, meta.c_str());
    lv_obj_set_style_text_font(metaLbl, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(metaLbl, lv_color_hex(accentBorder), LV_PART_MAIN);

    if (tmpl.rootNode.has_value()) {
        (void)m_reconciler.renderAuxiliarySubtree(*tmpl.rootNode, card);
    } else {
        lv_obj_t* fallbackLbl = lv_label_create(card);
        lv_label_set_text(fallbackLbl, "Lifecycle screen active.");
        lv_obj_set_style_text_color(fallbackLbl, lv_color_hex(dark ? 0xF8FAFC : 0x0F172A), LV_PART_MAIN);
    }

    lv_obj_move_foreground(cover);
    m_lifecycleContainer = cover;
}

void FyreTabSession::clearLifecycleOverlay(bool async) {
    m_activeLifecycleTemplate.reset();
    m_showingLifecycleReplace = false;
    scheduleDeleteObject(m_lifecycleContainer, async, false);
}

void FyreTabSession::renderErrorBannerOnLvgl() {
    clearErrorBannerWidget(false);
    if (!m_errorBanner.visible || m_mountContainer == nullptr || !lv_is_initialized()) {
        return;
    }

    lv_obj_t* banner = lv_obj_create(m_mountContainer);
    lv_obj_set_floating(banner, true);
    lv_obj_set_size(banner, lv_pct(96), LV_SIZE_CONTENT);
    lv_obj_align(banner, LV_ALIGN_TOP_MID, 0, 10);
    lv_obj_set_layout(banner, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(banner, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(banner, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(banner, lv_color_hex(0x991B1B), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(banner, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(banner, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(banner, lv_color_hex(0xF87171), LV_PART_MAIN);
    lv_obj_set_style_radius(banner, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(banner, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(banner, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_column(banner, 10, LV_PART_MAIN);
    lv_obj_set_scrollable(banner, false);

    std::string msg = m_errorBanner.statusCode.has_value()
        ? ("HTTP " + std::to_string(*m_errorBanner.statusCode) + " — " + m_errorBanner.message)
        : m_errorBanner.message;
    lv_obj_t* lbl = lv_label_create(banner);
    lv_label_set_text(lbl, msg.c_str());
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xFEF2F2), LV_PART_MAIN);
    lv_obj_set_flex_grow(lbl, 1);

    lv_obj_t* retryBtn = lv_button_create(banner);
    lv_obj_set_style_bg_color(retryBtn, lv_color_hex(0xDC2626), LV_PART_MAIN);
    lv_obj_set_style_radius(retryBtn, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(retryBtn, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(retryBtn, 5, LV_PART_MAIN);
    lv_obj_t* retryLbl = lv_label_create(retryBtn);
    lv_label_set_text(retryLbl, "Retry");
    lv_obj_set_style_text_color(retryLbl, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    attachSafeClickCallback(retryBtn, [](FyreTabSession* self) {
        self->retryLastFailure(true);
    });

    lv_obj_t* dismissBtn = lv_button_create(banner);
    lv_obj_set_style_bg_color(dismissBtn, lv_color_hex(0x7F1D1D), LV_PART_MAIN);
    lv_obj_set_style_radius(dismissBtn, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(dismissBtn, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(dismissBtn, 5, LV_PART_MAIN);
    lv_obj_t* dismissLbl = lv_label_create(dismissBtn);
    lv_label_set_text(dismissLbl, "Dismiss");
    lv_obj_set_style_text_color(dismissLbl, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    attachSafeClickCallback(dismissBtn, [](FyreTabSession* self) {
        self->dismissErrorBanner(true);
    });

    lv_obj_move_foreground(banner);
    m_errorBannerObj = banner;
}

void FyreTabSession::clearErrorBannerWidget(bool async) {
    scheduleDeleteObject(m_errorBannerObj, async, false);
}

} // namespace fyre::lvgl
