#include "fyre/bridge/mock_host.h"

#include "fyre/bridge/wire.h"
#include "crane_mock.h"

#include <cstring>
#include <utility>

namespace fyre::bridge {

namespace {

crane_bytes_t toCraneBytes(std::string_view sv) noexcept {
    return crane_bytes_t{
        sv.empty() ? nullptr : reinterpret_cast<const uint8_t*>(sv.data()),
        sv.size(),
    };
}

crane_bytes_t toCraneBytes(const std::vector<uint8_t>& buf) noexcept {
    return crane_bytes_t{
        buf.empty() ? nullptr : buf.data(),
        buf.size(),
    };
}

std::string_view fromCraneBytes(crane_bytes_t b) noexcept {
    if (b.ptr == nullptr || b.len == 0) {
        return {};
    }
    return std::string_view(reinterpret_cast<const char*>(b.ptr), b.len);
}

crane_owned_bytes_t allocCraneString(const std::string& s) noexcept {
    if (s.empty()) {
        return crane_owned_bytes_t{nullptr, 0};
    }
    crane_owned_bytes_t out = crane_alloc_bytes(s.size());
    if (out.ptr != nullptr) {
        std::memcpy(out.ptr, s.data(), s.size());
    }
    return out;
}

struct DynamicRouteCtx {
    DynamicRouteHandler handler;
};

struct ProbeCtx {
    SupportsProbeFn probe;
};

} // namespace

struct CraneMockHost::Trampoline {
    static void onEvent(void* ctx, uint32_t kind, crane_tab_id tabId, crane_bytes_t payload) {
        if (ctx != nullptr) {
            static_cast<CraneMockHost*>(ctx)->handleEvent(kind, tabId, payload.ptr, payload.len);
        }
    }

    static crane_owned_bytes_t onCapability(
        void* ctx,
        crane_bytes_t capId,
        crane_bytes_t method,
        crane_bytes_t payloadJson) {
        if (ctx == nullptr) {
            return {nullptr, 0};
        }
        const std::string res = static_cast<CraneMockHost*>(ctx)->handleCapabilityInvoke(
            fromCraneBytes(capId),
            fromCraneBytes(method),
            fromCraneBytes(payloadJson));
        return allocCraneString(res);
    }

    static crane_owned_bytes_t onNativeFunction(
        void* ctx,
        crane_tab_id tabId,
        crane_node_id nodeId,
        crane_bytes_t fnName,
        crane_bytes_t argJson) {
        if (ctx == nullptr) {
            return {nullptr, 0};
        }
        const std::string res = static_cast<CraneMockHost*>(ctx)->handleNativeFunctionInvoke(
            tabId,
            nodeId,
            fromCraneBytes(fnName),
            fromCraneBytes(argJson));
        return allocCraneString(res);
    }

    static void onInput(void* ctx, crane_tab_id tabId, crane_bytes_t inputWire) {
        if (ctx != nullptr) {
            static_cast<CraneMockHost*>(ctx)->handleInputHook(tabId, inputWire.ptr, inputWire.len);
        }
    }

    static void onDialog(void* ctx, uint64_t requestId, crane_bytes_t responseWire) {
        if (ctx != nullptr) {
            static_cast<CraneMockHost*>(ctx)->handleDialogHook(requestId, responseWire.ptr, responseWire.len);
        }
    }

    static void onProfile(void* ctx, crane_bytes_t profileWire) {
        if (ctx != nullptr) {
            static_cast<CraneMockHost*>(ctx)->handleProfileHook(profileWire.ptr, profileWire.len);
        }
    }

    static crane_owned_bytes_t onDynamicRoute(
        void* ctx,
        crane_bytes_t url,
        crane_bytes_t acceptHeader,
        crane_bytes_t parsedProfileWire) {
        if (ctx == nullptr) {
            return {nullptr, 0};
        }
        const auto* rctx = static_cast<const DynamicRouteCtx*>(ctx);
        if (!rctx->handler) {
            return {nullptr, 0};
        }
        ClientProfile parsed;
        if (parsedProfileWire.ptr != nullptr && parsedProfileWire.len > 0) {
            WireDecoder dec(parsedProfileWire.ptr, parsedProfileWire.len);
            (void)dec.readClientProfile(parsed);
        }
        const std::string body = rctx->handler(
            fromCraneBytes(url),
            fromCraneBytes(acceptHeader),
            parsed);
        return allocCraneString(body);
    }

    static void destroyDynamicRoute(void* ctx) {
        delete static_cast<DynamicRouteCtx*>(ctx);
    }

    static bool onSupportsProbe(void* ctx, crane_bytes_t stmt) {
        if (ctx == nullptr) {
            return false;
        }
        const auto* pctx = static_cast<const ProbeCtx*>(ctx);
        if (!pctx->probe) {
            return false;
        }
        return pctx->probe(fromCraneBytes(stmt));
    }

    static void destroyProbe(void* ctx) {
        delete static_cast<ProbeCtx*>(ctx);
    }
};

CraneMockHost::CraneMockHost(uint32_t mode, std::string_view dialect) {
    crane_mock_host_options_t opts{};
    opts.struct_size = sizeof(crane_mock_host_options_t);
    opts.mode = mode;
    opts.dialect = toCraneBytes(dialect);
    opts.on_event = &Trampoline::onEvent;
    opts.event_ctx = this;

    m_host = crane_mock_host_create(&opts);
    if (m_host != nullptr) {
        crane_mock_host_set_capability_hook(m_host, &Trampoline::onCapability, this, nullptr);
        crane_mock_host_set_native_function_hook(m_host, &Trampoline::onNativeFunction, this, nullptr);
    }
}

CraneMockHost::~CraneMockHost() {
    if (m_host != nullptr) {
        crane_mock_host_set_delegate(m_host, nullptr, nullptr);
        crane_mock_host_set_capability_hook(m_host, nullptr, nullptr, nullptr);
        crane_mock_host_set_native_function_hook(m_host, nullptr, nullptr, nullptr);
        crane_mock_host_set_input_hook(m_host, nullptr, nullptr, nullptr);
        crane_mock_host_set_dialog_hook(m_host, nullptr, nullptr, nullptr);
        crane_mock_host_set_profile_hook(m_host, nullptr, nullptr, nullptr);
        crane_mock_host_shutdown(m_host);
        crane_mock_host_destroy(m_host);
        m_host = nullptr;
    }
}

Status CraneMockHost::start() {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    return static_cast<Status>(crane_mock_host_start(m_host));
}

void CraneMockHost::shutdown() {
    if (m_host != nullptr) {
        crane_mock_host_stop_devtools(m_host);
        crane_mock_host_shutdown(m_host);
    }
}

void CraneMockHost::setDelegate(FyreEngineHostDelegate* delegate) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_delegate = delegate;
}

Status CraneMockHost::createTab(std::string_view initialUrl, TabId& outTabId) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    crane_tab_id tid = 0;
    const Status st = static_cast<Status>(
        crane_mock_host_create_tab(m_host, toCraneBytes(initialUrl), &tid));
    if (st == Status::Ok) {
        outTabId = tid;
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_geometries.find(tid) == m_geometries.end()) {
            m_geometries.emplace(tid, std::make_unique<GeometrySnapshot>());
        }
    }
    return st;
}

void CraneMockHost::closeTab(TabId tabId) {
    if (m_host != nullptr) {
        crane_mock_host_close_tab(m_host, tabId);
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_geometries.erase(tabId);
}

void CraneMockHost::navigate(TabId tabId, std::string_view url) {
    if (m_host != nullptr) {
        crane_mock_host_navigate(m_host, tabId, toCraneBytes(url));
    }
}

void CraneMockHost::reload(TabId tabId) {
    if (m_host != nullptr) {
        crane_mock_host_reload(m_host, tabId);
    }
}

void CraneMockHost::goHistory(TabId tabId, int64_t delta) {
    if (m_host != nullptr) {
        crane_mock_host_go_history(m_host, tabId, delta);
    }
}

void CraneMockHost::requestResync(TabId tabId) {
    if (m_host != nullptr) {
        crane_mock_host_request_resync(m_host, tabId);
    }
}

void CraneMockHost::dispatchInput(TabId tabId, const InputEvent& event) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeInputEvent(event);
    crane_mock_host_dispatch_input(m_host, tabId, toCraneBytes(enc.bytes()));
}

void CraneMockHost::respondDialog(uint64_t requestId, const DialogResponse& response) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeDialogResponse(response);
    crane_mock_host_respond_dialog(m_host, requestId, toCraneBytes(enc.bytes()));
}

void CraneMockHost::setClientProfile(const ClientProfile& profile) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeClientProfile(profile);
    crane_mock_host_set_client_profile(m_host, toCraneBytes(enc.bytes()));
}

void CraneMockHost::setDialectCapabilities(
    const DialectCapabilities& capabilities,
    SupportsProbeFn probe) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeDialectCapabilities(capabilities);
    if (probe) {
        auto* pctx = new ProbeCtx{std::move(probe)};
        crane_mock_host_set_dialect_capabilities(
            m_host,
            toCraneBytes(enc.bytes()),
            &Trampoline::onSupportsProbe,
            pctx,
            &Trampoline::destroyProbe);
    } else {
        crane_mock_host_set_dialect_capabilities(
            m_host,
            toCraneBytes(enc.bytes()),
            nullptr,
            nullptr,
            nullptr);
    }
}

Status CraneMockHost::registerDialectManifest(const DialectManifest& manifest) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    WireEncoder enc;
    enc.writeDialectManifest(manifest);
    return static_cast<Status>(
        crane_mock_host_register_dialect_manifest(m_host, toCraneBytes(enc.bytes())));
}

std::optional<DialectManifest> CraneMockHost::queryDialectManifest() const {
    if (m_host == nullptr) {
        return std::nullopt;
    }
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_mock_host_query(m_host, CRANE_QUERY_DIALECT_MANIFEST, 0, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    WireDecoder dec(out.ptr, out.len);
    DialectManifest manifest;
    const bool ok = dec.readDialectManifest(manifest);
    crane_bytes_free(out);
    if (!ok) {
        return std::nullopt;
    }
    return manifest;
}

void CraneMockHost::setNetworkReachability(const ReachabilityState& state) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeReachabilityState(state);
    crane_mock_host_set_network_reachability(m_host, toCraneBytes(enc.bytes()));
}

void CraneMockHost::setVisibility(TabId tabId, bool visible) {
    if (m_host != nullptr) {
        crane_mock_host_set_visibility(m_host, tabId, visible);
    }
}

void CraneMockHost::setViewport(TabId tabId, ViewportMetrics metrics) {
    if (m_host != nullptr) {
        crane_viewport_metrics_t cMetrics{
            metrics.width,
            metrics.height,
            metrics.scaleFactor,
            metrics.refreshRateHz,
        };
        crane_mock_host_set_viewport(m_host, tabId, cMetrics);
    }
    geometrySnapshot(tabId).updateViewport(metrics);
}

void CraneMockHost::setCssEnv(TabId tabId, const CssEnv& env) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeCssEnv(env);
    crane_mock_host_set_css_env(m_host, tabId, toCraneBytes(enc.bytes()));
}

void CraneMockHost::setPreferences(const UserPreferences& prefs) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeUserPreferences(prefs);
    crane_mock_host_set_preferences(m_host, toCraneBytes(enc.bytes()));
}

void CraneMockHost::notifyLayoutUpdated(TabId tabId) {
    if (m_host != nullptr) {
        crane_mock_host_notify_layout_updated(m_host, tabId);
    }
}

void CraneMockHost::notifyMemoryPressure(uint8_t level) {
    if (m_host != nullptr) {
        crane_mock_host_notify_memory_pressure(m_host, level);
    }
}

void CraneMockHost::flushStorage() {
    if (m_host != nullptr) {
        crane_mock_host_flush_storage(m_host);
    }
}

void CraneMockHost::registerCapabilityId(std::string_view capabilityId) {
    if (m_host != nullptr) {
        crane_mock_host_register_capability_id(m_host, toCraneBytes(capabilityId));
    }
}

void CraneMockHost::unregisterCapabilityId(std::string_view capabilityId) {
    if (m_host != nullptr) {
        crane_mock_host_unregister_capability_id(m_host, toCraneBytes(capabilityId));
    }
}

void CraneMockHost::setCapabilityHook(CapabilityInvokeHook hook) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_capabilityHook = std::move(hook);
}

Status CraneMockHost::invokeCapability(
    std::string_view capabilityId,
    std::string_view method,
    std::string_view payloadJson,
    std::string& outResultJson) {
    outResultJson.clear();
    if (m_host == nullptr) {
        return Status::Internal;
    }
    crane_owned_bytes_t out{nullptr, 0};
    const Status st = static_cast<Status>(crane_mock_host_invoke_capability(
        m_host,
        toCraneBytes(capabilityId),
        toCraneBytes(method),
        toCraneBytes(payloadJson),
        &out));
    if (out.ptr != nullptr && out.len > 0) {
        outResultJson.assign(reinterpret_cast<const char*>(out.ptr), out.len);
    }
    crane_bytes_free(out);
    return st;
}

void CraneMockHost::setNativeFunctionHook(NativeFunctionHook hook) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_nativeFunctionHook = std::move(hook);
}

Status CraneMockHost::invokeNativeFunction(
    TabId tabId,
    NodeId nodeId,
    std::string_view functionName,
    std::string_view argumentJson,
    std::string& outResultJson) {
    outResultJson.clear();
    if (m_host == nullptr) {
        return Status::Internal;
    }
    crane_owned_bytes_t out{nullptr, 0};
    const Status st = static_cast<Status>(crane_mock_host_invoke_native_function(
        m_host,
        tabId,
        nodeId,
        toCraneBytes(functionName),
        toCraneBytes(argumentJson),
        &out));
    if (out.ptr != nullptr && out.len > 0) {
        outResultJson.assign(reinterpret_cast<const char*>(out.ptr), out.len);
    }
    crane_bytes_free(out);
    return st;
}

Status CraneMockHost::startDevTools(const DevToolsOptions& options, DevToolsInfo& outInfo) {
    outInfo = {};
    if (m_host == nullptr) {
        return Status::Internal;
    }
    WireEncoder enc;
    enc.writeDevToolsOptions(options);
    crane_owned_bytes_t out{nullptr, 0};
    const Status st = static_cast<Status>(
        crane_mock_host_start_devtools(m_host, toCraneBytes(enc.bytes()), &out));
    if (st == Status::Ok && out.ptr != nullptr && out.len > 0) {
        WireDecoder dec(out.ptr, out.len);
        (void)dec.readDevToolsInfo(outInfo);
    }
    crane_bytes_free(out);
    return st;
}

void CraneMockHost::stopDevTools() {
    if (m_host != nullptr) {
        crane_mock_host_stop_devtools(m_host);
    }
}

std::optional<DevToolsInfo> CraneMockHost::queryDevToolsInfo() const {
    if (m_host == nullptr) {
        return std::nullopt;
    }
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_mock_host_query(m_host, CRANE_QUERY_DEVTOOLS_INFO, 0, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    WireDecoder dec(out.ptr, out.len);
    DevToolsInfo info;
    const bool ok = dec.readDevToolsInfo(info);
    crane_bytes_free(out);
    if (!ok) {
        return std::nullopt;
    }
    return info;
}

GeometrySnapshot& CraneMockHost::geometrySnapshot(TabId tabId) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto& ptr = m_geometries[tabId];
    if (!ptr) {
        ptr = std::make_unique<GeometrySnapshot>();
    }
    return *ptr;
}

Status CraneMockHost::registerRoute(
    std::string_view pathOrUrl,
    std::string_view vml,
    bool offlineCached) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    return static_cast<Status>(crane_mock_host_register_route(
        m_host,
        toCraneBytes(pathOrUrl),
        toCraneBytes(vml),
        offlineCached));
}

Status CraneMockHost::registerDynamicRoute(
    std::string_view pathOrUrl,
    DynamicRouteHandler handler,
    bool offlineCached) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    auto* rctx = new DynamicRouteCtx{std::move(handler)};
    return static_cast<Status>(crane_mock_host_register_dynamic_route(
        m_host,
        toCraneBytes(pathOrUrl),
        &Trampoline::onDynamicRoute,
        rctx,
        &Trampoline::destroyDynamicRoute,
        offlineCached));
}

Status CraneMockHost::registerFailingRoute(
    std::string_view pathOrUrl,
    std::optional<int32_t> statusCode,
    std::string_view message,
    bool isOffline) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    return static_cast<Status>(crane_mock_host_register_failing_route(
        m_host,
        toCraneBytes(pathOrUrl),
        statusCode.has_value(),
        statusCode.value_or(0),
        toCraneBytes(message),
        isOffline));
}

Status CraneMockHost::registerStylesheet(
    std::string_view pathOrUrl,
    std::string_view contentType,
    std::string_view body,
    bool offlineCached) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    return static_cast<Status>(crane_mock_host_register_stylesheet(
        m_host,
        toCraneBytes(pathOrUrl),
        toCraneBytes(contentType),
        toCraneBytes(body),
        offlineCached));
}

Status CraneMockHost::registerFailingStylesheet(
    std::string_view pathOrUrl,
    int32_t statusCode,
    std::string_view message) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    return static_cast<Status>(crane_mock_host_register_failing_stylesheet(
        m_host,
        toCraneBytes(pathOrUrl),
        statusCode,
        toCraneBytes(message)));
}

void CraneMockHost::unregisterStylesheet(std::string_view pathOrUrl) {
    if (m_host != nullptr) {
        crane_mock_host_unregister_stylesheet(m_host, toCraneBytes(pathOrUrl));
    }
}

void CraneMockHost::setSimulatedOffline(bool offline) {
    if (m_host != nullptr) {
        crane_mock_host_set_simulated_offline(m_host, offline);
    }
}

bool CraneMockHost::isSimulatedOffline() const {
    return m_host != nullptr && crane_mock_host_is_simulated_offline(m_host);
}

void CraneMockHost::setInputHook(InputHookFn hook) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_inputHook = std::move(hook);
    }
    if (m_host != nullptr) {
        crane_mock_host_set_input_hook(
            m_host,
            m_inputHook ? &Trampoline::onInput : nullptr,
            this,
            nullptr);
    }
}

void CraneMockHost::setDialogHook(DialogHookFn hook) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_dialogHook = std::move(hook);
    }
    if (m_host != nullptr) {
        crane_mock_host_set_dialog_hook(
            m_host,
            m_dialogHook ? &Trampoline::onDialog : nullptr,
            this,
            nullptr);
    }
}

void CraneMockHost::setProfileHook(ProfileHookFn hook) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_profileHook = std::move(hook);
    }
    if (m_host != nullptr) {
        crane_mock_host_set_profile_hook(
            m_host,
            m_profileHook ? &Trampoline::onProfile : nullptr,
            this,
            nullptr);
    }
}

Status CraneMockHost::loadVml(
    TabId tabId,
    std::string_view url,
    std::string_view vml,
    std::optional<RenderCommit>* outCommit) {
    return loadVmlEx(tabId, url, vml, PresentationHint::None, outCommit);
}

Status CraneMockHost::loadVmlEx(
    TabId tabId,
    std::string_view url,
    std::string_view vml,
    PresentationHint hint,
    std::optional<RenderCommit>* outCommit) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    crane_owned_bytes_t commitWire{nullptr, 0};
    const Status st = static_cast<Status>(crane_mock_host_load_vml_ex(
        m_host,
        tabId,
        toCraneBytes(url),
        toCraneBytes(vml),
        static_cast<uint8_t>(hint),
        outCommit != nullptr ? &commitWire : nullptr));
    if (outCommit != nullptr) {
        outCommit->reset();
        if (st == Status::Ok && commitWire.ptr != nullptr && commitWire.len > 0) {
            WireDecoder dec(commitWire.ptr, commitWire.len);
            RenderCommit rc;
            if (dec.readRenderCommit(rc)) {
                *outCommit = std::move(rc);
            }
        }
        crane_bytes_free(commitWire);
    }
    return st;
}

Status CraneMockHost::allocateNodeIds(TabId tabId, uint64_t count, NodeId& outBaseId) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    crane_node_id base = 0;
    const Status st = static_cast<Status>(
        crane_mock_host_allocate_node_ids(m_host, tabId, count, &base));
    if (st == Status::Ok) {
        outBaseId = base;
    }
    return st;
}

Status CraneMockHost::emitOps(
    TabId tabId,
    const std::vector<RenderOp>& ops,
    std::optional<uint64_t> explicitSequence,
    std::optional<RenderCommit>* outCommit) {
    if (m_host == nullptr) {
        return Status::Internal;
    }
    WireEncoder enc;
    enc.writeRenderOpsList(ops);
    crane_owned_bytes_t commitWire{nullptr, 0};
    const Status st = static_cast<Status>(crane_mock_host_emit_ops(
        m_host,
        tabId,
        toCraneBytes(enc.bytes()),
        explicitSequence.has_value(),
        explicitSequence.value_or(0),
        outCommit != nullptr ? &commitWire : nullptr));
    if (outCommit != nullptr) {
        outCommit->reset();
        if (st == Status::Ok && commitWire.ptr != nullptr && commitWire.len > 0) {
            WireDecoder dec(commitWire.ptr, commitWire.len);
            RenderCommit rc;
            if (dec.readRenderCommit(rc)) {
                *outCommit = std::move(rc);
            }
        }
        crane_bytes_free(commitWire);
    }
    return st;
}

void CraneMockHost::emitCommit(const RenderCommit& commit) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeRenderCommit(commit);
    crane_mock_host_emit_commit(m_host, toCraneBytes(enc.bytes()));
}

void CraneMockHost::emitNavigation(const NavigationEvent& nav) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeNavigationEvent(nav);
    crane_mock_host_emit_navigation(m_host, toCraneBytes(enc.bytes()));
}

void CraneMockHost::emitNavigationFailure(TabId tabId, const NavigationFailure& failure) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeNavigationFailure(failure);
    crane_mock_host_emit_navigation_failure(m_host, tabId, toCraneBytes(enc.bytes()));
}

void CraneMockHost::emitDialog(const DialogRequest& dialog) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeDialogRequest(dialog);
    crane_mock_host_emit_dialog(m_host, toCraneBytes(enc.bytes()));
}

void CraneMockHost::emitConsole(ConsoleLevel level, std::string_view message) {
    if (m_host != nullptr) {
        crane_mock_host_emit_console(m_host, static_cast<uint8_t>(level), toCraneBytes(message));
    }
}

void CraneMockHost::emitFontFace(const FontFacePayload& fontFace) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeFontFacePayload(fontFace);
    crane_mock_host_emit_font_face(m_host, toCraneBytes(enc.bytes()));
}

void CraneMockHost::simulateConnectionState(TabId tabId, const ConnectionState& state) {
    if (m_host == nullptr) {
        return;
    }
    WireEncoder enc;
    enc.writeConnectionState(state);
    crane_mock_host_simulate_connection_state(m_host, tabId, toCraneBytes(enc.bytes()));
}

std::optional<HostSummary> CraneMockHost::querySummary() const {
    if (m_host == nullptr) {
        return std::nullopt;
    }
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_mock_host_query(m_host, CRANE_QUERY_SUMMARY, 0, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    WireDecoder dec(out.ptr, out.len);
    HostSummary s;
    const bool ok = dec.readHostSummary(s);
    crane_bytes_free(out);
    return ok ? std::optional<HostSummary>(s) : std::nullopt;
}

std::vector<TabId> CraneMockHost::queryOpenTabs() const {
    std::vector<TabId> tabs;
    if (m_host == nullptr) {
        return tabs;
    }
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_mock_host_query(m_host, CRANE_QUERY_OPEN_TABS, 0, &out) == CRANE_MOCK_OK) {
        WireDecoder dec(out.ptr, out.len);
        uint32_t count = 0;
        if (dec.readU32(count) && count <= kMaxWireListItems) {
            tabs.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                TabId tid = 0;
                if (!dec.readU64(tid)) {
                    break;
                }
                tabs.push_back(tid);
            }
        }
    }
    crane_bytes_free(out);
    return tabs;
}

std::optional<SubtreeNode> CraneMockHost::queryTabTree(TabId tabId) const {
    if (m_host == nullptr) {
        return std::nullopt;
    }
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_mock_host_query(m_host, CRANE_QUERY_TAB_TREE, tabId, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    if (out.ptr == nullptr || out.len == 0) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    WireDecoder dec(out.ptr, out.len);
    SubtreeNode root;
    const bool ok = dec.readSubtreeNode(root, false);
    crane_bytes_free(out);
    return ok ? std::optional<SubtreeNode>(std::move(root)) : std::nullopt;
}

std::optional<TabHistory> CraneMockHost::queryTabHistory(TabId tabId) const {
    if (m_host == nullptr) {
        return std::nullopt;
    }
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_mock_host_query(m_host, CRANE_QUERY_TAB_HISTORY, tabId, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    WireDecoder dec(out.ptr, out.len);
    TabHistory hist;
    const bool ok = dec.readTabHistory(hist);
    crane_bytes_free(out);
    return ok ? std::optional<TabHistory>(std::move(hist)) : std::nullopt;
}

std::optional<std::string> CraneMockHost::queryLastAcceptHeader(TabId tabId) const {
    if (m_host == nullptr) {
        return std::nullopt;
    }
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_mock_host_query(m_host, CRANE_QUERY_LAST_ACCEPT_HEADER, tabId, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    std::string hdr;
    if (out.ptr != nullptr && out.len > 0) {
        hdr.assign(reinterpret_cast<const char*>(out.ptr), out.len);
    }
    crane_bytes_free(out);
    return hdr;
}

std::vector<RecordedInput> CraneMockHost::queryRecordedInputs() const {
    std::vector<RecordedInput> inputs;
    if (m_host == nullptr) {
        return inputs;
    }
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_mock_host_query(m_host, CRANE_QUERY_RECORDED_INPUTS, 0, &out) == CRANE_MOCK_OK) {
        WireDecoder dec(out.ptr, out.len);
        (void)dec.readRecordedInputs(inputs);
    }
    crane_bytes_free(out);
    return inputs;
}

std::vector<std::string> CraneMockHost::queryCapabilityIds() const {
    std::vector<std::string> ids;
    if (m_host == nullptr) {
        return ids;
    }
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_mock_host_query(m_host, CRANE_QUERY_CAPABILITY_IDS, 0, &out) == CRANE_MOCK_OK) {
        WireDecoder dec(out.ptr, out.len);
        (void)dec.readStrList(ids);
    }
    crane_bytes_free(out);
    return ids;
}

void CraneMockHost::handleEvent(uint32_t kind, TabId tabId, const uint8_t* ptr, size_t len) {
    FyreEngineHostDelegate* delegate = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        delegate = m_delegate;
    }
    if (delegate == nullptr) {
        return;
    }

    WireDecoder dec(ptr, len);
    switch (kind) {
    case CRANE_EVENT_RENDER_COMMIT: {
        RenderCommit commit;
        if (dec.readRenderCommit(commit)) {
            delegate->onRenderCommit(tabId, commit);
        }
        break;
    }
    case CRANE_EVENT_NAVIGATION: {
        NavigationEvent nav;
        if (dec.readNavigationEvent(nav)) {
            delegate->onNavigation(tabId, nav);
        }
        break;
    }
    case CRANE_EVENT_DIALOG_REQUEST: {
        DialogRequest req;
        if (dec.readDialogRequest(req)) {
            delegate->onDialogRequest(tabId, req);
        }
        break;
    }
    case CRANE_EVENT_CONSOLE: {
        ConsoleMessage msg;
        if (dec.readConsoleMessage(msg)) {
            delegate->onConsole(tabId, msg);
        }
        break;
    }
    case CRANE_EVENT_NAVIGATION_FAILURE: {
        NavigationFailure fail;
        if (dec.readNavigationFailure(fail)) {
            delegate->onNavigationFailure(tabId, fail);
        }
        break;
    }
    case CRANE_EVENT_CONNECTION_STATE: {
        ConnectionState state;
        if (dec.readConnectionState(state)) {
            delegate->onConnectionState(tabId, state);
        }
        break;
    }
    case CRANE_EVENT_FONT_FACE: {
        FontFacePayload ff;
        if (dec.readFontFacePayload(ff)) {
            delegate->onFontFace(tabId, ff);
        }
        break;
    }
    default:
        break;
    }
}

std::string CraneMockHost::handleCapabilityInvoke(
    std::string_view capId,
    std::string_view method,
    std::string_view payloadJson) {
    CapabilityInvokeHook hook;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        hook = m_capabilityHook;
    }
    if (!hook) {
        return R"({"error":"no capability hook installed"})";
    }
    return hook(capId, method, payloadJson);
}

std::string CraneMockHost::handleNativeFunctionInvoke(
    TabId tabId,
    NodeId nodeId,
    std::string_view fnName,
    std::string_view argJson) {
    NativeFunctionHook hook;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        hook = m_nativeFunctionHook;
    }
    if (!hook) {
        return R"({"error":"no native function hook installed"})";
    }
    return hook(tabId, nodeId, fnName, argJson);
}

void CraneMockHost::handleInputHook(TabId tabId, const uint8_t* ptr, size_t len) {
    InputHookFn hook;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        hook = m_inputHook;
    }
    if (!hook) {
        return;
    }
    WireDecoder dec(ptr, len);
    InputEvent ev;
    if (dec.readInputEvent(ev)) {
        hook(tabId, ev);
    }
}

void CraneMockHost::handleDialogHook(uint64_t requestId, const uint8_t* ptr, size_t len) {
    DialogHookFn hook;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        hook = m_dialogHook;
    }
    if (!hook) {
        return;
    }
    WireDecoder dec(ptr, len);
    DialogResponse resp;
    if (dec.readDialogResponse(resp)) {
        hook(requestId, resp);
    }
}

void CraneMockHost::handleProfileHook(const uint8_t* ptr, size_t len) {
    ProfileHookFn hook;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        hook = m_profileHook;
    }
    if (!hook) {
        return;
    }
    WireDecoder dec(ptr, len);
    ClientProfile prof;
    if (dec.readClientProfile(prof)) {
        hook(prof);
    }
}

LocalVmlMockHost::LocalVmlMockHost(std::string_view dialect)
    : CraneMockHost(CRANE_HOST_MODE_LOCAL_VML, dialect) {}

ProgrammaticMockHost::ProgrammaticMockHost(std::string_view dialect)
    : CraneMockHost(CRANE_HOST_MODE_PROGRAMMATIC, dialect) {}

} // namespace fyre::bridge
