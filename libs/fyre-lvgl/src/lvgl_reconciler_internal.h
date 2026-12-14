#pragma once

#include "fyre/lvgl/lvgl_reconciler.h"

#include <lvgl.h>

#include <string>
#include <utility>
#include <vector>

namespace fyre::lvgl {

struct LvglReconciler::NodeBinding {
    LvglReconciler* reconciler = nullptr;
    bridge::NodeId nodeId = bridge::kInvalidNodeId;
    std::string tagName;
    bool alive = true;
    bool hasSyncedOnce = false;
    bool hadCustomModifier = false;
    bool onClickWired = false;
    std::string onClickEventName;
    double valueScale = 1.0;
    std::string lastOptionsStr;
    lv_obj_t* innerControl = nullptr;
    lv_obj_t* overlayContainer = nullptr;
    lv_obj_t* headerSlotContainer = nullptr;
    lv_obj_t* footerSlotContainer = nullptr;
    lv_calendar_date_t highlightedDate{};
    bool hasHighlightedDate = false;
    bool animateEnabled = false;
    uint32_t spinnerDurationMs = 1000;
    uint32_t spinnerArcLength = 200;
    uint64_t lastSyncedStyleRevision = 0;
    bool lastSyncedDarkMode = true;
    uint64_t lastSyncedModifierGeneration = 0;
    std::vector<std::pair<lv_style_prop_t, lv_style_selector_t>> appliedLocalProps;
};

struct LvglReconciler::AuxBinding {
    LvglReconciler* reconciler = nullptr;
    std::string action;
    std::string href;
};

struct LvglReconciler::OwnedImageResource {
    std::shared_ptr<const DecodedImageBuffer> pixels;
    lv_image_dsc_t dsc{};
};

struct LvglReconciler::OwnedLinePoints {
    std::vector<lv_point_precise_t> points;
};

struct LvglReconciler::OwnedCanvasResource {
    lv_draw_buf_t* drawBuf = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;

    ~OwnedCanvasResource() {
        if (drawBuf != nullptr && lv_is_initialized()) {
            lv_draw_buf_destroy(drawBuf);
            drawBuf = nullptr;
        }
    }
};

struct LvglReconciler::OwnedGridResource {
    std::vector<int32_t> colDsc;
    std::vector<int32_t> rowDsc;
    int32_t columns = 0;
};

namespace reconciler_detail {

inline lv_color_t argbToLvColor(uint32_t argb) noexcept {
    return lv_color_make(
        static_cast<uint8_t>((argb >> 16u) & 0xFFu),
        static_cast<uint8_t>((argb >> 8u) & 0xFFu),
        static_cast<uint8_t>(argb & 0xFFu));
}

inline lv_opa_t alphaToLvOpa(uint32_t argb) noexcept {
    return static_cast<lv_opa_t>((argb >> 24u) & 0xFFu);
}

inline lv_align_t parseLvAlign(std::string_view v) {
    if (!v.empty() && v.front() == '.') v.remove_prefix(1);
    if (v == "top_left" || v == "topLeading") return LV_ALIGN_TOP_LEFT;
    if (v == "top_mid" || v == "top") return LV_ALIGN_TOP_MID;
    if (v == "top_right" || v == "topTrailing") return LV_ALIGN_TOP_RIGHT;
    if (v == "bottom_left" || v == "bottomLeading") return LV_ALIGN_BOTTOM_LEFT;
    if (v == "bottom_mid" || v == "bottom") return LV_ALIGN_BOTTOM_MID;
    if (v == "bottom_right" || v == "bottomTrailing") return LV_ALIGN_BOTTOM_RIGHT;
    if (v == "left_mid" || v == "leading" || v == "left") return LV_ALIGN_LEFT_MID;
    if (v == "right_mid" || v == "trailing" || v == "right") return LV_ALIGN_RIGHT_MID;
    return LV_ALIGN_CENTER;
}

inline lv_text_align_t parseLvTextAlign(std::string_view v) {
    if (!v.empty() && v.front() == '.') v.remove_prefix(1);
    if (v == "center") return LV_TEXT_ALIGN_CENTER;
    if (v == "right" || v == "trailing") return LV_TEXT_ALIGN_RIGHT;
    if (v == "left" || v == "leading") return LV_TEXT_ALIGN_LEFT;
    return LV_TEXT_ALIGN_AUTO;
}

inline lv_flex_align_t parseLvFlexAlign(std::string_view v) {
    if (!v.empty() && v.front() == '.') v.remove_prefix(1);
    if (v == "center") return LV_FLEX_ALIGN_CENTER;
    if (v == "end" || v == "trailing" || v == "bottom") return LV_FLEX_ALIGN_END;
    if (v == "space_evenly" || v == "spaceEvenly") return LV_FLEX_ALIGN_SPACE_EVENLY;
    if (v == "space_around" || v == "spaceAround") return LV_FLEX_ALIGN_SPACE_AROUND;
    if (v == "space_between" || v == "spaceBetween") return LV_FLEX_ALIGN_SPACE_BETWEEN;
    return LV_FLEX_ALIGN_START;
}

inline const FyreNode* findTemplateSlotChild(
    const FyreNode& node,
    std::string_view slotName,
    const std::function<const FyreNode*(bridge::NodeId)>& lookup) {
    for (bridge::NodeId cid : node.childIds) {
        const FyreNode* child = lookup(cid);
        if (child != nullptr && child->attribute("template") == slotName) {
            return child;
        }
    }
    return nullptr;
}

} // namespace reconciler_detail

} // namespace fyre::lvgl
