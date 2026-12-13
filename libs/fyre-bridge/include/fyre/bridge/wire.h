#pragma once

#include "fyre/bridge/types.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace fyre::bridge {

class WireEncoder {
public:
    void reserve(size_t bytes) { m_buf.reserve(bytes); }
    [[nodiscard]] const std::vector<uint8_t>& bytes() const noexcept { return m_buf; }
    [[nodiscard]] std::vector<uint8_t> takeBytes() noexcept { return std::move(m_buf); }

    void writeU8(uint8_t v);
    void writeBool(bool v);
    void writeU16(uint16_t v);
    void writeU32(uint32_t v);
    void writeI32(int32_t v);
    void writeU64(uint64_t v);
    void writeI64(int64_t v);
    void writeF64(double v);
    void writeStr(std::string_view s);
    void writeOptStr(const std::optional<std::string>& s);
    void writeOptU64(const std::optional<uint64_t>& v);
    void writeOptI32(const std::optional<int32_t>& v);
    void writeOptF64(const std::optional<double>& v);
    void writeStrList(const std::vector<std::string>& list);
    void writeOptStrList(const std::optional<std::vector<std::string>>& list);
    void writeKVList(const std::vector<KeyValue>& list);

    void writeControlState(const ControlState& cs);
    // Iterative pre-order encoding with O(N) duplicate/DAG check; returns false if DAG/duplicate ID found.
    bool writeSubtreeNodeChecked(const SubtreeNode& root);
    void writeSubtreeNode(const SubtreeNode& root);
    void writeRenderOp(const RenderOp& op);
    void writeRenderOpsList(const std::vector<RenderOp>& ops);
    void writeRenderCommit(const RenderCommit& commit);
    void writeNavigationEvent(const NavigationEvent& ev);
    void writeNavigationFailure(const NavigationFailure& fail);
    void writeConnectionState(const ConnectionState& state);
    void writeDialogRequest(const DialogRequest& req);
    void writeDialogResponse(const DialogResponse& resp);
    void writeFontFacePayload(const FontFacePayload& ff);
    void writeInputEvent(const InputEvent& ev);
    void writeClientProfile(const ClientProfile& prof);
    void writeDialectCapabilities(const DialectCapabilities& caps);
    void writeCssEnv(const CssEnv& env);
    void writeUserPreferences(const UserPreferences& prefs);
    void writeReachabilityState(const ReachabilityState& state);
    void writeElementDefinitionSpec(const ElementDefinitionSpec& spec);
    void writeDialectManifest(const DialectManifest& manifest);
    void writeDevToolsOptions(const DevToolsOptions& opts);
    void writeDevToolsInfo(const DevToolsInfo& info);
    void writeVssResolveRequest(const VssResolveRequest& req);

private:
    std::vector<uint8_t> m_buf;
};

class WireDecoder {
public:
    explicit WireDecoder(std::span<const uint8_t> data) noexcept
        : m_ptr(data.data()), m_len(data.size()) {}

    WireDecoder(const uint8_t* ptr, size_t len) noexcept
        : m_ptr(ptr), m_len(len) {}

    [[nodiscard]] size_t position() const noexcept { return m_pos; }
    [[nodiscard]] size_t remaining() const noexcept { return m_pos <= m_len ? (m_len - m_pos) : 0; }

    bool readU8(uint8_t& out);
    bool readBool(bool& out);
    bool readU16(uint16_t& out);
    bool readU32(uint32_t& out);
    bool readI32(int32_t& out);
    bool readU64(uint64_t& out);
    bool readI64(int64_t& out);
    bool readF64(double& out);
    bool readStr(std::string& out);
    bool readOptStr(std::optional<std::string>& out);
    bool readOptU64(std::optional<uint64_t>& out);
    bool readOptI32(std::optional<int32_t>& out);
    bool readOptF64(std::optional<double>& out);
    bool readStrList(std::vector<std::string>& out);
    bool readOptStrList(std::optional<std::vector<std::string>>& out);
    bool readKVList(std::vector<KeyValue>& out);

    bool readControlState(ControlState& out);
    // Iterative decode safe to 2,000+ depth; enforces unique non-zero IDs when validateUniqueIds == true.
    bool readSubtreeNode(SubtreeNode& out, bool validateUniqueIds = false);
    bool readRenderOp(RenderOp& out);
    bool readRenderCommit(RenderCommit& out);
    bool readNavigationEvent(NavigationEvent& out);
    bool readNavigationFailure(NavigationFailure& out);
    bool readConnectionState(ConnectionState& out);
    bool readDialogRequest(DialogRequest& out);
    bool readDialogResponse(DialogResponse& out);
    bool readConsoleMessage(ConsoleMessage& out);
    bool readFontFacePayload(FontFacePayload& out);
    bool readInputEvent(InputEvent& out);
    bool readClientProfile(ClientProfile& out);
    bool readElementDefinitionSpec(ElementDefinitionSpec& out);
    bool readDialectManifest(DialectManifest& out);
    bool readDevToolsOptions(DevToolsOptions& out);
    bool readDevToolsInfo(DevToolsInfo& out);
    bool readEnvelopeResult(VmlEnvelopeResult& out);
    bool readVssParsedStylesheet(VssParsedStylesheet& out);
    bool readVssInlineStyle(VssInlineStyle& out);
    bool readVssResolveResult(VssResolveResult& out);
    bool readHostSummary(HostSummary& out);
    bool readTabHistory(TabHistory& out);
    bool readRecordedInputs(std::vector<RecordedInput>& out);

private:
    const uint8_t* m_ptr = nullptr;
    size_t m_len = 0;
    size_t m_pos = 0;
};

[[nodiscard]] std::optional<std::string> wireToJson(WireKind kind, std::span<const uint8_t> wire);

} // namespace fyre::bridge
