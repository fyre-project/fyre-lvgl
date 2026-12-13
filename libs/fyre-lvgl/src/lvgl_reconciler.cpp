#include "fyre/lvgl/lvgl_reconciler.h"

#include "fyre/lvgl/safe_attributes.h"

#include <lvgl.h>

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
#include <cstring>
#include <fstream>
#include <sstream>

namespace fyre::lvgl {

struct LvglReconciler::NodeBinding {
    LvglReconciler* reconciler = nullptr;
    bridge::NodeId nodeId = bridge::kInvalidNodeId;
    std::string tagName;
    bool alive = true;
};

struct LvglReconciler::OwnedImageResource {
    std::shared_ptr<const DecodedImageBuffer> pixels;
    lv_image_dsc_t dsc{};
};

struct LvglReconciler::OwnedLinePoints {
    std::vector<lv_point_precise_t> points;
};

namespace {

lv_color_t argbToLvColor(uint32_t argb) noexcept {
    return lv_color_make(
        static_cast<uint8_t>((argb >> 16u) & 0xFFu),
        static_cast<uint8_t>((argb >> 8u) & 0xFFu),
        static_cast<uint8_t>(argb & 0xFFu));
}

lv_opa_t alphaToLvOpa(uint32_t argb) noexcept {
    return static_cast<lv_opa_t>((argb >> 24u) & 0xFFu);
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

lv_obj_t* findOrCreateInnerLabel(lv_obj_t* parent) {
    const uint32_t cnt = lv_obj_get_child_count(parent);
    for (uint32_t i = 0; i < cnt; ++i) {
        lv_obj_t* child = lv_obj_get_child(parent, static_cast<int32_t>(i));
        if (lv_obj_check_type(child, &lv_label_class) && lv_obj_get_user_data(child) == nullptr) {
            return child;
        }
    }
    lv_obj_t* lbl = lv_label_create(parent);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xF8FAFC), LV_PART_MAIN);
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

const FyreNode* findTemplateSlotChild(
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

lv_align_t parseLvAlign(std::string_view v) {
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

lv_text_align_t parseLvTextAlign(std::string_view v) {
    if (!v.empty() && v.front() == '.') v.remove_prefix(1);
    if (v == "center") return LV_TEXT_ALIGN_CENTER;
    if (v == "right" || v == "trailing") return LV_TEXT_ALIGN_RIGHT;
    if (v == "left" || v == "leading") return LV_TEXT_ALIGN_LEFT;
    return LV_TEXT_ALIGN_AUTO;
}

bool isLeafTextCarrier(std::string_view tag) {
    return tag == "Label" || tag == "Text" || tag == "Heading" || tag == "Title"
        || tag == "Button" || tag == "Link" || tag == "NavigationLink"
        || tag == "Badge" || tag == "Checkbox";
}

bool isFocusableControl(std::string_view tag) {
    return tag == "Button" || tag == "ImageButton" || tag == "Switch" || tag == "Checkbox"
        || tag == "Slider" || tag == "Arc" || tag == "Roller" || tag == "Dropdown"
        || tag == "Spinbox" || tag == "TextArea" || tag == "TextField"
        || tag == "Link" || tag == "NavigationLink" || tag == "ListItem";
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

void LvglReconciler::clearMountedTree() {
    m_clearing = true;
    if (m_container != nullptr && lv_is_initialized()) {
        lv_obj_clean(m_container);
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
    m_clearing = false;
}

void LvglReconciler::onObjectDeleted(bridge::NodeId nodeId, NodeBinding* binding) {
    if (m_clearing) {
        return;
    }
    m_widgets.erase(nodeId);
    m_ariaMap.erase(nodeId);
    m_imageResources.erase(nodeId);
    m_linePoints.erase(nodeId);
    const auto it = m_bindings.find(nodeId);
    if (it != m_bindings.end() && it->second == binding) {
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
    if (node.kind == bridge::NodeKind::Document || node.kind == bridge::NodeKind::DocumentFragment) {
        lv_obj_t* obj = lv_obj_create(parentObj);
        lv_obj_set_layout(obj, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(obj, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_row(obj, 8, LV_PART_MAIN);
        lv_obj_set_scrollable(obj, false);
        return obj;
    }

    if (node.kind == bridge::NodeKind::Text) {
        return nullptr; // Text nodes are folded into their parent Label/Button/Text widget
    }

    if (node.kind != bridge::NodeKind::Element) {
        return nullptr;
    }

    // VML Core envelope tags (`SPEC.md` §3.2):
    // Metadata tags inside `<head>` are non-visual; `<vml>` and `<body>` are transparent root containers.
    if (node.tagName == "head" || node.tagName == "title" || node.tagName == "link"
        || node.tagName == "style" || node.tagName == "meta" || node.tagName == "script") {
        return nullptr;
    }
    if (node.tagName == "vml" || node.tagName == "body") {
        outTransparentWrapper = true;
        lv_obj_t* envBox = lv_obj_create(parentObj);
        lv_obj_set_layout(envBox, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(envBox, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(envBox, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(envBox, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(envBox, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(envBox, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_row(envBox, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(envBox, false);
        return envBox;
    }

    // Direct children with template="..." are slot definitions rendered only when referenced.
    if (node.attribute("template").has_value()) {
        return nullptr;
    }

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
        // Transparent neutral group container (do NOT apply parent modifiers to unrelated children)
        outTransparentWrapper = true;
        lv_obj_t* group = lv_obj_create(parentObj);
        lv_obj_set_layout(group, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(group, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(group, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(group, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(group, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(group, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(group, false);
        return group;
    }

    ViewBuildContext ctx{&node, parentObj, &m_diagnostics, m_isFrozenSnapshot};
    lv_obj_t* obj = (*builder)(ctx);
    if (obj == nullptr) {
        obj = lv_obj_create(parentObj);
    }

    auto* binding = new NodeBinding{this, node.id, node.tagName, true};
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
    } else if (node.tagName == "Slider" || node.tagName == "Arc" || node.tagName == "Spinbox") {
        lv_obj_add_event_cb(
            obj,
            [](lv_event_t* e) {
                auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                if (b == nullptr || b->reconciler == nullptr || b->reconciler->m_suppressControlCallbacks) return;
                lv_obj_t* target = lv_event_get_target_obj(e);
                double val = 0.0;
                if (b->tagName == "Slider") val = static_cast<double>(lv_slider_get_value(target));
                else if (b->tagName == "Arc") val = static_cast<double>(lv_arc_get_value(target));
                else val = static_cast<double>(lv_spinbox_get_value(target));
                b->reconciler->dispatchOrSuppressInput(
                    bridge::InputEvent::editControl(b->nodeId, bridge::ControlState::numeric(val)),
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
    }

    if (isFocusableControl(node.tagName)) {
        lv_obj_add_event_cb(
            obj,
            [](lv_event_t* e) {
                auto* b = static_cast<NodeBinding*>(lv_event_get_user_data(e));
                if (b == nullptr || b->reconciler == nullptr || b->reconciler->m_suppressFocusCallbacks) return;
                b->reconciler->dispatchOrSuppressInput(
                    bridge::InputEvent::focus(b->nodeId), b->nodeId, b->tagName);
            },
            LV_EVENT_FOCUSED,
            binding);
    }

    return obj;
}

void LvglReconciler::syncNodePropsAndStyles(
    const FyreNode& node,
    lv_obj_t* obj,
    const std::function<const FyreNode*(bridge::NodeId)>& lookup) {
    if (obj == nullptr || node.kind != bridge::NodeKind::Element) {
        return;
    }

    const std::string summary = "<" + node.tagName + "#" + std::to_string(node.id) + ">";

    // WAI-ARIA 13-attribute sync (`SPEC.md` §10.4)
    const auto* spec = m_registry.lookupSpec(node.tagName);
    const std::string_view defRole = spec != nullptr ? std::string_view(spec->defaultAriaRole) : std::string_view{};
    AriaMetadata aria = AriaMetadata::fromNode(node, defRole, &m_diagnostics);
    m_ariaMap[node.id] = aria;

    if (aria.disabled) {
        lv_obj_add_state(obj, LV_STATE_DISABLED);
    } else {
        lv_obj_remove_state(obj, LV_STATE_DISABLED);
    }

    if (SafeAttributes::parsePresenceBool(node.attribute("hidden"), "hidden")) {
        lv_obj_set_hidden(obj, true);
    } else if (node.tagName != "FontFace") {
        lv_obj_set_hidden(obj, false);
    }

    // Interaction state bitmask sync
    if ((node.interactionStates & bridge::InteractionBits::kChecked) != 0) {
        lv_obj_add_state(obj, LV_STATE_CHECKED);
    }
    if ((node.interactionStates & bridge::InteractionBits::kFocus) != 0) {
        lv_obj_add_state(obj, LV_STATE_FOCUSED);
    } else {
        lv_obj_remove_state(obj, LV_STATE_FOCUSED);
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
    }

    // Widget-specific property sync
    m_suppressControlCallbacks = true;
    const std::string& tag = node.tagName;

    if (tag == "Label" || tag == "Text" || tag == "Heading" || tag == "Title") {
        std::string text = collectTextFromLookup(node, lookup);
        if (const auto ctxAttr = node.attribute("context"); ctxAttr.has_value()) {
            text = FyreLifecycleTemplateStore::resolveContextText(*ctxAttr, text, m_lifecycleCtx);
        }
        lv_label_set_text(obj, text.c_str());
        if (tag == "Heading") {
            const int32_t lvl = SafeAttributes::parseInt(node.attribute("level"), 2, 1, 6, &m_diagnostics, summary);
            const int32_t px = (lvl == 1) ? 28 : (lvl == 2) ? 22 : (lvl == 3) ? 18 : 16;
            lv_obj_set_style_text_font(obj, FyreFontRegistry::builtInFontForSize(px), LV_PART_MAIN);
        }
    } else if (tag == "Button" || tag == "Link" || tag == "NavigationLink" || tag == "Badge") {
        const std::string text = collectTextFromLookup(node, lookup);
        if (!text.empty()) {
            lv_obj_t* lbl = findOrCreateInnerLabel(obj);
            lv_label_set_text(lbl, text.c_str());
            if (tag == "Link") {
                lv_obj_set_style_text_color(lbl, lv_color_hex(0x38BDF8), LV_PART_MAIN);
                lv_obj_set_style_text_decor(lbl, LV_TEXT_DECOR_UNDERLINE, LV_PART_MAIN);
            } else if (tag == "Badge") {
                lv_obj_set_style_text_font(lbl, &lv_font_montserrat_12, LV_PART_MAIN);
            }
        }
        if (tag == "Button") {
            const auto variant = node.attribute("variant");
            const auto role = node.attribute("role");
            if (role == "destructive" || variant == "destructive") {
                lv_obj_set_style_bg_color(obj, lv_color_hex(0xDC2626), LV_PART_MAIN);
            } else if (variant == "outlined" || variant == "bordered") {
                lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
                lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
                lv_obj_set_style_border_color(obj, lv_color_hex(0x38BDF8), LV_PART_MAIN);
            } else if (variant == "plain") {
                lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
                lv_obj_set_style_shadow_width(obj, 0, LV_PART_MAIN);
            } else if (variant == "tonal") {
                lv_obj_set_style_bg_color(obj, lv_color_hex(0x1E3A5F), LV_PART_MAIN);
            }
        }
        if (tag == "Badge") {
            if (const auto col = node.attribute("color"); col.has_value()) {
                if (const auto argb = SafeAttributes::parseColorArgb(*col); argb.has_value()) {
                    lv_obj_set_style_bg_color(obj, argbToLvColor(*argb), LV_PART_MAIN);
                }
            }
        }
        if (tag == "Link" || tag == "NavigationLink") {
            const auto rawHref = node.attribute("href").has_value()
                ? node.attribute("href")
                : node.attribute("destination");
            if (rawHref.has_value()) {
                (void)SafeAttributes::sanitizeUrl(rawHref, false, true, &m_diagnostics, summary);
            }
        }
    } else if (tag == "Switch" || tag == "Checkbox") {
        if (tag == "Checkbox") {
            const std::string lbl = node.attribute("label").has_value()
                ? std::string(*node.attribute("label"))
                : collectTextFromLookup(node, lookup);
            lv_checkbox_set_text(obj, lbl.c_str());
        }
        bool checked = false;
        if (node.controlState.schema == bridge::ControlStateSchema::Checked) {
            checked = node.controlState.checkedValue;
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
        if (node.controlState.schema == bridge::ControlStateSchema::Numeric) {
            val = node.controlState.numericValue;
        }
        const int32_t iMin = static_cast<int32_t>(std::lround(rng.min));
        const int32_t iMax = static_cast<int32_t>(std::lround(rng.max));
        const int32_t iVal = std::clamp(static_cast<int32_t>(std::lround(val)), iMin, iMax);
        const lv_anim_enable_t anim = m_reducedMotion ? LV_ANIM_OFF : LV_ANIM_OFF;

        if (tag == "Slider") {
            lv_slider_set_range(obj, iMin, iMax);
            lv_slider_set_value(obj, iVal, anim);
        } else if (tag == "Arc") {
            lv_arc_set_range(obj, iMin, iMax);
            lv_arc_set_value(obj, iVal);
            if (!SafeAttributes::parseExplicitBool(node.attribute("interactive"), true)) {
                lv_obj_remove_style(obj, nullptr, LV_PART_KNOB);
                lv_obj_set_clickable(obj, false);
            }
        } else if (tag == "Bar" || tag == "ProgressView") {
            lv_bar_set_range(obj, iMin, iMax);
            lv_bar_set_value(obj, iVal, anim);
        } else if (tag == "Spinbox") {
            lv_spinbox_set_range(obj, iMin, iMax);
            const int32_t digits = SafeAttributes::parseInt(node.attribute("digits"), 4, 1, 9, &m_diagnostics, summary);
            lv_spinbox_set_digit_format(obj, static_cast<uint32_t>(digits), 0);
            lv_spinbox_set_value(obj, iVal);
        }
    } else if (tag == "TextArea" || tag == "TextField") {
        if (const auto ph = node.attribute("placeholder"); ph.has_value()) {
            lv_textarea_set_placeholder_text(obj, std::string(*ph).c_str());
        }
        if (SafeAttributes::parsePresenceBool(node.attribute("password"), "password")) {
            lv_textarea_set_password_mode(obj, true);
        }
        std::string txt;
        if (node.controlState.schema == bridge::ControlStateSchema::Text) {
            txt = node.controlState.textValue;
        } else if (const auto v = node.attribute("value"); v.has_value()) {
            txt = std::string(*v);
        }
        const char* cur = lv_textarea_get_text(obj);
        if (cur == nullptr || txt != cur) {
            lv_textarea_set_text(obj, txt.c_str());
        }
    } else if (tag == "Dropdown" || tag == "Roller") {
        if (const auto opts = node.attribute("options"); opts.has_value()) {
            std::string normalized;
            for (const std::string& item : splitCsv(*opts, ',')) {
                if (!normalized.empty()) normalized.push_back('\n');
                normalized += item;
            }
            if (tag == "Dropdown") {
                lv_dropdown_set_options(obj, normalized.c_str());
            } else {
                lv_roller_set_options(obj, normalized.c_str(), LV_ROLLER_MODE_NORMAL);
            }
        }
        if (const auto sel = node.attribute("selected"); sel.has_value()) {
            const uint32_t idx = static_cast<uint32_t>(
                SafeAttributes::parseInt(sel, 0, 0, 1024, &m_diagnostics, summary));
            if (tag == "Dropdown") {
                lv_dropdown_set_selected(obj, idx);
            } else {
                lv_roller_set_selected(obj, idx, LV_ANIM_OFF);
            }
        }
    } else if (tag == "Led") {
        if (const auto col = node.attribute("color"); col.has_value()) {
            if (const auto argb = SafeAttributes::parseColorArgb(*col); argb.has_value()) {
                lv_led_set_color(obj, argbToLvColor(*argb));
            }
        }
        const bool isOn = SafeAttributes::parseExplicitBool(node.attribute("on"), true);
        if (isOn) {
            lv_led_on(obj);
        } else {
            lv_led_off(obj);
        }
    } else if (tag == "Calendar") {
        const uint32_t year = static_cast<uint32_t>(SafeAttributes::parseInt(node.attribute("year"), 2026, 1970, 2200, &m_diagnostics, summary));
        const uint32_t month = static_cast<uint32_t>(SafeAttributes::parseInt(node.attribute("month"), 12, 1, 12, &m_diagnostics, summary));
        const uint32_t day = static_cast<uint32_t>(SafeAttributes::parseInt(node.attribute("day"), 13, 1, 31, &m_diagnostics, summary));
        lv_calendar_set_today_date(obj, year, month, day);
        lv_calendar_set_month_shown(obj, year, month);
    } else if (tag == "Chart") {
        const auto chartType = node.attribute("type");
        if (chartType == "bar") {
            lv_chart_set_type(obj, LV_CHART_TYPE_BAR);
        } else if (chartType == "scatter") {
            lv_chart_set_type(obj, LV_CHART_TYPE_SCATTER);
        } else {
            lv_chart_set_type(obj, LV_CHART_TYPE_LINE);
        }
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
            if (cols.size() > kMaxCols) {
                cols.resize(kMaxCols);
            }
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
        if (modeAttr == "round") {
            lv_scale_set_mode(obj, LV_SCALE_MODE_ROUND_INNER);
        } else if (modeAttr == "vertical") {
            lv_scale_set_mode(obj, LV_SCALE_MODE_VERTICAL_LEFT);
        } else {
            lv_scale_set_mode(obj, LV_SCALE_MODE_HORIZONTAL_BOTTOM);
        }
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
    } else if (tag == "Image" || tag == "AsyncImage") {
        const auto srcAttr = node.attribute("src");
        std::shared_ptr<const DecodedImageBuffer> imgBuf;
        if (srcAttr.has_value() && !srcAttr->empty()) {
            imgBuf = m_imageLoader.load(*srcAttr, &m_diagnostics, summary);
        }

        if (tag == "Image") {
            if (imgBuf && imgBuf->width > 0 && imgBuf->height > 0) {
                auto owned = std::make_unique<OwnedImageResource>();
                owned->pixels = imgBuf;
                owned->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
                owned->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
                owned->dsc.header.w = imgBuf->width;
                owned->dsc.header.h = imgBuf->height;
                owned->dsc.header.stride = imgBuf->width * 4u;
                owned->dsc.data_size = static_cast<uint32_t>(imgBuf->argb8888.size());
                owned->dsc.data = imgBuf->argb8888.data();
                lv_image_set_src(obj, &owned->dsc);
                m_imageResources[node.id] = std::move(owned);
            }
        } else {
            // AsyncImage with phase.empty / phase.success / phase.failure template slots (`SPEC.md` §10.2)
            lv_obj_clean(obj);
            if (!srcAttr.has_value() || srcAttr->empty()) {
                if (const FyreNode* slot = findTemplateSlotChild(node, "phase.empty", lookup)) {
                    (void)buildSubtreeIterative(lookup, slot->id, obj);
                } else {
                    lv_obj_t* sp = lv_spinner_create(obj);
                    lv_obj_set_size(sp, 32, 32);
                }
            } else if (imgBuf && imgBuf->width > 0 && imgBuf->height > 0) {
                lv_obj_t* imgObj = lv_image_create(obj);
                auto owned = std::make_unique<OwnedImageResource>();
                owned->pixels = imgBuf;
                owned->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
                owned->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
                owned->dsc.header.w = imgBuf->width;
                owned->dsc.header.h = imgBuf->height;
                owned->dsc.header.stride = imgBuf->width * 4u;
                owned->dsc.data_size = static_cast<uint32_t>(imgBuf->argb8888.size());
                owned->dsc.data = imgBuf->argb8888.data();
                lv_image_set_src(imgObj, &owned->dsc);
                m_imageResources[node.id] = std::move(owned);
            } else {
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
                    lv_obj_set_style_text_color(altLbl, lv_color_hex(0xF87171), LV_PART_MAIN);
                }
            }
        }
    } else if (tag == "FontFace") {
        bridge::FontFacePayload ff;
        ff.family = std::string(node.attribute("family").value_or(""));
        if (const auto s = node.attribute("src"); s.has_value()) ff.sourceUrl = std::string(*s);
        if (const auto d = node.attribute("data"); d.has_value()) ff.data = std::string(*d);
        ff.weight = static_cast<uint16_t>(SafeAttributes::parseInt(node.attribute("weight"), 400, 100, 900, &m_diagnostics, summary));
        const bool loaded = m_fontRegistry.registerFontFace(ff, &m_diagnostics, summary);
        dispatchOrSuppressInput(
            bridge::InputEvent::customEvent(
                node.id,
                loaded ? "load" : "error",
                std::string("{\"family\":\"") + ff.family + "\"}"),
            node.id,
            tag);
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
        lv_obj_t* tLbl = lv_label_create(obj);
        lv_label_set_text(tLbl, std::string(node.attribute("title").value_or("Unavailable")).c_str());
        lv_obj_set_style_text_font(tLbl, &lv_font_montserrat_18, LV_PART_MAIN);
        lv_obj_set_style_text_color(tLbl, lv_color_hex(0xF8FAFC), LV_PART_MAIN);
        if (const auto desc = node.attribute("description"); desc.has_value()) {
            lv_obj_t* dLbl = lv_label_create(obj);
            lv_label_set_text(dLbl, std::string(*desc).c_str());
            lv_obj_set_style_text_color(dLbl, lv_color_hex(0x94A3B8), LV_PART_MAIN);
        }
    }

    m_suppressControlCallbacks = false;

    // Apply VSS resolved styles or inline style="..."
    applyModifiersToObject(node, obj, lookup);
}

void LvglReconciler::applyModifiersToObject(
    const FyreNode& node,
    lv_obj_t* obj,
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
                continue;
            }
        }
        applySingleBuiltInModifier(call, node, obj, lookup);
    }
}

void LvglReconciler::applySingleBuiltInModifier(
    const ParsedModifierCall& call,
    const FyreNode& node,
    lv_obj_t* obj,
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

    if (m == "bg_color" || m == "background" || m == "fill") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_bg_color(obj, argbToLvColor(argb), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, alphaToLvOpa(argb), LV_PART_MAIN);
        }
    } else if (m == "bg_opa" || m == "opa" || m == "opacity") {
        if (call.args.empty()) { emitBadArgs("Expected opacity"); return; }
        lv_opa_t opa = LV_OPA_COVER;
        if (call.args[0].kind == ModifierArg::Kind::Percent) {
            opa = static_cast<lv_opa_t>(std::clamp(std::lround(call.args[0].numberValue * 2.55), 0l, 255l));
        } else if (call.args[0].kind == ModifierArg::Kind::Number) {
            const double v = call.args[0].numberValue;
            opa = (v <= 1.0 && v >= 0.0 && (m == "opacity" || v <= 1.0))
                ? static_cast<lv_opa_t>(std::clamp(std::lround(v * 255.0), 0l, 255l))
                : static_cast<lv_opa_t>(std::clamp(std::lround(v), 0l, 255l));
        } else {
            emitBadArgs("Expected 0..1, 0..255, or %");
            return;
        }
        if (m == "bg_opa") {
            lv_obj_set_style_bg_opa(obj, opa, LV_PART_MAIN);
        } else {
            lv_obj_set_style_opa(obj, opa, LV_PART_MAIN);
        }
    } else if (m == "bg_grad_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_bg_grad_color(obj, argbToLvColor(argb), LV_PART_MAIN);
            lv_obj_set_style_bg_grad_dir(obj, LV_GRAD_DIR_VER, LV_PART_MAIN);
        }
    } else if (m == "bg_grad_dir") {
        if (call.args.empty()) { emitBadArgs("Expected hor|ver|none"); return; }
        const std::string& d = call.args[0].rawText;
        lv_grad_dir_t dir = LV_GRAD_DIR_NONE;
        if (d == "hor" || d == ".hor" || d == "horizontal") dir = LV_GRAD_DIR_HOR;
        else if (d == "ver" || d == ".ver" || d == "vertical") dir = LV_GRAD_DIR_VER;
        lv_obj_set_style_bg_grad_dir(obj, dir, LV_PART_MAIN);
    } else if (m == "text_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_text_color(obj, argbToLvColor(argb), LV_PART_MAIN);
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
            int32_t sz = 14;
            if (call.args.size() > 1 && call.args[1].kind == ModifierArg::Kind::Number) {
                sz = static_cast<int32_t>(std::lround(call.args[1].numberValue));
            }
            font = m_fontRegistry.resolveFont(call.args[0].rawText, 400, bridge::FontStyle::Normal, sz);
        }
        if (font != nullptr) {
            lv_obj_set_style_text_font(obj, font, LV_PART_MAIN);
        }
    } else if (m == "text_align") {
        if (call.args.empty()) { emitBadArgs("Expected left|center|right"); return; }
        lv_obj_set_style_text_align(obj, parseLvTextAlign(call.args[0].rawText), LV_PART_MAIN);
    } else if (m == "text_decor") {
        if (call.args.empty()) { emitBadArgs("Expected underline|strikethrough|none"); return; }
        lv_text_decor_t dec = LV_TEXT_DECOR_NONE;
        if (call.args[0].rawText.find("underline") != std::string::npos) dec = LV_TEXT_DECOR_UNDERLINE;
        else if (call.args[0].rawText.find("strike") != std::string::npos) dec = LV_TEXT_DECOR_STRIKETHROUGH;
        lv_obj_set_style_text_decor(obj, dec, LV_PART_MAIN);
    } else if (m == "text_letter_space") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_text_letter_space(obj, v, LV_PART_MAIN);
    } else if (m == "text_line_space") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_text_line_space(obj, v, LV_PART_MAIN);
    } else if (m == "text_opa") {
        int32_t v = 255;
        if (requireNumber(0, v)) lv_obj_set_style_text_opa(obj, static_cast<lv_opa_t>(std::clamp(v, 0, 255)), LV_PART_MAIN);
    } else if (m == "bold") {
        lv_obj_set_style_text_font(obj, &lv_font_montserrat_16, LV_PART_MAIN);
    } else if (m == "italic") {
        lv_obj_set_style_text_letter_space(obj, 1, LV_PART_MAIN);
    } else if (m == "pad_all" || m == "padding") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_pad_all(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "pad_hor") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_pad_hor(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "pad_ver") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_pad_ver(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "pad_top") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_pad_top(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "pad_bottom") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_pad_bottom(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "pad_left") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_pad_left(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "pad_right") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_pad_right(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "pad_row") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_pad_row(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "pad_column") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_pad_column(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "radius" || m == "corner_radius") {
        if (!call.args.empty() && (call.args[0].rawText == ".circle" || call.args[0].rawText == "circle")) {
            lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        } else {
            int32_t v = 0;
            if (requireNumber(0, v)) lv_obj_set_style_radius(obj, std::max(0, v), LV_PART_MAIN);
        }
    } else if (m == "border_width") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_border_width(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "border_color" || m == "stroke") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_border_color(obj, argbToLvColor(argb), LV_PART_MAIN);
            lv_obj_set_style_border_opa(obj, alphaToLvOpa(argb), LV_PART_MAIN);
            if (m == "stroke" && call.args.size() > 1 && call.args[1].kind == ModifierArg::Kind::Number) {
                lv_obj_set_style_border_width(
                    obj, std::max(0, static_cast<int32_t>(std::lround(call.args[1].numberValue))), LV_PART_MAIN);
            }
        }
    } else if (m == "border_opa") {
        int32_t v = 255;
        if (requireNumber(0, v)) lv_obj_set_style_border_opa(obj, static_cast<lv_opa_t>(std::clamp(v, 0, 255)), LV_PART_MAIN);
    } else if (m == "outline_width") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_outline_width(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "outline_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) lv_obj_set_style_outline_color(obj, argbToLvColor(argb), LV_PART_MAIN);
    } else if (m == "outline_pad") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_outline_pad(obj, v, LV_PART_MAIN);
    } else if (m == "shadow_width") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_shadow_width(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "shadow_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) lv_obj_set_style_shadow_color(obj, argbToLvColor(argb), LV_PART_MAIN);
    } else if (m == "shadow_opa") {
        int32_t v = 128;
        if (requireNumber(0, v)) lv_obj_set_style_shadow_opa(obj, static_cast<lv_opa_t>(std::clamp(v, 0, 255)), LV_PART_MAIN);
    } else if (m == "shadow_ofs_x") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_shadow_offset_x(obj, v, LV_PART_MAIN);
    } else if (m == "shadow_ofs_y") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_shadow_offset_y(obj, v, LV_PART_MAIN);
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
        if (m == "width") lv_obj_set_width(obj, dim);
        else lv_obj_set_height(obj, dim);
    } else if (m == "size") {
        int32_t w = 0, h = 0;
        if (requireNumber(0, w)) {
            if (call.args.size() > 1 && call.args[1].kind == ModifierArg::Kind::Number) {
                h = static_cast<int32_t>(std::lround(call.args[1].numberValue));
            } else {
                h = w;
            }
            lv_obj_set_size(obj, std::max(0, w), std::max(0, h));
        }
    } else if (m == "min_width") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_min_width(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "max_width") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_max_width(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "min_height") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_min_height(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "max_height") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_max_height(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "flex_grow") {
        int32_t v = 1;
        if (requireNumber(0, v)) lv_obj_set_flex_grow(obj, static_cast<uint8_t>(std::clamp(v, 0, 255)));
    } else if (m == "flex_flow") {
        if (call.args.empty()) { emitBadArgs("Expected row|column|row_wrap"); return; }
        const std::string& f = call.args[0].rawText;
        lv_flex_flow_t flow = LV_FLEX_FLOW_COLUMN;
        if (f.find("row_wrap") != std::string::npos) flow = LV_FLEX_FLOW_ROW_WRAP;
        else if (f.find("row") != std::string::npos) flow = LV_FLEX_FLOW_ROW;
        lv_obj_set_flex_flow(obj, flow);
    } else if (m == "align") {
        if (call.args.empty()) { emitBadArgs("Expected alignment enum"); return; }
        lv_obj_set_align(obj, parseLvAlign(call.args[0].rawText));
    } else if (m == "arc_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) lv_obj_set_style_arc_color(obj, argbToLvColor(argb), LV_PART_INDICATOR);
    } else if (m == "arc_width") {
        int32_t v = 8;
        if (requireNumber(0, v)) {
            lv_obj_set_style_arc_width(obj, std::max(1, v), LV_PART_MAIN);
            lv_obj_set_style_arc_width(obj, std::max(1, v), LV_PART_INDICATOR);
        }
    } else if (m == "arc_rounded") {
        const bool rounded = call.args.empty() || call.args[0].boolValue;
        lv_obj_set_style_arc_rounded(obj, rounded, LV_PART_INDICATOR);
    } else if (m == "arc_opa") {
        int32_t v = 255;
        if (requireNumber(0, v)) lv_obj_set_style_arc_opa(obj, static_cast<lv_opa_t>(std::clamp(v, 0, 255)), LV_PART_INDICATOR);
    } else if (m == "indicator_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_bg_color(obj, argbToLvColor(argb), LV_PART_INDICATOR);
            lv_obj_set_style_arc_color(obj, argbToLvColor(argb), LV_PART_INDICATOR);
        }
    } else if (m == "knob_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) lv_obj_set_style_bg_color(obj, argbToLvColor(argb), LV_PART_KNOB);
    } else if (m == "line_color") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) lv_obj_set_style_line_color(obj, argbToLvColor(argb), LV_PART_MAIN);
    } else if (m == "line_width") {
        int32_t v = 2;
        if (requireNumber(0, v)) lv_obj_set_style_line_width(obj, std::max(1, v), LV_PART_MAIN);
    } else if (m == "line_rounded") {
        const bool r = call.args.empty() || call.args[0].boolValue;
        lv_obj_set_style_line_rounded(obj, r, LV_PART_MAIN);
    } else if (m == "line_dash_width") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_line_dash_width(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "line_dash_gap") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_line_dash_gap(obj, std::max(0, v), LV_PART_MAIN);
    } else if (m == "img_recolor") {
        uint32_t argb = 0;
        if (requireColor(0, argb)) {
            lv_obj_set_style_image_recolor(obj, argbToLvColor(argb), LV_PART_MAIN);
            lv_obj_set_style_image_recolor_opa(obj, LV_OPA_50, LV_PART_MAIN);
        }
    } else if (m == "img_recolor_opa") {
        int32_t v = 255;
        if (requireNumber(0, v)) lv_obj_set_style_image_recolor_opa(obj, static_cast<lv_opa_t>(std::clamp(v, 0, 255)), LV_PART_MAIN);
    } else if (m == "img_opa") {
        int32_t v = 255;
        if (requireNumber(0, v)) lv_obj_set_style_image_opa(obj, static_cast<lv_opa_t>(std::clamp(v, 0, 255)), LV_PART_MAIN);
    } else if (m == "anim_time") {
        int32_t ms = 150;
        if (requireNumber(0, ms)) {
            lv_obj_set_style_anim_duration(obj, m_reducedMotion ? 0u : static_cast<uint32_t>(std::max(0, ms)), LV_PART_MAIN);
        }
    } else if (m == "clip_corner") {
        const bool en = call.args.empty() || call.args[0].boolValue;
        lv_obj_set_style_clip_corner(obj, en, LV_PART_MAIN);
    } else if (m == "scrollable") {
        const bool en = call.args.empty() || call.args[0].boolValue;
        lv_obj_set_scrollable(obj, en);
    } else if (m == "hidden") {
        const bool en = call.args.empty() || call.args[0].boolValue;
        lv_obj_set_hidden(obj, en);
    } else if (m == "translate_x") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_translate_x(obj, v, LV_PART_MAIN);
    } else if (m == "translate_y") {
        int32_t v = 0;
        if (requireNumber(0, v)) lv_obj_set_style_translate_y(obj, v, LV_PART_MAIN);
    } else if (m == "transform_scale") {
        int32_t v = 256;
        if (requireNumber(0, v)) lv_obj_set_style_transform_scale(obj, std::clamp(v, 16, 1024), LV_PART_MAIN);
    } else if (m == "overlay" || m == "sheet") {
        // Check `:slot` reference -> emit FYRE-TAG-003 if missing!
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
                    for (bridge::NodeId cid : slotChild->childIds) {
                        (void)buildSubtreeIterative(lookup, cid, obj);
                    }
                }
            }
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
    };

    lv_obj_t* rootObj = nullptr;
    std::vector<BuildTask> stack;
    stack.push_back(BuildTask{rootId, parentObj});

    while (!stack.empty()) {
        const BuildTask task = stack.back();
        stack.pop_back();

        const FyreNode* node = lookup(task.nodeId);
        if (node == nullptr) {
            continue;
        }
        if (node->kind == bridge::NodeKind::Text) {
            continue;
        }

        // Special handling for <TabView> children (<Tab title="...">)
        lv_obj_t* targetParent = task.parent;
        if (node->tagName == "Tab" && lv_obj_check_type(task.parent, &lv_tabview_class)) {
            const std::string tabTitle = std::string(
                node->attribute("title").value_or(node->attribute("label").value_or("Tab")));
            targetParent = lv_tabview_add_tab(task.parent, tabTitle.c_str());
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

        // Avoid duplicating leaf text children or AsyncImage slot children
        if (node->tagName == "AsyncImage" || node->tagName == "ContentUnavailableView"
            || isLeafTextCarrier(node->tagName)) {
            continue;
        }

        for (size_t i = node->childIds.size(); i > 0; --i) {
            stack.push_back(BuildTask{node->childIds[i - 1], obj});
        }
    }

    return rootObj;
}

void LvglReconciler::applyScrollRequest(const CommitApplyResult::ScrollRequest& req) {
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
        if (lv_obj_t* obj = widgetForNode(*target)) {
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
    } else {
        // 1. Remove deleted LVGL objects (deleting root of removed subtree cleans children via LV_EVENT_DELETE)
        for (bridge::NodeId rid : diff.removedNodes) {
            if (const auto it = m_widgets.find(rid); it != m_widgets.end()) {
                lv_obj_t* obj = it->second;
                if (obj != nullptr) {
                    lv_obj_delete(obj);
                }
            }
        }

        // 2. Insert newly created subtrees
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
                (void)buildSubtreeIterative(lookup, iid, parentObj);
            }
        }

        // 3. Incrementally update modified nodes
        for (bridge::NodeId uid : diff.updatedNodes) {
            const FyreNode* node = store.findNode(uid);
            lv_obj_t* obj = widgetForNode(uid);
            if (node != nullptr && obj != nullptr) {
                syncNodePropsAndStyles(*node, obj, lookup);
            }
        }
    }

    if (diff.focusChanged) {
        applyFocusTarget(diff.focusTarget);
    }

    for (const auto& scrollReq : diff.scrollRequests) {
        applyScrollRequest(scrollReq);
    }
}

void LvglReconciler::renderSnapshot(const FyreNodeSnapshot& snapshot) {
    if (m_container == nullptr || !lv_is_initialized()) {
        return;
    }
    const bool prevFrozen = m_isFrozenSnapshot;
    m_isFrozenSnapshot = true;
    clearMountedTree();
    if (snapshot.rootId != bridge::kInvalidNodeId) {
        const auto lookup = [&snapshot](bridge::NodeId id) -> const FyreNode* {
            return snapshot.find(id);
        };
        (void)buildSubtreeIterative(lookup, snapshot.rootId, m_container);
    }
    m_isFrozenSnapshot = prevFrozen;
}

void LvglReconciler::syncGeometry(const FyreNodeStore& store, bridge::GeometrySnapshot& geometry) {
    if (m_container == nullptr || !lv_is_initialized()) {
        return;
    }
    lv_obj_update_layout(m_container);
    geometry.reset();

    if (lv_display_t* disp = lv_display_get_default()) {
        geometry.updateViewport(bridge::ViewportMetrics{
            static_cast<double>(lv_display_get_horizontal_resolution(disp)),
            static_cast<double>(lv_display_get_vertical_resolution(disp)),
            1.0,
            60.0,
        });
    }

    int64_t zOrder = 1;
    for (const auto& [nid, obj] : m_widgets) {
        if (obj == nullptr) continue;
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
            const int32_t sx = lv_obj_get_scroll_x(obj);
            const int32_t sy = lv_obj_get_scroll_y(obj);
            scroll = bridge::ScrollMetrics{
                static_cast<double>(sx),
                static_cast<double>(sy),
                static_cast<double>(lv_obj_get_content_width(obj)),
                static_cast<double>(lv_obj_get_content_height(obj)),
                frame.width,
                frame.height,
            };
        }

        std::optional<std::string> text;
        if (lv_obj_check_type(obj, &lv_label_class)) {
            const char* t = lv_label_get_text(obj);
            if (t != nullptr) text = std::string(t);
        } else {
            const std::string collected = store.collectTextContent(nid);
            if (!collected.empty()) text = collected;
        }

        geometry.updateNode(
            nid,
            frame,
            visible,
            zOrder++,
            scroll,
            text.has_value() ? std::optional<std::string_view>(*text) : std::nullopt);
    }
}

lv_obj_t* LvglReconciler::widgetForNode(bridge::NodeId nodeId) const {
    const auto it = m_widgets.find(nodeId);
    return it != m_widgets.end() ? it->second : nullptr;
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
