#include "fyre/lvgl/devtools.h"

#ifndef NDEBUG

#include "fyre/bridge/bridge.hpp"
#include "fyre/bridge/wire_codec.hpp"

#include <lvgl.h>

#include <cctype>
#include <cmath>
#include <sstream>

namespace fyre::lvgl {

namespace {

std::string escapeJson(std::string_view s) {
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
            if (c >= 0x20u) out.push_back(static_cast<char>(c));
            break;
        }
    }
    return out;
}

std::optional<std::string> jsonGetString(std::string_view json, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string_view::npos) return std::nullopt;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string_view::npos) return std::nullopt;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (pos >= json.size() || json[pos] != '"') return std::nullopt;
    ++pos;
    std::string out;
    while (pos < json.size()) {
        const char ch = json[pos++];
        if (ch == '"') return out;
        if (ch == '\\' && pos < json.size()) {
            const char esc = json[pos++];
            switch (esc) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            default: out.push_back(esc); break;
            }
        } else {
            out.push_back(ch);
        }
    }
    return std::nullopt;
}

std::optional<uint64_t> jsonGetUint(std::string_view json, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string_view::npos) return std::nullopt;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string_view::npos) return std::nullopt;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (pos >= json.size() || !std::isdigit(static_cast<unsigned char>(json[pos]))) return std::nullopt;
    uint64_t val = 0;
    while (pos < json.size() && std::isdigit(static_cast<unsigned char>(json[pos]))) {
        val = val * 10u + static_cast<uint64_t>(json[pos++] - '0');
    }
    return val;
}

std::optional<std::string> jsonGetRawValue(std::string_view json, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string_view::npos) return std::nullopt;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string_view::npos) return std::nullopt;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (pos >= json.size()) return std::nullopt;
    const size_t start = pos;
    if (json[pos] == '{' || json[pos] == '[') {
        const char open = json[pos];
        const char close = (open == '{') ? '}' : ']';
        int depth = 0;
        bool inStr = false;
        bool esc = false;
        while (pos < json.size()) {
            const char c = json[pos++];
            if (inStr) {
                if (esc) esc = false;
                else if (c == '\\') esc = true;
                else if (c == '"') inStr = false;
            } else {
                if (c == '"') inStr = true;
                else if (c == open) ++depth;
                else if (c == close) {
                    --depth;
                    if (depth == 0) {
                        return std::string(json.substr(start, pos - start));
                    }
                }
            }
        }
        return std::nullopt;
    }
    if (json[pos] == '"') {
        ++pos;
        bool esc = false;
        while (pos < json.size()) {
            const char c = json[pos++];
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') return std::string(json.substr(start, pos - start));
        }
        return std::nullopt;
    }
    while (pos < json.size() && json[pos] != ',' && json[pos] != '}' && json[pos] != ']'
           && !std::isspace(static_cast<unsigned char>(json[pos]))) {
        ++pos;
    }
    return std::string(json.substr(start, pos - start));
}

} // namespace

// ============================================================================
// FyreDiagnosticsOverlay (DEBUG ONLY)
// ============================================================================

FyreDiagnosticsOverlay::FyreDiagnosticsOverlay(FyreDiagnostics& diagnostics, lv_obj_t* parentLayer)
    : m_diagnostics(diagnostics) {
    if (parentLayer != nullptr && lv_is_initialized()) {
        m_panel = lv_obj_create(parentLayer);
        lv_obj_set_size(m_panel, 400, 168);
        lv_obj_align(m_panel, LV_ALIGN_BOTTOM_RIGHT, -14, -14);
        lv_obj_set_style_bg_color(m_panel, lv_color_hex(0x0B1120), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(m_panel, LV_OPA_90, LV_PART_MAIN);
        lv_obj_set_style_border_width(m_panel, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(m_panel, lv_color_hex(0xF59E0B), LV_PART_MAIN);
        lv_obj_set_style_radius(m_panel, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_all(m_panel, 10, LV_PART_MAIN);
        lv_obj_set_scrollable(m_panel, true);
        lv_obj_set_hidden(m_panel, true);

        m_label = lv_label_create(m_panel);
        lv_obj_set_width(m_label, lv_pct(100));
        lv_label_set_long_mode(m_label, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(m_label, &lv_font_montserrat_12, LV_PART_MAIN);
        lv_obj_set_style_text_color(m_label, lv_color_hex(0xFDE68A), LV_PART_MAIN);
    }
}

FyreDiagnosticsOverlay::~FyreDiagnosticsOverlay() {
    if (m_panel != nullptr && lv_is_initialized()) {
        lv_obj_delete(m_panel);
    }
    m_panel = nullptr;
    m_label = nullptr;
}

void FyreDiagnosticsOverlay::setVisible(bool visible) {
    m_visible = visible;
    if (m_panel != nullptr && lv_is_initialized()) {
        if (visible) {
            lv_obj_set_hidden(m_panel, false);
            lv_obj_move_foreground(m_panel);
            refresh();
        } else {
            lv_obj_set_hidden(m_panel, true);
        }
    }
}

std::string FyreDiagnosticsOverlay::snapshotText() const {
    const auto events = m_diagnostics.recentEvents();
    std::ostringstream ss;
    ss << "Fyre Diagnostics (" << events.size() << ")\n";
    if (events.empty()) {
        ss << "No diagnostics emitted on this screen.";
        return ss.str();
    }
    const size_t start = events.size() > 8 ? events.size() - 8 : 0;
    for (size_t i = start; i < events.size(); ++i) {
        ss << "[" << events[i].code << "] " << events[i].message << "\n";
    }
    return ss.str();
}

void FyreDiagnosticsOverlay::refresh() {
    if (m_label != nullptr && lv_is_initialized()) {
        const std::string text = snapshotText();
        lv_label_set_text(m_label, text.c_str());
    }
}

// ============================================================================
// FyreNodeHighlightOverlay (DEBUG ONLY)
// ============================================================================

FyreNodeHighlightOverlay::FyreNodeHighlightOverlay(lv_obj_t* parentLayer) {
    if (parentLayer != nullptr && lv_is_initialized()) {
        m_box = lv_obj_create(parentLayer);
        lv_obj_set_style_bg_color(m_box, lv_color_hex(0x38BDF8), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(m_box, LV_OPA_20, LV_PART_MAIN);
        lv_obj_set_style_border_width(m_box, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(m_box, lv_color_hex(0x38BDF8), LV_PART_MAIN);
        lv_obj_set_style_radius(m_box, 4, LV_PART_MAIN);
        lv_obj_set_clickable(m_box, false);
        lv_obj_set_hidden(m_box, true);

        m_badge = lv_label_create(m_box);
        lv_obj_set_style_text_font(m_badge, &lv_font_montserrat_12, LV_PART_MAIN);
        lv_obj_set_style_text_color(m_badge, lv_color_hex(0x0F172A), LV_PART_MAIN);
        lv_obj_set_style_bg_color(m_badge, lv_color_hex(0x38BDF8), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(m_badge, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(m_badge, 4, LV_PART_MAIN);
    }
}

FyreNodeHighlightOverlay::~FyreNodeHighlightOverlay() {
    if (m_box != nullptr && lv_is_initialized()) {
        lv_obj_delete(m_box);
    }
    m_box = nullptr;
    m_badge = nullptr;
}

void FyreNodeHighlightOverlay::highlightNode(
    bridge::NodeId nodeId,
    const bridge::Rect& box,
    std::string_view tagName) {
    m_highlightedNode = nodeId;
    if (m_box != nullptr && lv_is_initialized()) {
        lv_obj_set_pos(m_box, static_cast<int32_t>(std::lround(box.x)), static_cast<int32_t>(std::lround(box.y)));
        lv_obj_set_size(
            m_box,
            static_cast<int32_t>(std::max<long>(1L, std::lround(box.width))),
            static_cast<int32_t>(std::max<long>(1L, std::lround(box.height))));
        lv_obj_set_hidden(m_box, false);
        lv_obj_move_foreground(m_box);
        if (m_badge != nullptr) {
            const std::string txt = "<" + std::string(tagName) + "#" + std::to_string(nodeId) + ">";
            lv_label_set_text(m_badge, txt.c_str());
        }
    }
}

void FyreNodeHighlightOverlay::clearHighlight() {
    m_highlightedNode.reset();
    if (m_box != nullptr && lv_is_initialized()) {
        lv_obj_set_hidden(m_box, true);
    }
}

// ============================================================================
// DevToolsServer (DEBUG ONLY)
// ============================================================================

DevToolsServer::DevToolsServer(FyreEngine& engine)
    : m_engine(engine) {}

DevToolsServer::~DevToolsServer() {
    stop();
}

bool DevToolsServer::start(const bridge::DevToolsOptions& options) {
    const bridge::Status st = m_engine.host().startDevTools(options, m_info);
    if (st != bridge::Status::Ok) {
        m_engine.diagnostics().emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::General,
            DiagCode::kDevToolsFailed,
            "Failed to start DevTools / MCP server",
            {},
            "Try ephemeral port=0");
        return false;
    }
    return m_info.active;
}

void DevToolsServer::stop() {
    if (m_info.active) {
        m_engine.host().stopDevTools();
        m_info = {};
    }
}

std::string DevToolsServer::handleMcpToolCall(
    std::string_view toolName,
    std::string_view argsJson,
    bridge::TabId activeTabId) {
    const bridge::TabId targetTab = jsonGetUint(argsJson, "tabId").value_or(activeTabId);

    if (toolName == "fyre.getManifest") {
        const auto manifest = m_engine.registry().buildDialectManifest();
        bridge::WireEncoder enc;
        enc.writeDialectManifest(manifest);
        return bridge::wireToJson(bridge::WireJsonKind::DialectManifest, enc.bytes())
            .value_or(R"({"error":"manifest serialization failed"})");
    }
    if (toolName == "fyre.getTree") {
        if (FyreTabSession* sess = m_engine.tabSession(targetTab)) {
            std::ostringstream ss;
            ss << "{\"tabId\":" << targetTab
               << ",\"nodeCount\":" << sess->nodeStore().nodeCount()
               << ",\"rootId\":" << sess->nodeStore().rootId().value_or(0)
               << ",\"mountedWidgets\":" << sess->reconciler().mountedWidgetCount() << "}";
            return ss.str();
        }
        return R"({"error":"no active tab"})";
    }
    if (toolName == "fyre.getGeometry") {
        auto geom = m_engine.host().geometrySnapshot(targetTab);
        if (!geom) {
            return R"({"error":"no geometry snapshot"})";
        }
        const auto vp = geom->viewport();
        std::ostringstream ss;
        ss << "{\"tabId\":" << targetTab
           << ",\"tracked\":" << geom->trackedCount()
           << ",\"width\":" << vp.width
           << ",\"height\":" << vp.height;
        if (const auto nid = jsonGetUint(argsJson, "nodeId"); nid.has_value()) {
            if (const auto box = geom->layoutBox(*nid); box.has_value()) {
                ss << ",\"nodeId\":" << *nid
                   << ",\"box\":{\"x\":" << box->x << ",\"y\":" << box->y
                   << ",\"width\":" << box->width << ",\"height\":" << box->height << "}";
            }
        }
        ss << "}";
        return ss.str();
    }
    if (toolName == "fyre.getDiagnostics") {
        const auto evs = m_engine.diagnostics().recentEvents();
        std::ostringstream ss;
        ss << "{\"count\":" << evs.size() << ",\"events\":[";
        for (size_t i = 0; i < evs.size(); ++i) {
            if (i > 0) ss << ',';
            ss << "{\"code\":\"" << escapeJson(evs[i].code)
               << "\",\"message\":\"" << escapeJson(evs[i].message) << "\"}";
        }
        ss << "]}";
        return ss.str();
    }
    if (toolName == "fyre.highlightNode") {
        const auto nid = jsonGetUint(argsJson, "nodeId");
        if (!nid.has_value() || *nid == 0) {
            m_highlightedNode.reset();
            if (m_highlightOverlay != nullptr) {
                m_highlightOverlay->clearHighlight();
            }
            return R"({"ok":true,"cleared":true})";
        }
        m_highlightedNode = *nid;
        bool found = false;
        if (FyreTabSession* sess = m_engine.tabSession(targetTab)) {
            auto geom = m_engine.host().geometrySnapshot(targetTab);
            const auto box = geom ? geom->layoutBox(*nid) : std::nullopt;
            const FyreNode* node = sess->nodeStore().findNode(*nid);
            if (box.has_value()) {
                found = true;
                if (m_highlightOverlay != nullptr) {
                    m_highlightOverlay->highlightNode(
                        *nid, *box, node != nullptr ? std::string_view(node->tagName) : std::string_view("Node"));
                }
            }
        }
        return std::string(R"({"ok":true,"nodeId":)") + std::to_string(*nid)
            + ",\"found\":" + (found ? "true" : "false") + "}";
    }
    if (toolName == "fyre.invokeCapability") {
        const auto capId = jsonGetString(argsJson, "capability")
            .value_or(jsonGetString(argsJson, "capabilityId").value_or(""));
        const auto method = jsonGetString(argsJson, "method").value_or("");
        if (capId.empty() || method.empty()) {
            return R"({"error":"missing capability or method argument"})";
        }
        const std::string payload = jsonGetRawValue(argsJson, "payload")
            .value_or(jsonGetRawValue(argsJson, "args").value_or("{}"));
        std::string res;
        const auto st = m_engine.host().invokeCapability(capId, method, payload, res);
        if (st != bridge::Status::Ok && res.empty()) {
            return R"({"error":"capability invocation failed"})";
        }
        return res;
    }
    if (toolName == "fyre.invokeFunction") {
        const auto fnName = jsonGetString(argsJson, "name")
            .value_or(jsonGetString(argsJson, "function").value_or(""));
        if (fnName.empty()) {
            return R"({"error":"missing function name argument"})";
        }
        const bridge::NodeId nodeId = jsonGetUint(argsJson, "nodeId").value_or(1);
        const std::string argJson = jsonGetRawValue(argsJson, "args")
            .value_or(jsonGetRawValue(argsJson, "argument").value_or("{}"));
        std::string res;
        const auto st = m_engine.host().invokeNativeFunction(targetTab, nodeId, fnName, argJson, res);
        if (st != bridge::Status::Ok && res.empty()) {
            return R"({"error":"native function invocation failed"})";
        }
        return res;
    }
    return R"({"error":"unknown MCP tool"})";
}

} // namespace fyre::lvgl

#endif // !NDEBUG
