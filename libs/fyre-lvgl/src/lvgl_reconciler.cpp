#include "lvgl_reconciler_internal.h"

#include "fyre/lvgl/safe_attributes.h"

extern "C" {
unsigned lodepng_encode32(
    unsigned char** out,
    size_t* outsize,
    const unsigned char* image,
    unsigned w,
    unsigned h);
}

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace fyre::lvgl {

using namespace reconciler_detail;

namespace {

std::string jsonEscape(std::string_view s) {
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
            if (c < 0x20u) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

lv_dir_t parseTileDir(std::optional<std::string_view> dirAttr) noexcept {
    if (!dirAttr.has_value()) return LV_DIR_ALL;
    const std::string_view d = *dirAttr;
    if (d == "hor" || d == "horizontal") return LV_DIR_HOR;
    if (d == "ver" || d == "vertical") return LV_DIR_VER;
    if (d == "left") return LV_DIR_LEFT;
    if (d == "right") return LV_DIR_RIGHT;
    if (d == "top") return LV_DIR_TOP;
    if (d == "bottom") return LV_DIR_BOTTOM;
    if (d == "none") return LV_DIR_NONE;
    return LV_DIR_ALL;
}

bridge::FontStyle parseFontStyleAttr(std::optional<std::string_view> s) noexcept {
    if (!s.has_value()) return bridge::FontStyle::Normal;
    if (*s == "italic") return bridge::FontStyle::Italic;
    if (*s == "oblique") return bridge::FontStyle::Oblique;
    return bridge::FontStyle::Normal;
}

bridge::FontDisplay parseFontDisplayAttr(std::optional<std::string_view> s) noexcept {
    if (!s.has_value()) return bridge::FontDisplay::Swap;
    if (*s == "auto") return bridge::FontDisplay::Auto;
    if (*s == "block") return bridge::FontDisplay::Block;
    if (*s == "fallback") return bridge::FontDisplay::Fallback;
    if (*s == "optional") return bridge::FontDisplay::Optional;
    return bridge::FontDisplay::Swap;
}

std::string collectTextFromLookup(
    const FyreNode& node,
    const std::function<const FyreNode*(bridge::NodeId)>& lookup) {
    if (node.kind == bridge::NodeKind::Text) {
        return node.textValue;
    }
    if (const auto txtAttr = node.attribute("text"); txtAttr.has_value()) {
        return std::string(*txtAttr);
    }
    if (const auto titleAttr = node.attribute("title"); titleAttr.has_value()
        && (node.tagName == "Button" || node.tagName == "Link" || node.tagName == "NavigationLink"
            || node.tagName == "Badge" || node.tagName == "ListItem" || node.tagName == "ContentUnavailableView")) {
        return std::string(*titleAttr);
    }
    std::string out;
    std::vector<bridge::NodeId> stack;
    for (size_t i = node.childIds.size(); i > 0; --i) {
        stack.push_back(node.childIds[i - 1]);
    }
    while (!stack.empty()) {
        const bridge::NodeId cid = stack.back();
        stack.pop_back();
        const FyreNode* child = lookup(cid);
        if (child == nullptr) continue;
        if (child->kind == bridge::NodeKind::Text) {
            out += child->textValue;
        } else if (child->kind == bridge::NodeKind::Element || child->kind == bridge::NodeKind::DocumentFragment) {
            if (!child->attribute("template").has_value()) {
                for (size_t i = child->childIds.size(); i > 0; --i) {
                    stack.push_back(child->childIds[i - 1]);
                }
            }
        }
    }
    return out;
}

bool hasNonTemplateElementChildren(
    const FyreNode& node,
    const std::function<const FyreNode*(bridge::NodeId)>& lookup) {
    for (bridge::NodeId cid : node.childIds) {
        const FyreNode* ch = lookup(cid);
        if (ch != nullptr && ch->kind == bridge::NodeKind::Element && !ch->attribute("template").has_value()) {
            return true;
        }
    }
    return false;
}

lv_obj_t* findOrCreateInnerLabel(lv_obj_t* parent, uint32_t defaultRgb) {
    const uint32_t cnt = lv_obj_get_child_count(parent);
    for (uint32_t i = 0; i < cnt; ++i) {
        lv_obj_t* child = lv_obj_get_child(parent, static_cast<int32_t>(i));
        if (lv_obj_check_type(child, &lv_label_class) && lv_obj_get_user_data(child) == nullptr) {
            lv_obj_set_style_text_color(child, lv_color_hex(defaultRgb), LV_PART_MAIN);
            return child;
        }
    }
    lv_obj_t* lbl = lv_label_create(parent);
    lv_obj_set_style_text_color(lbl, lv_color_hex(defaultRgb), LV_PART_MAIN);
    lv_obj_center(lbl);
    return lbl;
}

std::vector<std::string> splitCsv(std::string_view s, char delim) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= s.size()) {
        const size_t next = s.find(delim, pos);
        std::string_view part = (next == std::string_view::npos) ? s.substr(pos) : s.substr(pos, next - pos);
        while (!part.empty() && std::isspace(static_cast<unsigned char>(part.front()))) part.remove_prefix(1);
        while (!part.empty() && std::isspace(static_cast<unsigned char>(part.back()))) part.remove_suffix(1);
        if (!part.empty()) {
            out.emplace_back(part);
        }
        if (next == std::string_view::npos) break;
        pos = next + 1;
    }
    return out;
}

bool isPureTextLeaf(std::string_view tag) {
    return tag == "Label" || tag == "Text" || tag == "Heading" || tag == "Title" || tag == "Checkbox";
}

bool isButtonLikeCarrier(std::string_view tag) {
    return tag == "Button" || tag == "Link" || tag == "NavigationLink" || tag == "Badge";
}

bool isFocusableControl(std::string_view tag) {
    return tag == "Button" || tag == "ImageButton" || tag == "Switch" || tag == "Checkbox"
        || tag == "Slider" || tag == "Arc" || tag == "Roller" || tag == "Dropdown"
        || tag == "Spinbox" || tag == "TextArea" || tag == "TextField"
        || tag == "Link" || tag == "NavigationLink" || tag == "ListItem";
}

bool shouldScaleFloatRange(double lo, double hi, double val, std::optional<std::string_view> stepAttr) {
    const double span = std::abs(hi - lo);
    if (span > 0.0 && span <= 10.0) {
        return true;
    }
    auto hasFrac = [](double x) { return std::abs(x - std::round(x)) > 1e-6; };
    if (hasFrac(lo) || hasFrac(hi) || hasFrac(val)) {
        return true;
    }
    if (stepAttr.has_value() && stepAttr->find('.') != std::string_view::npos) {
        return true;
    }
    return false;
}

bool parseIsoDate(std::string_view s, uint32_t& y, uint32_t& m, uint32_t& d) {
    unsigned yy = 0, mm = 0, dd = 0;
    std::string buf(s);
    if (std::sscanf(buf.c_str(), "%u-%u-%u", &yy, &mm, &dd) == 3
        && yy >= 1970 && yy <= 2200 && mm >= 1 && mm <= 12 && dd >= 1 && dd <= 31) {
        y = yy;
        m = mm;
        d = dd;
        return true;
    }
    return false;
}

void arcPulseAnimExecCb(void* var, int32_t v) {
    auto* obj = static_cast<lv_obj_t*>(var);
    if (obj != nullptr) {
        lv_arc_set_value(obj, v);
    }
}

void rectTranslateAnimExecCb(void* var, int32_t v) {
    auto* obj = static_cast<lv_obj_t*>(var);
    if (obj != nullptr) {
        lv_obj_set_style_translate_x(obj, v, LV_PART_MAIN);
    }
}

void drawTelemetryCanvas(lv_obj_t* canvas, uint32_t w, uint32_t h, uint32_t bgArgb, bool darkMode) {
    lv_canvas_fill_bg(canvas, argbToLvColor(bgArgb), alphaToLvOpa(bgArgb));

    lv_layer_t layer;
    lv_canvas_init_layer(canvas, &layer);

    // Subtle background grid lines
    lv_draw_line_dsc_t gridDsc;
    lv_draw_line_dsc_init(&gridDsc);
    gridDsc.color = lv_color_hex(darkMode ? 0x1E293B : 0xCBD5E1);
    gridDsc.width = 1;
    gridDsc.opa = LV_OPA_80;
    for (uint32_t gy = h / 4; gy < h; gy += std::max<uint32_t>(12u, h / 4)) {
        gridDsc.p1.x = 0;
        gridDsc.p1.y = static_cast<lv_value_precise_t>(gy);
        gridDsc.p2.x = static_cast<lv_value_precise_t>(w);
        gridDsc.p2.y = static_cast<lv_value_precise_t>(gy);
        lv_draw_line(&layer, &gridDsc);
    }
    for (uint32_t gx = w / 6; gx < w; gx += std::max<uint32_t>(24u, w / 6)) {
        gridDsc.p1.x = static_cast<lv_value_precise_t>(gx);
        gridDsc.p1.y = 0;
        gridDsc.p2.x = static_cast<lv_value_precise_t>(gx);
        gridDsc.p2.y = static_cast<lv_value_precise_t>(h);
        lv_draw_line(&layer, &gridDsc);
    }

    // Crisp multi-segment telemetry sine waveform
    lv_draw_line_dsc_t waveDsc;
    lv_draw_line_dsc_init(&waveDsc);
    waveDsc.color = lv_color_hex(darkMode ? 0x38BDF8 : 0x0284C7);
    waveDsc.width = 3;
    waveDsc.round_start = 1;
    waveDsc.round_end = 1;

    constexpr int kSteps = 24;
    auto waveY = [&](int idx) -> float {
        const float t = static_cast<float>(idx) / static_cast<float>(kSteps);
        const float norm = 0.5f + 0.34f * std::sin(t * 6.28318f * 1.5f) + 0.10f * std::cos(t * 6.28318f * 3.0f);
        return std::clamp(norm * static_cast<float>(h - 10) + 5.0f, 4.0f, static_cast<float>(h - 4));
    };

    for (int i = 0; i < kSteps; ++i) {
        const float x0 = static_cast<float>(i) * static_cast<float>(w - 12) / static_cast<float>(kSteps) + 6.0f;
        const float x1 = static_cast<float>(i + 1) * static_cast<float>(w - 12) / static_cast<float>(kSteps) + 6.0f;
        waveDsc.p1.x = x0;
        waveDsc.p1.y = waveY(i);
        waveDsc.p2.x = x1;
        waveDsc.p2.y = waveY(i + 1);
        lv_draw_line(&layer, &waveDsc);
    }

    // Accent sample dots along the waveform
    lv_draw_rect_dsc_t dotDsc;
    lv_draw_rect_dsc_init(&dotDsc);
    dotDsc.bg_color = lv_color_hex(0x22C55E);
    dotDsc.bg_opa = LV_OPA_COVER;
    dotDsc.radius = LV_RADIUS_CIRCLE;
    for (int i = 0; i <= kSteps; i += 4) {
        const int32_t cx = static_cast<int32_t>(
            std::lround(static_cast<float>(i) * static_cast<float>(w - 12) / static_cast<float>(kSteps) + 6.0f));
        const int32_t cy = static_cast<int32_t>(std::lround(waveY(i)));
        lv_area_t dotArea{cx - 3, cy - 3, cx + 3, cy + 3};
        lv_draw_rect(&layer, &dotDsc, &dotArea);
    }

    // Crisp outer border
    lv_draw_rect_dsc_t borderDsc;
    lv_draw_rect_dsc_init(&borderDsc);
    borderDsc.bg_opa = LV_OPA_TRANSP;
    borderDsc.border_color = lv_color_hex(darkMode ? 0x38BDF8 : 0x0284C7);
    borderDsc.border_width = 1;
    borderDsc.radius = 8;
    lv_area_t fullArea{0, 0, static_cast<int32_t>(w) - 1, static_cast<int32_t>(h) - 1};
    lv_draw_rect(&layer, &borderDsc, &fullArea);

    lv_canvas_finish_layer(canvas, &layer);
}

std::string collectSubtreeText(const bridge::SubtreeNode& node) {
    if (node.kind == bridge::NodeKind::Text) {
        return node.textValue;
    }
    if (const auto t = node.attribute("text"); t.has_value()) {
        return std::string(*t);
    }
    if (const auto title = node.attribute("title"); title.has_value()
        && (node.tagName == "Button" || node.tagName == "Link" || node.tagName == "NavigationLink" || node.tagName == "Badge")) {
        return std::string(*title);
    }
    std::string out;
    for (const auto& c : node.children) {
        if (c.kind == bridge::NodeKind::Text) {
            out += c.textValue;
        } else if (c.kind == bridge::NodeKind::Element) {
            out += collectSubtreeText(c);
        }
    }
    return out;
}

} // namespace

LvglReconciler::LvglReconciler(
    const FyreElementRegistry& registry,
    ModifierParser& modifierParser,
    FyreFontRegistry& fontRegistry,
    FyreImageLoader& imageLoader,
    FyreDiagnostics& diagnostics)
    : m_registry(registry)
    , m_modifierParser(modifierParser)
    , m_fontRegistry(fontRegistry)
    , m_imageLoader(imageLoader)
    , m_diagnostics(diagnostics) {}

LvglReconciler::~LvglReconciler() {
    if (m_aliveToken) {
        *m_aliveToken = false;
    }
    unmount();
}

void LvglReconciler::mount(lv_obj_t* container, lv_group_t* focusGroup) {
    if (m_container != container) {
        clearMountedTree();
    }
    m_container = container;
    m_focusGroup = focusGroup;
}

void LvglReconciler::unmount() {
    clearMountedTree();
    m_container = nullptr;
    m_focusGroup = nullptr;
}

void LvglReconciler::setCallbacks(ReconcilerCallbacks callbacks) {
    m_callbacks = std::move(callbacks);
}

void LvglReconciler::setReducedMotion(bool reduced) {
    m_reducedMotion = reduced;
    if (!lv_is_initialized()) {
        return;
    }
    for (const auto& [nid, obj] : m_widgets) {
        if (obj == nullptr) continue;
        const auto bit = m_bindings.find(nid);
        NodeBinding* b = (bit != m_bindings.end()) ? bit->second : nullptr;
        if (b != nullptr && (b->tagName == "Spinner" || b->animateEnabled)) {
            syncSpinnerAndMotionState(obj, nullptr, b);
        }
    }
}

void LvglReconciler::setDarkMode(bool darkMode) {
    m_darkMode = darkMode;
}

void LvglReconciler::syncSpinnerAndMotionState(lv_obj_t* obj, const FyreNode* node, NodeBinding* binding) {
    if (obj == nullptr || !lv_is_initialized()) {
        return;
    }
    const std::string_view tag = (node != nullptr)
        ? std::string_view(node->tagName)
        : (binding != nullptr ? std::string_view(binding->tagName) : std::string_view{});

    if (tag == "Spinner") {
        uint32_t dur = (binding != nullptr) ? binding->spinnerDurationMs : 1000u;
        uint32_t sweep = (binding != nullptr) ? binding->spinnerArcLength : 200u;
        if (node != nullptr) {
            if (const auto t = node->attribute("animTime"); t.has_value()) {
                dur = static_cast<uint32_t>(SafeAttributes::parseInt(t, 1000, 100, 10000, &m_diagnostics));
            }
            if (const auto a = node->attribute("arcLength"); a.has_value()) {
                sweep = static_cast<uint32_t>(SafeAttributes::parseInt(a, 200, 15, 340, &m_diagnostics));
            }
            if (binding != nullptr) {
                binding->spinnerDurationMs = dur;
                binding->spinnerArcLength = sweep;
            }
        }
        if (m_reducedMotion) {
            lv_anim_delete(obj, nullptr);
            lv_arc_set_angles(obj, 0, 120);
        } else {
            lv_spinner_set_anim_params(obj, dur, sweep);
        }
        return;
    }

    const bool animate = (binding != nullptr && binding->animateEnabled);
    if (tag == "Arc" && animate) {
        lv_anim_delete(obj, arcPulseAnimExecCb);
        if (!m_reducedMotion) {
            const int32_t minV = lv_arc_get_min_value(obj);
            const int32_t maxV = lv_arc_get_max_value(obj);
            const int32_t lo = minV + (maxV - minV) / 5;
            const int32_t hi = minV + ((maxV - minV) * 9) / 10;
            lv_anim_t a;
            lv_anim_init(&a);
            lv_anim_set_var(&a, obj);
            lv_anim_set_exec_cb(&a, arcPulseAnimExecCb);
            lv_anim_set_values(&a, lo, hi);
            lv_anim_set_duration(&a, 1400);
            lv_anim_set_reverse_duration(&a, 1400);
            lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
            lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
            lv_anim_start(&a);
        }
    } else if (tag == "RoundedRectangle" && animate) {
        lv_anim_delete(obj, rectTranslateAnimExecCb);
        if (m_reducedMotion) {
            lv_obj_set_style_translate_x(obj, 0, LV_PART_MAIN);
        } else {
            lv_anim_t a;
            lv_anim_init(&a);
            lv_anim_set_var(&a, obj);
            lv_anim_set_exec_cb(&a, rectTranslateAnimExecCb);
            lv_anim_set_values(&a, 0, 48);
            lv_anim_set_duration(&a, 1100);
            lv_anim_set_reverse_duration(&a, 1100);
            lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
            lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
            lv_anim_start(&a);
        }
    }
}

void LvglReconciler::applyWidgetThemeDefaults(std::string_view tag, lv_obj_t* obj, bool dark) {
    if (obj == nullptr) return;
    if (tag == "Card") {
        lv_obj_set_style_bg_color(obj, lv_color_hex(dark ? 0x161F30 : 0xFFFFFF), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(obj, lv_color_hex(dark ? 0x283548 : 0xCBD5E1), LV_PART_MAIN);
        lv_obj_set_style_radius(obj, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_all(obj, 14, LV_PART_MAIN);
    } else if (tag == "GroupBox") {
        lv_obj_set_style_bg_color(obj, lv_color_hex(dark ? 0x111827 : 0xF8FAFC), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(obj, lv_color_hex(dark ? 0x334155 : 0xCBD5E1), LV_PART_MAIN);
        lv_obj_set_style_radius(obj, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_all(obj, 12, LV_PART_MAIN);
    } else if (tag == "ListItem") {
        lv_obj_set_style_bg_color(obj, lv_color_hex(dark ? 0x1E293B : 0xF1F5F9), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(obj, lv_color_hex(dark ? 0x283548 : 0xCBD5E1), LV_PART_MAIN);
        lv_obj_set_style_radius(obj, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_all(obj, 10, LV_PART_MAIN);
    } else if (tag == "Divider") {
        lv_obj_set_style_bg_color(obj, lv_color_hex(dark ? 0x334155 : 0xCBD5E1), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
    } else if (tag == "Label" || tag == "Text") {
        lv_obj_set_style_text_font(obj, &lv_font_montserrat_16, LV_PART_MAIN);
        lv_obj_set_style_text_color(obj, lv_color_hex(dark ? 0xE2E8F0 : 0x1E293B), LV_PART_MAIN);
    } else if (tag == "Heading") {
        lv_obj_set_style_text_color(obj, lv_color_hex(dark ? 0xF8FAFC : 0x0F172A), LV_PART_MAIN);
        lv_obj_set_style_text_font(obj, &lv_font_montserrat_22, LV_PART_MAIN);
    } else if (tag == "Title") {
        lv_obj_set_style_text_color(obj, lv_color_hex(dark ? 0xF8FAFC : 0x0F172A), LV_PART_MAIN);
        lv_obj_set_style_text_font(obj, &lv_font_montserrat_28, LV_PART_MAIN);
    } else if (tag == "Checkbox") {
        lv_obj_set_style_text_font(obj, &lv_font_montserrat_16, LV_PART_MAIN);
        lv_obj_set_style_text_color(obj, lv_color_hex(dark ? 0xE2E8F0 : 0x1E293B), LV_PART_MAIN);
    } else if (tag == "Button") {
        lv_obj_set_style_bg_color(obj, lv_color_hex(0x2563EB), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(obj, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(obj, 14, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(obj, 8, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(obj, 0, LV_PART_MAIN);
    } else if (tag == "Badge") {
        lv_obj_set_style_bg_color(obj, lv_color_hex(0x0EA5E9), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(obj, 999, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(obj, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(obj, 4, LV_PART_MAIN);
    } else if (tag == "Modal") {
        lv_obj_set_style_bg_color(obj, lv_color_hex(dark ? 0x0F172A : 0xFFFFFF), LV_PART_MAIN);
        lv_obj_set_style_border_color(obj, lv_color_hex(dark ? 0x38BDF8 : 0x0284C7), LV_PART_MAIN);
    } else if (tag == "Dialog") {
        lv_obj_set_style_bg_color(obj, lv_color_hex(dark ? 0x1E293B : 0xFFFFFF), LV_PART_MAIN);
        lv_obj_set_style_border_color(obj, lv_color_hex(dark ? 0x475569 : 0x94A3B8), LV_PART_MAIN);
    } else if (tag == "Rectangle") {
        lv_obj_set_style_bg_color(obj, lv_color_hex(0x38BDF8), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
    } else if (tag == "RoundedRectangle") {
        lv_obj_set_style_bg_color(obj, lv_color_hex(0x6366F1), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
    } else if (tag == "Circle") {
        lv_obj_set_style_bg_color(obj, lv_color_hex(0x22C55E), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
    } else if (tag == "Capsule") {
        lv_obj_set_style_bg_color(obj, lv_color_hex(0xF97316), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
    }
}

void LvglReconciler::clearMountedTree() {
    m_clearing = true;
    const bool prevFocus = m_suppressFocusCallbacks;
    const bool prevCtrl = m_suppressControlCallbacks;
    m_suppressFocusCallbacks = true;
    m_suppressControlCallbacks = true;

    if (m_container != nullptr && lv_is_initialized()) {
        // Delete only direct children owned by this reconciler, re-scanning after each delete
        // because LVGL widgets like `lv_dropdown` attach auxiliary popups (`lv_dropdown-list`)
        // to the active screen and destroy them automatically when their owner is deleted.
        while (true) {
            lv_obj_t* victim = nullptr;
            const uint32_t cnt = lv_obj_get_child_count(m_container);
            for (uint32_t i = 0; i < cnt; ++i) {
                lv_obj_t* ch = lv_obj_get_child(m_container, static_cast<int32_t>(i));
                if (ch == nullptr || lv_obj_is_floating(ch)) {
                    continue;
                }
                void* ud = lv_obj_get_user_data(ch);
                bool owned = false;
                if (ud != nullptr) {
                    for (const auto& [nid, b] : m_bindings) {
                        (void)nid;
                        if (b == ud) {
                            owned = true;
                            break;
                        }
                    }
                }
                if (owned) {
                    victim = ch;
                    break;
                }
            }
            if (victim == nullptr) {
                break;
            }
            lv_obj_delete(victim);
        }
    }
    for (auto& [nid, binding] : m_bindings) {
        (void)nid;
        delete binding;
    }
    m_bindings.clear();
    m_widgets.clear();
    m_ariaMap.clear();
    m_imageResources.clear();
    m_linePoints.clear();
    m_canvasResources.clear();
    m_gridResources.clear();

    m_suppressFocusCallbacks = prevFocus;
    m_suppressControlCallbacks = prevCtrl;
    m_clearing = false;
}

void LvglReconciler::onObjectDeleted(bridge::NodeId nodeId, NodeBinding* binding) {
    if (m_clearing) {
        return;
    }
    const auto it = m_bindings.find(nodeId);
    if (it != m_bindings.end() && it->second == binding) {
        m_widgets.erase(nodeId);
        m_ariaMap.erase(nodeId);
        m_imageResources.erase(nodeId);
        m_linePoints.erase(nodeId);
        m_canvasResources.erase(nodeId);
        m_gridResources.erase(nodeId);
        m_bindings.erase(it);
    }
    delete binding;
}

void LvglReconciler::dispatchOrSuppressInput(
    const bridge::InputEvent& ev,
    bridge::NodeId nodeId,
    std::string_view tag) {
    if (m_isFrozenSnapshot) {
        m_diagnostics.emit(
            DiagnosticSeverity::Info,
            DiagnosticCategory::Event,
            DiagCode::kEvtSuppressed,
            "Suppressed interactive input event from frozen navigation snapshot",
            "<" + std::string(tag) + "#" + std::to_string(nodeId) + ">");
        return;
    }
    if (const auto ariaIt = m_ariaMap.find(nodeId); ariaIt != m_ariaMap.end() && ariaIt->second.disabled) {
        m_diagnostics.emit(
            DiagnosticSeverity::Info,
            DiagnosticCategory::Event,
            DiagCode::kEvtSuppressed,
            "Suppressed interactive input event on disabled node",
            "<" + std::string(tag) + "#" + std::to_string(nodeId) + ">");
        return;
    }
    if (m_callbacks.onInputEvent) {
        m_callbacks.onInputEvent(ev);
    }
}

lv_obj_t* LvglReconciler::createWidgetForNode(
    const FyreNode& node,
    lv_obj_t* parentObj,
    bool& outTransparentWrapper) {
    outTransparentWrapper = false;
    lv_obj_t* obj = nullptr;

    if (node.kind == bridge::NodeKind::Document || node.kind == bridge::NodeKind::DocumentFragment) {
        outTransparentWrapper = true;
        obj = lv_obj_create(parentObj);
        lv_obj_set_layout(obj, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(obj, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_row(obj, 8, LV_PART_MAIN);
        lv_obj_set_scrollable(obj, false);
    } else if (node.kind == bridge::NodeKind::Text) {
        return nullptr; // Text nodes are folded into their parent Label/Button/Text widget
    } else if (node.kind != bridge::NodeKind::Element) {
        return nullptr;
    } else if (node.tagName == "head" || node.tagName == "title" || node.tagName == "link"
               || node.tagName == "style" || node.tagName == "meta" || node.tagName == "script") {
        return nullptr;
    } else if (node.tagName == "vml" || node.tagName == "body") {
        outTransparentWrapper = true;
        obj = lv_obj_create(parentObj);
        lv_obj_set_layout(obj, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(obj, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_row(obj, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(obj, false);
    } else if (node.attribute("template").has_value()) {
        return nullptr;
    } else {
        const std::string summary = "<" + node.tagName + "#" + std::to_string(node.id) + ">";
        const ViewBuilderFn* builder = m_registry.lookupView(node.tagName);
        if (builder == nullptr) {
            if (const auto suggestion = m_registry.suggestTagName(node.tagName); suggestion.has_value()) {
                m_diagnostics.emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::Tag,
                    DiagCode::kTagCaseMismatch,
                    "Unknown tag <" + node.tagName + "> (case mismatch)",
                    summary,
                    "Did you mean <" + *suggestion + ">?");
            } else {
                m_diagnostics.emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::Tag,
                    DiagCode::kTagUnknown,
                    "Unregistered VML tag <" + node.tagName + ">; rendering children transparently",
                    summary);
            }
            outTransparentWrapper = true;
            obj = lv_obj_create(parentObj);
            lv_obj_set_layout(obj, LV_LAYOUT_FLEX);
            lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_size(obj, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
            lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
            lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
            lv_obj_set_scrollable(obj, false);
        } else {
            ViewBuildContext ctx{&node, parentObj, &m_diagnostics, m_isFrozenSnapshot, m_darkMode};
            obj = (*builder)(ctx);
            if (obj == nullptr) {
                obj = lv_obj_create(parentObj);
            }
        }
    }

    // If a stale binding existed for this NodeId (e.g. from slot rebuild), clean it safely.
    if (const auto prevIt = m_widgets.find(node.id); prevIt != m_widgets.end() && prevIt->second != nullptr) {
        lv_obj_t* oldObj = prevIt->second;
        m_widgets.erase(prevIt);
        lv_obj_delete(oldObj);
    }

    auto* binding = new NodeBinding{};
    binding->reconciler = this;
    binding->nodeId = node.id;
    binding->tagName = node.tagName.empty() ? "Document" : node.tagName;
    lv_obj_set_user_data(obj, binding);
    m_widgets[node.id] = obj;
    m_bindings[node.id] = binding;

    // Guaranteed cleanup hook so LVGL object destruction never leaves stale pointers!
    lv_obj_add_event_cb(
        obj,
        [](lv_event_t* e) {
            auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
            if (b != nullptr && b->reconciler != nullptr) {
                b->reconciler->onObjectDeleted(b->nodeId, b);
            }
        },
        LV_EVENT_DELETE,
        binding);

    if (outTransparentWrapper) {
        return obj;
    }

    // Spinbox composite wrapper: child(0)='-', child(1)=lv_spinbox, child(2)='+'
    if (node.tagName == "Spinbox" && lv_obj_get_child_count(obj) >= 3) {
        lv_obj_t* decBtn = lv_obj_get_child(obj, 0);
        lv_obj_t* sb = lv_obj_get_child(obj, 1);
        lv_obj_t* incBtn = lv_obj_get_child(obj, 2);
        binding->innerControl = sb;

        if (m_focusGroup != nullptr && sb != nullptr) {
            lv_group_add_obj(m_focusGroup, sb);
        }
        if (decBtn != nullptr && sb != nullptr) {
            lv_obj_add_event_cb(
                decBtn,
                [](lv_event_t* e) {
                    auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                    if (b == nullptr || b->innerControl == nullptr) return;
                    lv_spinbox_decrement(b->innerControl);
                },
                LV_EVENT_CLICKED,
                binding);
        }
        if (incBtn != nullptr && sb != nullptr) {
            lv_obj_add_event_cb(
                incBtn,
                [](lv_event_t* e) {
                    auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                    if (b == nullptr || b->innerControl == nullptr) return;
                    lv_spinbox_increment(b->innerControl);
                },
                LV_EVENT_CLICKED,
                binding);
        }
        if (sb != nullptr) {
            lv_obj_add_event_cb(
                sb,
                [](lv_event_t* e) {
                    auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                    if (b == nullptr || b->reconciler == nullptr || b->reconciler->m_suppressControlCallbacks) return;
                    lv_obj_t* target = lv_event_get_target_obj(e);
                    const double val = static_cast<double>(lv_spinbox_get_value(target));
                    b->reconciler->dispatchOrSuppressInput(
                        bridge::InputEvent::editControl(b->nodeId, bridge::ControlState::numeric(val)),
                        b->nodeId,
                        b->tagName);
                },
                LV_EVENT_VALUE_CHANGED,
                binding);
            lv_obj_add_event_cb(
                sb,
                [](lv_event_t* e) {
                    auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                    if (b == nullptr || b->reconciler == nullptr || b->reconciler->m_suppressFocusCallbacks) return;
                    b->reconciler->dispatchOrSuppressInput(
                        bridge::InputEvent::focusEvent(b->nodeId), b->nodeId, b->tagName);
                },
                LV_EVENT_FOCUSED,
                binding);
        }
        return obj;
    }

    // Focus group wiring (`SPEC.md` §10.4)
    if (m_focusGroup != nullptr && isFocusableControl(node.tagName)) {
        lv_group_add_obj(m_focusGroup, obj);
    }

    // Wire interactive LVGL events -> FyreInputEvent
    if (node.tagName == "Button" || node.tagName == "ImageButton"
        || node.tagName == "Link" || node.tagName == "NavigationLink"
        || node.tagName == "ListItem") {
        lv_obj_add_event_cb(
            obj,
            [](lv_event_t* e) {
                auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                if (b == nullptr || b->reconciler == nullptr) return;
                b->reconciler->dispatchOrSuppressInput(
                    bridge::InputEvent::activate(b->nodeId), b->nodeId, b->tagName);
            },
            LV_EVENT_CLICKED,
            binding);
    } else if (node.tagName == "Switch" || node.tagName == "Checkbox") {
        lv_obj_add_event_cb(
            obj,
            [](lv_event_t* e) {
                auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                if (b == nullptr || b->reconciler == nullptr || b->reconciler->m_suppressControlCallbacks) return;
                lv_obj_t* target = lv_event_get_target_obj(e);
                const bool checked = lv_obj_has_state(target, LV_STATE_CHECKED);
                b->reconciler->dispatchOrSuppressInput(
                    bridge::InputEvent::editControl(b->nodeId, bridge::ControlState::checked(checked)),
                    b->nodeId,
                    b->tagName);
            },
            LV_EVENT_VALUE_CHANGED,
            binding);
    } else if (node.tagName == "Slider" || node.tagName == "Arc") {
        lv_obj_add_event_cb(
            obj,
            [](lv_event_t* e) {
                auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                if (b == nullptr || b->reconciler == nullptr || b->reconciler->m_suppressControlCallbacks) return;
                lv_obj_t* target = lv_event_get_target_obj(e);
                const double raw = (b->tagName == "Slider")
                    ? static_cast<double>(lv_slider_get_value(target))
                    : static_cast<double>(lv_arc_get_value(target));
                const double scale = (b->valueScale > 0.0) ? b->valueScale : 1.0;
                b->reconciler->dispatchOrSuppressInput(
                    bridge::InputEvent::editControl(b->nodeId, bridge::ControlState::numeric(raw / scale)),
                    b->nodeId,
                    b->tagName);
            },
            LV_EVENT_VALUE_CHANGED,
            binding);
    } else if (node.tagName == "TextArea" || node.tagName == "TextField") {
        lv_obj_add_event_cb(
            obj,
            [](lv_event_t* e) {
                auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                if (b == nullptr || b->reconciler == nullptr || b->reconciler->m_suppressControlCallbacks) return;
                lv_obj_t* target = lv_event_get_target_obj(e);
                const char* txt = lv_textarea_get_text(target);
                b->reconciler->dispatchOrSuppressInput(
                    bridge::InputEvent::editControl(
                        b->nodeId, bridge::ControlState::text(txt != nullptr ? std::string(txt) : std::string{})),
                    b->nodeId,
                    b->tagName);
            },
            LV_EVENT_VALUE_CHANGED,
            binding);
    } else if (node.tagName == "Dropdown" || node.tagName == "Roller") {
        lv_obj_add_event_cb(
            obj,
            [](lv_event_t* e) {
                auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                if (b == nullptr || b->reconciler == nullptr || b->reconciler->m_suppressControlCallbacks) return;
                lv_obj_t* target = lv_event_get_target_obj(e);
                char buf[128] = {0};
                if (b->tagName == "Dropdown") {
                    lv_dropdown_get_selected_str(target, buf, sizeof(buf));
                } else {
                    lv_roller_get_selected_str(target, buf, sizeof(buf));
                }
                b->reconciler->dispatchOrSuppressInput(
                    bridge::InputEvent::editControl(
                        b->nodeId, bridge::ControlState::selection({std::string(buf)})),
                    b->nodeId,
                    b->tagName);
            },
            LV_EVENT_VALUE_CHANGED,
            binding);
    } else if (node.tagName == "Calendar") {
        lv_obj_add_event_cb(
            obj,
            [](lv_event_t* e) {
                auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                if (b == nullptr || b->reconciler == nullptr || b->reconciler->m_suppressControlCallbacks) return;
                lv_obj_t* cal = lv_event_get_current_target_obj(e);
                lv_calendar_date_t d{};
                if (lv_calendar_get_pressed_date(cal, &d) == LV_RESULT_OK) {
                    b->highlightedDate = d;
                    b->hasHighlightedDate = true;
                    lv_calendar_set_highlighted_dates(cal, &b->highlightedDate, 1);
                    char iso[32];
                    std::snprintf(
                        iso,
                        sizeof(iso),
                        "%04u-%02u-%02u",
                        static_cast<unsigned>(d.year),
                        static_cast<unsigned>(d.month),
                        static_cast<unsigned>(d.day));
                    b->reconciler->dispatchOrSuppressInput(
                        bridge::InputEvent::editControl(b->nodeId, bridge::ControlState::date(iso)),
                        b->nodeId,
                        b->tagName);
                }
            },
            LV_EVENT_VALUE_CHANGED,
            binding);
    } else if (node.tagName == "TabView") {
        lv_obj_add_event_cb(
            obj,
            [](lv_event_t* e) {
                auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                if (b == nullptr || b->reconciler == nullptr || b->reconciler->m_suppressControlCallbacks) return;
                lv_obj_t* tv = lv_event_get_current_target_obj(e);
                const uint32_t idx = lv_tabview_get_tab_active(tv);
                std::string label = std::to_string(idx);
                if (lv_obj_t* tabBar = lv_tabview_get_tab_bar(tv)) {
                    if (lv_obj_t* btn = lv_obj_get_child(tabBar, static_cast<int32_t>(idx))) {
                        if (lv_obj_t* lbl = lv_obj_get_child_by_type(btn, 0, &lv_label_class)) {
                            if (const char* t = lv_label_get_text(lbl); t != nullptr && t[0] != '\0') {
                                label = t;
                            }
                        }
                    }
                }
                b->reconciler->dispatchOrSuppressInput(
                    bridge::InputEvent::editControl(b->nodeId, bridge::ControlState::selection({label})),
                    b->nodeId,
                    b->tagName);
            },
            LV_EVENT_VALUE_CHANGED,
            binding);
    }

    if (isFocusableControl(node.tagName)) {
        lv_obj_add_event_cb(
            obj,
            [](lv_event_t* e) {
                auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                if (b == nullptr || b->reconciler == nullptr || b->reconciler->m_suppressFocusCallbacks) return;
                lv_obj_t* target = lv_event_get_target_obj(e);
                if (b->tagName == "TextField" || b->tagName == "TextArea") {
                    for (const auto& [nid, kbObj] : b->reconciler->m_widgets) {
                        const auto kbBindIt = b->reconciler->m_bindings.find(nid);
                        if (kbObj != nullptr && kbBindIt != b->reconciler->m_bindings.end()
                            && kbBindIt->second->tagName == "Keyboard") {
                            lv_keyboard_set_textarea(kbObj, target);
                        }
                    }
                }
                b->reconciler->dispatchOrSuppressInput(
                    bridge::InputEvent::focusEvent(b->nodeId), b->nodeId, b->tagName);
            },
            LV_EVENT_FOCUSED,
            binding);
    }

    return obj;
}

void LvglReconciler::syncGridChildrenLayout(const FyreNode& parentNode, lv_obj_t* gridObj) {
    if (gridObj == nullptr) return;
    const auto gIt = m_gridResources.find(parentNode.id);
    if (gIt == m_gridResources.end() || !gIt->second || gIt->second->columns <= 0) {
        return;
    }
    const int32_t cols = gIt->second->columns;
    const uint32_t childCnt = lv_obj_get_child_count(gridObj);
    const int32_t rows = std::max<int32_t>(1, static_cast<int32_t>((childCnt + static_cast<uint32_t>(cols) - 1u) / static_cast<uint32_t>(cols)));

    if (static_cast<int32_t>(gIt->second->rowDsc.size()) != rows + 1) {
        gIt->second->rowDsc.assign(static_cast<size_t>(rows), LV_GRID_CONTENT);
        gIt->second->rowDsc.push_back(LV_GRID_TEMPLATE_LAST);
        lv_obj_set_grid_dsc_array(gridObj, gIt->second->colDsc.data(), gIt->second->rowDsc.data());
    }

    for (uint32_t i = 0; i < childCnt; ++i) {
        lv_obj_t* ch = lv_obj_get_child(gridObj, static_cast<int32_t>(i));
        if (ch == nullptr) continue;
        const int32_t col = static_cast<int32_t>(i) % cols;
        const int32_t row = static_cast<int32_t>(i) / cols;
        lv_obj_set_grid_cell(ch, LV_GRID_ALIGN_STRETCH, col, 1, LV_GRID_ALIGN_START, row, 1);
    }
}

void LvglReconciler::syncKeyboardBindings(const FyreNodeStore* store) {
    if (store == nullptr) return;
    for (const auto& [nid, kbObj] : m_widgets) {
        if (kbObj == nullptr) continue;
        const auto bit = m_bindings.find(nid);
        if (bit == m_bindings.end() || bit->second->tagName != "Keyboard") continue;
        const FyreNode* kbNode = store->findNode(nid);
        if (kbNode == nullptr) continue;

        const auto targetId = kbNode->attribute("targetId");
        lv_obj_t* matchedTa = nullptr;
        for (const auto& [otherId, otherObj] : m_widgets) {
            if (otherObj == nullptr) continue;
            const FyreNode* otherNode = store->findNode(otherId);
            if (otherNode == nullptr) continue;
            if (otherNode->tagName != "TextField" && otherNode->tagName != "TextArea") continue;
            if (targetId.has_value() && !targetId->empty()) {
                if (otherNode->attribute("id") == *targetId) {
                    matchedTa = otherObj;
                    break;
                }
            } else if (matchedTa == nullptr) {
                matchedTa = otherObj;
            }
        }
        if (matchedTa != nullptr) {
            lv_keyboard_set_textarea(kbObj, matchedTa);
        }
    }
}

void LvglReconciler::syncTextContentOnly(
    const FyreNode& node,
    lv_obj_t* obj,
    const std::function<const FyreNode*(bridge::NodeId)>& lookup) {
    if (obj == nullptr || node.kind != bridge::NodeKind::Element) {
        return;
    }
    const std::string& tag = node.tagName;
    if (tag == "Label" || tag == "Text" || tag == "Heading" || tag == "Title") {
        std::string text = collectTextFromLookup(node, lookup);
        if (const auto ctxAttr = node.attribute("context"); ctxAttr.has_value()) {
            text = FyreLifecycleTemplateStore::resolveContextText(*ctxAttr, text, m_lifecycleCtx);
        }
        lv_label_set_text(obj, text.c_str());
    } else if (tag == "Checkbox") {
        const std::string lbl = node.attribute("label").has_value()
            ? std::string(*node.attribute("label"))
            : collectTextFromLookup(node, lookup);
        lv_checkbox_set_text(obj, lbl.c_str());
    } else if ((tag == "Button" || tag == "Link" || tag == "NavigationLink" || tag == "Badge")
               && !hasNonTemplateElementChildren(node, lookup)) {
        const std::string text = collectTextFromLookup(node, lookup);
        if (!text.empty()) {
            const uint32_t cnt = lv_obj_get_child_count(obj);
            for (uint32_t i = 0; i < cnt; ++i) {
                lv_obj_t* child = lv_obj_get_child(obj, static_cast<int32_t>(i));
                if (lv_obj_check_type(child, &lv_label_class) && lv_obj_get_user_data(child) == nullptr) {
                    lv_label_set_text(child, text.c_str());
                    return;
                }
            }
            lv_obj_t* lbl = lv_label_create(obj);
            lv_label_set_text(lbl, text.c_str());
            lv_obj_center(lbl);
        }
    }
}

void LvglReconciler::syncNodePropsAndStyles(
    const FyreNode& node,
    lv_obj_t* obj,
    const std::function<const FyreNode*(bridge::NodeId)>& lookup,
    bool forceStyleResync) {
    if (obj == nullptr || node.kind != bridge::NodeKind::Element) {
        return;
    }

    const auto bindIt = m_bindings.find(node.id);
    NodeBinding* binding = (bindIt != m_bindings.end()) ? bindIt->second : nullptr;

    const uint64_t modGen = m_registry.modifierGeneration();
    const bool needsStyleResync = forceStyleResync
        || binding == nullptr
        || !binding->hasSyncedOnce
        || binding->lastSyncedStyleRevision != node.styleRevision
        || binding->lastSyncedDarkMode != m_darkMode
        || binding->lastSyncedModifierGeneration != modGen;

    // ONLY reset previously applied dynamic local styles when style-relevant state actually changed!
    if (needsStyleResync) {
        resetTrackedLocalStyles(node, obj, binding);
    }
    if (binding != nullptr) {
        binding->hasSyncedOnce = true;
    }

    const std::string summary = "<" + node.tagName + "#" + std::to_string(node.id) + ">";

    // WAI-ARIA 13-attribute sync (`SPEC.md` §10.4)
    const auto* spec = m_registry.lookupSpec(node.tagName);
    const std::string_view defRole = spec != nullptr ? std::string_view(spec->defaultAriaRole) : std::string_view{};
    AriaMetadata aria = AriaMetadata::fromNode(node, defRole, &m_diagnostics);
    m_ariaMap[node.id] = aria;

    if (aria.disabled) {
        lv_obj_add_state(obj, LV_STATE_DISABLED);
        if (binding != nullptr && binding->innerControl != nullptr) {
            lv_obj_add_state(binding->innerControl, LV_STATE_DISABLED);
        }
    } else {
        lv_obj_remove_state(obj, LV_STATE_DISABLED);
        if (binding != nullptr && binding->innerControl != nullptr) {
            lv_obj_remove_state(binding->innerControl, LV_STATE_DISABLED);
        }
    }

    if (SafeAttributes::parsePresenceBool(node.attribute("hidden"), "hidden")) {
        lv_obj_set_hidden(obj, true);
    } else if (node.tagName != "FontFace") {
        lv_obj_set_hidden(obj, false);
    }

    // Interaction state bitmask sync — NEVER strip LV_STATE_FOCUSED on unrelated updates!
    if ((node.interactionStates & bridge::InteractionBits::kChecked) != 0) {
        lv_obj_add_state(obj, LV_STATE_CHECKED);
    }
    if ((node.interactionStates & bridge::InteractionBits::kFocus) != 0) {
        lv_obj_add_state(obj, LV_STATE_FOCUSED);
    }
    if ((node.interactionStates & bridge::InteractionBits::kActive) != 0) {
        lv_obj_add_state(obj, LV_STATE_PRESSED);
    } else {
        lv_obj_remove_state(obj, LV_STATE_PRESSED);
    }

    // Layout spacing attribute on containers
    if (const auto spAttr = node.attribute("spacing"); spAttr.has_value()) {
        const int32_t sp = static_cast<int32_t>(std::lround(
            SafeAttributes::parseNonNegativeExtent(spAttr, 8.0, &m_diagnostics, summary)));
        lv_obj_set_style_pad_row(obj, sp, LV_PART_MAIN);
        lv_obj_set_style_pad_column(obj, sp, LV_PART_MAIN);
        recordLocalStyleProp(binding, LV_STYLE_PAD_ROW, LV_PART_MAIN);
        recordLocalStyleProp(binding, LV_STYLE_PAD_COLUMN, LV_PART_MAIN);
    }

    // Widget-specific property sync
    m_suppressControlCallbacks = true;
    const std::string& tag = node.tagName;
    const bridge::ControlState& effectiveState = node.displayedControlState();

    if (tag == "VStack" || tag == "HStack") {
        if (const auto alignAttr = node.attribute("align"); alignAttr.has_value()) {
            const lv_flex_align_t crossAlign = parseLvFlexAlign(*alignAttr);
            lv_obj_set_flex_align(obj, LV_FLEX_ALIGN_START, crossAlign, crossAlign);
            recordLocalStyleProp(binding, LV_STYLE_FLEX_MAIN_PLACE, LV_PART_MAIN);
            recordLocalStyleProp(binding, LV_STYLE_FLEX_CROSS_PLACE, LV_PART_MAIN);
            recordLocalStyleProp(binding, LV_STYLE_FLEX_TRACK_PLACE, LV_PART_MAIN);
        }
    } else if (tag == "ZStack") {
        if (const auto alignAttr = node.attribute("align"); alignAttr.has_value()) {
            const lv_align_t childAlign = parseLvAlign(*alignAttr);
            const uint32_t cnt = lv_obj_get_child_count(obj);
            for (uint32_t i = 0; i < cnt; ++i) {
                if (lv_obj_t* ch = lv_obj_get_child(obj, static_cast<int32_t>(i))) {
                    lv_obj_set_align(ch, childAlign);
                }
            }
        }
    } else if (tag == "ScrollView") {
        const auto axisAttr = node.attribute("axis");
        if (axisAttr == "horizontal") {
            lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_ROW);
            lv_obj_set_scroll_dir(obj, LV_DIR_HOR);
        } else if (axisAttr == "both") {
            lv_obj_set_scroll_dir(obj, LV_DIR_ALL);
        } else {
            lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_scroll_dir(obj, LV_DIR_VER);
        }
        const bool showInd = SafeAttributes::parseExplicitBool(node.attribute("showsIndicators"), true);
        lv_obj_set_scrollbar_mode(obj, showInd ? LV_SCROLLBAR_MODE_AUTO : LV_SCROLLBAR_MODE_OFF);
    } else if (tag == "Spacer") {
        if (const auto minLen = node.attribute("minLength"); minLen.has_value()) {
            const int32_t px = static_cast<int32_t>(std::lround(
                SafeAttributes::parseNonNegativeExtent(minLen, 8.0, &m_diagnostics, summary)));
            lv_obj_set_style_min_width(obj, px, LV_PART_MAIN);
            lv_obj_set_style_min_height(obj, px, LV_PART_MAIN);
            recordLocalStyleProp(binding, LV_STYLE_MIN_WIDTH, LV_PART_MAIN);
            recordLocalStyleProp(binding, LV_STYLE_MIN_HEIGHT, LV_PART_MAIN);
        }
    } else if (tag == "Divider") {
        if (node.attribute("orientation") == "vertical") {
            lv_obj_set_size(obj, 1, lv_pct(100));
        } else {
            lv_obj_set_size(obj, lv_pct(100), 1);
        }
    } else if (tag == "Label" || tag == "Text" || tag == "Heading" || tag == "Title") {
        std::string text = collectTextFromLookup(node, lookup);
        if (const auto ctxAttr = node.attribute("context"); ctxAttr.has_value()) {
            text = FyreLifecycleTemplateStore::resolveContextText(*ctxAttr, text, m_lifecycleCtx);
        }
        lv_label_set_text(obj, text.c_str());
        if (tag == "Text" && node.attribute("wrap").has_value()) {
            const bool doWrap = SafeAttributes::parseExplicitBool(node.attribute("wrap"), true);
            if (doWrap) {
                lv_label_set_long_mode(obj, LV_LABEL_LONG_WRAP);
                lv_obj_set_width(obj, lv_pct(100));
            } else {
                lv_label_set_long_mode(obj, LV_LABEL_LONG_CLIP);
                lv_obj_set_width(obj, LV_SIZE_CONTENT);
            }
        }
        if (tag == "Heading") {
            const int32_t lvl = SafeAttributes::parseInt(node.attribute("level"), 2, 1, 6, &m_diagnostics, summary);
            const int32_t px = (lvl == 1) ? 28 : (lvl == 2) ? 22 : (lvl == 3) ? 18 : 16;
            lv_obj_set_style_text_font(obj, FyreFontRegistry::builtInFontForSize(px), LV_PART_MAIN);
        }
    } else if (tag == "Button" || tag == "Link" || tag == "NavigationLink" || tag == "Badge") {
        uint32_t labelRgb = 0xFFFFFF;
        if (tag == "Button") {
            const auto variant = node.attribute("variant");
            const auto role = node.attribute("role");
            if (role == "destructive" || variant == "destructive") {
                lv_obj_set_style_bg_color(obj, lv_color_hex(0xDC2626), LV_PART_MAIN);
                lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
                labelRgb = 0xFFFFFF;
            } else if (variant == "outlined" || variant == "bordered") {
                lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
                lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
                lv_obj_set_style_border_color(obj, lv_color_hex(m_darkMode ? 0x38BDF8 : 0x0284C7), LV_PART_MAIN);
                labelRgb = m_darkMode ? 0xE2E8F0 : 0x0F172A;
            } else if (variant == "plain") {
                lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
                lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
                lv_obj_set_style_shadow_width(obj, 0, LV_PART_MAIN);
                labelRgb = m_darkMode ? 0xE2E8F0 : 0x0F172A;
            } else if (variant == "tonal") {
                lv_obj_set_style_bg_color(obj, lv_color_hex(m_darkMode ? 0x1E3A5F : 0xDBEAFE), LV_PART_MAIN);
                lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
                labelRgb = m_darkMode ? 0xF8FAFC : 0x1E3A8A;
            }
        } else if (tag == "Link") {
            labelRgb = m_darkMode ? 0x38BDF8 : 0x0369A1;
        } else if (tag == "Badge") {
            if (const auto col = node.attribute("color"); col.has_value()) {
                if (const auto argb = SafeAttributes::parseColorArgb(*col); argb.has_value()) {
                    lv_obj_set_style_bg_color(obj, argbToLvColor(*argb), LV_PART_MAIN);
                }
            }
            labelRgb = 0xFFFFFF;
        }

        const bool richChildren = hasNonTemplateElementChildren(node, lookup);
        if (richChildren) {
            lv_obj_set_layout(obj, LV_LAYOUT_FLEX);
            lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(obj, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_column(obj, 6, LV_PART_MAIN);
        } else {
            const std::string text = collectTextFromLookup(node, lookup);
            if (!text.empty()) {
                lv_obj_t* lbl = findOrCreateInnerLabel(obj, labelRgb);
                lv_label_set_text(lbl, text.c_str());
                if (tag == "Link") {
                    lv_obj_set_style_text_decor(lbl, LV_TEXT_DECOR_UNDERLINE, LV_PART_MAIN);
                    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, LV_PART_MAIN);
                } else if (tag == "Badge") {
                    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_12, LV_PART_MAIN);
                } else {
                    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_14, LV_PART_MAIN);
                }
            }
        }

        if (tag == "Link" || tag == "NavigationLink") {
            const auto rawHref = node.attribute("href").has_value()
                ? node.attribute("href")
                : node.attribute("destination");
            if (rawHref.has_value()) {
                (void)SafeAttributes::sanitizeUrl(rawHref, bridge::UrlContext::Link, &m_diagnostics, summary);
            }
        }
    } else if (tag == "GroupBox" || tag == "Card") {
        if (const auto titleAttr = node.attribute("title"); titleAttr.has_value() && !titleAttr->empty()) {
            lv_obj_t* headerLbl = nullptr;
            if (lv_obj_get_child_count(obj) > 0) {
                lv_obj_t* c0 = lv_obj_get_child(obj, 0);
                if (lv_obj_check_type(c0, &lv_label_class) && lv_obj_get_user_data(c0) == nullptr) {
                    headerLbl = c0;
                }
            }
            if (headerLbl == nullptr) {
                headerLbl = lv_label_create(obj);
                lv_obj_move_to_index(headerLbl, 0);
            }
            lv_label_set_text(headerLbl, std::string(*titleAttr).c_str());
            lv_obj_set_style_text_font(headerLbl, &lv_font_montserrat_16, LV_PART_MAIN);
            lv_obj_set_style_text_color(headerLbl, lv_color_hex(m_darkMode ? 0x94A3B8 : 0x475569), LV_PART_MAIN);
        }
    } else if (tag == "Section") {
        if (needsStyleResync) {
            if (const FyreNode* hSlot = findTemplateSlotChild(node, "header", lookup)) {
                lv_obj_t* holder = lv_obj_create(obj);
                lv_obj_set_layout(holder, LV_LAYOUT_FLEX);
                lv_obj_set_flex_flow(holder, LV_FLEX_FLOW_COLUMN);
                lv_obj_set_size(holder, lv_pct(100), LV_SIZE_CONTENT);
                lv_obj_set_style_bg_opa(holder, LV_OPA_TRANSP, LV_PART_MAIN);
                lv_obj_set_style_border_width(holder, 0, LV_PART_MAIN);
                lv_obj_set_style_pad_all(holder, 0, LV_PART_MAIN);
                lv_obj_set_scrollable(holder, false);
                lv_obj_move_to_index(holder, 0);
                if (binding != nullptr) binding->headerSlotContainer = holder;
                for (bridge::NodeId cid : hSlot->childIds) {
                    (void)buildSubtreeIterative(lookup, cid, holder);
                }
            } else if (const auto hAttr = node.attribute("header"); hAttr.has_value() && !hAttr->empty()) {
                lv_obj_t* hLbl = lv_label_create(obj);
                lv_label_set_text(hLbl, std::string(*hAttr).c_str());
                lv_obj_set_style_text_font(hLbl, &lv_font_montserrat_14, LV_PART_MAIN);
                lv_obj_set_style_text_color(hLbl, lv_color_hex(m_darkMode ? 0x94A3B8 : 0x475569), LV_PART_MAIN);
                lv_obj_move_to_index(hLbl, 0);
                if (binding != nullptr) binding->headerSlotContainer = hLbl;
            }
            if (const FyreNode* fSlot = findTemplateSlotChild(node, "footer", lookup)) {
                lv_obj_t* holder = lv_obj_create(obj);
                lv_obj_set_layout(holder, LV_LAYOUT_FLEX);
                lv_obj_set_flex_flow(holder, LV_FLEX_FLOW_COLUMN);
                lv_obj_set_size(holder, lv_pct(100), LV_SIZE_CONTENT);
                lv_obj_set_style_bg_opa(holder, LV_OPA_TRANSP, LV_PART_MAIN);
                lv_obj_set_style_border_width(holder, 0, LV_PART_MAIN);
                lv_obj_set_style_pad_all(holder, 0, LV_PART_MAIN);
                lv_obj_set_scrollable(holder, false);
                if (binding != nullptr) binding->footerSlotContainer = holder;
                for (bridge::NodeId cid : fSlot->childIds) {
                    (void)buildSubtreeIterative(lookup, cid, holder);
                }
            } else if (const auto fAttr = node.attribute("footer"); fAttr.has_value() && !fAttr->empty()) {
                lv_obj_t* fLbl = lv_label_create(obj);
                lv_label_set_text(fLbl, std::string(*fAttr).c_str());
                lv_obj_set_style_text_font(fLbl, &lv_font_montserrat_12, LV_PART_MAIN);
                lv_obj_set_style_text_color(fLbl, lv_color_hex(m_darkMode ? 0x64748B : 0x64748B), LV_PART_MAIN);
                if (binding != nullptr) binding->footerSlotContainer = fLbl;
            }
        }
    } else if (tag == "ListItem") {
        const bool isSelected = SafeAttributes::parsePresenceBool(node.attribute("selected"), "selected");
        if (isSelected) {
            lv_obj_set_style_border_color(obj, lv_color_hex(0x38BDF8), LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 2, LV_PART_MAIN);
        }
        if (!hasNonTemplateElementChildren(node, lookup)) {
            const auto titleAttr = node.attribute("title");
            const auto subtitleAttr = node.attribute("subtitle");
            if (titleAttr.has_value() || subtitleAttr.has_value()) {
                // Reuse or create unowned inner title & subtitle labels cleanly
                std::vector<lv_obj_t*> unownedLabels;
                const uint32_t cnt = lv_obj_get_child_count(obj);
                for (uint32_t i = 0; i < cnt; ++i) {
                    lv_obj_t* ch = lv_obj_get_child(obj, static_cast<int32_t>(i));
                    if (lv_obj_check_type(ch, &lv_label_class) && lv_obj_get_user_data(ch) == nullptr) {
                        unownedLabels.push_back(ch);
                    }
                }
                if (titleAttr.has_value()) {
                    lv_obj_t* tLbl = !unownedLabels.empty() ? unownedLabels[0] : lv_label_create(obj);
                    lv_label_set_text(tLbl, std::string(*titleAttr).c_str());
                    lv_obj_set_style_text_font(tLbl, &lv_font_montserrat_16, LV_PART_MAIN);
                    lv_obj_set_style_text_color(tLbl, lv_color_hex(m_darkMode ? 0xF8FAFC : 0x0F172A), LV_PART_MAIN);
                }
                if (subtitleAttr.has_value()) {
                    lv_obj_t* sLbl = (unownedLabels.size() > 1) ? unownedLabels[1] : lv_label_create(obj);
                    lv_label_set_text(sLbl, std::string(*subtitleAttr).c_str());
                    lv_obj_set_style_text_font(sLbl, &lv_font_montserrat_12, LV_PART_MAIN);
                    lv_obj_set_style_text_color(sLbl, lv_color_hex(m_darkMode ? 0x94A3B8 : 0x475569), LV_PART_MAIN);
                }
            }
        }
    } else if (tag == "Grid") {
        if (const auto colsAttr = node.attribute("columns"); colsAttr.has_value()) {
            const int32_t cols = SafeAttributes::parseInt(colsAttr, 2, 1, 12, &m_diagnostics, summary);
            auto res = std::make_unique<OwnedGridResource>();
            res->columns = cols;
            res->colDsc.assign(static_cast<size_t>(cols), LV_GRID_FR(1));
            res->colDsc.push_back(LV_GRID_TEMPLATE_LAST);
            res->rowDsc = {LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};
            lv_obj_set_layout(obj, LV_LAYOUT_GRID);
            lv_obj_set_grid_dsc_array(obj, res->colDsc.data(), res->rowDsc.data());
            m_gridResources[node.id] = std::move(res);
            syncGridChildrenLayout(node, obj);
        }
    } else if (tag == "Switch" || tag == "Checkbox") {
        if (tag == "Checkbox") {
            const std::string lbl = node.attribute("label").has_value()
                ? std::string(*node.attribute("label"))
                : collectTextFromLookup(node, lookup);
            lv_checkbox_set_text(obj, lbl.c_str());
        }
        bool checked = false;
        if (effectiveState.tag == bridge::ControlStateSchema::Checked) {
            checked = effectiveState.checkedValue;
        } else if (node.attribute("isOn").has_value()) {
            checked = SafeAttributes::parseExplicitBool(node.attribute("isOn"), false);
        } else {
            checked = SafeAttributes::parsePresenceBool(node.attribute("checked"), "checked");
        }
        if (checked) {
            lv_obj_add_state(obj, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(obj, LV_STATE_CHECKED);
        }
    } else if (tag == "Slider" || tag == "Arc" || tag == "Bar" || tag == "ProgressView" || tag == "Spinbox") {
        const SafeRange rng = SafeAttributes::parseRange(
            node.attribute("min"),
            node.attribute("max").has_value() ? node.attribute("max") : node.attribute("total"),
            node.attribute("in"),
            0.0,
            100.0,
            &m_diagnostics,
            summary);
        double val = SafeAttributes::parseFiniteDouble(node.attribute("value"), rng.min, &m_diagnostics, summary);
        if (effectiveState.tag == bridge::ControlStateSchema::Numeric) {
            val = effectiveState.numericValue;
        }

        if (tag == "Spinbox") {
            lv_obj_t* sb = (binding != nullptr && binding->innerControl != nullptr) ? binding->innerControl : obj;
            const int32_t iMin = static_cast<int32_t>(std::lround(rng.min));
            const int32_t iMax = static_cast<int32_t>(std::lround(rng.max));
            const int32_t iVal = std::clamp(static_cast<int32_t>(std::lround(val)), iMin, iMax);
            lv_spinbox_set_range(sb, iMin, iMax);
            const int32_t digits = SafeAttributes::parseInt(node.attribute("digits"), 4, 1, 9, &m_diagnostics, summary);
            lv_spinbox_set_digit_format(sb, static_cast<uint32_t>(digits), 0);
            if (const auto stepAttr = node.attribute("step"); stepAttr.has_value()) {
                const int32_t step = SafeAttributes::parseInt(stepAttr, 1, 1, 10000, &m_diagnostics, summary);
                lv_spinbox_set_step(sb, static_cast<uint32_t>(step));
            } else {
                lv_spinbox_set_step(sb, 1);
            }
            lv_spinbox_set_value(sb, iVal);
        } else {
            const double scale = shouldScaleFloatRange(rng.min, rng.max, val, node.attribute("step")) ? 1000.0 : 1.0;
            if (binding != nullptr) {
                binding->valueScale = scale;
            }
            const int32_t iMin = static_cast<int32_t>(std::lround(rng.min * scale));
            const int32_t iMax = static_cast<int32_t>(std::lround(rng.max * scale));
            const int32_t iVal = std::clamp(static_cast<int32_t>(std::lround(val * scale)), iMin, iMax);

            if (tag == "Slider") {
                lv_slider_set_range(obj, iMin, iMax);
                lv_slider_set_value(obj, iVal, LV_ANIM_OFF);
            } else if (tag == "Arc") {
                if (node.attribute("startAngle").has_value() || node.attribute("endAngle").has_value()) {
                    const int32_t startDeg = SafeAttributes::parseInt(node.attribute("startAngle"), 135, 0, 360, &m_diagnostics, summary);
                    const int32_t endDeg = SafeAttributes::parseInt(node.attribute("endAngle"), 45, 0, 360, &m_diagnostics, summary);
                    lv_arc_set_bg_angles(obj, static_cast<lv_value_precise_t>(startDeg), static_cast<lv_value_precise_t>(endDeg));
                }
                lv_arc_set_range(obj, iMin, iMax);
                lv_arc_set_value(obj, iVal);
                if (!SafeAttributes::parseExplicitBool(node.attribute("interactive"), true)) {
                    lv_obj_remove_style(obj, nullptr, LV_PART_KNOB);
                    lv_obj_set_clickable(obj, false);
                }
                if (binding != nullptr) {
                    binding->animateEnabled = SafeAttributes::parsePresenceBool(node.attribute("animate"), "animate");
                    syncSpinnerAndMotionState(obj, &node, binding);
                }
            } else {
                lv_bar_set_range(obj, iMin, iMax);
                lv_bar_set_value(obj, iVal, LV_ANIM_OFF);
            }
        }
    } else if (tag == "Spinner") {
        syncSpinnerAndMotionState(obj, &node, binding);
    } else if (tag == "TextArea" || tag == "TextField") {
        if (const auto ph = node.attribute("placeholder"); ph.has_value()) {
            lv_textarea_set_placeholder_text(obj, std::string(*ph).c_str());
        }
        if (SafeAttributes::parsePresenceBool(node.attribute("password"), "password")) {
            lv_textarea_set_password_mode(obj, true);
        }
        if (tag == "TextArea" && node.attribute("oneLine").has_value()) {
            lv_textarea_set_one_line(obj, SafeAttributes::parseExplicitBool(node.attribute("oneLine"), false));
        }
        if (const auto maxLenAttr = node.attribute("maxLength"); maxLenAttr.has_value()) {
            const int32_t maxLen = SafeAttributes::parseInt(maxLenAttr, 0, 0, 65535, &m_diagnostics, summary);
            lv_textarea_set_max_length(obj, static_cast<uint32_t>(maxLen));
        }
        std::string txt;
        if (effectiveState.tag == bridge::ControlStateSchema::Text) {
            txt = effectiveState.textValue;
        } else if (const auto v = node.attribute("value"); v.has_value()) {
            txt = std::string(*v);
        }
        const char* cur = lv_textarea_get_text(obj);
        if (cur == nullptr || txt != cur) {
            lv_textarea_set_text(obj, txt.c_str());
        }
    } else if (tag == "Dropdown" || tag == "Roller") {
        if (tag == "Roller" && node.attribute("visibleRows").has_value()) {
            const int32_t rows = SafeAttributes::parseInt(node.attribute("visibleRows"), 3, 1, 16, &m_diagnostics, summary);
            lv_roller_set_visible_row_count(obj, static_cast<uint32_t>(rows));
        }
        std::vector<std::string> items;
        if (const auto opts = node.attribute("options"); opts.has_value()) {
            items = splitCsv(*opts, ',');
            std::string normalized;
            for (const std::string& item : items) {
                if (!normalized.empty()) normalized.push_back('\n');
                normalized += item;
            }
            if (binding == nullptr || binding->lastOptionsStr != normalized) {
                const uint32_t prevSel = (tag == "Dropdown")
                    ? lv_dropdown_get_selected(obj)
                    : lv_roller_get_selected(obj);
                if (tag == "Dropdown") {
                    lv_dropdown_set_options(obj, normalized.c_str());
                } else {
                    lv_roller_set_options(obj, normalized.c_str(), LV_ROLLER_MODE_NORMAL);
                }
                if (binding != nullptr) {
                    binding->lastOptionsStr = normalized;
                }
                if (!items.empty()) {
                    const uint32_t clamped = std::min<uint32_t>(prevSel, static_cast<uint32_t>(items.size() - 1));
                    if (tag == "Dropdown") lv_dropdown_set_selected(obj, clamped);
                    else lv_roller_set_selected(obj, clamped, LV_ANIM_OFF);
                }
            }
        }
        std::optional<uint32_t> desiredIdx;
        if (effectiveState.tag == bridge::ControlStateSchema::Selection
            && !effectiveState.listValues.empty()) {
            const std::string& target = effectiveState.listValues.front();
            for (size_t i = 0; i < items.size(); ++i) {
                if (items[i] == target) {
                    desiredIdx = static_cast<uint32_t>(i);
                    break;
                }
            }
            if (!desiredIdx.has_value()) {
                const int32_t parsed = SafeAttributes::parseInt(target, -1, 0, 1024);
                if (parsed >= 0) desiredIdx = static_cast<uint32_t>(parsed);
            }
        } else if (const auto sel = node.attribute("selected"); sel.has_value()) {
            desiredIdx = static_cast<uint32_t>(
                SafeAttributes::parseInt(sel, 0, 0, 1024, &m_diagnostics, summary));
        }
        if (desiredIdx.has_value()) {
            const uint32_t idx = items.empty()
                ? *desiredIdx
                : std::min<uint32_t>(*desiredIdx, static_cast<uint32_t>(items.size() - 1));
            if (tag == "Dropdown") {
                lv_dropdown_set_selected(obj, idx);
            } else {
                lv_roller_set_selected(obj, idx, LV_ANIM_OFF);
            }
        }
    } else if (tag == "TabView") {
        if (const auto posAttr = node.attribute("position"); posAttr.has_value()) {
            lv_dir_t dir = LV_DIR_TOP;
            if (*posAttr == "bottom") dir = LV_DIR_BOTTOM;
            else if (*posAttr == "left") dir = LV_DIR_LEFT;
            else if (*posAttr == "right") dir = LV_DIR_RIGHT;
            lv_tabview_set_tab_bar_position(obj, dir);
        }
        if (effectiveState.tag == bridge::ControlStateSchema::Selection
            && !effectiveState.listValues.empty()) {
            const int32_t idx = SafeAttributes::parseInt(effectiveState.listValues.front(), -1, 0, 64);
            if (idx >= 0) {
                lv_tabview_set_active(obj, static_cast<uint32_t>(idx), LV_ANIM_OFF);
            }
        } else if (const auto sel = node.attribute("selected"); sel.has_value()) {
            const int32_t idx = SafeAttributes::parseInt(sel, 0, 0, 64, &m_diagnostics, summary);
            lv_tabview_set_active(obj, static_cast<uint32_t>(idx), LV_ANIM_OFF);
        }
    } else if (tag == "Keyboard") {
        const auto modeAttr = node.attribute("mode");
        if (modeAttr == "number") lv_keyboard_set_mode(obj, LV_KEYBOARD_MODE_NUMBER);
        else if (modeAttr == "special") lv_keyboard_set_mode(obj, LV_KEYBOARD_MODE_SPECIAL);
        else if (modeAttr == "text_upper") lv_keyboard_set_mode(obj, LV_KEYBOARD_MODE_TEXT_UPPER);
        else lv_keyboard_set_mode(obj, LV_KEYBOARD_MODE_TEXT_LOWER);
    } else if (tag == "Led") {
        if (const auto col = node.attribute("color"); col.has_value()) {
            if (const auto argb = SafeAttributes::parseColorArgb(*col); argb.has_value()) {
                lv_led_set_color(obj, argbToLvColor(*argb));
            }
        }
        if (const auto brAttr = node.attribute("brightness"); brAttr.has_value()) {
            const int32_t br = SafeAttributes::parseInt(brAttr, 255, 0, 255, &m_diagnostics, summary);
            lv_led_set_brightness(obj, static_cast<uint8_t>(br));
        } else {
            const bool isOn = SafeAttributes::parseExplicitBool(node.attribute("on"), true);
            if (isOn) lv_led_on(obj);
            else lv_led_off(obj);
        }
    } else if (tag == "Calendar") {
        uint32_t year = static_cast<uint32_t>(SafeAttributes::parseInt(node.attribute("year"), 2026, 1970, 2200, &m_diagnostics, summary));
        uint32_t month = static_cast<uint32_t>(SafeAttributes::parseInt(node.attribute("month"), 12, 1, 12, &m_diagnostics, summary));
        uint32_t day = static_cast<uint32_t>(SafeAttributes::parseInt(node.attribute("day"), 13, 1, 31, &m_diagnostics, summary));
        if (effectiveState.tag == bridge::ControlStateSchema::Date
            && !effectiveState.textValue.empty()) {
            (void)parseIsoDate(effectiveState.textValue, year, month, day);
        }
        lv_calendar_set_today_date(obj, year, month, day);
        lv_calendar_set_month_shown(obj, year, month);
        if (binding != nullptr) {
            binding->highlightedDate.year = static_cast<uint16_t>(year);
            binding->highlightedDate.month = static_cast<uint8_t>(month);
            binding->highlightedDate.day = static_cast<uint8_t>(day);
            binding->hasHighlightedDate = true;
            lv_calendar_set_highlighted_dates(obj, &binding->highlightedDate, 1);
        }
    } else if (tag == "Chart") {
        // Remove all prior series before re-adding to eliminate leaks & duplicate plots!
        while (lv_chart_series_t* oldSer = lv_chart_get_series_next(obj, nullptr)) {
            lv_chart_remove_series(obj, oldSer);
        }
        const auto chartType = node.attribute("type");
        if (chartType == "bar") lv_chart_set_type(obj, LV_CHART_TYPE_BAR);
        else if (chartType == "scatter") lv_chart_set_type(obj, LV_CHART_TYPE_SCATTER);
        else lv_chart_set_type(obj, LV_CHART_TYPE_LINE);

        const SafeRange rng = SafeAttributes::parseRange(
            node.attribute("min"), node.attribute("max"), std::nullopt, 0.0, 100.0, &m_diagnostics, summary);
        lv_chart_set_axis_range(
            obj,
            LV_CHART_AXIS_PRIMARY_Y,
            static_cast<int32_t>(std::lround(rng.min)),
            static_cast<int32_t>(std::lround(rng.max)));
        if (const auto ptsAttr = node.attribute("points"); ptsAttr.has_value()) {
            const auto tokens = splitCsv(*ptsAttr, ',');
            if (!tokens.empty()) {
                lv_chart_set_point_count(obj, static_cast<uint32_t>(tokens.size()));
                lv_color_t seriesColor = lv_color_hex(0x38BDF8);
                if (const auto colAttr = node.attribute("color"); colAttr.has_value()) {
                    if (const auto argb = SafeAttributes::parseColorArgb(*colAttr); argb.has_value()) {
                        seriesColor = argbToLvColor(*argb);
                    }
                }
                lv_chart_series_t* ser = lv_chart_add_series(obj, seriesColor, LV_CHART_AXIS_PRIMARY_Y);
                if (ser != nullptr) {
                    for (const std::string& tok : tokens) {
                        const double v = SafeAttributes::parseFiniteDouble(tok, 0.0, &m_diagnostics, summary);
                        lv_chart_set_next_value(obj, ser, static_cast<int32_t>(std::lround(v)));
                    }
                }
            }
        }
    } else if (tag == "Canvas") {
        const uint32_t w = static_cast<uint32_t>(std::clamp<int32_t>(
            static_cast<int32_t>(std::lround(SafeAttributes::parseNonNegativeExtent(node.attribute("width"), 240.0, &m_diagnostics, summary))),
            32, 1024));
        const uint32_t h = static_cast<uint32_t>(std::clamp<int32_t>(
            static_cast<int32_t>(std::lround(SafeAttributes::parseNonNegativeExtent(node.attribute("height"), 76.0, &m_diagnostics, summary))),
            24, 512));

        uint32_t bgArgb = m_darkMode ? 0xFF0F172Au : 0xFFF8FAFCu;
        if (const auto fillAttr = node.attribute("fill"); fillAttr.has_value()) {
            if (const auto parsed = SafeAttributes::parseColorArgb(*fillAttr); parsed.has_value()) {
                bgArgb = *parsed;
            }
        }

        auto& slot = m_canvasResources[node.id];
        if (!slot || slot->width != w || slot->height != h || slot->drawBuf == nullptr) {
            slot = std::make_unique<OwnedCanvasResource>();
            slot->width = w;
            slot->height = h;
            slot->drawBuf = lv_draw_buf_create(w, h, LV_COLOR_FORMAT_ARGB8888, 0);
        }
        if (slot->drawBuf != nullptr) {
            lv_canvas_set_draw_buf(obj, slot->drawBuf);
            drawTelemetryCanvas(obj, w, h, bgArgb, m_darkMode);
        }
    } else if (tag == "Table") {
        const auto headersAttr = node.attribute("headers");
        const auto dataAttr = node.attribute("data");
        std::vector<std::string> headers = headersAttr.has_value() ? splitCsv(*headersAttr, ',') : std::vector<std::string>{};
        std::vector<std::string> rowStrings = dataAttr.has_value() ? splitCsv(*dataAttr, ';') : std::vector<std::string>{};
        constexpr size_t kMaxCols = 10;
        if (headers.size() > kMaxCols) {
            m_diagnostics.emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::View,
                DiagCode::kViewConstraint,
                "Table exceeded maximum of 10 columns; truncating cleanly",
                summary);
            headers.resize(kMaxCols);
        }
        uint32_t colCount = static_cast<uint32_t>(headers.size());
        std::vector<std::vector<std::string>> rows;
        for (const std::string& rs : rowStrings) {
            auto cols = splitCsv(rs, ',');
            if (cols.size() > kMaxCols) cols.resize(kMaxCols);
            colCount = std::max(colCount, static_cast<uint32_t>(cols.size()));
            rows.push_back(std::move(cols));
        }
        if (colCount > 0) {
            lv_table_set_column_count(obj, colCount);
            uint32_t rIdx = 0;
            if (!headers.empty()) {
                for (uint32_t c = 0; c < headers.size(); ++c) {
                    lv_table_set_cell_value(obj, rIdx, c, headers[c].c_str());
                }
                ++rIdx;
            }
            for (const auto& r : rows) {
                for (uint32_t c = 0; c < r.size(); ++c) {
                    lv_table_set_cell_value(obj, rIdx, c, r[c].c_str());
                }
                ++rIdx;
            }
        }
    } else if (tag == "Scale") {
        const auto modeAttr = node.attribute("mode");
        if (modeAttr == "round") lv_scale_set_mode(obj, LV_SCALE_MODE_ROUND_INNER);
        else if (modeAttr == "vertical") lv_scale_set_mode(obj, LV_SCALE_MODE_VERTICAL_LEFT);
        else lv_scale_set_mode(obj, LV_SCALE_MODE_HORIZONTAL_BOTTOM);

        const SafeRange rng = SafeAttributes::parseRange(
            node.attribute("min"), node.attribute("max"), std::nullopt, 0.0, 100.0, &m_diagnostics, summary);
        lv_scale_set_range(
            obj,
            static_cast<int32_t>(std::lround(rng.min)),
            static_cast<int32_t>(std::lround(rng.max)));
        const uint32_t ticks = static_cast<uint32_t>(
            SafeAttributes::parseInt(node.attribute("ticks"), 21, 2, 128, &m_diagnostics, summary));
        const uint32_t majorEvery = static_cast<uint32_t>(
            SafeAttributes::parseInt(node.attribute("majorEvery"), 5, 1, 64, &m_diagnostics, summary));
        lv_scale_set_total_tick_count(obj, ticks);
        lv_scale_set_major_tick_every(obj, majorEvery);
    } else if (tag == "Line") {
        if (const auto ptsAttr = node.attribute("points"); ptsAttr.has_value()) {
            auto owned = std::make_unique<OwnedLinePoints>();
            for (const std::string& pairStr : splitCsv(*ptsAttr, ';')) {
                const auto xy = splitCsv(pairStr, ',');
                if (xy.size() == 2) {
                    const double px = SafeAttributes::parseFiniteDouble(xy[0], 0.0, &m_diagnostics, summary);
                    const double py = SafeAttributes::parseFiniteDouble(xy[1], 0.0, &m_diagnostics, summary);
                    owned->points.push_back(lv_point_precise_t{
                        static_cast<lv_value_precise_t>(px),
                        static_cast<lv_value_precise_t>(py),
                    });
                }
            }
            if (!owned->points.empty()) {
                lv_line_set_points(obj, owned->points.data(), static_cast<uint32_t>(owned->points.size()));
                m_linePoints[node.id] = std::move(owned);
            }
        }
        if (const auto col = node.attribute("color"); col.has_value()) {
            if (const auto argb = SafeAttributes::parseColorArgb(*col); argb.has_value()) {
                lv_obj_set_style_line_color(obj, argbToLvColor(*argb), LV_PART_MAIN);
            }
        }
        if (const auto w = node.attribute("width"); w.has_value()) {
            const int32_t lw = static_cast<int32_t>(std::lround(
                SafeAttributes::parseNonNegativeExtent(w, 2.0, &m_diagnostics, summary)));
            lv_obj_set_style_line_width(obj, lw, LV_PART_MAIN);
        }
    } else if (tag == "ImageButton") {
        if (const auto srcAttr = node.attribute("src"); srcAttr.has_value() && !srcAttr->empty()) {
            if (auto imgBuf = m_imageLoader.load(*srcAttr, &m_diagnostics, summary);
                imgBuf && imgBuf->width > 0 && imgBuf->height > 0) {
                auto owned = std::make_unique<OwnedImageResource>();
                owned->pixels = imgBuf;
                owned->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
                owned->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
                owned->dsc.header.w = imgBuf->width;
                owned->dsc.header.h = imgBuf->height;
                owned->dsc.header.stride = imgBuf->width * 4u;
                owned->dsc.data_size = static_cast<uint32_t>(imgBuf->argb8888.size());
                owned->dsc.data = imgBuf->argb8888.data();
                lv_imagebutton_set_src(obj, LV_IMAGEBUTTON_STATE_RELEASED, nullptr, &owned->dsc, nullptr);
                lv_obj_set_size(obj, static_cast<int32_t>(imgBuf->width), static_cast<int32_t>(imgBuf->height));
                m_imageResources[node.id] = std::move(owned);
            }
        }
    } else if (tag == "Image" || tag == "AsyncImage") {
        const auto srcAttr = node.attribute("src");
        auto bindDecodedImage = [&](lv_obj_t* targetImg, const std::shared_ptr<const DecodedImageBuffer>& buf) {
            auto owned = std::make_unique<OwnedImageResource>();
            owned->pixels = buf;
            owned->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
            owned->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
            owned->dsc.header.w = buf->width;
            owned->dsc.header.h = buf->height;
            owned->dsc.header.stride = buf->width * 4u;
            owned->dsc.data_size = static_cast<uint32_t>(buf->argb8888.size());
            owned->dsc.data = buf->argb8888.data();
            lv_image_set_src(targetImg, &owned->dsc);
            m_imageResources[node.id] = std::move(owned);
        };

        if (const auto wAttr = node.attribute("width"); wAttr.has_value()) {
            const int32_t w = static_cast<int32_t>(std::lround(
                SafeAttributes::parseNonNegativeExtent(wAttr, 0.0, &m_diagnostics, summary)));
            if (w > 0) lv_obj_set_width(obj, w);
        }
        if (const auto hAttr = node.attribute("height"); hAttr.has_value()) {
            const int32_t h = static_cast<int32_t>(std::lround(
                SafeAttributes::parseNonNegativeExtent(hAttr, 0.0, &m_diagnostics, summary)));
            if (h > 0) lv_obj_set_height(obj, h);
        }

        if (tag == "Image") {
            if (srcAttr.has_value() && !srcAttr->empty()) {
                if (auto imgBuf = m_imageLoader.load(*srcAttr, &m_diagnostics, summary);
                    imgBuf && imgBuf->width > 0 && imgBuf->height > 0) {
                    bindDecodedImage(obj, imgBuf);
                }
            }
        } else {
            // AsyncImage with phase.empty / phase.success / phase.failure template slots (`SPEC.md` §10.2)
            lv_obj_clean(obj);
            auto renderEmptyPhase = [&]() {
                if (const FyreNode* slot = findTemplateSlotChild(node, "phase.empty", lookup)) {
                    for (bridge::NodeId cid : slot->childIds) {
                        (void)buildSubtreeIterative(lookup, cid, obj);
                    }
                } else {
                    lv_obj_t* sp = lv_spinner_create(obj);
                    lv_obj_set_size(sp, 32, 32);
                }
            };
            auto renderFailurePhase = [&]() {
                if (const FyreNode* slot = findTemplateSlotChild(node, "phase.failure", lookup)) {
                    for (bridge::NodeId cid : slot->childIds) {
                        (void)buildSubtreeIterative(lookup, cid, obj);
                    }
                } else {
                    lv_obj_t* altLbl = lv_label_create(obj);
                    const std::string altText = node.attribute("alt").has_value()
                        ? std::string(*node.attribute("alt"))
                        : std::string("Image failed to load");
                    lv_label_set_text(altLbl, altText.c_str());
                    lv_obj_set_style_text_color(altLbl, lv_color_hex(0xEF4444), LV_PART_MAIN);
                }
            };
            auto renderSuccessPhase = [&](const std::shared_ptr<const DecodedImageBuffer>& buf) {
                lv_obj_t* imgObj = lv_image_create(obj);
                bindDecodedImage(imgObj, buf);
                if (const FyreNode* slot = findTemplateSlotChild(node, "phase.success", lookup)) {
                    for (bridge::NodeId cid : slot->childIds) {
                        (void)buildSubtreeIterative(lookup, cid, obj);
                    }
                }
            };

            if (!srcAttr.has_value() || srcAttr->empty()) {
                renderEmptyPhase();
            } else {
                bool isInstant = false;
                auto imgBuf = m_imageLoader.tryLoadInstant(*srcAttr, isInstant, &m_diagnostics, summary);
                if (isInstant) {
                    if (imgBuf && imgBuf->width > 0 && imgBuf->height > 0) {
                        renderSuccessPhase(imgBuf);
                    } else {
                        renderFailurePhase();
                    }
                } else {
                    // Schedule non-blocking background fetch so the SDL2 frame loop never stalls!
                    renderEmptyPhase();
                    const bridge::NodeId capturedId = node.id;
                    const std::weak_ptr<bool> weakAlive = m_aliveToken;
                    m_imageLoader.loadAsync(
                        *srcAttr,
                        [this, capturedId, weakAlive](std::shared_ptr<const DecodedImageBuffer> loaded) {
                            auto alive = weakAlive.lock();
                            if (!alive || !(*alive)) return;
                            lv_obj_t* containerObj = widgetForNode(capturedId);
                            if (containerObj == nullptr || !lv_is_initialized()) return;
                            lv_obj_clean(containerObj);
                            if (loaded && loaded->width > 0 && loaded->height > 0) {
                                lv_obj_t* imgObj = lv_image_create(containerObj);
                                auto owned = std::make_unique<OwnedImageResource>();
                                owned->pixels = loaded;
                                owned->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
                                owned->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
                                owned->dsc.header.w = loaded->width;
                                owned->dsc.header.h = loaded->height;
                                owned->dsc.header.stride = loaded->width * 4u;
                                owned->dsc.data_size = static_cast<uint32_t>(loaded->argb8888.size());
                                owned->dsc.data = loaded->argb8888.data();
                                lv_image_set_src(imgObj, &owned->dsc);
                                m_imageResources[capturedId] = std::move(owned);
                            } else {
                                lv_obj_t* errLbl = lv_label_create(containerObj);
                                lv_label_set_text(errLbl, "Image failed to load");
                                lv_obj_set_style_text_color(errLbl, lv_color_hex(0xEF4444), LV_PART_MAIN);
                            }
                        },
                        &m_diagnostics,
                        summary);
                }
            }
        }
    } else if (tag == "FontFace") {
        bridge::FontFacePayload ff;
        ff.nodeId = node.id;
        ff.family = std::string(node.attribute("family").value_or(""));
        if (const auto s = node.attribute("src"); s.has_value()) ff.srcUrl = std::string(*s);
        if (const auto d = node.attribute("data"); d.has_value() && !d->empty()) {
            if (auto dec = FyreFontRegistry::decodeBase64FontData(*d); dec.has_value()) {
                ff.fontBytes = std::move(*dec);
            }
        }
        ff.weight = static_cast<uint16_t>(SafeAttributes::parseInt(node.attribute("weight"), 400, 100, 900, &m_diagnostics, summary));
        ff.style = parseFontStyleAttr(node.attribute("style"));
        ff.display = parseFontDisplayAttr(node.attribute("display"));
        const bool loaded = m_fontRegistry.registerFontFace(ff, &m_diagnostics, summary);
        dispatchOrSuppressInput(
            bridge::InputEvent::customEvent(
                node.id,
                loaded ? "load" : "error",
                std::string("{\"family\":\"") + jsonEscape(ff.family) + "\"}"),
            node.id,
            tag);
    } else if (tag == "Modal") {
        const bool isOpen = SafeAttributes::parseExplicitBool(node.attribute("open"), true);
        lv_obj_set_hidden(obj, !isOpen);
        if (node.attribute("presentation") == "fullScreenCover") {
            lv_obj_set_size(obj, lv_pct(100), lv_pct(100));
        }
        if (const auto titleAttr = node.attribute("title"); titleAttr.has_value() && !titleAttr->empty()) {
            lv_obj_t* hdr = nullptr;
            if (lv_obj_get_child_count(obj) > 0) {
                lv_obj_t* c0 = lv_obj_get_child(obj, 0);
                if (lv_obj_check_type(c0, &lv_label_class) && lv_obj_get_user_data(c0) == nullptr) {
                    hdr = c0;
                }
            }
            if (hdr == nullptr) {
                hdr = lv_label_create(obj);
                lv_obj_move_to_index(hdr, 0);
            }
            lv_label_set_text(hdr, std::string(*titleAttr).c_str());
            lv_obj_set_style_text_font(hdr, &lv_font_montserrat_18, LV_PART_MAIN);
            lv_obj_set_style_text_color(hdr, lv_color_hex(m_darkMode ? 0xF8FAFC : 0x0F172A), LV_PART_MAIN);
        }
        if (needsStyleResync) {
            if (const FyreNode* contentSlot = findTemplateSlotChild(node, "content", lookup)) {
                lv_obj_t* holder = lv_obj_create(obj);
                lv_obj_set_layout(holder, LV_LAYOUT_FLEX);
                lv_obj_set_flex_flow(holder, LV_FLEX_FLOW_COLUMN);
                lv_obj_set_size(holder, lv_pct(100), LV_SIZE_CONTENT);
                lv_obj_set_style_bg_opa(holder, LV_OPA_TRANSP, LV_PART_MAIN);
                lv_obj_set_style_border_width(holder, 0, LV_PART_MAIN);
                lv_obj_set_style_pad_all(holder, 0, LV_PART_MAIN);
                lv_obj_set_scrollable(holder, false);
                if (binding != nullptr) binding->overlayContainer = holder;
                for (bridge::NodeId cid : contentSlot->childIds) {
                    (void)buildSubtreeIterative(lookup, cid, holder);
                }
            }
        }
    } else if (tag == "Dialog") {
        const bool isOpen = SafeAttributes::parseExplicitBool(node.attribute("open"), true);
        lv_obj_set_hidden(obj, !isOpen);
        std::vector<lv_obj_t*> unownedLabels;
        const uint32_t cnt = lv_obj_get_child_count(obj);
        for (uint32_t i = 0; i < cnt; ++i) {
            lv_obj_t* ch = lv_obj_get_child(obj, static_cast<int32_t>(i));
            if (lv_obj_check_type(ch, &lv_label_class) && lv_obj_get_user_data(ch) == nullptr) {
                unownedLabels.push_back(ch);
            }
        }
        if (const auto titleAttr = node.attribute("title"); titleAttr.has_value() && !titleAttr->empty()) {
            lv_obj_t* tLbl = !unownedLabels.empty() ? unownedLabels[0] : lv_label_create(obj);
            lv_label_set_text(tLbl, std::string(*titleAttr).c_str());
            lv_obj_set_style_text_font(tLbl, &lv_font_montserrat_18, LV_PART_MAIN);
            lv_obj_set_style_text_color(tLbl, lv_color_hex(m_darkMode ? 0xF8FAFC : 0x0F172A), LV_PART_MAIN);
        }
        if (const auto msgAttr = node.attribute("message"); msgAttr.has_value() && !msgAttr->empty()) {
            lv_obj_t* mLbl = (unownedLabels.size() > 1) ? unownedLabels[1] : lv_label_create(obj);
            lv_label_set_text(mLbl, std::string(*msgAttr).c_str());
            lv_obj_set_style_text_color(mLbl, lv_color_hex(m_darkMode ? 0xCBD5E1 : 0x334155), LV_PART_MAIN);
        }
    } else if (tag == "Rectangle" || tag == "RoundedRectangle" || tag == "Circle" || tag == "Capsule") {
        if (const auto wAttr = node.attribute("width"); wAttr.has_value()) {
            const int32_t w = static_cast<int32_t>(std::lround(
                SafeAttributes::parseNonNegativeExtent(wAttr, 64.0, &m_diagnostics, summary)));
            lv_obj_set_width(obj, w);
        }
        if (const auto hAttr = node.attribute("height"); hAttr.has_value()) {
            const int32_t h = static_cast<int32_t>(std::lround(
                SafeAttributes::parseNonNegativeExtent(hAttr, 48.0, &m_diagnostics, summary)));
            lv_obj_set_height(obj, h);
        }
        if (tag == "Circle") {
            const auto szAttr = node.attribute("diameter").has_value()
                ? node.attribute("diameter")
                : node.attribute("size");
            if (szAttr.has_value()) {
                const int32_t d = static_cast<int32_t>(std::lround(
                    SafeAttributes::parseNonNegativeExtent(szAttr, 48.0, &m_diagnostics, summary)));
                lv_obj_set_size(obj, d, d);
            }
        }
        if (tag == "RoundedRectangle") {
            if (const auto rAttr = node.attribute("cornerRadius"); rAttr.has_value()) {
                const int32_t r = static_cast<int32_t>(std::lround(
                    SafeAttributes::parseNonNegativeExtent(rAttr, 12.0, &m_diagnostics, summary)));
                lv_obj_set_style_radius(obj, r, LV_PART_MAIN);
            }
            if (binding != nullptr) {
                binding->animateEnabled = SafeAttributes::parsePresenceBool(node.attribute("animate"), "animate");
                syncSpinnerAndMotionState(obj, &node, binding);
            }
        }
        if (const auto fill = node.attribute("fill"); fill.has_value()) {
            if (const auto argb = SafeAttributes::parseColorArgb(*fill); argb.has_value()) {
                lv_obj_set_style_bg_color(obj, argbToLvColor(*argb), LV_PART_MAIN);
                lv_obj_set_style_bg_opa(obj, alphaToLvOpa(*argb), LV_PART_MAIN);
            }
        }
        if (const auto stroke = node.attribute("stroke"); stroke.has_value()) {
            if (const auto argb = SafeAttributes::parseColorArgb(*stroke); argb.has_value()) {
                lv_obj_set_style_border_color(obj, argbToLvColor(*argb), LV_PART_MAIN);
                lv_obj_set_style_border_width(obj, 2, LV_PART_MAIN);
            }
        }
    } else if (tag == "ContentUnavailableView") {
        lv_obj_clean(obj);
        if (const auto sym = node.attribute("symbol"); sym.has_value() && !sym->empty()) {
            lv_obj_t* sLbl = lv_label_create(obj);
            lv_label_set_text(sLbl, std::string(*sym).c_str());
            lv_obj_set_style_text_font(sLbl, &lv_font_montserrat_22, LV_PART_MAIN);
            lv_obj_set_style_text_color(sLbl, lv_color_hex(m_darkMode ? 0x38BDF8 : 0x0284C7), LV_PART_MAIN);
        }
        lv_obj_t* tLbl = lv_label_create(obj);
        lv_label_set_text(tLbl, std::string(node.attribute("title").value_or("Unavailable")).c_str());
        lv_obj_set_style_text_font(tLbl, &lv_font_montserrat_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(tLbl, lv_color_hex(m_darkMode ? 0xF8FAFC : 0x0F172A), LV_PART_MAIN);
        if (const auto desc = node.attribute("description"); desc.has_value()) {
            lv_obj_t* dLbl = lv_label_create(obj);
            lv_label_set_text(dLbl, std::string(*desc).c_str());
            lv_obj_set_style_text_color(dLbl, lv_color_hex(m_darkMode ? 0x94A3B8 : 0x475569), LV_PART_MAIN);
        }
    }

    m_suppressControlCallbacks = false;

    // Apply VSS resolved styles or inline style="..." ONLY when style-relevant state changed!
    if (needsStyleResync) {
        applyModifiersToObject(node, obj, binding, lookup);
        if (binding != nullptr) {
            binding->lastSyncedStyleRevision = node.styleRevision;
            binding->lastSyncedDarkMode = m_darkMode;
            binding->lastSyncedModifierGeneration = modGen;
        }
    }
}

lv_obj_t* LvglReconciler::buildSubtreeIterative(
    const std::function<const FyreNode*(bridge::NodeId)>& lookup,
    bridge::NodeId rootId,
    lv_obj_t* parentObj) {
    if (parentObj == nullptr) {
        return nullptr;
    }

    struct BuildTask {
        bridge::NodeId nodeId = bridge::kInvalidNodeId;
        lv_obj_t* parent = nullptr;
        uint32_t tileIndex = 0;
    };

    lv_obj_t* rootObj = nullptr;
    std::vector<std::pair<bridge::NodeId, lv_obj_t*>> builtGrids;
    std::vector<BuildTask> stack;
    stack.push_back(BuildTask{rootId, parentObj, 0});

    while (!stack.empty()) {
        const BuildTask task = stack.back();
        stack.pop_back();

        const FyreNode* node = lookup(task.nodeId);
        if (node == nullptr || node->kind == bridge::NodeKind::Text) {
            continue;
        }

        // Special handling for <TabView> children (<Tab title="...">) and <TileView> children
        lv_obj_t* targetParent = task.parent;
        if (node->tagName == "Tab" && lv_obj_check_type(task.parent, &lv_tabview_class)) {
            const std::string tabTitle = std::string(
                node->attribute("title").value_or(node->attribute("label").value_or("Tab")));
            targetParent = lv_tabview_add_tab(task.parent, tabTitle.c_str());
        } else if (lv_obj_check_type(task.parent, &lv_tileview_class)) {
            const uint8_t col = static_cast<uint8_t>(
                SafeAttributes::parseInt(node->attribute("col"), static_cast<int32_t>(task.tileIndex), 0, 16));
            const uint8_t row = static_cast<uint8_t>(
                SafeAttributes::parseInt(node->attribute("row"), 0, 0, 16));
            targetParent = lv_tileview_add_tile(task.parent, col, row, parseTileDir(node->attribute("dir")));
        }

        bool transparentWrapper = false;
        lv_obj_t* obj = createWidgetForNode(*node, targetParent, transparentWrapper);
        if (obj == nullptr) {
            continue;
        }
        if (rootObj == nullptr) {
            rootObj = obj;
        }

        if (!transparentWrapper) {
            syncNodePropsAndStyles(*node, obj, lookup);
        }

        if (node->tagName == "Grid" && node->attribute("columns").has_value()) {
            builtGrids.emplace_back(node->id, obj);
        }

        // Avoid duplicating pure leaf text children or AsyncImage slot children;
        // Button/Link/NavigationLink/Badge recurse into children ONLY when real Element children exist!
        if (node->tagName == "AsyncImage" || node->tagName == "ContentUnavailableView"
            || isPureTextLeaf(node->tagName)) {
            continue;
        }
        if (isButtonLikeCarrier(node->tagName) && !hasNonTemplateElementChildren(*node, lookup)) {
            continue;
        }

        for (size_t i = node->childIds.size(); i > 0; --i) {
            stack.push_back(BuildTask{node->childIds[i - 1], obj, static_cast<uint32_t>(i - 1)});
        }
    }

    // Apply grid cell positions once all Grid children are mounted
    for (const auto& [gid, gridObj] : builtGrids) {
        if (const FyreNode* gNode = lookup(gid)) {
            syncGridChildrenLayout(*gNode, gridObj);
        }
    }

    return rootObj;
}

lv_obj_t* LvglReconciler::renderAuxiliarySubtree(const bridge::SubtreeNode& root, lv_obj_t* targetParent) {
    if (targetParent == nullptr || !lv_is_initialized()) {
        return nullptr;
    }

    // Build a temporary flat lookup table for auxiliary subtree nodes (isolated from m_widgets!)
    std::unordered_map<bridge::NodeId, FyreNode> tempNodes;
    {
        std::vector<const bridge::SubtreeNode*> scan{&root};
        while (!scan.empty()) {
            const bridge::SubtreeNode* cur = scan.back();
            scan.pop_back();
            FyreNode fn;
            fn.id = cur->id;
            fn.kind = cur->kind;
            fn.tagName = cur->tagName;
            fn.textValue = cur->textValue;
            for (const auto& kv : cur->attributes) {
                fn.attributes[kv.key] = kv.value;
            }
            fn.resolvedStyleStatements = cur->resolvedStyleStatements;
            for (const auto& c : cur->children) {
                fn.childIds.push_back(c.id);
                scan.push_back(&c);
            }
            tempNodes.emplace(fn.id, std::move(fn));
        }
    }
    const auto lookup = [&tempNodes](bridge::NodeId id) -> const FyreNode* {
        const auto it = tempNodes.find(id);
        return it != tempNodes.end() ? &it->second : nullptr;
    };

    struct AuxTask {
        const bridge::SubtreeNode* src = nullptr;
        lv_obj_t* parent = nullptr;
    };
    lv_obj_t* rootObj = nullptr;
    std::vector<AuxTask> stack;
    stack.push_back(AuxTask{&root, targetParent});

    while (!stack.empty()) {
        const AuxTask task = stack.back();
        stack.pop_back();
        const bridge::SubtreeNode* src = task.src;
        if (src == nullptr || src->kind == bridge::NodeKind::Text) {
            continue;
        }
        const FyreNode* fn = lookup(src->id);
        if (fn == nullptr) continue;

        lv_obj_t* obj = nullptr;
        if (src->kind == bridge::NodeKind::Document || src->kind == bridge::NodeKind::DocumentFragment
            || src->tagName == "vml" || src->tagName == "body") {
            obj = lv_obj_create(task.parent);
            lv_obj_set_layout(obj, LV_LAYOUT_FLEX);
            lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_size(obj, lv_pct(100), LV_SIZE_CONTENT);
            lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
            lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
            lv_obj_set_style_pad_row(obj, 8, LV_PART_MAIN);
            lv_obj_set_scrollable(obj, false);
        } else if (const ViewBuilderFn* builder = m_registry.lookupView(src->tagName)) {
            ViewBuildContext ctx{fn, task.parent, &m_diagnostics, false, m_darkMode};
            obj = (*builder)(ctx);
        } else {
            obj = lv_obj_create(task.parent);
            lv_obj_set_layout(obj, LV_LAYOUT_FLEX);
            lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_size(obj, lv_pct(100), LV_SIZE_CONTENT);
            lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
            lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
            lv_obj_set_scrollable(obj, false);
        }
        if (obj == nullptr) continue;
        if (rootObj == nullptr) rootObj = obj;

        const std::string& tag = src->tagName;
        if (const auto spAttr = fn->attribute("spacing"); spAttr.has_value()) {
            const int32_t sp = static_cast<int32_t>(std::lround(
                SafeAttributes::parseNonNegativeExtent(spAttr, 8.0)));
            lv_obj_set_style_pad_row(obj, sp, LV_PART_MAIN);
            lv_obj_set_style_pad_column(obj, sp, LV_PART_MAIN);
        }

        if (tag == "Label" || tag == "Text" || tag == "Heading" || tag == "Title") {
            std::string text = collectSubtreeText(*src);
            if (const auto ctxAttr = fn->attribute("context"); ctxAttr.has_value()) {
                text = FyreLifecycleTemplateStore::resolveContextText(*ctxAttr, text, m_lifecycleCtx);
            }
            lv_label_set_text(obj, text.c_str());
            if (tag == "Heading") {
                const int32_t lvl = SafeAttributes::parseInt(fn->attribute("level"), 2, 1, 6);
                const int32_t px = (lvl == 1) ? 28 : (lvl == 2) ? 22 : (lvl == 3) ? 18 : 16;
                lv_obj_set_style_text_font(obj, FyreFontRegistry::builtInFontForSize(px), LV_PART_MAIN);
            }
        } else if (tag == "Button" || tag == "Link" || tag == "NavigationLink" || tag == "Badge") {
            const std::string text = collectSubtreeText(*src);
            if (!text.empty()) {
                uint32_t rgb = 0xFFFFFF;
                if (tag == "Button") {
                    const auto v = fn->attribute("variant");
                    if (v == "outlined") {
                        lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
                        lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
                        lv_obj_set_style_border_color(obj, lv_color_hex(m_darkMode ? 0x38BDF8 : 0x0284C7), LV_PART_MAIN);
                        rgb = m_darkMode ? 0xE2E8F0 : 0x0F172A;
                    } else if (v == "tonal") {
                        lv_obj_set_style_bg_color(obj, lv_color_hex(m_darkMode ? 0x1E3A5F : 0xDBEAFE), LV_PART_MAIN);
                        rgb = m_darkMode ? 0xF8FAFC : 0x1E3A8A;
                    }
                } else if (tag == "Link") {
                    rgb = m_darkMode ? 0x38BDF8 : 0x0369A1;
                }
                lv_obj_t* lbl = findOrCreateInnerLabel(obj, rgb);
                lv_label_set_text(lbl, text.c_str());
            }

            const auto actAttr = fn->attribute("action");
            const auto hrefAttr = fn->attribute("href").has_value() ? fn->attribute("href") : fn->attribute("destination");
            if ((actAttr.has_value() && !actAttr->empty()) || (hrefAttr.has_value() && !hrefAttr->empty())) {
                auto* aux = new AuxBinding{
                    this,
                    actAttr.has_value() ? std::string(*actAttr) : std::string{},
                    hrefAttr.has_value() ? std::string(*hrefAttr) : std::string{},
                };
                lv_obj_add_event_cb(
                    obj,
                    [](lv_event_t* e) {
                        auto* a = static_cast<AuxBinding*>(lv_event_get_user_data(e));
                        if (a == nullptr || a->reconciler == nullptr) return;
                        if (!a->action.empty() && a->reconciler->m_callbacks.onLifecycleAction) {
                            a->reconciler->m_callbacks.onLifecycleAction(a->action);
                        } else if (!a->href.empty() && a->reconciler->m_callbacks.onNavigateLink) {
                            const auto safe = SafeAttributes::sanitizeUrl(
                                a->href, bridge::UrlContext::Link, &a->reconciler->m_diagnostics, "<AuxLink>");
                            if (safe.has_value()) {
                                a->reconciler->m_callbacks.onNavigateLink(*safe);
                            }
                        }
                    },
                    LV_EVENT_CLICKED,
                    aux);
                lv_obj_add_event_cb(
                    obj,
                    [](lv_event_t* e) {
                        delete static_cast<AuxBinding*>(lv_event_get_user_data(e));
                    },
                    LV_EVENT_DELETE,
                    aux);
            }
        } else if (tag == "Spinner") {
            if (m_reducedMotion) {
                lv_anim_delete(obj, nullptr);
                lv_arc_set_angles(obj, 0, 120);
            }
        }

        // Apply inline/resolved modifiers cleanly (binding == nullptr -> non-tracked auxiliary node)
        applyModifiersToObject(*fn, obj, nullptr, lookup);

        if (isPureTextLeaf(tag) || (isButtonLikeCarrier(tag) && !hasNonTemplateElementChildren(*fn, lookup))) {
            continue;
        }
        for (size_t i = src->children.size(); i > 0; --i) {
            stack.push_back(AuxTask{&src->children[i - 1], obj});
        }
    }

    return rootObj;
}

void LvglReconciler::applyScrollRequest(const bridge::ScrollRequest& req) {
    lv_obj_t* obj = widgetForNode(req.nodeId);
    if (obj == nullptr) {
        return;
    }
    const lv_anim_enable_t anim = (req.animated && !m_reducedMotion) ? LV_ANIM_ON : LV_ANIM_OFF;
    if (req.isIntoView) {
        lv_obj_scroll_to_view(obj, anim);
    } else {
        const int32_t sx = std::isfinite(req.x) ? static_cast<int32_t>(std::lround(req.x)) : 0;
        const int32_t sy = std::isfinite(req.y) ? static_cast<int32_t>(std::lround(req.y)) : 0;
        lv_obj_scroll_to(obj, sx, sy, anim);
    }
}

void LvglReconciler::applyFocusTarget(std::optional<bridge::NodeId> target) {
    m_suppressFocusCallbacks = true;
    if (target.has_value()) {
        if (lv_obj_t* obj = innerControlForNode(*target)) {
            if (m_focusGroup != nullptr) {
                lv_group_focus_obj(obj);
            }
            lv_obj_add_state(obj, LV_STATE_FOCUSED);
        }
    } else {
        for (auto& [nid, obj] : m_widgets) {
            (void)nid;
            if (obj != nullptr) {
                lv_obj_remove_state(obj, LV_STATE_FOCUSED);
            }
        }
    }
    m_suppressFocusCallbacks = false;
}

void LvglReconciler::reconcile(const FyreNodeStore& store, const CommitApplyResult& diff) {
    if (m_container == nullptr || !lv_is_initialized()) {
        return;
    }

    const auto lookup = [&store](bridge::NodeId id) -> const FyreNode* {
        return store.findNode(id);
    };

    if (diff.documentReset) {
        clearMountedTree();
        if (store.rootId().has_value()) {
            (void)buildSubtreeIterative(lookup, *store.rootId(), m_container);
        }
        syncKeyboardBindings(&store);
    } else {
        // 1. Remove deleted LVGL objects (suppress focus/control churn during removal!)
        {
            const bool prevFocus = m_suppressFocusCallbacks;
            const bool prevCtrl = m_suppressControlCallbacks;
            m_suppressFocusCallbacks = true;
            m_suppressControlCallbacks = true;
            for (bridge::NodeId rid : diff.removedNodes) {
                if (const auto it = m_widgets.find(rid); it != m_widgets.end()) {
                    lv_obj_t* obj = it->second;
                    if (obj != nullptr) {
                        lv_obj_delete(obj);
                    }
                }
            }
            m_suppressFocusCallbacks = prevFocus;
            m_suppressControlCallbacks = prevCtrl;
        }

        // 2. Insert newly created subtrees at their EXACT sibling index (`lv_obj_move_to_index`)!
        std::unordered_set<bridge::NodeId> touchedParents;
        for (bridge::NodeId iid : diff.insertedNodes) {
            if (m_widgets.find(iid) != m_widgets.end()) {
                continue; // Already created as descendant of earlier inserted ancestor
            }
            const FyreNode* node = store.findNode(iid);
            if (node == nullptr) continue;
            lv_obj_t* parentObj = (node->parentId == bridge::kInvalidNodeId)
                ? m_container
                : widgetForNode(node->parentId);
            if (parentObj != nullptr) {
                lv_obj_t* created = buildSubtreeIterative(lookup, iid, parentObj);
                if (created != nullptr && node->parentId != bridge::kInvalidNodeId) {
                    if (const FyreNode* parentNode = store.findNode(node->parentId)) {
                        // Compute exact visual index among mounted direct children of parentObj
                        int32_t visualIdx = 0;
                        // Account for any unowned header label (e.g. GroupBox/Card/Modal title at index 0)
                        if ((parentNode->tagName == "GroupBox" || parentNode->tagName == "Card" || parentNode->tagName == "Modal")
                            && lv_obj_get_child_count(parentObj) > 0) {
                            lv_obj_t* c0 = lv_obj_get_child(parentObj, 0);
                            if (c0 != created && lv_obj_check_type(c0, &lv_label_class) && lv_obj_get_user_data(c0) == nullptr) {
                                ++visualIdx;
                            }
                        }
                        for (bridge::NodeId sibId : parentNode->childIds) {
                            if (sibId == iid) {
                                break;
                            }
                            if (lv_obj_t* sibObj = widgetForNode(sibId);
                                sibObj != nullptr && lv_obj_get_parent(sibObj) == parentObj) {
                                ++visualIdx;
                            }
                        }
                        if (lv_obj_get_parent(created) == parentObj) {
                            lv_obj_move_to_index(created, visualIdx);
                        }
                        if (parentNode->tagName == "Grid" && parentNode->attribute("columns").has_value()) {
                            touchedParents.insert(parentNode->id);
                        }
                    }
                }
            }
        }
        for (bridge::NodeId pid : touchedParents) {
            if (const FyreNode* pNode = store.findNode(pid)) {
                syncGridChildrenLayout(*pNode, widgetForNode(pid));
            }
        }

        // 3. Incrementally update modified nodes (deduplicated; text-only fast-path skips local style resets!)
        std::unordered_set<bridge::NodeId> updatedElements;
        std::unordered_set<bridge::NodeId> textOnlyParents;
        for (bridge::NodeId uid : diff.updatedNodes) {
            const FyreNode* node = store.findNode(uid);
            if (node == nullptr) continue;
            if (node->kind == bridge::NodeKind::Text) {
                if (node->parentId != bridge::kInvalidNodeId) {
                    textOnlyParents.insert(node->parentId);
                }
                continue;
            }
            if (updatedElements.insert(uid).second) {
                if (lv_obj_t* obj = widgetForNode(uid)) {
                    syncNodePropsAndStyles(*node, obj, lookup, false);
                }
            }
        }
        for (bridge::NodeId pid : textOnlyParents) {
            if (updatedElements.find(pid) != updatedElements.end()) {
                continue; // Already synced with full element update
            }
            const FyreNode* pNode = store.findNode(pid);
            lv_obj_t* pObj = widgetForNode(pid);
            if (pNode != nullptr && pObj != nullptr) {
                syncTextContentOnly(*pNode, pObj, lookup);
            }
        }

        if (!diff.insertedNodes.empty()) {
            syncKeyboardBindings(&store);
        }
    }

    if (diff.focusChanged) {
        applyFocusTarget(diff.focusTarget);
    }

    for (const auto& scrollReq : diff.scrollRequests) {
        applyScrollRequest(scrollReq);
    }
}

void LvglReconciler::syncAllMountedWidgets(const FyreNodeStore& store, bool forceStyleResync) {
    if (m_container == nullptr || !lv_is_initialized()) {
        return;
    }
    const auto lookup = [&store](bridge::NodeId id) -> const FyreNode* {
        return store.findNode(id);
    };
    std::vector<bridge::NodeId> ids;
    ids.reserve(m_widgets.size());
    for (const auto& [nid, obj] : m_widgets) {
        if (obj != nullptr) ids.push_back(nid);
    }
    for (bridge::NodeId nid : ids) {
        const FyreNode* node = store.findNode(nid);
        lv_obj_t* obj = widgetForNode(nid);
        if (node != nullptr && obj != nullptr && node->kind == bridge::NodeKind::Element
            && node->tagName != "vml" && node->tagName != "body") {
            syncNodePropsAndStyles(*node, obj, lookup, forceStyleResync);
        }
    }
}

void LvglReconciler::renderSnapshot(const FyreNodeSnapshot& snapshot) {
    if (m_container == nullptr || !lv_is_initialized()) {
        return;
    }
    const bool prevFrozen = m_isFrozenSnapshot;
    m_isFrozenSnapshot = true;
    clearMountedTree();
    if (snapshot.rootId.has_value() && *snapshot.rootId != bridge::kInvalidNodeId) {
        const auto lookup = [&snapshot](bridge::NodeId id) -> const FyreNode* {
            return snapshot.find(id);
        };
        (void)buildSubtreeIterative(lookup, *snapshot.rootId, m_container);
    }
    m_isFrozenSnapshot = prevFrozen;
}

size_t LvglReconciler::pollAsyncMedia(const FyreNodeStore& store) {
    (void)store;
    return m_imageLoader.pollAsyncCompletions();
}

void LvglReconciler::syncGeometry(
    const FyreNodeStore& store,
    bridge::GeometrySnapshot& geometry,
    double scaleFactor) {
    if (m_container == nullptr || !lv_is_initialized()) {
        return;
    }
    lv_obj_update_layout(m_container);
    geometry.reset();

    if (lv_display_t* disp = lv_display_get_default()) {
        geometry.updateViewport(bridge::ViewportMetrics{
            static_cast<double>(lv_display_get_horizontal_resolution(disp)),
            static_cast<double>(lv_display_get_vertical_resolution(disp)),
            scaleFactor,
            60.0,
        });
    }

    // Precompute per-node direct/descendant text in a single O(N) bottom-up pass (eliminates O(N^2)!).
    constexpr size_t kMaxCachedTextBytes = 4096u;
    std::unordered_map<bridge::NodeId, std::string> textMemo;
    if (store.rootId().has_value()) {
        std::vector<bridge::NodeId> order;
        order.reserve(store.nodeCount());
        std::vector<bridge::NodeId> dfs{*store.rootId()};
        while (!dfs.empty()) {
            const bridge::NodeId nid = dfs.back();
            dfs.pop_back();
            const FyreNode* n = store.findNode(nid);
            if (n == nullptr) continue;
            order.push_back(nid);
            for (size_t i = n->childIds.size(); i > 0; --i) {
                dfs.push_back(n->childIds[i - 1]);
            }
        }
        textMemo.reserve(order.size());
        for (size_t idx = order.size(); idx > 0; --idx) {
            const bridge::NodeId nid = order[idx - 1];
            const FyreNode* n = store.findNode(nid);
            if (n == nullptr) continue;
            if (n->kind == bridge::NodeKind::Text) {
                textMemo[nid] = n->textValue.size() > kMaxCachedTextBytes
                    ? n->textValue.substr(0, kMaxCachedTextBytes)
                    : n->textValue;
            } else if (n->kind == bridge::NodeKind::Element || n->kind == bridge::NodeKind::DocumentFragment) {
                if (n->attribute("template").has_value()) {
                    continue;
                }
                std::string acc;
                for (bridge::NodeId cid : n->childIds) {
                    const auto it = textMemo.find(cid);
                    if (it != textMemo.end() && !it->second.empty()) {
                        const size_t avail = kMaxCachedTextBytes - acc.size();
                        if (avail == 0) break;
                        if (it->second.size() <= avail) {
                            acc.append(it->second);
                        } else {
                            acc.append(it->second.data(), avail);
                            break;
                        }
                    }
                }
                if (!acc.empty()) {
                    textMemo[nid] = std::move(acc);
                }
            }
        }
    }

    // Traverse REAL LVGL object tree in true paint order (pre-order depth-first, child 0..N-1)!
    int64_t zOrder = 1;
    std::vector<lv_obj_t*> stack;
    stack.push_back(m_container);

    while (!stack.empty()) {
        lv_obj_t* obj = stack.back();
        stack.pop_back();
        if (obj == nullptr || lv_obj_is_hidden(obj)) {
            continue;
        }
        if (obj != m_container && lv_obj_is_floating(obj)) {
            continue;
        }

        if (void* ud = lv_obj_get_user_data(obj); ud != nullptr) {
            auto* b = static_cast<NodeBinding*>(ud);
            if (b->reconciler == this) {
                const auto bit = m_bindings.find(b->nodeId);
                if (bit != m_bindings.end() && bit->second == b) {
                    lv_area_t coords{};
                    lv_obj_get_coords(obj, &coords);
                    const bool visible = !lv_obj_is_hidden(obj);
                    const bridge::Rect frame{
                        static_cast<double>(coords.x1),
                        static_cast<double>(coords.y1),
                        static_cast<double>(std::max<int32_t>(0, coords.x2 - coords.x1 + 1)),
                        static_cast<double>(std::max<int32_t>(0, coords.y2 - coords.y1 + 1)),
                    };

                    std::optional<bridge::ScrollMetrics> scroll;
                    if (lv_obj_is_scrollable(obj)) {
                        scroll = bridge::ScrollMetrics{
                            static_cast<double>(lv_obj_get_scroll_x(obj)),
                            static_cast<double>(lv_obj_get_scroll_y(obj)),
                            static_cast<double>(lv_obj_get_content_width(obj)),
                            static_cast<double>(lv_obj_get_content_height(obj)),
                            frame.width,
                            frame.height,
                        };
                    }

                    std::optional<std::string_view> textView;
                    if (lv_obj_check_type(obj, &lv_label_class)) {
                        if (const char* t = lv_label_get_text(obj); t != nullptr) {
                            textView = std::string_view(t);
                        }
                    } else if (const auto tit = textMemo.find(b->nodeId);
                               tit != textMemo.end() && !tit->second.empty()) {
                        textView = std::string_view(tit->second);
                    }

                    geometry.updateNode(
                        b->nodeId,
                        frame,
                        visible,
                        zOrder++,
                        scroll,
                        textView);
                }
            }
        }

        const uint32_t cnt = lv_obj_get_child_count(obj);
        for (uint32_t i = cnt; i > 0; --i) {
            stack.push_back(lv_obj_get_child(obj, static_cast<int32_t>(i - 1)));
        }
    }
}

lv_obj_t* LvglReconciler::widgetForNode(bridge::NodeId nodeId) const {
    const auto it = m_widgets.find(nodeId);
    return it != m_widgets.end() ? it->second : nullptr;
}

lv_obj_t* LvglReconciler::innerControlForNode(bridge::NodeId nodeId) const {
    if (const auto bit = m_bindings.find(nodeId); bit != m_bindings.end() && bit->second != nullptr
        && bit->second->innerControl != nullptr) {
        return bit->second->innerControl;
    }
    return widgetForNode(nodeId);
}

std::optional<AriaMetadata> LvglReconciler::ariaForNode(bridge::NodeId nodeId) const {
    const auto it = m_ariaMap.find(nodeId);
    return it != m_ariaMap.end() ? std::optional<AriaMetadata>(it->second) : std::nullopt;
}

bool LvglReconciler::captureDisplayToPng(lv_display_t* display, const std::string& pngPath) {
    if (display == nullptr || !lv_is_initialized()) {
        return false;
    }
    lv_obj_t* scr = lv_display_get_screen_active(display);
    if (scr == nullptr) {
        return false;
    }
    lv_obj_update_layout(scr);
    lv_obj_invalidate(scr);
    lv_refr_now(display);

    const uint32_t dispW = static_cast<uint32_t>(lv_display_get_horizontal_resolution(display));
    const uint32_t dispH = static_cast<uint32_t>(lv_display_get_vertical_resolution(display));

    lv_draw_buf_t* activeBuf = lv_display_get_buf_active(display);
    lv_draw_buf_t* ownedSnap = nullptr;
    lv_draw_buf_t* srcBuf = nullptr;

    if (activeBuf != nullptr && activeBuf->data != nullptr
        && activeBuf->header.w == dispW && activeBuf->header.h == dispH
        && (activeBuf->header.cf == LV_COLOR_FORMAT_XRGB8888
            || activeBuf->header.cf == LV_COLOR_FORMAT_ARGB8888)) {
        srcBuf = activeBuf;
    } else {
        ownedSnap = lv_snapshot_take(scr, LV_COLOR_FORMAT_ARGB8888);
        srcBuf = ownedSnap;
    }

    if (srcBuf == nullptr || srcBuf->data == nullptr || srcBuf->header.w == 0 || srcBuf->header.h == 0) {
        if (ownedSnap != nullptr) {
            lv_draw_buf_destroy(ownedSnap);
        }
        return false;
    }

    const uint32_t w = srcBuf->header.w;
    const uint32_t h = srcBuf->header.h;
    const uint32_t stride = srcBuf->header.stride;

    std::vector<unsigned char> rgba(static_cast<size_t>(w) * h * 4u);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* srcRow = srcBuf->data + static_cast<size_t>(y) * stride;
        unsigned char* dstRow = rgba.data() + static_cast<size_t>(y) * w * 4u;
        for (uint32_t x = 0; x < w; ++x) {
            // LV_COLOR_FORMAT_XRGB8888 / ARGB8888 is little-endian BGRA -> RGBA for PNG
            dstRow[x * 4u + 0] = srcRow[x * 4u + 2]; // R
            dstRow[x * 4u + 1] = srcRow[x * 4u + 1]; // G
            dstRow[x * 4u + 2] = srcRow[x * 4u + 0]; // B
            dstRow[x * 4u + 3] = 255u;
        }
    }
    if (ownedSnap != nullptr) {
        lv_draw_buf_destroy(ownedSnap);
    }

    unsigned char* pngBytes = nullptr;
    size_t pngSize = 0;
    const unsigned err = lodepng_encode32(&pngBytes, &pngSize, rgba.data(), w, h);
    if (err != 0 || pngBytes == nullptr || pngSize == 0) {
        if (pngBytes != nullptr) {
            lv_free(pngBytes);
        }
        return false;
    }

    std::ofstream ofs(pngPath, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        lv_free(pngBytes);
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(pngBytes), static_cast<std::streamsize>(pngSize));
    ofs.close();
    lv_free(pngBytes);
    return static_cast<bool>(ofs);
}

} // namespace fyre::lvgl
