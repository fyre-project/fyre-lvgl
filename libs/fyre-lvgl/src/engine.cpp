#include "fyre/lvgl/engine.h"

#include <cstdio>

namespace fyre::lvgl {

namespace {

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20u) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

} // namespace

uint32_t FyreEngine::maxImageDimForProfile(const bridge::ClientProfile& profile) noexcept {
    const auto target = profile.param("target");
    if (target == "embedded" || target == "watch") {
        return FyreImageLoader::kLowMemMaxDimension;
    }
    return FyreImageLoader::kDefaultMaxDimension;
}

FyreEngine::FyreEngine(
    std::unique_ptr<bridge::FyreEngineHost> host,
    bridge::ClientProfile initialProfile,
    std::filesystem::path lifecycleCacheDir)
    : m_host(std::move(host))
    , m_profile(std::move(initialProfile))
    , m_imageLoader(maxImageDimForProfile(m_profile))
    , m_lifecycleStore(std::move(lifecycleCacheDir)) {
    m_lifecycleStore.setDiagnosticCallback([this](std::string_view code, std::string_view msg) {
        m_diagnostics.emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Network,
            code,
            std::string(msg));
    });

    // Register Tier-A built-in privacy-safe capabilities (Layer 2 Core — ZERO OS privacy frameworks!)
    (void)m_registry.registerCapability(std::make_shared<LvglClipboardCapability>());
    (void)m_registry.registerCapability(std::make_shared<LvglFilePickerCapability>());
    (void)m_registry.registerCapability(std::make_shared<LvglHapticsCapability>());
    (void)m_registry.registerCapability(std::make_shared<LvglShareCapability>());

    m_reachability.setCallback([this](const bridge::ReachabilityState& st, bool reconnected) {
        if (m_host) {
            m_host->setNetworkReachability(st);
        }
        // PWA autoReloadOnReconnect policy (`SPEC.md` §9.4):
        // ONLY retry tabs in Disconnected or Error state — NEVER disrupt an active Connected offline PWA tab!
        if (reconnected && m_autoReloadOnReconnect) {
            for (auto& [tid, sess] : m_tabs) {
                (void)tid;
                if (!sess) continue;
                const auto tag = sess->connectionState().tag;
                if (tag == bridge::ConnectionStateTag::Disconnected
                    || tag == bridge::ConnectionStateTag::Error) {
                    sess->retryLastFailure();
                }
            }
        }
    });
}

FyreEngine::~FyreEngine() {
    shutdown();
}

bool FyreEngine::registerView(
    std::string tagName,
    bridge::ElementDefinitionSpec spec,
    ViewBuilderFn builder) {
    return m_registry.registerView(std::move(tagName), std::move(spec), std::move(builder), &m_diagnostics);
}

bool FyreEngine::registerThrowingView(
    std::string tagName,
    bridge::ElementDefinitionSpec spec,
    ViewBuilderFn throwingBuilder) {
    return m_registry.registerThrowingView(
        std::move(tagName), std::move(spec), std::move(throwingBuilder), &m_diagnostics);
}

bool FyreEngine::registerModifier(
    std::string name,
    CustomModifierHandler handler,
    std::vector<std::string> allowedTags) {
    return m_registry.registerModifier(std::move(name), std::move(handler), std::move(allowedTags));
}

bool FyreEngine::registerFunction(std::string name, NativeFunctionHandler fn) {
    return m_registry.registerFunction(std::move(name), std::move(fn));
}

bool FyreEngine::registerCapability(std::shared_ptr<FyreCapabilityProvider> provider) {
    return m_registry.registerCapability(std::move(provider));
}

bridge::Status FyreEngine::start() {
    if (!m_host) {
        return bridge::Status::Internal;
    }
    if (m_started) {
        return bridge::Status::Ok;
    }

    // Boot Sequence (`SPEC.md` §3.1 & §3.5):
    // 1. Freeze boot-time registry so dialect manifest is immutable for engine lifetime.
    m_registry.freeze();

    // 2. Wire delegate & JS->Native capability/function hooks.
    m_host->setDelegate(this);
    m_host->setCapabilityHook([this](std::string_view capId, std::string_view method, std::string_view payloadJson) {
        return m_registry.invokeCapability(capId, method, payloadJson);
    });
    m_host->setNativeFunctionHook(
        [this](bridge::TabId tabId, bridge::NodeId nodeId, std::string_view fnName, std::string_view argJson) {
            return m_registry.invokeFunction(tabId, nodeId, fnName, argJson);
        });

    // 3. Publish immutable DialectManifest + DialectCapabilities + lock-free `@supports` probe BEFORE tabs!
    const bridge::DialectManifest manifest = m_registry.buildDialectManifest();
    const bridge::Status manStatus = m_host->registerDialectManifest(manifest);
    if (manStatus != bridge::Status::Ok) {
        return manStatus;
    }

    for (const std::string& capId : manifest.capabilityIds) {
        m_host->registerCapabilityId(capId);
    }

    const bridge::DialectCapabilities caps = m_registry.buildDialectCapabilities();
    m_host->setDialectCapabilities(caps, [this](std::string_view stmt) -> bool {
        return m_modifierParser.probeSignature(stmt, [this](std::string_view name) {
            return m_registry.hasCustomModifier(name);
        });
    });

    // 4. Push initial ClientProfile & UserPreferences, then start host.
    m_host->setClientProfile(m_profile);
    m_host->setPreferences(m_prefs);

    const bridge::Status st = m_host->start();
    if (st == bridge::Status::Ok) {
        m_started = true;
    }
    return st;
}

void FyreEngine::shutdown() {
    if (m_started) {
        flushStorage();
    }
    for (auto& [tid, sess] : m_tabs) {
        if (sess) {
            sess->cancelAllPendingDialogs();
            sess->unmount();
        }
        if (m_host) {
            m_host->closeTab(tid);
        }
    }
    m_tabs.clear();
    m_fontRegistry.reclaimRetiredFonts();
    if (m_host) {
        m_host->setDelegate(nullptr);
        m_host->shutdown();
    }
    m_started = false;
}

FyreTabSession* FyreEngine::createTab(std::string_view initialUrl) {
    if (!m_host) {
        return nullptr;
    }
    if (!m_started && start() != bridge::Status::Ok) {
        return nullptr;
    }

    bridge::TabId tabId = 0;
    if (m_host->createTab("", tabId) != bridge::Status::Ok) {
        return nullptr;
    }
    auto session = std::make_unique<FyreTabSession>(*this, tabId);
    FyreTabSession* raw = session.get();
    m_tabs.emplace(tabId, std::move(session));

    if (!initialUrl.empty()) {
        raw->navigate(initialUrl);
    }
    return raw;
}

void FyreEngine::closeTab(bridge::TabId tabId) {
    if (const auto it = m_tabs.find(tabId); it != m_tabs.end()) {
        if (it->second) {
            it->second->cancelAllPendingDialogs();
            it->second->unmount();
        }
        m_tabs.erase(it);
    }
    if (m_host) {
        m_host->closeTab(tabId);
    }
}

FyreTabSession* FyreEngine::tabSession(bridge::TabId tabId) {
    const auto it = m_tabs.find(tabId);
    return it != m_tabs.end() ? it->second.get() : nullptr;
}

void FyreEngine::setClientProfile(bridge::ClientProfile profile) {
    m_profile = std::move(profile);
    m_imageLoader.setMaxDimension(maxImageDimForProfile(m_profile));
    if (const auto cs = m_profile.param("color-scheme"); cs.has_value()) {
        if (*cs == "light") m_prefs.colorScheme = bridge::ColorScheme::Light;
        else if (*cs == "dark") m_prefs.colorScheme = bridge::ColorScheme::Dark;
        else m_prefs.colorScheme = bridge::ColorScheme::System;
    }
    if (const auto rm = m_profile.param("reduced-motion"); rm.has_value()) {
        m_prefs.reducedMotion = (*rm == "true");
    }
    if (const auto ct = m_profile.param("contrast"); ct.has_value()) {
        m_prefs.highContrast = (*ct == "increased" || *ct == "high");
    }
    if (m_host) {
        m_host->setClientProfile(m_profile);
        m_host->setPreferences(m_prefs);
    }
    const bool isDark = (m_prefs.colorScheme != bridge::ColorScheme::Light);
    for (auto& [tid, sess] : m_tabs) {
        (void)tid;
        if (sess) {
            sess->reconciler().setReducedMotion(m_prefs.reducedMotion);
            sess->setDarkMode(isDark);
        }
    }
}

void FyreEngine::setPreferences(bridge::UserPreferences prefs) {
    m_prefs = prefs;
    m_profile.setParam(
        "color-scheme",
        prefs.colorScheme == bridge::ColorScheme::Light ? "light"
            : prefs.colorScheme == bridge::ColorScheme::Dark ? "dark" : "system");
    m_profile.setParam("reduced-motion", prefs.reducedMotion ? "true" : "false");
    m_profile.setParam("contrast", prefs.highContrast ? "increased" : "standard");

    if (m_host) {
        m_host->setPreferences(m_prefs);
        m_host->setClientProfile(m_profile);
    }
    const bool isDark = (m_prefs.colorScheme != bridge::ColorScheme::Light);
    for (auto& [tid, sess] : m_tabs) {
        (void)tid;
        if (sess) {
            sess->reconciler().setReducedMotion(m_prefs.reducedMotion);
            sess->setDarkMode(isDark);
        }
    }
}

void FyreEngine::setViewport(bridge::TabId tabId, bridge::ViewportMetrics metrics) {
    if (m_host) {
        m_host->setViewport(tabId, metrics);
    }
}

void FyreEngine::setCssEnv(bridge::TabId tabId, const bridge::CSSEnv& env) {
    if (m_host) {
        m_host->setCssEnv(tabId, env);
    }
}

void FyreEngine::setVisibility(bridge::TabId tabId, bool visible) {
    if (m_host) {
        m_host->setVisibility(tabId, visible);
    }
}

void FyreEngine::updateReachability(const bridge::ReachabilityState& state) {
    m_reachability.updateReachability(state);
}

bool FyreEngine::handleDeepLink(bridge::TabId tabId, std::string_view incomingUrl) {
    const auto resolved = m_deepLinkRouter.route(incomingUrl, &m_diagnostics);
    if (!resolved.has_value()) {
        return false;
    }
    if (FyreTabSession* sess = tabSession(tabId)) {
        sess->navigate(*resolved);
        return true;
    }
    return false;
}

void FyreEngine::handleMemoryPressure(uint8_t level) {
    m_modifierParser.clearCache();
    m_imageLoader.clearCache();
    m_fontRegistry.reclaimRetiredFonts();
    for (auto& [tid, sess] : m_tabs) {
        (void)tid;
        if (sess) {
            sess->handleMemoryPressure(level);
        }
    }
    if (m_host) {
        m_host->notifyMemoryPressure(level);
    }
}

void FyreEngine::flushStorage() {
    m_lifecycleStore.flushToDisk();
    if (m_host) {
        m_host->flushStorage();
    }
}

void FyreEngine::onRenderCommit(const bridge::RenderCommit& commit) {
    if (FyreTabSession* sess = tabSession(commit.tabId)) {
        sess->handleRenderCommit(commit);
    }
}

void FyreEngine::onNavigationEvent(const bridge::NavigationEvent& event) {
    if (FyreTabSession* sess = tabSession(event.tabId)) {
        sess->handleNavigation(event);
    }
}

void FyreEngine::onDialogRequest(const bridge::DialogRequest& request) {
    if (FyreTabSession* sess = tabSession(request.tabId)) {
        sess->handleDialogRequest(request);
    }
}

void FyreEngine::onConsoleMessage(const bridge::ConsoleMessage& message) {
    DiagnosticSeverity sev = DiagnosticSeverity::Info;
    if (message.level == bridge::ConsoleLevel::Warning) sev = DiagnosticSeverity::Warning;
    else if (message.level == bridge::ConsoleLevel::Error) sev = DiagnosticSeverity::Error;
    m_diagnostics.emit(
        sev,
        DiagnosticCategory::Console,
        DiagCode::kConsole,
        message.message,
        "console");
}

void FyreEngine::onNavigationFailure(const bridge::NavigationFailure& failure) {
    if (FyreTabSession* sess = tabSession(failure.tabId)) {
        sess->handleNavigationFailure(failure);
    }
}

void FyreEngine::onConnectionStateChanged(bridge::TabId tabId, const bridge::ConnectionState& state) {
    if (FyreTabSession* sess = tabSession(tabId)) {
        sess->handleConnectionState(state);
    }
}

void FyreEngine::onFontFace(bridge::TabId tabId, const bridge::FontFacePayload& fontFace) {
    const std::string summary = fontFace.nodeId != bridge::kInvalidNodeId
        ? ("<FontFace#" + std::to_string(fontFace.nodeId) + ">")
        : ("tab#" + std::to_string(tabId));
    const bool loaded = m_fontRegistry.registerFontFace(fontFace, &m_diagnostics, summary);

    FyreTabSession* sess = tabSession(tabId);
    if (sess == nullptr && !m_tabs.empty()) {
        // Fallback for host-wide CRANE_EVENT_FONT_FACE (tabId == 0)
        sess = m_tabs.begin()->second.get();
    }

    if (loaded) {
        // Re-sync all mounted tabs so widgets pick up newly registered font faces,
        // THEN safely scrub and destroy any retired old lv_font_t* handles (zero UAF!).
        for (auto& [tid, tabSess] : m_tabs) {
            (void)tid;
            if (tabSess) {
                tabSess->reconciler().syncAllMountedWidgets(tabSess->nodeStore(), true);
            }
        }
        m_fontRegistry.reclaimRetiredFonts();
    }

    // Dispatch "load" / "error" CustomEvent when CRANE_EVENT_FONT_FACE carries non-zero nodeId!
    if (fontFace.nodeId != bridge::kInvalidNodeId && sess != nullptr) {
        (void)sess->dispatchCustomEvent(
            fontFace.nodeId,
            loaded ? "load" : "error",
            std::string("{\"family\":\"") + jsonEscape(fontFace.family) + "\"}");
    }
}

} // namespace fyre::lvgl
