#pragma once

// Debug-only DevTools, MCP bridge & inspection overlays (`SPEC.md` §11.3–§11.4).
// STRICTLY COMPILED OUT in Release builds (`#ifndef NDEBUG`) so Release binaries contain
// ZERO DevTools/overlay symbols!

#ifndef NDEBUG

#include "fyre/bridge/types.hpp"
#include "fyre/lvgl/engine.h"

#include <optional>
#include <string>
#include <string_view>

struct _lv_obj_t;
typedef struct _lv_obj_t lv_obj_t;

namespace fyre::lvgl {

class FyreDiagnosticsOverlay {
public:
    FyreDiagnosticsOverlay(FyreDiagnostics& diagnostics, lv_obj_t* parentLayer);
    ~FyreDiagnosticsOverlay();

    void setVisible(bool visible);
    [[nodiscard]] bool isVisible() const noexcept { return m_visible; }
    void refresh();
    [[nodiscard]] std::string snapshotText() const;

private:
    FyreDiagnostics& m_diagnostics;
    lv_obj_t* m_panel = nullptr;
    lv_obj_t* m_label = nullptr;
    bool m_visible = false;
};

class FyreNodeHighlightOverlay {
public:
    explicit FyreNodeHighlightOverlay(lv_obj_t* parentLayer);
    ~FyreNodeHighlightOverlay();

    void highlightNode(bridge::NodeId nodeId, const bridge::Rect& box, std::string_view tagName);
    void clearHighlight();
    [[nodiscard]] std::optional<bridge::NodeId> highlightedNodeId() const noexcept { return m_highlightedNode; }

private:
    lv_obj_t* m_box = nullptr;
    lv_obj_t* m_badge = nullptr;
    std::optional<bridge::NodeId> m_highlightedNode;
};

class DevToolsServer {
public:
    explicit DevToolsServer(FyreEngine& engine);
    ~DevToolsServer();

    bool start(const bridge::DevToolsOptions& options = {});
    void stop();

    [[nodiscard]] bool isActive() const noexcept { return m_info.active; }
    [[nodiscard]] const bridge::DevToolsInfo& info() const noexcept { return m_info; }
    void setHighlightOverlay(FyreNodeHighlightOverlay* overlay) noexcept { m_highlightOverlay = overlay; }
    [[nodiscard]] std::optional<bridge::NodeId> highlightedNodeId() const noexcept { return m_highlightedNode; }

    // Handles MCP JSON-RPC tool invocations: fyre.getManifest, fyre.getTree, fyre.getGeometry,
    // fyre.getDiagnostics, fyre.highlightNode, fyre.invokeCapability, fyre.invokeFunction.
    [[nodiscard]] std::string handleMcpToolCall(
        std::string_view toolName,
        std::string_view argsJson,
        bridge::TabId activeTabId = 1);

private:
    FyreEngine& m_engine;
    bridge::DevToolsInfo m_info;
    FyreNodeHighlightOverlay* m_highlightOverlay = nullptr;
    std::optional<bridge::NodeId> m_highlightedNode;
};

} // namespace fyre::lvgl

#endif // !NDEBUG
