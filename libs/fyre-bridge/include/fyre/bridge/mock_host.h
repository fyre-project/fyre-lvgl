#pragma once

#include "fyre/bridge/engine_host.h"

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct crane_mock_host;

namespace fyre::bridge {

using DynamicRouteHandler = std::function<std::string(
    std::string_view url,
    std::string_view acceptHeader,
    const ClientProfile& parsedProfile)>;

using InputHookFn = std::function<void(TabId tabId, const InputEvent& event)>;
using DialogHookFn = std::function<void(uint64_t requestId, const DialogResponse& response)>;
using ProfileHookFn = std::function<void(const ClientProfile& profile)>;

// Shared C++20 base host wrapping `crane_mock_host_t*` (`v0.2.0`).
class CraneMockHost : public FyreEngineHost {
public:
    ~CraneMockHost() override;

    CraneMockHost(const CraneMockHost&) = delete;
    CraneMockHost& operator=(const CraneMockHost&) = delete;

    Status start() override;
    void shutdown() override;
    void setDelegate(FyreEngineHostDelegate* delegate) override;

    Status createTab(std::string_view initialUrl, TabId& outTabId) override;
    void closeTab(TabId tabId) override;
    void navigate(TabId tabId, std::string_view url) override;
    void reload(TabId tabId) override;
    void goHistory(TabId tabId, int64_t delta) override;
    void requestResync(TabId tabId) override;

    void dispatchInput(TabId tabId, const InputEvent& event) override;
    void respondDialog(uint64_t requestId, const DialogResponse& response) override;

    void setClientProfile(const ClientProfile& profile) override;
    void setDialectCapabilities(
        const DialectCapabilities& capabilities,
        SupportsProbeFn probe = {}) override;
    Status registerDialectManifest(const DialectManifest& manifest) override;
    std::optional<DialectManifest> queryDialectManifest() const override;

    void setNetworkReachability(const ReachabilityState& state) override;
    void setVisibility(TabId tabId, bool visible) override;
    void setViewport(TabId tabId, ViewportMetrics metrics) override;
    void setCssEnv(TabId tabId, const CssEnv& env) override;
    void setPreferences(const UserPreferences& prefs) override;
    void notifyLayoutUpdated(TabId tabId) override;
    void notifyMemoryPressure(uint8_t level) override;
    void flushStorage() override;

    void registerCapabilityId(std::string_view capabilityId) override;
    void unregisterCapabilityId(std::string_view capabilityId) override;
    void setCapabilityHook(CapabilityInvokeHook hook) override;
    Status invokeCapability(
        std::string_view capabilityId,
        std::string_view method,
        std::string_view payloadJson,
        std::string& outResultJson) override;

    void setNativeFunctionHook(NativeFunctionHook hook) override;
    Status invokeNativeFunction(
        TabId tabId,
        NodeId nodeId,
        std::string_view functionName,
        std::string_view argumentJson,
        std::string& outResultJson) override;

    Status startDevTools(const DevToolsOptions& options, DevToolsInfo& outInfo) override;
    void stopDevTools() override;
    std::optional<DevToolsInfo> queryDevToolsInfo() const override;

    GeometrySnapshot& geometrySnapshot(TabId tabId) override;

    // Route & stylesheet registration (LocalVML & test fixtures)
    Status registerRoute(std::string_view pathOrUrl, std::string_view vml, bool offlineCached = false);
    Status registerDynamicRoute(
        std::string_view pathOrUrl,
        DynamicRouteHandler handler,
        bool offlineCached = false);
    Status registerFailingRoute(
        std::string_view pathOrUrl,
        std::optional<int32_t> statusCode,
        std::string_view message,
        bool isOffline = false);
    Status registerStylesheet(
        std::string_view pathOrUrl,
        std::string_view contentType,
        std::string_view body,
        bool offlineCached = false);
    Status registerFailingStylesheet(
        std::string_view pathOrUrl,
        int32_t statusCode,
        std::string_view message);
    void unregisterStylesheet(std::string_view pathOrUrl);

    // Offline simulation & observation hooks
    void setSimulatedOffline(bool offline);
    [[nodiscard]] bool isSimulatedOffline() const;
    void setInputHook(InputHookFn hook);
    void setDialogHook(DialogHookFn hook);
    void setProfileHook(ProfileHookFn hook);

    // Direct VML / RenderOp / Event emission
    Status loadVml(
        TabId tabId,
        std::string_view url,
        std::string_view vml,
        std::optional<RenderCommit>* outCommit = nullptr);
    Status loadVmlEx(
        TabId tabId,
        std::string_view url,
        std::string_view vml,
        PresentationHint hint,
        std::optional<RenderCommit>* outCommit = nullptr);
    Status allocateNodeIds(TabId tabId, uint64_t count, NodeId& outBaseId);
    Status emitOps(
        TabId tabId,
        const std::vector<RenderOp>& ops,
        std::optional<uint64_t> explicitSequence = std::nullopt,
        std::optional<RenderCommit>* outCommit = nullptr);
    void emitCommit(const RenderCommit& commit);
    void emitNavigation(const NavigationEvent& nav);
    void emitNavigationFailure(TabId tabId, const NavigationFailure& failure);
    void emitDialog(const DialogRequest& dialog);
    void emitConsole(ConsoleLevel level, std::string_view message);
    void emitFontFace(const FontFacePayload& fontFace);
    void simulateConnectionState(TabId tabId, const ConnectionState& state);

    // Introspection queries (`CRANE_QUERY_*`)
    [[nodiscard]] std::optional<HostSummary> querySummary() const;
    [[nodiscard]] std::vector<TabId> queryOpenTabs() const;
    [[nodiscard]] std::optional<SubtreeNode> queryTabTree(TabId tabId) const;
    [[nodiscard]] std::optional<TabHistory> queryTabHistory(TabId tabId) const;
    [[nodiscard]] std::optional<std::string> queryLastAcceptHeader(TabId tabId) const;
    [[nodiscard]] std::vector<RecordedInput> queryRecordedInputs() const;
    [[nodiscard]] std::vector<std::string> queryCapabilityIds() const;

    [[nodiscard]] crane_mock_host* rawHandle() const noexcept { return m_host; }

protected:
    CraneMockHost(uint32_t mode, std::string_view dialect);

private:
    struct Trampoline;

    void handleEvent(uint32_t kind, TabId tabId, const uint8_t* ptr, size_t len);
    std::string handleCapabilityInvoke(
        std::string_view capId,
        std::string_view method,
        std::string_view payloadJson);
    std::string handleNativeFunctionInvoke(
        TabId tabId,
        NodeId nodeId,
        std::string_view fnName,
        std::string_view argJson);
    void handleInputHook(TabId tabId, const uint8_t* ptr, size_t len);
    void handleDialogHook(uint64_t requestId, const uint8_t* ptr, size_t len);
    void handleProfileHook(const uint8_t* ptr, size_t len);

    crane_mock_host* m_host = nullptr;
    mutable std::mutex m_mutex;
    FyreEngineHostDelegate* m_delegate = nullptr;
    CapabilityInvokeHook m_capabilityHook;
    NativeFunctionHook m_nativeFunctionHook;
    InputHookFn m_inputHook;
    DialogHookFn m_dialogHook;
    ProfileHookFn m_profileHook;
    std::unordered_map<TabId, std::unique_ptr<GeometrySnapshot>> m_geometries;
};

class LocalVmlMockHost final : public CraneMockHost {
public:
    explicit LocalVmlMockHost(std::string_view dialect = kDialectName);
};

class ProgrammaticMockHost final : public CraneMockHost {
public:
    explicit ProgrammaticMockHost(std::string_view dialect = kDialectName);
};

} // namespace fyre::bridge
