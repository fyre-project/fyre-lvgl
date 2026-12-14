#pragma once

#include "fyre/bridge/engine_host.hpp"
#include "fyre/lvgl/capabilities.h"
#include "fyre/lvgl/diagnostics.h"
#include "fyre/lvgl/element_registry.h"
#include "fyre/lvgl/font_registry.h"
#include "fyre/lvgl/image_loader.h"
#include "fyre/lvgl/lifecycle.h"
#include "fyre/lvgl/modifier_parser.h"
#include "fyre/lvgl/navigation.h"
#include "fyre/lvgl/profile.h"
#include "fyre/lvgl/tab_session.h"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>

namespace fyre::lvgl {

// Core Layer-2 engine orchestrating boot-time DialectManifest publication,
// shared services, capability/function hooks, and FyreTabSessions (`SPEC.md` §3–§11).
class FyreEngine : public bridge::FyreEngineHostDelegate {
public:
    explicit FyreEngine(
        std::unique_ptr<bridge::FyreEngineHost> host,
        bridge::ClientProfile initialProfile = makeLvglProfile(LvglTargetPreset::DesktopSim),
        std::filesystem::path lifecycleCacheDir = {});

    ~FyreEngine() override;

    FyreEngine(const FyreEngine&) = delete;
    FyreEngine& operator=(const FyreEngine&) = delete;

    // Pre-start registration convenience wrappers (MUST be called before start() per SPEC.md §3.5).
    bool registerView(
        std::string tagName,
        bridge::ElementDefinitionSpec spec,
        ViewBuilderFn builder);
    bool registerThrowingView(
        std::string tagName,
        bridge::ElementDefinitionSpec spec,
        ViewBuilderFn throwingBuilder);
    bool registerModifier(
        std::string name,
        CustomModifierHandler handler,
        std::vector<std::string> allowedTags = {});
    bool registerFunction(std::string name, NativeFunctionHandler fn);
    bool registerCapability(std::shared_ptr<FyreCapabilityProvider> provider);

    // Boot sequence (`SPEC.md` §3.1 & §3.5):
    // Freezes registry, publishes immutable DialectManifest + DialectCapabilities + lock-free probe,
    // wires capability/function hooks, pushes profile/prefs, and starts host.
    bridge::Status start();
    void shutdown();
    [[nodiscard]] bool isStarted() const noexcept { return m_started; }

    // Tab lifecycle
    FyreTabSession* createTab(std::string_view initialUrl = {});
    void closeTab(bridge::TabId tabId);
    [[nodiscard]] FyreTabSession* tabSession(bridge::TabId tabId);

    // Live runtime environment synchronization (`SPEC.md` §2.3)
    void setClientProfile(bridge::ClientProfile profile);
    [[nodiscard]] const bridge::ClientProfile& clientProfile() const noexcept { return m_profile; }
    void setPreferences(bridge::UserPreferences prefs);
    [[nodiscard]] const bridge::UserPreferences& preferences() const noexcept { return m_prefs; }
    void setViewport(bridge::TabId tabId, bridge::ViewportMetrics metrics);
    void setCssEnv(bridge::TabId tabId, const bridge::CSSEnv& env);
    void setVisibility(bridge::TabId tabId, bool visible);
    void updateReachability(const bridge::ReachabilityState& state);

    // Deep links, memory pressure, storage flush (`SPEC.md` §4.4)
    bool handleDeepLink(bridge::TabId tabId, std::string_view incomingUrl);
    void handleMemoryPressure(uint8_t level);
    void flushStorage();

    // Policy flags
    void setAutoReloadOnReconnect(bool enabled) noexcept { m_autoReloadOnReconnect = enabled; }
    [[nodiscard]] bool autoReloadOnReconnect() const noexcept { return m_autoReloadOnReconnect; }

    // Subsystems
    [[nodiscard]] bridge::FyreEngineHost& host() noexcept { return *m_host; }
    [[nodiscard]] FyreElementRegistry& registry() noexcept { return m_registry; }
    [[nodiscard]] const FyreElementRegistry& registry() const noexcept { return m_registry; }
    [[nodiscard]] ModifierParser& modifierParser() noexcept { return m_modifierParser; }
    [[nodiscard]] FyreFontRegistry& fontRegistry() noexcept { return m_fontRegistry; }
    [[nodiscard]] FyreImageLoader& imageLoader() noexcept { return m_imageLoader; }
    [[nodiscard]] FyreLifecycleTemplateStore& lifecycleStore() noexcept { return m_lifecycleStore; }
    [[nodiscard]] FyreReachabilityMonitor& reachability() noexcept { return m_reachability; }
    [[nodiscard]] FyreDiagnostics& diagnostics() noexcept { return m_diagnostics; }
    [[nodiscard]] FyreDeepLinkRouter& deepLinkRouter() noexcept { return m_deepLinkRouter; }

    // FyreEngineHostDelegate callbacks (exact fyre-bridge-cpp v0.3.0 interface)
    void onRenderCommit(const bridge::RenderCommit& commit) override;
    void onNavigationEvent(const bridge::NavigationEvent& event) override;
    void onDialogRequest(const bridge::DialogRequest& request) override;
    void onConsoleMessage(const bridge::ConsoleMessage& message) override;
    void onNavigationFailure(const bridge::NavigationFailure& failure) override;
    void onConnectionStateChanged(bridge::TabId tabId, const bridge::ConnectionState& state) override;
    void onFontFace(bridge::TabId tabId, const bridge::FontFacePayload& fontFace) override;

private:
    static uint32_t maxImageDimForProfile(const bridge::ClientProfile& profile) noexcept;

    std::unique_ptr<bridge::FyreEngineHost> m_host;
    bridge::ClientProfile m_profile;
    bridge::UserPreferences m_prefs;
    FyreDiagnostics m_diagnostics;
    FyreElementRegistry m_registry;
    ModifierParser m_modifierParser;
    FyreFontRegistry m_fontRegistry;
    FyreImageLoader m_imageLoader;
    FyreLifecycleTemplateStore m_lifecycleStore;
    FyreReachabilityMonitor m_reachability;
    FyreDeepLinkRouter m_deepLinkRouter;

    std::unordered_map<bridge::TabId, std::unique_ptr<FyreTabSession>> m_tabs;
    bool m_started = false;
    bool m_autoReloadOnReconnect = true;
};

} // namespace fyre::lvgl
