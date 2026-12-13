#include "fyre/bridge/wire.h"

#include "crane_mock.h"

#include <bit>
#include <cstring>
#include <unordered_set>

namespace fyre::bridge {

// ============================================================================
// WireEncoder
// ============================================================================

void WireEncoder::writeU8(uint8_t v) {
    m_buf.push_back(v);
}

void WireEncoder::writeBool(bool v) {
    writeU8(v ? 1u : 0u);
}

void WireEncoder::writeU16(uint16_t v) {
    m_buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    m_buf.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
}

void WireEncoder::writeU32(uint32_t v) {
    m_buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    m_buf.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    m_buf.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    m_buf.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
}

void WireEncoder::writeI32(int32_t v) {
    writeU32(static_cast<uint32_t>(v));
}

void WireEncoder::writeU64(uint64_t v) {
    for (unsigned shift = 0; shift < 64u; shift += 8u) {
        m_buf.push_back(static_cast<uint8_t>((v >> shift) & 0xFFu));
    }
}

void WireEncoder::writeI64(int64_t v) {
    writeU64(static_cast<uint64_t>(v));
}

void WireEncoder::writeF64(double v) {
    writeU64(std::bit_cast<uint64_t>(v));
}

void WireEncoder::writeStr(std::string_view s) {
    writeU32(static_cast<uint32_t>(s.size()));
    if (!s.empty()) {
        const auto* begin = reinterpret_cast<const uint8_t*>(s.data());
        m_buf.insert(m_buf.end(), begin, begin + s.size());
    }
}

void WireEncoder::writeOptStr(const std::optional<std::string>& s) {
    if (s.has_value()) {
        writeU8(1u);
        writeStr(*s);
    } else {
        writeU8(0u);
    }
}

void WireEncoder::writeOptU64(const std::optional<uint64_t>& v) {
    if (v.has_value()) {
        writeU8(1u);
        writeU64(*v);
    } else {
        writeU8(0u);
    }
}

void WireEncoder::writeOptI32(const std::optional<int32_t>& v) {
    if (v.has_value()) {
        writeU8(1u);
        writeI32(*v);
    } else {
        writeU8(0u);
    }
}

void WireEncoder::writeOptF64(const std::optional<double>& v) {
    if (v.has_value()) {
        writeU8(1u);
        writeF64(*v);
    } else {
        writeU8(0u);
    }
}

void WireEncoder::writeStrList(const std::vector<std::string>& list) {
    writeU32(static_cast<uint32_t>(list.size()));
    for (const std::string& item : list) {
        writeStr(item);
    }
}

void WireEncoder::writeOptStrList(const std::optional<std::vector<std::string>>& list) {
    if (list.has_value()) {
        writeU8(1u);
        writeStrList(*list);
    } else {
        writeU8(0u);
    }
}

void WireEncoder::writeKVList(const std::vector<KeyValue>& list) {
    writeU32(static_cast<uint32_t>(list.size()));
    for (const KeyValue& kv : list) {
        writeStr(kv.key);
        writeStr(kv.value);
    }
}

void WireEncoder::writeControlState(const ControlState& cs) {
    writeU8(static_cast<uint8_t>(cs.schema));
    switch (cs.schema) {
    case ControlStateSchema::None:
        break;
    case ControlStateSchema::Text:
        writeStr(cs.textValue);
        writeOptI32(cs.selectionStart);
        writeOptI32(cs.selectionEnd);
        break;
    case ControlStateSchema::Checked:
        writeBool(cs.checkedValue);
        break;
    case ControlStateSchema::Selection:
        writeStrList(cs.listValues);
        break;
    case ControlStateSchema::Numeric:
        writeF64(cs.numericValue);
        writeOptF64(cs.numericMin);
        writeOptF64(cs.numericMax);
        writeOptF64(cs.numericStep);
        break;
    case ControlStateSchema::Date:
    case ControlStateSchema::Color:
        writeStr(cs.textValue);
        break;
    case ControlStateSchema::MultiDate:
        writeStrList(cs.listValues);
        break;
    }
}

bool WireEncoder::writeSubtreeNodeChecked(const SubtreeNode& root) {
    if (root.hasDuplicateOrInvalidIds()) {
        return false;
    }
    writeSubtreeNode(root);
    return true;
}

void WireEncoder::writeSubtreeNode(const SubtreeNode& root) {
    std::vector<const SubtreeNode*> stack;
    stack.push_back(&root);

    while (!stack.empty()) {
        const SubtreeNode* node = stack.back();
        stack.pop_back();

        writeU64(node->id);
        writeU8(static_cast<uint8_t>(node->kind));
        writeStr(node->tagName);
        writeStr(node->textValue);
        writeKVList(node->attributes);
        writeControlState(node->controlState);
        writeU32(node->interactionStates);
        writeOptStrList(node->resolvedStyleStatements);
        writeU32(static_cast<uint32_t>(node->children.size()));

        for (size_t i = node->children.size(); i > 0; --i) {
            stack.push_back(&node->children[i - 1]);
        }
    }
}

void WireEncoder::writeRenderOp(const RenderOp& op) {
    writeU8(static_cast<uint8_t>(op.tag));
    switch (op.tag) {
    case RenderOp::Tag::ResetDocument:
        writeSubtreeNode(op.subtree);
        break;
    case RenderOp::Tag::InsertSubtree:
        writeU64(op.parentId);
        writeOptU64(op.optionalNodeId);
        writeSubtreeNode(op.subtree);
        break;
    case RenderOp::Tag::RemoveNode:
        writeU64(op.nodeId);
        break;
    case RenderOp::Tag::SetAttribute:
        writeU64(op.nodeId);
        writeStr(op.name);
        writeStr(op.value);
        break;
    case RenderOp::Tag::RemoveAttribute:
        writeU64(op.nodeId);
        writeStr(op.name);
        break;
    case RenderOp::Tag::SetText:
        writeU64(op.nodeId);
        writeStr(op.value);
        break;
    case RenderOp::Tag::SetControlState:
        writeU64(op.nodeId);
        writeControlState(op.controlState);
        break;
    case RenderOp::Tag::SetFocus:
        writeOptU64(op.optionalNodeId);
        break;
    case RenderOp::Tag::SetInteractionStates:
        writeU64(op.nodeId);
        writeU32(op.interactionStates);
        break;
    case RenderOp::Tag::ScrollTo:
        writeU64(op.nodeId);
        writeF64(op.scrollX);
        writeF64(op.scrollY);
        writeBool(op.animated);
        break;
    case RenderOp::Tag::ScrollIntoView:
        writeU64(op.nodeId);
        writeU8(static_cast<uint8_t>(op.scrollAnchor));
        writeBool(op.animated);
        break;
    case RenderOp::Tag::SetResolvedStyles:
        writeU64(op.nodeId);
        writeOptStrList(op.styleStatements);
        break;
    case RenderOp::Tag::SetInternedStyles:
        writeU64(op.nodeId);
        writeU32(static_cast<uint32_t>(op.styleIndices.size()));
        for (uint32_t idx : op.styleIndices) {
            writeU32(idx);
        }
        break;
    }
}

void WireEncoder::writeRenderOpsList(const std::vector<RenderOp>& ops) {
    writeU32(static_cast<uint32_t>(ops.size()));
    for (const RenderOp& op : ops) {
        writeRenderOp(op);
    }
}

void WireEncoder::writeRenderCommit(const RenderCommit& commit) {
    writeU32(kWireMagic);
    writeU64(commit.tabId);
    writeU64(commit.sequence);
    writeU64(commit.timestampNs);
    writeStrList(commit.styleTable);
    writeRenderOpsList(commit.ops);
}

void WireEncoder::writeNavigationEvent(const NavigationEvent& ev) {
    writeU64(ev.tabId);
    writeU8(static_cast<uint8_t>(ev.kind));
    writeStr(ev.url);
    writeOptStr(ev.title);
    writeI32(ev.entryIndex);
    writeStr(ev.entryKey);
    writeU8(static_cast<uint8_t>(ev.presentationHint));
}

void WireEncoder::writeNavigationFailure(const NavigationFailure& fail) {
    writeU64(fail.tabId);
    writeStr(fail.url);
    writeStr(fail.message);
    writeOptI32(fail.statusCode);
    writeBool(fail.isOffline);
}

void WireEncoder::writeConnectionState(const ConnectionState& state) {
    writeU8(static_cast<uint8_t>(state.kind));
    if (state.kind == ConnectionStateKind::Disconnected) {
        writeOptStr(state.reason);
    } else if (state.kind == ConnectionStateKind::Error) {
        writeNavigationFailure(state.failure);
    }
}

void WireEncoder::writeDialogRequest(const DialogRequest& req) {
    writeU64(req.id);
    writeU64(req.tabId);
    writeU8(static_cast<uint8_t>(req.kind));
    writeStr(req.message);
    writeStr(req.defaultText);
}

void WireEncoder::writeDialogResponse(const DialogResponse& resp) {
    writeBool(resp.accepted);
    writeOptStr(resp.text);
}

void WireEncoder::writeFontFacePayload(const FontFacePayload& ff) {
    writeStr(ff.family);
    writeOptStr(ff.sourceUrl);
    writeU16(ff.weight);
    writeU8(static_cast<uint8_t>(ff.style));
    writeU8(static_cast<uint8_t>(ff.display));
    writeOptStr(ff.data);
    writeOptStr(ff.fileExtension);
}

void WireEncoder::writeInputEvent(const InputEvent& ev) {
    writeU8(static_cast<uint8_t>(ev.tag));
    switch (ev.tag) {
    case InputEvent::Tag::Activate:
        writeU64(ev.nodeId);
        break;
    case InputEvent::Tag::EditControl:
        writeU64(ev.nodeId);
        writeControlState(ev.controlState);
        break;
    case InputEvent::Tag::Key:
        writeOptU64(ev.optionalNodeId);
        writeStr(ev.key);
        writeStr(ev.code);
        writeBool(ev.flag);
        writeU32(ev.modifiers);
        break;
    case InputEvent::Tag::Ime:
        writeU64(ev.nodeId);
        writeU8(static_cast<uint8_t>(ev.imePhase));
        writeStr(ev.name);
        break;
    case InputEvent::Tag::Focus:
        writeOptU64(ev.optionalNodeId);
        break;
    case InputEvent::Tag::Hover:
        writeU64(ev.nodeId);
        writeBool(ev.flag);
        break;
    case InputEvent::Tag::CustomEvent:
        writeU64(ev.nodeId);
        writeStr(ev.name);
        writeOptStr(ev.detailJson);
        break;
    case InputEvent::Tag::AttributeMutation:
        writeU64(ev.nodeId);
        writeStr(ev.name);
        writeOptStr(ev.value);
        writeStr(ev.eventName);
        writeOptStr(ev.detailJson);
        break;
    }
}

void WireEncoder::writeClientProfile(const ClientProfile& prof) {
    writeStr(prof.dialect);
    writeStr(prof.mediaType);
    writeKVList(prof.params);
}

void WireEncoder::writeDialectCapabilities(const DialectCapabilities& caps) {
    writeStr(caps.dialect);
    writeStrList(caps.supportedElements);
    writeStrList(caps.supportedModifiers);
    writeBool(caps.hasSignatureProbe);
}

void WireEncoder::writeCssEnv(const CssEnv& env) {
    writeF64(env.safeAreaTop);
    writeF64(env.safeAreaBottom);
    writeF64(env.safeAreaLeading);
    writeF64(env.safeAreaTrailing);
    writeF64(env.keyboardInsetBottom);
    writeF64(env.preferredTextScale);
}

void WireEncoder::writeUserPreferences(const UserPreferences& prefs) {
    writeU8(static_cast<uint8_t>(prefs.colorScheme));
    writeBool(prefs.reducedMotion);
    writeBool(prefs.highContrast);
}

void WireEncoder::writeReachabilityState(const ReachabilityState& state) {
    writeBool(state.isConnected);
    writeBool(state.isExpensive);
    writeBool(state.isConstrained);
    writeStr(state.interfaceKind);
}

void WireEncoder::writeElementDefinitionSpec(const ElementDefinitionSpec& spec) {
    writeStr(spec.tagName);
    writeStrList(spec.observedAttributes);
    writeBool(spec.formAssociated);
    writeU8(static_cast<uint8_t>(spec.controlStateSchema));
    writeStr(spec.defaultAriaRole);
    writeStrList(spec.templateSlots);
    writeBool(spec.contextSpecificModifiers);
    writeStrList(spec.jsProperties);
    writeStrList(spec.jsMethods);
    writeStrList(spec.dispatchedEvents);
}

void WireEncoder::writeDialectManifest(const DialectManifest& manifest) {
    writeU32(kWireMagic);
    writeStr(manifest.dialect);
    writeStr(manifest.contentType);
    writeStr(manifest.vssMediaType);
    writeU32(static_cast<uint32_t>(manifest.elements.size()));
    for (const ElementDefinitionSpec& elem : manifest.elements) {
        writeElementDefinitionSpec(elem);
    }
    writeStrList(manifest.modifiers);
    writeStrList(manifest.nativeFunctions);
    writeStrList(manifest.capabilityIds);
}

void WireEncoder::writeDevToolsOptions(const DevToolsOptions& opts) {
    writeBool(opts.enabled);
    writeStr(opts.host);
    writeU16(opts.port);
    writeBool(opts.enableMcp);
    writeU16(opts.mcpPort);
}

void WireEncoder::writeDevToolsInfo(const DevToolsInfo& info) {
    writeBool(info.active);
    writeStr(info.inspectorUrl);
    writeStr(info.frontendUrl);
    writeStr(info.mcpUrl);
    writeU16(info.port);
}

void WireEncoder::writeVssResolveRequest(const VssResolveRequest& req) {
    writeU32(kWireMagic);
    writeSubtreeNode(req.root);

    writeU32(static_cast<uint32_t>(req.stylesheets.size()));
    for (const VssStylesheetSource& s : req.stylesheets) {
        writeStr(s.url);
        writeOptStr(s.contentType);
        writeStr(s.body);
    }

    writeU32(static_cast<uint32_t>(req.registry.size()));
    for (const auto& [key, sheet] : req.registry) {
        writeStr(key);
        writeStr(sheet.url);
        writeOptStr(sheet.contentType);
        writeStr(sheet.body);
    }

    writeU32(static_cast<uint32_t>(req.inlineBlocks.size()));
    for (const InlineStyleBlock& blk : req.inlineBlocks) {
        writeOptStr(blk.mediaType);
        writeStr(blk.body);
    }

    writeF64(req.viewportWidth);
    writeF64(req.viewportHeight);
    writeF64(req.scaleFactor);
    writeU8(static_cast<uint8_t>(req.colorScheme));
    writeBool(req.reducedMotion);
    writeBool(req.highContrast);
    if (req.profile.has_value()) {
        writeU8(1u);
        writeClientProfile(*req.profile);
    } else {
        writeU8(0u);
    }
    writeDialectCapabilities(req.capabilities);
}

// ============================================================================
// WireDecoder
// ============================================================================

bool WireDecoder::readU8(uint8_t& out) {
    if (m_pos >= m_len || m_ptr == nullptr) {
        return false;
    }
    out = m_ptr[m_pos++];
    return true;
}

bool WireDecoder::readBool(bool& out) {
    uint8_t v = 0;
    if (!readU8(v)) {
        return false;
    }
    out = (v != 0);
    return true;
}

bool WireDecoder::readU16(uint16_t& out) {
    if (m_pos + 2 > m_len || m_ptr == nullptr) {
        return false;
    }
    out = static_cast<uint16_t>(static_cast<uint16_t>(m_ptr[m_pos])
        | (static_cast<uint16_t>(m_ptr[m_pos + 1]) << 8u));
    m_pos += 2;
    return true;
}

bool WireDecoder::readU32(uint32_t& out) {
    if (m_pos + 4 > m_len || m_ptr == nullptr) {
        return false;
    }
    out = static_cast<uint32_t>(m_ptr[m_pos])
        | (static_cast<uint32_t>(m_ptr[m_pos + 1]) << 8u)
        | (static_cast<uint32_t>(m_ptr[m_pos + 2]) << 16u)
        | (static_cast<uint32_t>(m_ptr[m_pos + 3]) << 24u);
    m_pos += 4;
    return true;
}

bool WireDecoder::readI32(int32_t& out) {
    uint32_t raw = 0;
    if (!readU32(raw)) {
        return false;
    }
    out = static_cast<int32_t>(raw);
    return true;
}

bool WireDecoder::readU64(uint64_t& out) {
    if (m_pos + 8 > m_len || m_ptr == nullptr) {
        return false;
    }
    uint64_t v = 0;
    for (unsigned i = 0; i < 8u; ++i) {
        v |= static_cast<uint64_t>(m_ptr[m_pos + i]) << (i * 8u);
    }
    m_pos += 8;
    out = v;
    return true;
}

bool WireDecoder::readI64(int64_t& out) {
    uint64_t raw = 0;
    if (!readU64(raw)) {
        return false;
    }
    out = static_cast<int64_t>(raw);
    return true;
}

bool WireDecoder::readF64(double& out) {
    uint64_t bits = 0;
    if (!readU64(bits)) {
        return false;
    }
    out = std::bit_cast<double>(bits);
    return true;
}

bool WireDecoder::readStr(std::string& out) {
    uint32_t len = 0;
    if (!readU32(len) || len > kMaxWireStringBytes || m_pos + len > m_len) {
        return false;
    }
    if (len == 0) {
        out.clear();
        return true;
    }
    if (m_ptr == nullptr) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(m_ptr + m_pos), len);
    m_pos += len;
    return true;
}

bool WireDecoder::readOptStr(std::optional<std::string>& out) {
    uint8_t present = 0;
    if (!readU8(present)) {
        return false;
    }
    if (present == 0) {
        out.reset();
        return true;
    }
    std::string val;
    if (!readStr(val)) {
        return false;
    }
    out = std::move(val);
    return true;
}

bool WireDecoder::readOptU64(std::optional<uint64_t>& out) {
    uint8_t present = 0;
    if (!readU8(present)) {
        return false;
    }
    if (present == 0) {
        out.reset();
        return true;
    }
    uint64_t val = 0;
    if (!readU64(val)) {
        return false;
    }
    out = val;
    return true;
}

bool WireDecoder::readOptI32(std::optional<int32_t>& out) {
    uint8_t present = 0;
    if (!readU8(present)) {
        return false;
    }
    if (present == 0) {
        out.reset();
        return true;
    }
    int32_t val = 0;
    if (!readI32(val)) {
        return false;
    }
    out = val;
    return true;
}

bool WireDecoder::readOptF64(std::optional<double>& out) {
    uint8_t present = 0;
    if (!readU8(present)) {
        return false;
    }
    if (present == 0) {
        out.reset();
        return true;
    }
    double val = 0.0;
    if (!readF64(val)) {
        return false;
    }
    out = val;
    return true;
}

bool WireDecoder::readStrList(std::vector<std::string>& out) {
    uint32_t count = 0;
    if (!readU32(count) || count > kMaxWireListItems) {
        return false;
    }
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        std::string s;
        if (!readStr(s)) {
            return false;
        }
        out.push_back(std::move(s));
    }
    return true;
}

bool WireDecoder::readOptStrList(std::optional<std::vector<std::string>>& out) {
    uint8_t present = 0;
    if (!readU8(present)) {
        return false;
    }
    if (present == 0) {
        out.reset();
        return true;
    }
    std::vector<std::string> list;
    if (!readStrList(list)) {
        return false;
    }
    out = std::move(list);
    return true;
}

bool WireDecoder::readKVList(std::vector<KeyValue>& out) {
    uint32_t count = 0;
    if (!readU32(count) || count > kMaxWireListItems) {
        return false;
    }
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        KeyValue kv;
        if (!readStr(kv.key) || !readStr(kv.value)) {
            return false;
        }
        out.push_back(std::move(kv));
    }
    return true;
}

bool WireDecoder::readControlState(ControlState& out) {
    out = {};
    uint8_t tag = 0;
    if (!readU8(tag) || tag > 7u) {
        return false;
    }
    out.schema = static_cast<ControlStateSchema>(tag);
    switch (out.schema) {
    case ControlStateSchema::None:
        return true;
    case ControlStateSchema::Text:
        return readStr(out.textValue)
            && readOptI32(out.selectionStart)
            && readOptI32(out.selectionEnd);
    case ControlStateSchema::Checked:
        return readBool(out.checkedValue);
    case ControlStateSchema::Selection:
        return readStrList(out.listValues);
    case ControlStateSchema::Numeric:
        return readF64(out.numericValue)
            && readOptF64(out.numericMin)
            && readOptF64(out.numericMax)
            && readOptF64(out.numericStep);
    case ControlStateSchema::Date:
    case ControlStateSchema::Color:
        return readStr(out.textValue);
    case ControlStateSchema::MultiDate:
        return readStrList(out.listValues);
    }
    return false;
}

bool WireDecoder::readSubtreeNode(SubtreeNode& out, bool validateUniqueIds) {
    struct Frame {
        SubtreeNode node;
        uint32_t expectedChildren = 0;
    };

    std::vector<Frame> stack;
    std::unordered_set<NodeId> seenIds;
    uint32_t nodesRead = 0;

    while (true) {
        if (++nodesRead > kMaxWireTreeNodes) {
            return false;
        }

        SubtreeNode node;
        uint8_t kindRaw = 0;
        uint32_t childCount = 0;

        if (!readU64(node.id)
            || !readU8(kindRaw)
            || kindRaw > 6u
            || !readStr(node.tagName)
            || !readStr(node.textValue)
            || !readKVList(node.attributes)
            || !readControlState(node.controlState)
            || !readU32(node.interactionStates)
            || !readOptStrList(node.resolvedStyleStatements)
            || !readU32(childCount)
            || childCount > kMaxWireListItems) {
            return false;
        }
        if (validateUniqueIds) {
            if (node.id == kInvalidNodeId || !seenIds.insert(node.id).second) {
                return false;
            }
        }
        node.kind = static_cast<NodeKind>(kindRaw);

        if (childCount > 0) {
            node.children.reserve(childCount);
            stack.push_back(Frame{std::move(node), childCount});
            continue;
        }

        SubtreeNode completed = std::move(node);
        while (!stack.empty()) {
            Frame& top = stack.back();
            top.node.children.push_back(std::move(completed));
            if (static_cast<uint32_t>(top.node.children.size()) < top.expectedChildren) {
                break;
            }
            completed = std::move(top.node);
            stack.pop_back();
        }
        if (stack.empty()) {
            out = std::move(completed);
            return true;
        }
    }
}

bool WireDecoder::readRenderOp(RenderOp& out) {
    out = {};
    uint8_t tag = 0;
    if (!readU8(tag) || tag > 12u) {
        return false;
    }
    out.tag = static_cast<RenderOp::Tag>(tag);
    switch (out.tag) {
    case RenderOp::Tag::ResetDocument:
        return readSubtreeNode(out.subtree, false);
    case RenderOp::Tag::InsertSubtree:
        return readU64(out.parentId)
            && readOptU64(out.optionalNodeId)
            && readSubtreeNode(out.subtree, false);
    case RenderOp::Tag::RemoveNode:
        return readU64(out.nodeId);
    case RenderOp::Tag::SetAttribute:
        return readU64(out.nodeId) && readStr(out.name) && readStr(out.value);
    case RenderOp::Tag::RemoveAttribute:
        return readU64(out.nodeId) && readStr(out.name);
    case RenderOp::Tag::SetText:
        return readU64(out.nodeId) && readStr(out.value);
    case RenderOp::Tag::SetControlState:
        return readU64(out.nodeId) && readControlState(out.controlState);
    case RenderOp::Tag::SetFocus:
        return readOptU64(out.optionalNodeId);
    case RenderOp::Tag::SetInteractionStates:
        return readU64(out.nodeId) && readU32(out.interactionStates);
    case RenderOp::Tag::ScrollTo:
        return readU64(out.nodeId)
            && readF64(out.scrollX)
            && readF64(out.scrollY)
            && readBool(out.animated);
    case RenderOp::Tag::ScrollIntoView: {
        uint8_t anchor = 0;
        if (!readU64(out.nodeId) || !readU8(anchor) || anchor > 5u || !readBool(out.animated)) {
            return false;
        }
        out.scrollAnchor = static_cast<ScrollAnchor>(anchor);
        return true;
    }
    case RenderOp::Tag::SetResolvedStyles:
        return readU64(out.nodeId) && readOptStrList(out.styleStatements);
    case RenderOp::Tag::SetInternedStyles: {
        uint32_t count = 0;
        if (!readU64(out.nodeId) || !readU32(count) || count > kMaxWireListItems) {
            return false;
        }
        out.styleIndices.resize(count);
        for (uint32_t i = 0; i < count; ++i) {
            if (!readU32(out.styleIndices[i])) {
                return false;
            }
        }
        return true;
    }
    }
    return false;
}

bool WireDecoder::readRenderCommit(RenderCommit& out) {
    out = {};
    uint32_t magic = 0;
    uint32_t opCount = 0;
    if (!readU32(magic) || magic != kWireMagic
        || !readU64(out.tabId)
        || !readU64(out.sequence)
        || !readU64(out.timestampNs)
        || !readStrList(out.styleTable)
        || !readU32(opCount)
        || opCount > kMaxWireListItems) {
        return false;
    }
    out.ops.reserve(opCount);
    for (uint32_t i = 0; i < opCount; ++i) {
        RenderOp op;
        if (!readRenderOp(op)) {
            return false;
        }
        out.ops.push_back(std::move(op));
    }
    return true;
}

bool WireDecoder::readNavigationEvent(NavigationEvent& out) {
    out = {};
    uint8_t kindRaw = 0;
    uint8_t hintRaw = 0;
    if (!readU64(out.tabId)
        || !readU8(kindRaw) || kindRaw > 3u
        || !readStr(out.url)
        || !readOptStr(out.title)
        || !readI32(out.entryIndex)
        || !readStr(out.entryKey)
        || !readU8(hintRaw) || hintRaw > 5u) {
        return false;
    }
    out.kind = static_cast<NavigationKind>(kindRaw);
    out.presentationHint = static_cast<PresentationHint>(hintRaw);
    return true;
}

bool WireDecoder::readNavigationFailure(NavigationFailure& out) {
    out = {};
    return readU64(out.tabId)
        && readStr(out.url)
        && readStr(out.message)
        && readOptI32(out.statusCode)
        && readBool(out.isOffline);
}

bool WireDecoder::readConnectionState(ConnectionState& out) {
    out = {};
    uint8_t tag = 0;
    if (!readU8(tag) || tag > 4u) {
        return false;
    }
    out.kind = static_cast<ConnectionStateKind>(tag);
    if (out.kind == ConnectionStateKind::Disconnected) {
        return readOptStr(out.reason);
    }
    if (out.kind == ConnectionStateKind::Error) {
        return readNavigationFailure(out.failure);
    }
    return true;
}

bool WireDecoder::readDialogRequest(DialogRequest& out) {
    out = {};
    uint8_t kindRaw = 0;
    if (!readU64(out.id)
        || !readU64(out.tabId)
        || !readU8(kindRaw) || kindRaw > 2u
        || !readStr(out.message)
        || !readStr(out.defaultText)) {
        return false;
    }
    out.kind = static_cast<DialogKind>(kindRaw);
    return true;
}

bool WireDecoder::readDialogResponse(DialogResponse& out) {
    out = {};
    return readBool(out.accepted) && readOptStr(out.text);
}

bool WireDecoder::readConsoleMessage(ConsoleMessage& out) {
    out = {};
    uint8_t levelRaw = 0;
    if (!readU8(levelRaw) || levelRaw > 4u || !readStr(out.message)) {
        return false;
    }
    out.level = static_cast<ConsoleLevel>(levelRaw);
    return true;
}

bool WireDecoder::readFontFacePayload(FontFacePayload& out) {
    out = {};
    uint8_t styleRaw = 0;
    uint8_t displayRaw = 0;
    if (!readStr(out.family)
        || !readOptStr(out.sourceUrl)
        || !readU16(out.weight)
        || !readU8(styleRaw) || styleRaw > 2u
        || !readU8(displayRaw) || displayRaw > 4u
        || !readOptStr(out.data)
        || !readOptStr(out.fileExtension)) {
        return false;
    }
    out.style = static_cast<FontStyle>(styleRaw);
    out.display = static_cast<FontDisplay>(displayRaw);
    return true;
}

bool WireDecoder::readInputEvent(InputEvent& out) {
    out = {};
    uint8_t tag = 0;
    if (!readU8(tag) || tag > 7u) {
        return false;
    }
    out.tag = static_cast<InputEvent::Tag>(tag);
    switch (out.tag) {
    case InputEvent::Tag::Activate:
        return readU64(out.nodeId);
    case InputEvent::Tag::EditControl:
        return readU64(out.nodeId) && readControlState(out.controlState);
    case InputEvent::Tag::Key:
        return readOptU64(out.optionalNodeId)
            && readStr(out.key)
            && readStr(out.code)
            && readBool(out.flag)
            && readU32(out.modifiers);
    case InputEvent::Tag::Ime: {
        uint8_t phaseRaw = 0;
        if (!readU64(out.nodeId) || !readU8(phaseRaw) || phaseRaw > 2u || !readStr(out.name)) {
            return false;
        }
        out.imePhase = static_cast<ImePhase>(phaseRaw);
        return true;
    }
    case InputEvent::Tag::Focus:
        return readOptU64(out.optionalNodeId);
    case InputEvent::Tag::Hover:
        return readU64(out.nodeId) && readBool(out.flag);
    case InputEvent::Tag::CustomEvent:
        return readU64(out.nodeId) && readStr(out.name) && readOptStr(out.detailJson);
    case InputEvent::Tag::AttributeMutation:
        return readU64(out.nodeId)
            && readStr(out.name)
            && readOptStr(out.value)
            && readStr(out.eventName)
            && readOptStr(out.detailJson);
    }
    return false;
}

bool WireDecoder::readClientProfile(ClientProfile& out) {
    out = {};
    return readStr(out.dialect) && readStr(out.mediaType) && readKVList(out.params);
}

bool WireDecoder::readElementDefinitionSpec(ElementDefinitionSpec& out) {
    out = {};
    uint8_t schemaRaw = 0;
    if (!readStr(out.tagName)
        || !readStrList(out.observedAttributes)
        || !readBool(out.formAssociated)
        || !readU8(schemaRaw) || schemaRaw > 7u
        || !readStr(out.defaultAriaRole)
        || !readStrList(out.templateSlots)
        || !readBool(out.contextSpecificModifiers)
        || !readStrList(out.jsProperties)
        || !readStrList(out.jsMethods)
        || !readStrList(out.dispatchedEvents)) {
        return false;
    }
    out.controlStateSchema = static_cast<ControlStateSchema>(schemaRaw);
    return true;
}

bool WireDecoder::readDialectManifest(DialectManifest& out) {
    out = {};
    uint32_t magic = 0;
    uint32_t elemCount = 0;
    if (!readU32(magic) || magic != kWireMagic
        || !readStr(out.dialect)
        || !readStr(out.contentType)
        || !readStr(out.vssMediaType)
        || !readU32(elemCount)
        || elemCount > kMaxWireListItems) {
        return false;
    }
    out.elements.reserve(elemCount);
    for (uint32_t i = 0; i < elemCount; ++i) {
        ElementDefinitionSpec spec;
        if (!readElementDefinitionSpec(spec)) {
            return false;
        }
        out.elements.push_back(std::move(spec));
    }
    return readStrList(out.modifiers)
        && readStrList(out.nativeFunctions)
        && readStrList(out.capabilityIds);
}

bool WireDecoder::readDevToolsOptions(DevToolsOptions& out) {
    out = {};
    return readBool(out.enabled)
        && readStr(out.host)
        && readU16(out.port)
        && readBool(out.enableMcp)
        && readU16(out.mcpPort);
}

bool WireDecoder::readDevToolsInfo(DevToolsInfo& out) {
    out = {};
    return readBool(out.active)
        && readStr(out.inspectorUrl)
        && readStr(out.frontendUrl)
        && readStr(out.mcpUrl)
        && readU16(out.port);
}

bool WireDecoder::readEnvelopeResult(VmlEnvelopeResult& out) {
    out = {};
    if (!readSubtreeNode(out.root, false) || !readOptStr(out.title)) {
        return false;
    }
    uint32_t linkCount = 0;
    if (!readU32(linkCount) || linkCount > kMaxWireListItems) {
        return false;
    }
    out.stylesheetLinks.reserve(linkCount);
    for (uint32_t i = 0; i < linkCount; ++i) {
        StylesheetLink link;
        if (!readStr(link.href) || !readOptStr(link.mediaType) || !readOptStr(link.mediaQuery)) {
            return false;
        }
        out.stylesheetLinks.push_back(std::move(link));
    }

    uint32_t styleCount = 0;
    if (!readU32(styleCount) || styleCount > kMaxWireListItems) {
        return false;
    }
    out.inlineStyles.reserve(styleCount);
    for (uint32_t i = 0; i < styleCount; ++i) {
        InlineStyleBlock blk;
        if (!readOptStr(blk.mediaType) || !readStr(blk.body)) {
            return false;
        }
        out.inlineStyles.push_back(std::move(blk));
    }

    uint32_t ffCount = 0;
    if (!readU32(ffCount) || ffCount > kMaxWireListItems) {
        return false;
    }
    out.fontFaces.reserve(ffCount);
    for (uint32_t i = 0; i < ffCount; ++i) {
        FontFacePayload ff;
        if (!readFontFacePayload(ff)) {
            return false;
        }
        out.fontFaces.push_back(std::move(ff));
    }

    uint32_t tmplCount = 0;
    if (!readU32(tmplCount) || tmplCount > kMaxWireListItems) {
        return false;
    }
    out.lifecycleTemplates.reserve(tmplCount);
    for (uint32_t i = 0; i < tmplCount; ++i) {
        LifecycleTemplate tmpl;
        uint8_t kindRaw = 0;
        uint8_t presRaw = 0;
        if (!readU8(kindRaw) || kindRaw > 3u
            || !readU8(presRaw) || presRaw > 2u
            || !readSubtreeNode(tmpl.root, false)) {
            return false;
        }
        tmpl.kind = static_cast<LifecycleTemplateKind>(kindRaw);
        tmpl.presentation = static_cast<LifecyclePresentation>(presRaw);
        out.lifecycleTemplates.push_back(std::move(tmpl));
    }
    return true;
}

bool WireDecoder::readVssParsedStylesheet(VssParsedStylesheet& out) {
    out = {};
    uint32_t magic = 0;
    uint32_t ffCount = 0;
    uint32_t diagCount = 0;
    if (!readU32(magic) || magic != kWireMagic
        || !readU32(out.itemCount)
        || !readU32(out.totalRules)
        || !readU32(ffCount) || ffCount > kMaxWireListItems) {
        return false;
    }
    out.fontFaces.reserve(ffCount);
    for (uint32_t i = 0; i < ffCount; ++i) {
        FontFacePayload ff;
        if (!readFontFacePayload(ff)) {
            return false;
        }
        out.fontFaces.push_back(std::move(ff));
    }
    if (!readU32(diagCount) || diagCount > kMaxWireListItems) {
        return false;
    }
    out.diagnostics.reserve(diagCount);
    for (uint32_t i = 0; i < diagCount; ++i) {
        VssDiagnostic d;
        if (!readU8(d.severity) || !readStr(d.message)) {
            return false;
        }
        out.diagnostics.push_back(std::move(d));
    }
    return true;
}

bool WireDecoder::readVssInlineStyle(VssInlineStyle& out) {
    out = {};
    uint32_t magic = 0;
    uint32_t cpCount = 0;
    uint32_t stmtCount = 0;
    uint32_t diagCount = 0;
    if (!readU32(magic) || magic != kWireMagic
        || !readU32(cpCount) || cpCount > kMaxWireListItems) {
        return false;
    }
    out.customProperties.reserve(cpCount);
    for (uint32_t i = 0; i < cpCount; ++i) {
        KeyValue kv;
        if (!readStr(kv.key) || !readStr(kv.value)) {
            return false;
        }
        out.customProperties.push_back(std::move(kv));
    }
    if (!readU32(stmtCount) || stmtCount > kMaxWireListItems) {
        return false;
    }
    out.statements.reserve(stmtCount);
    for (uint32_t i = 0; i < stmtCount; ++i) {
        uint8_t tag = 0;
        if (!readU8(tag)) {
            return false;
        }
        if (tag == 0u) {
            out.statements.push_back(VssInlineStyleStatement{true, "reset"});
        } else if (tag == 1u) {
            std::string stmt;
            if (!readStr(stmt)) {
                return false;
            }
            out.statements.push_back(VssInlineStyleStatement{false, std::move(stmt)});
        } else {
            return false;
        }
    }
    if (!readU32(diagCount) || diagCount > kMaxWireListItems) {
        return false;
    }
    out.diagnostics.reserve(diagCount);
    for (uint32_t i = 0; i < diagCount; ++i) {
        VssDiagnostic d;
        if (!readU8(d.severity) || !readStr(d.message)) {
            return false;
        }
        out.diagnostics.push_back(std::move(d));
    }
    return true;
}

bool WireDecoder::readVssResolveResult(VssResolveResult& out) {
    out = {};
    uint32_t magic = 0;
    uint32_t mapCount = 0;
    uint32_t ffCount = 0;
    uint32_t diagCount = 0;
    if (!readU32(magic) || magic != kWireMagic
        || !readStrList(out.styleTable)
        || !readU32(mapCount) || mapCount > kMaxWireListItems) {
        return false;
    }
    out.nodeStyleIndices.reserve(mapCount);
    for (uint32_t i = 0; i < mapCount; ++i) {
        NodeId nid = 0;
        uint32_t idxCount = 0;
        if (!readU64(nid) || !readU32(idxCount) || idxCount > kMaxWireListItems) {
            return false;
        }
        std::vector<uint32_t> indices(idxCount);
        for (uint32_t j = 0; j < idxCount; ++j) {
            if (!readU32(indices[j])) {
                return false;
            }
        }
        out.nodeStyleIndices.emplace(nid, std::move(indices));
    }
    if (!readU32(ffCount) || ffCount > kMaxWireListItems) {
        return false;
    }
    out.fontFaces.reserve(ffCount);
    for (uint32_t i = 0; i < ffCount; ++i) {
        FontFacePayload ff;
        if (!readFontFacePayload(ff)) {
            return false;
        }
        out.fontFaces.push_back(std::move(ff));
    }
    if (!readU32(diagCount) || diagCount > kMaxWireListItems) {
        return false;
    }
    out.diagnostics.reserve(diagCount);
    for (uint32_t i = 0; i < diagCount; ++i) {
        VssDiagnostic d;
        if (!readU8(d.severity) || !readStr(d.message)) {
            return false;
        }
        out.diagnostics.push_back(std::move(d));
    }
    return true;
}

bool WireDecoder::readHostSummary(HostSummary& out) {
    out = {};
    uint32_t magic = 0;
    return readU32(magic) && magic == kWireMagic
        && readBool(out.isStarted)
        && readBool(out.isShutdown)
        && readBool(out.isOffline)
        && readU32(out.openTabCount)
        && readU32(out.recordedInputs)
        && readU32(out.recordedNavs)
        && readU32(out.recordedDialogs)
        && readU32(out.recordedProfiles)
        && readU32(out.recordedReachability)
        && readU32(out.recordedPrefs)
        && readU32(out.recordedMemory)
        && readU32(out.capabilityCount)
        && readU64(out.layoutUpdateCount)
        && readU64(out.flushStorageCount)
        && readU64(out.resyncRequestCount);
}

bool WireDecoder::readTabHistory(TabHistory& out) {
    out = {};
    return readI32(out.currentIndex) && readI32(out.baseIndex) && readStrList(out.urls);
}

bool WireDecoder::readRecordedInputs(std::vector<RecordedInput>& out) {
    uint32_t count = 0;
    if (!readU32(count) || count > kMaxWireListItems) {
        return false;
    }
    out.clear();
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        RecordedInput item;
        if (!readU64(item.tabId) || !readInputEvent(item.event)) {
            return false;
        }
        out.push_back(std::move(item));
    }
    return true;
}

std::optional<std::string> wireToJson(WireKind kind, std::span<const uint8_t> wire) {
    crane_bytes_t input{wire.data(), wire.size()};
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_wire_to_json(static_cast<uint32_t>(kind), input, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    std::string json;
    if (out.ptr != nullptr && out.len > 0) {
        json.assign(reinterpret_cast<const char*>(out.ptr), out.len);
    }
    crane_bytes_free(out);
    return json;
}

} // namespace fyre::bridge
