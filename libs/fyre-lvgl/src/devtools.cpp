#include "fyre/lvgl/devtools.h"

#ifndef NDEBUG

#include "fyre/bridge/wire.h"

#include <lvgl.h>

#include <cmath>
#include <sstream>

namespace fyre::lvgl {

// ============================================================================
// FyreDiagnosticsOverlay (DEBUG ONLY)
// ============================================================================

FyreDiagnosticsOverlay::FyreDiagnosticsOverlay(FyreDiagnostics& diagnostics, lv_obj_t* parentLayer)
    : m_diagnostics(diagnostics) {
    if (parentLayer != nullptr && lv_is_initialized()) {
        m_panel = lv_obj_create(parentLayer);
        lv_obj_set_size(m_panel, 360, 140);
        lv_obj_align(m_panel, LV_ALIGN_BOTTOM_RIGHT, -12, -12);
        lv_obj_set_style_bg_color(m_panel, lv_color_hex(0x0B1120), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(m_panel, LV_OPA_90, LV_PART_MAIN);
        lv_obj_set_style_border_width(m_panel, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(m_panel, lv_color_hex(0xF59E0B), LV_PART_MAIN);
        lv_obj_set_style_radius(m_panel, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_all(m_panel, 8, LV_PART_MAIN);
        lv_obj_set_hidden(m_panel, true);

        m_label = lv_label_create(m_panel);
        lv_obj_set_width(m_label, lv_pct(100));
        lv_label_set_long_mode(m_label, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(m_label, &lv_font_montserrat_10, LV_PART_MAIN);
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
    const size_t start = events.size() > 6 ? events.size() - 6 : 0;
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
        lv_obj_set_style_text_font(m_badge, &lv_font_montserrat_10, LV_PART_MAIN);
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
    if (toolName == "fyre.getManifest") {
        const auto manifest = m_engine.registry().buildDialectManifest();
        bridge::WireEncoder enc;
        enc.writeDialectManifest(manifest);
        return bridge::wireToJson(bridge::WireKind::DialectManifest, enc.bytes())
            .value_or(R"({"error":"manifest serialization failed"})");
    }
    if (toolName == "fyre.getTree") {
        if (FyreTabSession* sess = m_engine.tabSession(activeTabId)) {
            return std::string(R"({"tabId":)") + std::to_string(activeTabId)
                + ",\"nodeCount\":" + std::to_string(sess->nodeStore().nodeCount()) + "}";
        }
        return R"({"error":"no active tab"})";
    }
    if (toolName == "fyre.getGeometry") {
        auto& geom = m_engine.host().geometrySnapshot(activeTabId);
        const auto vp = geom.viewport();
        return std::string(R"({"tracked":)") + std::to_string(geom.trackedCount())
            + ",\"width\":" + std::to_string(vp.width)
            + ",\"height\":" + std::to_string(vp.height) + "}";
    }
    if (toolName == "fyre.getDiagnostics") {
        const auto evs = m_engine.diagnostics().recentEvents();
        return std::string(R"({"count":)") + std::to_string(evs.size()) + "}";
    }
    if (toolName == "fyre.highlightNode") {
        (void)argsJson;
        m_highlightedNode = 1;
        return R"({"ok":true})";
    }
    if (toolName == "fyre.invokeCapability") {
        std::string res;
        (void)m_engine.host().invokeCapability("fyre.clipboard", "read", argsJson, res);
        return res;
    }
    if (toolName == "fyre.invokeFunction") {
        std::string res;
        (void)m_engine.host().invokeNativeFunction(activeTabId, 1, "ping", argsJson, res);
        return res;
    }
    return R"({"error":"unknown MCP tool"})";
}

} // namespace fyre::lvgl

#endif // !NDEBUG
