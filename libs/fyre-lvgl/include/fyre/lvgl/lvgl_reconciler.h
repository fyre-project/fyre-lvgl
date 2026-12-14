#pragma once

#include "fyre/bridge/geometry.hpp"
#include "fyre/bridge/types.hpp"
#include "fyre/lvgl/aria_focus.h"
#include "fyre/lvgl/diagnostics.h"
#include "fyre/lvgl/element_registry.h"
#include "fyre/lvgl/font_registry.h"
#include "fyre/lvgl/image_loader.h"
#include "fyre/lvgl/lifecycle.h"
#include "fyre/lvgl/modifier_parser.h"
#include "fyre/lvgl/node_store.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

struct _lv_obj_t;
typedef struct _lv_obj_t lv_obj_t;
struct _lv_group_t;
typedef struct _lv_group_t lv_group_t;
struct _lv_display_t;
typedef struct _lv_display_t lv_display_t;

namespace fyre::lvgl {

struct ReconcilerCallbacks {
    std::function<void(const bridge::InputEvent&)> onInputEvent;
    std::function<void(std::string_view action)> onLifecycleAction; // "retry" | "reload" | "back"
    std::function<void(std::string_view href)> onNavigateLink;
};

// Imperative `NodeId -> lv_obj_t*` reconciler driving real LVGL 9 widget trees.
// Guarantees zero leaked lv_obj_t instances or dangling user_data pointers via LV_EVENT_DELETE hooks.
class LvglReconciler {
public:
    LvglReconciler(
        const FyreElementRegistry& registry,
        ModifierParser& modifierParser,
        FyreFontRegistry& fontRegistry,
        FyreImageLoader& imageLoader,
        FyreDiagnostics& diagnostics);

    ~LvglReconciler();

    LvglReconciler(const LvglReconciler&) = delete;
    LvglReconciler& operator=(const LvglReconciler&) = delete;

    void mount(lv_obj_t* container, lv_group_t* focusGroup = nullptr);
    void unmount();

    void setCallbacks(ReconcilerCallbacks callbacks);
    void setReducedMotion(bool reduced);
    [[nodiscard]] bool isReducedMotion() const noexcept { return m_reducedMotion; }
    void setDarkMode(bool darkMode);
    [[nodiscard]] bool isDarkMode() const noexcept { return m_darkMode; }
    void setFrozenSnapshotMode(bool frozen) noexcept { m_isFrozenSnapshot = frozen; }
    void setLifecycleContext(LifecycleContextValues ctx) { m_lifecycleCtx = std::move(ctx); }

    // Applies an atomic CommitApplyResult incrementally onto the mounted LVGL tree.
    void reconcile(const FyreNodeStore& store, const CommitApplyResult& diff);

    // Re-syncs styles & theme defaults across all currently mounted widgets (e.g. after theme/font update).
    void syncAllMountedWidgets(const FyreNodeStore& store, bool forceStyleResync = true);

    // Renders a full frozen FyreNodeSnapshot (with isFrozenSnapshot = true).
    void renderSnapshot(const FyreNodeSnapshot& snapshot);

    // Renders an auxiliary standalone VML SubtreeNode (e.g. lifecycle templates / modals) into
    // `targetParent` without touching `m_widgets` / `m_bindings` (safe against NodeId overlap).
    lv_obj_t* renderAuxiliarySubtree(const bridge::SubtreeNode& root, lv_obj_t* targetParent);

    // Publishes real measured `lv_obj_get_coords()` & scroll metrics in true LVGL paint order (O(N)).
    void syncGeometry(
        const FyreNodeStore& store,
        bridge::GeometrySnapshot& geometry,
        double scaleFactor = 1.0);

    // Drains completed background AsyncImage loads safely on the LVGL UI thread.
    size_t pollAsyncMedia(const FyreNodeStore& store);

    [[nodiscard]] lv_obj_t* widgetForNode(bridge::NodeId nodeId) const;
    [[nodiscard]] lv_obj_t* innerControlForNode(bridge::NodeId nodeId) const;
    [[nodiscard]] size_t mountedWidgetCount() const noexcept { return m_widgets.size(); }
    [[nodiscard]] uint64_t styleResetCount() const noexcept { return m_styleResetCount; }
    [[nodiscard]] std::optional<AriaMetadata> ariaForNode(bridge::NodeId nodeId) const;

    // Renders a headless software LVGL display frame directly to a real PNG file (UI thread only).
    static bool captureDisplayToPng(lv_display_t* display, const std::string& pngPath);

private:
    struct NodeBinding;
    struct AuxBinding;
    struct OwnedImageResource;
    struct OwnedLinePoints;
    struct OwnedCanvasResource;
    struct OwnedGridResource;

    void clearMountedTree();
    lv_obj_t* buildSubtreeIterative(
        const std::function<const FyreNode*(bridge::NodeId)>& lookup,
        bridge::NodeId rootId,
        lv_obj_t* parentObj);
    lv_obj_t* createWidgetForNode(const FyreNode& node, lv_obj_t* parentObj, bool& outTransparentWrapper);
    void syncTextContentOnly(
        const FyreNode& node,
        lv_obj_t* obj,
        const std::function<const FyreNode*(bridge::NodeId)>& lookup);
    void syncNodePropsAndStyles(
        const FyreNode& node,
        lv_obj_t* obj,
        const std::function<const FyreNode*(bridge::NodeId)>& lookup,
        bool forceStyleResync = false);
    void resetTrackedLocalStyles(const FyreNode& node, lv_obj_t* obj, NodeBinding* binding);
    void applyWidgetThemeDefaults(std::string_view tagName, lv_obj_t* obj, bool darkMode);
    void applyModifiersToObject(
        const FyreNode& node,
        lv_obj_t* obj,
        NodeBinding* binding,
        const std::function<const FyreNode*(bridge::NodeId)>& lookup);
    void applySingleBuiltInModifier(
        const ParsedModifierCall& call,
        const FyreNode& node,
        lv_obj_t* obj,
        NodeBinding* binding,
        const std::function<const FyreNode*(bridge::NodeId)>& lookup);
    void recordLocalStyleProp(NodeBinding* binding, uint32_t prop, uint32_t selector);
    void syncSpinnerAndMotionState(lv_obj_t* obj, const FyreNode* node, NodeBinding* binding);
    void syncGridChildrenLayout(const FyreNode& parentNode, lv_obj_t* gridObj);
    void syncKeyboardBindings(const FyreNodeStore* store);
    void applyScrollRequest(const bridge::ScrollRequest& req);
    void applyFocusTarget(std::optional<bridge::NodeId> target);

    void onObjectDeleted(bridge::NodeId nodeId, NodeBinding* binding);
    void dispatchOrSuppressInput(const bridge::InputEvent& ev, bridge::NodeId nodeId, std::string_view tag);

    const FyreElementRegistry& m_registry;
    ModifierParser& m_modifierParser;
    FyreFontRegistry& m_fontRegistry;
    FyreImageLoader& m_imageLoader;
    FyreDiagnostics& m_diagnostics;

    lv_obj_t* m_container = nullptr;
    lv_group_t* m_focusGroup = nullptr;
    ReconcilerCallbacks m_callbacks;
    bool m_reducedMotion = false;
    bool m_darkMode = true;
    bool m_isFrozenSnapshot = false;
    bool m_suppressControlCallbacks = false;
    bool m_suppressFocusCallbacks = false;
    bool m_clearing = false;
    uint64_t m_styleResetCount = 0;
    LifecycleContextValues m_lifecycleCtx;
    std::shared_ptr<bool> m_aliveToken = std::make_shared<bool>(true);

    std::unordered_map<bridge::NodeId, lv_obj_t*> m_widgets;
    std::unordered_map<bridge::NodeId, NodeBinding*> m_bindings;
    std::unordered_map<bridge::NodeId, AriaMetadata> m_ariaMap;
    std::unordered_map<bridge::NodeId, std::unique_ptr<OwnedImageResource>> m_imageResources;
    std::unordered_map<bridge::NodeId, std::unique_ptr<OwnedLinePoints>> m_linePoints;
    std::unordered_map<bridge::NodeId, std::unique_ptr<OwnedCanvasResource>> m_canvasResources;
    std::unordered_map<bridge::NodeId, std::unique_ptr<OwnedGridResource>> m_gridResources;
};

} // namespace fyre::lvgl
