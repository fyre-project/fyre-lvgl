#pragma once

#include "fyre/bridge/geometry.h"
#include "fyre/bridge/profile.h"
#include "fyre/bridge/types.h"
#include "fyre/bridge/vss.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace fyre::bridge {

// Delegate interface receiving all 7 normative Host Events (`crane_mock_event_kind` 1..7).
class FyreEngineHostDelegate {
public:
    virtual ~FyreEngineHostDelegate() = default;

    virtual void onRenderCommit(TabId tabId, const RenderCommit& commit) = 0;
    virtual void onNavigation(TabId tabId, const NavigationEvent& event) = 0;
    virtual void onDialogRequest(TabId tabId, const DialogRequest& request) = 0;
    virtual void onConsole(TabId tabId, const ConsoleMessage& message) = 0;
    virtual void onNavigationFailure(TabId tabId, const NavigationFailure& failure) = 0;
    virtual void onConnectionState(TabId tabId, const ConnectionState& state) = 0;
    virtual void onFontFace(TabId tabId, const FontFacePayload& fontFace) = 0;
};

using CapabilityInvokeHook = std::function<std::string(
    std::string_view capabilityId,
    std::string_view method,
    std::string_view payloadJson)>;

using NativeFunctionHook = std::function<std::string(
    TabId tabId,
    NodeId nodeId,
    std::string_view functionName,
    std::string_view argumentJson)>;

// Layer-1 abstract engine host contract (`SPEC.md` §4.1).
// Swapping `crane-mock` for real `crane` implements this interface with zero Layer-2 edits.
class FyreEngineHost {
public:
    virtual ~FyreEngineHost() = default;

    virtual Status start() = 0;
    virtual void shutdown() = 0;
    virtual void setDelegate(FyreEngineHostDelegate* delegate) = 0;

    virtual Status createTab(std::string_view initialUrl, TabId& outTabId) = 0;
    virtual void closeTab(TabId tabId) = 0;
    virtual void navigate(TabId tabId, std::string_view url) = 0;
    virtual void reload(TabId tabId) = 0;
    virtual void goHistory(TabId tabId, int64_t delta) = 0;
    virtual void requestResync(TabId tabId) = 0;

    virtual void dispatchInput(TabId tabId, const InputEvent& event) = 0;
    virtual void respondDialog(uint64_t requestId, const DialogResponse& response) = 0;

    virtual void setClientProfile(const ClientProfile& profile) = 0;
    virtual void setDialectCapabilities(
        const DialectCapabilities& capabilities,
        SupportsProbeFn probe = {}) = 0;
    virtual Status registerDialectManifest(const DialectManifest& manifest) = 0;
    virtual std::optional<DialectManifest> queryDialectManifest() const = 0;

    virtual void setNetworkReachability(const ReachabilityState& state) = 0;
    virtual void setVisibility(TabId tabId, bool visible) = 0;
    virtual void setViewport(TabId tabId, ViewportMetrics metrics) = 0;
    virtual void setCssEnv(TabId tabId, const CssEnv& env) = 0;
    virtual void setPreferences(const UserPreferences& prefs) = 0;
    virtual void notifyLayoutUpdated(TabId tabId) = 0;
    virtual void notifyMemoryPressure(uint8_t level) = 0;
    virtual void flushStorage() = 0;

    virtual void registerCapabilityId(std::string_view capabilityId) = 0;
    virtual void unregisterCapabilityId(std::string_view capabilityId) = 0;
    virtual void setCapabilityHook(CapabilityInvokeHook hook) = 0;
    virtual Status invokeCapability(
        std::string_view capabilityId,
        std::string_view method,
        std::string_view payloadJson,
        std::string& outResultJson) = 0;

    virtual void setNativeFunctionHook(NativeFunctionHook hook) = 0;
    virtual Status invokeNativeFunction(
        TabId tabId,
        NodeId nodeId,
        std::string_view functionName,
        std::string_view argumentJson,
        std::string& outResultJson) = 0;

    virtual Status startDevTools(const DevToolsOptions& options, DevToolsInfo& outInfo) = 0;
    virtual void stopDevTools() = 0;
    virtual std::optional<DevToolsInfo> queryDevToolsInfo() const = 0;

    virtual GeometrySnapshot& geometrySnapshot(TabId tabId) = 0;
};

} // namespace fyre::bridge
