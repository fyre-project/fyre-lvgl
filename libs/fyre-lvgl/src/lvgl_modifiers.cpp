#include "lvgl_reconciler_internal.h"

#include "fyre/lvgl/safe_attributes.h"

#include <algorithm>
#include <cmath>

namespace fyre::lvgl {

using namespace reconciler_detail;

void LvglReconciler::recordLocalStyleProp(NodeBinding* binding, uint32_t prop, uint32_t selector) {
    if (binding == nullptr) {
        return;
    }
    const auto p = static_cast<lv_style_prop_t>(prop);
    const auto s = static_cast<lv_style_selector_t>(selector);
    for (const auto& existing : binding->appliedLocalProps) {
        if (existing.first == p && existing.second == s) {
            return;
        }
    }
    binding->appliedLocalProps.emplace_back(p, s);
}

void LvglReconciler::resetTrackedLocalStyles(const FyreNode& node, lv_obj_t* obj, NodeBinding* binding) {
    if (obj == nullptr || binding == nullptr || !binding->hasSyncedOnce) {
        return;
    }
    ++m_styleResetCount;

    if (binding->hadCustomModifier) {
        // Custom modifiers may set common visual local style props directly on obj.
        static constexpr lv_style_prop_t kCustomResetProps[] = {
            LV_STYLE_BG_COLOR, LV_STYLE_BG_OPA, LV_STYLE_BORDER_COLOR, LV_STYLE_BORDER_WIDTH,
            LV_STYLE_BORDER_OPA, LV_STYLE_OUTLINE_COLOR, LV_STYLE_OUTLINE_WIDTH,
            LV_STYLE_SHADOW_WIDTH, LV_STYLE_SHADOW_COLOR, LV_STYLE_RADIUS,
            LV_STYLE_OPA, LV_STYLE_TEXT_COLOR, LV_STYLE_TEXT_FONT,
        };
        for (lv_style_prop_t p : kCustomResetProps) {
            lv_obj_remove_local_style_prop(obj, p, LV_PART_MAIN);
        }
        binding->hadCustomModifier = false;
    }

    for (const auto& [prop, sel] : binding->appliedLocalProps) {
        lv_obj_remove_local_style_prop(obj, prop, sel);
    }
    binding->appliedLocalProps.clear();

    auto deleteAuxContainer = [&](lv_obj_t*& ptr) {
        if (ptr != nullptr && lv_is_initialized()) {
            const bool prevSuppressFocus = m_suppressFocusCallbacks;
            const bool prevSuppressCtrl = m_suppressControlCallbacks;
            m_suppressFocusCallbacks = true;
            m_suppressControlCallbacks = true;
            lv_obj_delete(ptr);
            ptr = nullptr;
            m_suppressFocusCallbacks = prevSuppressFocus;
            m_suppressControlCallbacks = prevSuppressCtrl;
        } else {
            ptr = nullptr;
        }
    };
    deleteAuxContainer(binding->overlayContainer);
    deleteAuxContainer(binding->headerSlotContainer);
    deleteAuxContainer(binding->footerSlotContainer);

    applyWidgetThemeDefaults(node.tagName, obj, m_darkMode);
}

void LvglReconciler::applyModifiersToObject(
    const FyreNode& node,
    lv_obj_t* obj,
    NodeBinding* binding,
    const std::function<const FyreNode*(bridge::NodeId)>& lookup) {
    std::vector<std::string> statements;
    if (node.resolvedStyleStatements.has_value() && !node.resolvedStyleStatements->empty()) {
        statements = *node.resolvedStyleStatements;
    } else if (const auto inlineStyle = node.attribute("style"); inlineStyle.has_value() && !inlineStyle->empty()) {
        statements.emplace_back(*inlineStyle);
    }
    if (statements.empty()) {
        return;
    }

    const std::string summary = "<" + node.tagName + "#" + std::to_string(node.id) + ">";
    const auto calls = m_modifierParser.parseAndPartitionStatements(
        statements,
        node.tagName,
        node.attributes,
        m_registry.modifierGeneration(),
        &m_diagnostics,
        summary);

    for (const ParsedModifierCall& call : calls) {
        // Custom modifiers evaluate in LIFO order before built-in fallback (`SPEC.md` §7.2)
        if (m_registry.hasCustomModifier(call.name)) {
            if (m_registry.applyCustomModifier(call, node, obj, &m_diagnostics)) {
                if (binding != nullptr) {
                    binding->hadCustomModifier = true;
                }
                continue;
            }
        }
        applySingleBuiltInModifier(call, node, obj, binding, lookup);
    }
}

void LvglReconciler::applySingleBuiltInModifier(
    const ParsedModifierCall& call,
    const FyreNode& node,
    lv_obj_t* obj,
    NodeBinding* binding,
    const std::function<const FyreNode*(bridge::NodeId)>& lookup) {
    const std::string summary = "<" + node.tagName + "#" + std::to_string(node.id) + ">";
    const std::string& m = call.name;

    if (!ModifierParser::isBuiltInModifier(m)) {
        m_diagnostics.emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Modifier,
            DiagCode::kModUnknown,
            "Unknown LVGL modifier '" + m + "'",
            summary);
        return;
    }

    auto emitBadArgs = [&](std::string_view hint) {
        m_diagnostics.emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Modifier,
            DiagCode::kModInvalidArgs,
            "Invalid arguments for modifier '" + m + "'",
            summary,
            hint);
    };

    auto requireNumber = [&](size_t idx, int32_t& out) -> bool {
        if (idx >= call.args.size() || call.args[idx].kind != ModifierArg::Kind::Number) {
            emitBadArgs("Expected finite numeric argument");
            return false;
        }
        out = static_cast<int32_t>(std::lround(call.args[idx].numberValue));
        return true;
    };

    auto requireColor = [&](size_t idx, uint32_t& out) -> bool {
        if (idx >= call.args.size()) {
            emitBadArgs("Expected color argument");
            return false;
        }
        if (call.args[idx].kind == ModifierArg::Kind::Color) {
            out = call.args[idx].colorArgb;
            return true;
        }
        if (const auto parsed = SafeAttributes::parseColorArgb(call.args[idx].rawText); parsed.has_value()) {
            out = *parsed;
            return true;
        }
        emitBadArgs("Expected hex, rgb(), rgba(), hsl(), or named color");
        return false;
    };

    auto track = [&](lv_style_prop_t prop, lv_style_selector_t sel = LV_PART_MAIN) {
        recordLocalStyleProp(binding, static_cast<uint32_t>(prop), static_cast<uint32_t>(sel));
    };

    if (m == "bg_color" || m == "background" || m == "fill") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_bg_color(obj, argbToLvColor(argb), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, alphaToLvOpa(argb), LV_PART_MAIN);
            track(LV_STYLE_BG_COLOR);
            track(LV_STYLE_BG_OPA);
        }
    } else if (m == "bg_opa" || m == "opa" || m == "opacity") {
        if (call.args.empty()) { emitBadArgs("Expected opacity"); return; }
        lv_opa_t opa = LV_OPA_COVER;
        if (call.args[0].kind == ModifierArg::Kind::Percent) {
            opa = static_cast<lv_opa_t>(std::clamp(std::lround(call.args[0].numberValue * 2.55), 0l, 255l));
        } else if (call.args[0].kind == ModifierArg::Kind::Number) {
            const double v = call.args[0].numberValue;
            opa = (v <= 1.0 && v >= 0.0)
                ? static_cast<lv_opa_t>(std::clamp(std::lround(v * 255.0), 0l, 255l))
                : static_cast<lv_opa_t>(std::clamp(std::lround(v), 0l, 255l));
        } else {
            emitBadArgs("Expected 0..1, 0..255, or %");
            return;
        }
        if (m == "bg_opa") {
            lv_obj_set_style_bg_opa(obj, opa, LV_PART_MAIN);
            track(LV_STYLE_BG_OPA);
        } else {
            lv_obj_set_style_opa(obj, opa, LV_PART_MAIN);
            track(LV_STYLE_OPA);
        }
    } else if (m == "bg_grad_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_bg_grad_color(obj, argbToLvColor(argb), LV_PART_MAIN);
            lv_obj_set_style_bg_grad_dir(obj, LV_GRAD_DIR_VER, LV_PART_MAIN);
            track(LV_STYLE_BG_GRAD_COLOR);
            track(LV_STYLE_BG_GRAD_DIR);
        }
    } else if (m == "bg_grad_dir") {
        if (call.args.empty()) { emitBadArgs("Expected hor|ver|none"); return; }
        const std::string& d = call.args[0].rawText;
        lv_grad_dir_t dir = LV_GRAD_DIR_NONE;
        if (d == "hor" || d == ".hor" || d == "horizontal") dir = LV_GRAD_DIR_HOR;
        else if (d == "ver" || d == ".ver" || d == "vertical") dir = LV_GRAD_DIR_VER;
        lv_obj_set_style_bg_grad_dir(obj, dir, LV_PART_MAIN);
        track(LV_STYLE_BG_GRAD_DIR);
    } else if (m == "text_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_text_color(obj, argbToLvColor(argb), LV_PART_MAIN);
            track(LV_STYLE_TEXT_COLOR);
            const uint32_t cnt = lv_obj_get_child_count(obj);
            for (uint32_t i = 0; i < cnt; ++i) {
                lv_obj_t* c = lv_obj_get_child(obj, static_cast<int32_t>(i));
                if (lv_obj_check_type(c, &lv_label_class) && lv_obj_get_user_data(c) == nullptr) {
                    lv_obj_set_style_text_color(c, argbToLvColor(argb), LV_PART_MAIN);
                }
            }
        }
    } else if (m == "text_font") {
        if (call.args.empty()) { emitBadArgs("Expected font size or family"); return; }
        const lv_font_t* font = nullptr;
        if (call.args[0].kind == ModifierArg::Kind::Number) {
            font = FyreFontRegistry::builtInFontForSize(static_cast<int32_t>(std::lround(call.args[0].numberValue)));
        } else {
            int32_t sz = 16;
            if (call.args.size() > 1 && call.args[1].kind == ModifierArg::Kind::Number) {
                sz = static_cast<int32_t>(std::lround(call.args[1].numberValue));
            }
            font = m_fontRegistry.resolveFont(call.args[0].rawText, 400, bridge::FontStyle::Normal, sz);
        }
        if (font != nullptr) {
            lv_obj_set_style_text_font(obj, font, LV_PART_MAIN);
            track(LV_STYLE_TEXT_FONT);
            const uint32_t cnt = lv_obj_get_child_count(obj);
            for (uint32_t i = 0; i < cnt; ++i) {
                lv_obj_t* c = lv_obj_get_child(obj, static_cast<int32_t>(i));
                if (lv_obj_check_type(c, &lv_label_class) && lv_obj_get_user_data(c) == nullptr) {
                    lv_obj_set_style_text_font(c, font, LV_PART_MAIN);
                }
            }
        }
    } else if (m == "text_align") {
        if (call.args.empty()) { emitBadArgs("Expected left|center|right"); return; }
        lv_obj_set_style_text_align(obj, parseLvTextAlign(call.args[0].rawText), LV_PART_MAIN);
        track(LV_STYLE_TEXT_ALIGN);
    } else if (m == "text_decor") {
        if (call.args.empty()) { emitBadArgs("Expected underline|strikethrough|none"); return; }
        lv_text_decor_t dec = LV_TEXT_DECOR_NONE;
        if (call.args[0].rawText.find("underline") != std::string::npos) dec = LV_TEXT_DECOR_UNDERLINE;
        else if (call.args[0].rawText.find("strike") != std::string::npos) dec = LV_TEXT_DECOR_STRIKETHROUGH;
        lv_obj_set_style_text_decor(obj, dec, LV_PART_MAIN);
        track(LV_STYLE_TEXT_DECOR);
    } else if (m == "text_letter_space") {
        int32_t v = 0;
        if (requireNumber(0, v)) {
            lv_obj_set_style_text_letter_space(obj, v, LV_PART_MAIN);
            track(LV_STYLE_TEXT_LETTER_SPACE);
        }
    } else if (m == "text_line_space") {
        int32_t v = 0;
        if (requireNumber(0, v)) {
            lv_obj_set_style_text_line_space(obj, v, LV_PART_MAIN);
            track(LV_STYLE_TEXT_LINE_SPACE);
        }
    } else if (m == "text_opa") {
        int32_t v = 255;
        if (requireNumber(0, v)) {
            lv_obj_set_style_text_opa(obj, static_cast<lv_opa_t>(std::clamp(v, 0, 255)), LV_PART_MAIN);
            track(LV_STYLE_TEXT_OPA);
        }
    } else if (m == "bold") {
        // Never shrink text that is already larger than 16px!
        const lv_font_t* curFont = lv_obj_get_style_text_font(obj, LV_PART_MAIN);
        const int32_t curH = (curFont != nullptr) ? curFont->line_height : 16;
        // LVGL Montserrat line_height is ~1.2x pixel size; preserve large headings or bump body size cleanly.
        const int32_t estPx = std::max<int32_t>(16, static_cast<int32_t>(std::lround(curH * 0.85)));
        const int32_t targetPx = (estPx < 18) ? 18 : std::min<int32_t>(36, estPx + 2);
        const lv_font_t* bumped = FyreFontRegistry::builtInFontForSize(targetPx);
        if (bumped != nullptr && (curFont == nullptr || bumped->line_height >= curFont->line_height)) {
            lv_obj_set_style_text_font(obj, bumped, LV_PART_MAIN);
            track(LV_STYLE_TEXT_FONT);
        }
    } else if (m == "italic") {
        lv_obj_set_style_text_letter_space(obj, 1, LV_PART_MAIN);
        track(LV_STYLE_TEXT_LETTER_SPACE);
    } else if (m == "pad_all" || m == "padding") {
        int32_t v = 0;
        if (requireNumber(0, v)) {
            lv_obj_set_style_pad_all(obj, std::max(0, v), LV_PART_MAIN);
            track(LV_STYLE_PAD_TOP);
            track(LV_STYLE_PAD_BOTTOM);
            track(LV_STYLE_PAD_LEFT);
            track(LV_STYLE_PAD_RIGHT);
        }
    } else if (m == "pad_hor") {
        int32_t v = 0;
        if (requireNumber(0, v)) {
            lv_obj_set_style_pad_hor(obj, std::max(0, v), LV_PART_MAIN);
            track(LV_STYLE_PAD_LEFT);
            track(LV_STYLE_PAD_RIGHT);
        }
    } else if (m == "pad_ver") {
        int32_t v = 0;
        if (requireNumber(0, v)) {
            lv_obj_set_style_pad_ver(obj, std::max(0, v), LV_PART_MAIN);
            track(LV_STYLE_PAD_TOP);
            track(LV_STYLE_PAD_BOTTOM);
        }
    } else if (m == "pad_top") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_pad_top(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_PAD_TOP); }
    } else if (m == "pad_bottom") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_pad_bottom(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_PAD_BOTTOM); }
    } else if (m == "pad_left") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_pad_left(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_PAD_LEFT); }
    } else if (m == "pad_right") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_pad_right(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_PAD_RIGHT); }
    } else if (m == "pad_row") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_pad_row(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_PAD_ROW); }
    } else if (m == "pad_column") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_pad_column(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_PAD_COLUMN); }
    } else if (m == "radius" || m == "corner_radius") {
        if (!call.args.empty() && (call.args[0].rawText == ".circle" || call.args[0].rawText == "circle")) {
            lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, LV_PART_MAIN);
            track(LV_STYLE_RADIUS);
        } else {
            int32_t v = 0;
            if (requireNumber(0, v)) {
                lv_obj_set_style_radius(obj, std::max(0, v), LV_PART_MAIN);
                track(LV_STYLE_RADIUS);
            }
        }
    } else if (m == "border_width") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_border_width(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_BORDER_WIDTH); }
    } else if (m == "border_color" || m == "stroke") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_border_color(obj, argbToLvColor(argb), LV_PART_MAIN);
            lv_obj_set_style_border_opa(obj, alphaToLvOpa(argb), LV_PART_MAIN);
            track(LV_STYLE_BORDER_COLOR);
            track(LV_STYLE_BORDER_OPA);
            if (m == "stroke" && call.args.size() > 1 && call.args[1].kind == ModifierArg::Kind::Number) {
                lv_obj_set_style_border_width(
                    obj, std::max(0, static_cast<int32_t>(std::lround(call.args[1].numberValue))), LV_PART_MAIN);
                track(LV_STYLE_BORDER_WIDTH);
            }
        }
    } else if (m == "border_opa") {
        int32_t v = 255;
        if (requireNumber(0, v)) {
            lv_obj_set_style_border_opa(obj, static_cast<lv_opa_t>(std::clamp(v, 0, 255)), LV_PART_MAIN);
            track(LV_STYLE_BORDER_OPA);
        }
    } else if (m == "outline_width") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_outline_width(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_OUTLINE_WIDTH); }
    } else if (m == "outline_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) { lv_obj_set_style_outline_color(obj, argbToLvColor(argb), LV_PART_MAIN); track(LV_STYLE_OUTLINE_COLOR); }
    } else if (m == "outline_pad") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_outline_pad(obj, v, LV_PART_MAIN); track(LV_STYLE_OUTLINE_PAD); }
    } else if (m == "shadow_width") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_shadow_width(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_SHADOW_WIDTH); }
    } else if (m == "shadow_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) { lv_obj_set_style_shadow_color(obj, argbToLvColor(argb), LV_PART_MAIN); track(LV_STYLE_SHADOW_COLOR); }
    } else if (m == "shadow_opa") {
        int32_t v = 128;
        if (requireNumber(0, v)) {
            lv_obj_set_style_shadow_opa(obj, static_cast<lv_opa_t>(std::clamp(v, 0, 255)), LV_PART_MAIN);
            track(LV_STYLE_SHADOW_OPA);
        }
    } else if (m == "shadow_ofs_x") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_shadow_offset_x(obj, v, LV_PART_MAIN); track(LV_STYLE_SHADOW_OFFSET_X); }
    } else if (m == "shadow_ofs_y") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_shadow_offset_y(obj, v, LV_PART_MAIN); track(LV_STYLE_SHADOW_OFFSET_Y); }
    } else if (m == "width" || m == "height") {
        if (call.args.empty()) { emitBadArgs("Expected px, %, or content"); return; }
        int32_t dim = LV_SIZE_CONTENT;
        if (call.args[0].kind == ModifierArg::Kind::Percent) {
            dim = lv_pct(static_cast<int32_t>(std::lround(call.args[0].numberValue)));
        } else if (call.args[0].kind == ModifierArg::Kind::Number) {
            dim = std::max(0, static_cast<int32_t>(std::lround(call.args[0].numberValue)));
        } else if (call.args[0].rawText == "content" || call.args[0].rawText == ".content") {
            dim = LV_SIZE_CONTENT;
        } else {
            emitBadArgs("Expected numeric width/height, %, or content");
            return;
        }
        if (m == "width") {
            lv_obj_set_width(obj, dim);
            track(LV_STYLE_WIDTH);
        } else {
            lv_obj_set_height(obj, dim);
            track(LV_STYLE_HEIGHT);
        }
    } else if (m == "size") {
        int32_t w = 0, h = 0;
        if (requireNumber(0, w)) {
            if (call.args.size() > 1 && call.args[1].kind == ModifierArg::Kind::Number) {
                h = static_cast<int32_t>(std::lround(call.args[1].numberValue));
            } else {
                h = w;
            }
            lv_obj_set_size(obj, std::max(0, w), std::max(0, h));
            track(LV_STYLE_WIDTH);
            track(LV_STYLE_HEIGHT);
        }
    } else if (m == "min_width") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_min_width(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_MIN_WIDTH); }
    } else if (m == "max_width") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_max_width(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_MAX_WIDTH); }
    } else if (m == "min_height") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_min_height(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_MIN_HEIGHT); }
    } else if (m == "max_height") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_max_height(obj, std::max(0, v), LV_PART_MAIN); track(LV_STYLE_MAX_HEIGHT); }
    } else if (m == "flex_grow") {
        int32_t v = 1;
        if (requireNumber(0, v)) {
            lv_obj_set_flex_grow(obj, static_cast<uint8_t>(std::clamp(v, 0, 255)));
            track(LV_STYLE_FLEX_GROW);
        }
    } else if (m == "flex_flow") {
        if (call.args.empty()) { emitBadArgs("Expected row|column|row_wrap"); return; }
        const std::string& f = call.args[0].rawText;
        lv_flex_flow_t flow = LV_FLEX_FLOW_COLUMN;
        if (f.find("row_wrap") != std::string::npos) flow = LV_FLEX_FLOW_ROW_WRAP;
        else if (f.find("row") != std::string::npos) flow = LV_FLEX_FLOW_ROW;
        lv_obj_set_flex_flow(obj, flow);
        track(LV_STYLE_FLEX_FLOW);
    } else if (m == "flex_align") {
        if (call.args.empty()) { emitBadArgs("Expected main [, cross [, track]] alignment"); return; }
        const lv_flex_align_t mainA = parseLvFlexAlign(call.args[0].rawText);
        const lv_flex_align_t crossA = (call.args.size() > 1) ? parseLvFlexAlign(call.args[1].rawText) : mainA;
        const lv_flex_align_t trackA = (call.args.size() > 2) ? parseLvFlexAlign(call.args[2].rawText) : crossA;
        lv_obj_set_flex_align(obj, mainA, crossA, trackA);
        track(LV_STYLE_FLEX_MAIN_PLACE);
        track(LV_STYLE_FLEX_CROSS_PLACE);
        track(LV_STYLE_FLEX_TRACK_PLACE);
    } else if (m == "align") {
        if (call.args.empty()) { emitBadArgs("Expected alignment enum"); return; }
        lv_obj_set_align(obj, parseLvAlign(call.args[0].rawText));
        track(LV_STYLE_ALIGN);
    } else if (m == "arc_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_arc_color(obj, argbToLvColor(argb), LV_PART_INDICATOR);
            track(LV_STYLE_ARC_COLOR, LV_PART_INDICATOR);
        }
    } else if (m == "arc_width") {
        int32_t v = 8;
        if (requireNumber(0, v)) {
            lv_obj_set_style_arc_width(obj, std::max(1, v), LV_PART_MAIN);
            lv_obj_set_style_arc_width(obj, std::max(1, v), LV_PART_INDICATOR);
            track(LV_STYLE_ARC_WIDTH, LV_PART_MAIN);
            track(LV_STYLE_ARC_WIDTH, LV_PART_INDICATOR);
        }
    } else if (m == "arc_rounded") {
        const bool rounded = call.args.empty() || call.args[0].boolValue;
        lv_obj_set_style_arc_rounded(obj, rounded, LV_PART_INDICATOR);
        track(LV_STYLE_ARC_ROUNDED, LV_PART_INDICATOR);
    } else if (m == "arc_opa") {
        int32_t v = 255;
        if (requireNumber(0, v)) {
            lv_obj_set_style_arc_opa(obj, static_cast<lv_opa_t>(std::clamp(v, 0, 255)), LV_PART_INDICATOR);
            track(LV_STYLE_ARC_OPA, LV_PART_INDICATOR);
        }
    } else if (m == "indicator_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_bg_color(obj, argbToLvColor(argb), LV_PART_INDICATOR);
            lv_obj_set_style_arc_color(obj, argbToLvColor(argb), LV_PART_INDICATOR);
            track(LV_STYLE_BG_COLOR, LV_PART_INDICATOR);
            track(LV_STYLE_ARC_COLOR, LV_PART_INDICATOR);
        }
    } else if (m == "knob_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_bg_color(obj, argbToLvColor(argb), LV_PART_KNOB);
            track(LV_STYLE_BG_COLOR, LV_PART_KNOB);
        }
    } else if (m == "line_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_line_color(obj, argbToLvColor(argb), LV_PART_MAIN);
            track(LV_STYLE_LINE_COLOR);
        }
    } else if (m == "line_width") {
        int32_t v = 2;
        if (requireNumber(0, v)) {
            lv_obj_set_style_line_width(obj, std::max(1, v), LV_PART_MAIN);
            track(LV_STYLE_LINE_WIDTH);
        }
    } else if (m == "line_rounded") {
        const bool r = call.args.empty() || call.args[0].boolValue;
        lv_obj_set_style_line_rounded(obj, r, LV_PART_MAIN);
        track(LV_STYLE_LINE_ROUNDED);
    } else if (m == "line_dash_width") {
        int32_t v = 0;
        if (requireNumber(0, v)) {
            lv_obj_set_style_line_dash_width(obj, std::max(0, v), LV_PART_MAIN);
            track(LV_STYLE_LINE_DASH_WIDTH);
        }
    } else if (m == "line_dash_gap") {
        int32_t v = 0;
        if (requireNumber(0, v)) {
            lv_obj_set_style_line_dash_gap(obj, std::max(0, v), LV_PART_MAIN);
            track(LV_STYLE_LINE_DASH_GAP);
        }
    } else if (m == "img_recolor") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_image_recolor(obj, argbToLvColor(argb), LV_PART_MAIN);
            lv_obj_set_style_image_recolor_opa(obj, LV_OPA_50, LV_PART_MAIN);
            track(LV_STYLE_IMAGE_RECOLOR);
            track(LV_STYLE_IMAGE_RECOLOR_OPA);
        }
    } else if (m == "img_recolor_opa") {
        int32_t v = 255;
        if (requireNumber(0, v)) {
            lv_obj_set_style_image_recolor_opa(obj, static_cast<lv_opa_t>(std::clamp(v, 0, 255)), LV_PART_MAIN);
            track(LV_STYLE_IMAGE_RECOLOR_OPA);
        }
    } else if (m == "img_opa") {
        int32_t v = 255;
        if (requireNumber(0, v)) {
            lv_obj_set_style_image_opa(obj, static_cast<lv_opa_t>(std::clamp(v, 0, 255)), LV_PART_MAIN);
            track(LV_STYLE_IMAGE_OPA);
        }
    } else if (m == "resizable") {
        if (lv_obj_check_type(obj, &lv_image_class)) {
            lv_image_set_inner_align(obj, LV_IMAGE_ALIGN_STRETCH);
        } else {
            const uint32_t cnt = lv_obj_get_child_count(obj);
            for (uint32_t i = 0; i < cnt; ++i) {
                lv_obj_t* ch = lv_obj_get_child(obj, static_cast<int32_t>(i));
                if (lv_obj_check_type(ch, &lv_image_class)) {
                    lv_image_set_inner_align(ch, LV_IMAGE_ALIGN_STRETCH);
                }
            }
        }
    } else if (m == "anim_time") {
        int32_t ms = 150;
        if (requireNumber(0, ms)) {
            const uint32_t dur = static_cast<uint32_t>(std::max(0, ms));
            if (binding != nullptr && node.tagName == "Spinner") {
                binding->spinnerDurationMs = std::max<uint32_t>(100u, dur);
                syncSpinnerAndMotionState(obj, &node, binding);
            }
            lv_obj_set_style_anim_duration(obj, m_reducedMotion ? 0u : dur, LV_PART_MAIN);
            track(LV_STYLE_ANIM_DURATION);
        }
    } else if (m == "clip_corner") {
        const bool en = call.args.empty() || call.args[0].boolValue;
        lv_obj_set_style_clip_corner(obj, en, LV_PART_MAIN);
        track(LV_STYLE_CLIP_CORNER);
    } else if (m == "scrollable") {
        const bool en = call.args.empty() || call.args[0].boolValue;
        lv_obj_set_scrollable(obj, en);
    } else if (m == "hidden") {
        const bool en = call.args.empty() || call.args[0].boolValue;
        lv_obj_set_hidden(obj, en);
    } else if (m == "translate_x") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_translate_x(obj, v, LV_PART_MAIN); track(LV_STYLE_TRANSLATE_X); }
    } else if (m == "translate_y") {
        int32_t v = 0;
        if (requireNumber(0, v)) { lv_obj_set_style_translate_y(obj, v, LV_PART_MAIN); track(LV_STYLE_TRANSLATE_Y); }
    } else if (m == "transform_scale") {
        int32_t v = 256;
        if (requireNumber(0, v)) {
            lv_obj_set_style_transform_scale(obj, std::clamp(v, 16, 1024), LV_PART_MAIN);
            track(LV_STYLE_TRANSFORM_SCALE_X);
            track(LV_STYLE_TRANSFORM_SCALE_Y);
        }
    } else if (m == "on_click") {
        lv_obj_set_clickable(obj, true);
        if (binding != nullptr) {
            binding->onClickEventName = (!call.args.empty() && !call.args[0].rawText.empty())
                ? call.args[0].rawText
                : std::string{};
            if (!binding->onClickWired) {
                binding->onClickWired = true;
                lv_obj_add_event_cb(
                    obj,
                    [](lv_event_t* e) {
                        auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                        if (b == nullptr || b->reconciler == nullptr) return;
                        if (!b->onClickEventName.empty()) {
                            b->reconciler->dispatchOrSuppressInput(
                                bridge::InputEvent::customEvent(b->nodeId, b->onClickEventName, "{}"),
                                b->nodeId,
                                b->tagName);
                        } else {
                            b->reconciler->dispatchOrSuppressInput(
                                bridge::InputEvent::activate(b->nodeId),
                                b->nodeId,
                                b->tagName);
                        }
                    },
                    LV_EVENT_CLICKED,
                    binding);
            }
        }
    } else if (m == "overlay" || m == "sheet") {
        // Check `:slot` reference -> emit FYRE-TAG-003 if missing; clear previous wrapper to avoid leaks!
        for (const ModifierArg& arg : call.args) {
            if (arg.kind == ModifierArg::Kind::Slot) {
                const FyreNode* slotChild = findTemplateSlotChild(node, arg.rawText, lookup);
                if (slotChild == nullptr) {
                    m_diagnostics.emit(
                        DiagnosticSeverity::Warning,
                        DiagnosticCategory::Tag,
                        DiagCode::kTagSlotOrReserved,
                        "Referenced template slot ':" + arg.rawText + "' was not found among direct children",
                        summary);
                } else {
                    if (binding != nullptr && binding->overlayContainer != nullptr) {
                        lv_obj_delete(binding->overlayContainer);
                        binding->overlayContainer = nullptr;
                    }
                    lv_obj_t* holder = lv_obj_create(obj);
                    lv_obj_set_layout(holder, LV_LAYOUT_FLEX);
                    lv_obj_set_flex_flow(holder, LV_FLEX_FLOW_COLUMN);
                    lv_obj_set_size(holder, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
                    lv_obj_set_style_bg_opa(holder, LV_OPA_TRANSP, LV_PART_MAIN);
                    lv_obj_set_style_border_width(holder, 0, LV_PART_MAIN);
                    lv_obj_set_style_pad_all(holder, 0, LV_PART_MAIN);
                    lv_obj_set_scrollable(holder, false);
                    if (binding != nullptr) {
                        binding->overlayContainer = holder;
                    }
                    for (bridge::NodeId cid : slotChild->childIds) {
                        (void)buildSubtreeIterative(lookup, cid, holder);
                    }
                }
            }
        }
    }
}

} // namespace fyre::lvgl
