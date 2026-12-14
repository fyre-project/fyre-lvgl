#include "fyre/lvgl/element_registry.h"

#include "fyre/lvgl/node_store.h"
#include "fyre/lvgl/profile.h"

#include <lvgl.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <exception>
#include <unordered_set>

namespace fyre::lvgl {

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

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bridge::ElementDefinitionSpec makeSpec(
    std::string tag,
    std::vector<std::string> attrs,
    bool formAssoc,
    bridge::ControlStateSchema schema,
    std::string role,
    std::vector<std::string> slots = {},
    bool ctxMods = false,
    std::vector<std::string> jsProps = {},
    std::vector<std::string> jsMethods = {},
    std::vector<std::string> events = {}) {
    bridge::ElementDefinitionSpec s;
    s.tagName = std::move(tag);
    s.observedAttributes = std::move(attrs);
    s.formAssociated = formAssoc;
    s.controlStateSchema = schema;
    s.defaultAriaRole = std::move(role);
    s.templateSlots = std::move(slots);
    s.contextSpecificModifiers = ctxMods;
    s.jsProperties = std::move(jsProps);
    s.jsMethods = std::move(jsMethods);
    s.dispatchedEvents = std::move(events);
    return s;
}

lv_obj_t* makeFlexContainer(lv_obj_t* parent, lv_flex_flow_t flow, int32_t padRow, int32_t padCol) {
    lv_obj_t* obj = lv_obj_create(parent);
    lv_obj_set_layout(obj, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(obj, flow);
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(obj, padRow, LV_PART_MAIN);
    lv_obj_set_style_pad_column(obj, padCol, LV_PART_MAIN);
    lv_obj_set_size(obj, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(obj, false);
    return obj;
}

bool isRowParent(lv_obj_t* parent) {
    if (parent == nullptr) return false;
    const lv_flex_flow_t flow = lv_obj_get_style_flex_flow(parent, LV_PART_MAIN);
    return flow == LV_FLEX_FLOW_ROW
        || flow == LV_FLEX_FLOW_ROW_WRAP
        || flow == LV_FLEX_FLOW_ROW_REVERSE
        || flow == LV_FLEX_FLOW_ROW_WRAP_REVERSE;
}

struct RegistryThemeColors {
    uint32_t cardBg;
    uint32_t cardBorder;
    uint32_t groupBg;
    uint32_t groupBorder;
    uint32_t itemBg;
    uint32_t divider;
    uint32_t textPrimary;
    uint32_t textBody;
    uint32_t modalBg;
    uint32_t dialogBg;
    uint32_t dialogBorder;
};

RegistryThemeColors themeColors(bool dark) noexcept {
    if (dark) {
        return {
            0x161F30, 0x283548,
            0x111827, 0x334155,
            0x1E293B, 0x334155,
            0xF8FAFC, 0xE2E8F0,
            0x0F172A, 0x1E293B, 0x475569,
        };
    }
    return {
        0xFFFFFF, 0xCBD5E1,
        0xF8FAFC, 0xCBD5E1,
        0xF1F5F9, 0xCBD5E1,
        0x0F172A, 0x1E293B,
        0xFFFFFF, 0xFFFFFF, 0x94A3B8,
    };
}

} // namespace

FyreElementRegistry::FyreElementRegistry() {
    registerBuiltInElements();
}

bool FyreElementRegistry::isReservedEnvelopeTag(std::string_view tagName) noexcept {
    // SPEC.md §3.2: Exact lowercase VML 2.1 Core reserved envelope tags ONLY.
    // PascalCase <Link> and <Title> are valid dialect elements!
    return bridge::isReservedEnvelopeTag(tagName);
}

bool FyreElementRegistry::isValidDialectTagName(std::string_view tagName) noexcept {
    if (tagName.empty() || isReservedEnvelopeTag(tagName)) {
        return false;
    }
    const unsigned char first = static_cast<unsigned char>(tagName.front());
    if (first >= '0' && first <= '9') {
        return false;
    }
    for (unsigned char c : tagName) {
        if (c <= 0x20u || c == 0x7Fu) {
            return false;
        }
    }
    return true;
}

void FyreElementRegistry::registerBuiltInElements() {
    using S = bridge::ControlStateSchema;

    auto add = [&](bridge::ElementDefinitionSpec spec, ViewBuilderFn builder) {
        const std::string tag = spec.tagName;
        (void)registerView(tag, std::move(spec), std::move(builder), nullptr);
    };

    // Layout & Container Widgets (17)
    add(makeSpec("VStack", {"spacing", "align", "style", "class"}, false, S::None, "group"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 8, 8);
            lv_obj_set_width(obj, isRowParent(ctx.parentObj) ? LV_SIZE_CONTENT : lv_pct(100));
            return obj;
        });

    add(makeSpec("HStack", {"spacing", "align", "wrap", "style", "class"}, false, S::None, "group"),
        [](const ViewBuildContext& ctx) {
            const bool disableWrap = (ctx.node != nullptr && ctx.node->attribute("wrap") == "false");
            const lv_flex_flow_t flow = disableWrap ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_ROW_WRAP;
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, flow, 8, 8);
            lv_obj_set_flex_align(obj, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_width(obj, isRowParent(ctx.parentObj) ? LV_SIZE_CONTENT : lv_pct(100));
            return obj;
        });

    add(makeSpec("ZStack", {"align", "style", "class"}, false, S::None, "group"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = lv_obj_create(ctx.parentObj);
            lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
            lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
            lv_obj_set_size(obj, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
            lv_obj_set_scrollable(obj, false);
            return obj;
        });

    add(makeSpec("Grid", {"columns", "spacing", "style", "class"}, false, S::None, "grid"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_ROW_WRAP, 10, 10);
            lv_obj_set_width(obj, lv_pct(100));
            return obj;
        });

    add(makeSpec("ScrollView", {"axis", "showsIndicators", "style", "class"}, false, S::None, "region"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 8, 8);
            lv_obj_set_size(obj, lv_pct(100), lv_pct(100));
            lv_obj_set_scrollable(obj, true);
            return obj;
        });

    add(makeSpec("Card", {"title", "style", "class"}, false, S::None, "region"),
        [](const ViewBuildContext& ctx) {
            const auto pal = themeColors(ctx.darkMode);
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 8, 8);
            lv_obj_set_width(obj, lv_pct(100));
            lv_obj_set_style_bg_color(obj, lv_color_hex(pal.cardBg), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
            lv_obj_set_style_border_color(obj, lv_color_hex(pal.cardBorder), LV_PART_MAIN);
            lv_obj_set_style_radius(obj, 12, LV_PART_MAIN);
            lv_obj_set_style_pad_all(obj, 14, LV_PART_MAIN);
            return obj;
        });

    add(makeSpec("GroupBox", {"title", "style", "class"}, false, S::None, "group"),
        [](const ViewBuildContext& ctx) {
            const auto pal = themeColors(ctx.darkMode);
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 8, 8);
            lv_obj_set_width(obj, lv_pct(100));
            lv_obj_set_style_bg_color(obj, lv_color_hex(pal.groupBg), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
            lv_obj_set_style_border_color(obj, lv_color_hex(pal.groupBorder), LV_PART_MAIN);
            lv_obj_set_style_radius(obj, 10, LV_PART_MAIN);
            lv_obj_set_style_pad_all(obj, 12, LV_PART_MAIN);
            return obj;
        });

    add(makeSpec("Section", {"header", "footer", "style", "class"}, false, S::None, "region", {"header", "footer"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 6, 6);
            lv_obj_set_width(obj, lv_pct(100));
            return obj;
        });

    add(makeSpec("List", {"style", "class"}, false, S::None, "list"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 6, 6);
            lv_obj_set_width(obj, lv_pct(100));
            lv_obj_set_scrollable(obj, true);
            return obj;
        });

    add(makeSpec("ListItem", {"title", "subtitle", "selected", "style", "class"}, false, S::None, "listitem", {}, false, {}, {}, {"activate"}),
        [](const ViewBuildContext& ctx) {
            const auto pal = themeColors(ctx.darkMode);
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 4, 10);
            lv_obj_set_width(obj, lv_pct(100));
            lv_obj_set_style_bg_color(obj, lv_color_hex(pal.itemBg), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
            lv_obj_set_style_border_color(obj, lv_color_hex(pal.cardBorder), LV_PART_MAIN);
            lv_obj_set_style_radius(obj, 8, LV_PART_MAIN);
            lv_obj_set_style_pad_all(obj, 10, LV_PART_MAIN);
            lv_obj_set_clickable(obj, true);
            return obj;
        });

    add(makeSpec("TabView", {"selected", "position", "style", "class"}, true, S::Selection, "tablist", {}, false, {"selected"}, {}, {"change"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = lv_tabview_create(ctx.parentObj);
            lv_tabview_set_tab_bar_size(obj, 42);
            lv_obj_set_size(obj, lv_pct(100), 240);
            return obj;
        });

    add(makeSpec("Tab", {"title", "label", "style", "class"}, false, S::None, "tab"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 8, 8);
            lv_obj_set_width(obj, lv_pct(100));
            lv_obj_set_style_pad_all(obj, 8, LV_PART_MAIN);
            return obj;
        });

    add(makeSpec("TileView", {"style", "class"}, false, S::None, "region"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = lv_tileview_create(ctx.parentObj);
            lv_obj_set_size(obj, lv_pct(100), 200);
            return obj;
        });

    add(makeSpec("Tile", {"col", "row", "dir", "style", "class"}, false, S::None, "region"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 8, 8);
            lv_obj_set_size(obj, lv_pct(100), lv_pct(100));
            lv_obj_set_style_pad_all(obj, 10, LV_PART_MAIN);
            return obj;
        });

    add(makeSpec("NavigationStack", {"style", "class"}, false, S::None, "navigation"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 8, 8);
            lv_obj_set_width(obj, lv_pct(100));
            return obj;
        });

    add(makeSpec("NavigationLink", {"href", "destination", "presentation", "title", "style", "class"}, false, S::None, "link", {}, false, {}, {}, {"activate"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* btn = lv_button_create(ctx.parentObj);
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x1D4ED8), LV_PART_MAIN);
            lv_obj_set_style_radius(btn, 8, LV_PART_MAIN);
            lv_obj_set_style_pad_hor(btn, 14, LV_PART_MAIN);
            lv_obj_set_style_pad_ver(btn, 8, LV_PART_MAIN);
            return btn;
        });

    add(makeSpec("Spacer", {"minLength", "style", "class"}, false, S::None, "presentation"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = lv_obj_create(ctx.parentObj);
            lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
            lv_obj_set_size(obj, 8, 8);
            lv_obj_set_flex_grow(obj, 1);
            lv_obj_set_scrollable(obj, false);
            return obj;
        });

    add(makeSpec("Divider", {"orientation", "style", "class"}, false, S::None, "separator", {}, true),
        [](const ViewBuildContext& ctx) {
            const auto pal = themeColors(ctx.darkMode);
            lv_obj_t* obj = lv_obj_create(ctx.parentObj);
            lv_obj_set_size(obj, lv_pct(100), 1);
            lv_obj_set_style_bg_color(obj, lv_color_hex(pal.divider), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
            lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
            lv_obj_set_scrollable(obj, false);
            return obj;
        });

    // Typography & Text Widgets (4 — including PascalCase <Title>!)
    add(makeSpec("Label", {"text", "context", "style", "class"}, false, S::None, "", {}, true),
        [](const ViewBuildContext& ctx) {
            const auto pal = themeColors(ctx.darkMode);
            lv_obj_t* lbl = lv_label_create(ctx.parentObj);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, LV_PART_MAIN);
            lv_obj_set_style_text_color(lbl, lv_color_hex(pal.textBody), LV_PART_MAIN);
            return lbl;
        });

    add(makeSpec("Text", {"text", "context", "wrap", "style", "class"}, false, S::None, "", {}, true),
        [](const ViewBuildContext& ctx) {
            const auto pal = themeColors(ctx.darkMode);
            lv_obj_t* lbl = lv_label_create(ctx.parentObj);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, LV_PART_MAIN);
            lv_obj_set_style_text_color(lbl, lv_color_hex(pal.textBody), LV_PART_MAIN);
            if (isRowParent(ctx.parentObj)) {
                lv_obj_set_width(lbl, LV_SIZE_CONTENT);
            } else {
                lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
                lv_obj_set_width(lbl, lv_pct(100));
            }
            return lbl;
        });

    add(makeSpec("Heading", {"level", "text", "style", "class"}, false, S::None, "heading", {}, true),
        [](const ViewBuildContext& ctx) {
            const auto pal = themeColors(ctx.darkMode);
            lv_obj_t* lbl = lv_label_create(ctx.parentObj);
            lv_obj_set_style_text_color(lbl, lv_color_hex(pal.textPrimary), LV_PART_MAIN);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_22, LV_PART_MAIN);
            if (!isRowParent(ctx.parentObj)) {
                lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
                lv_obj_set_width(lbl, lv_pct(100));
            }
            return lbl;
        });

    add(makeSpec("Title", {"text", "style", "class"}, false, S::None, "heading", {}, true),
        [](const ViewBuildContext& ctx) {
            const auto pal = themeColors(ctx.darkMode);
            lv_obj_t* lbl = lv_label_create(ctx.parentObj);
            lv_obj_set_style_text_color(lbl, lv_color_hex(pal.textPrimary), LV_PART_MAIN);
            lv_obj_set_style_text_font(lbl, &lv_font_montserrat_28, LV_PART_MAIN);
            if (!isRowParent(ctx.parentObj)) {
                lv_label_set_long_mode(lbl, LV_LABEL_LONG_WRAP);
                lv_obj_set_width(lbl, lv_pct(100));
            }
            return lbl;
        });

    // Buttons & Interactive Controls (16)
    add(makeSpec("Button", {"title", "variant", "role", "action", "disabled", "style", "class"}, false, S::None, "button", {}, false, {}, {"click"}, {"activate"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* btn = lv_button_create(ctx.parentObj);
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x2563EB), LV_PART_MAIN);
            lv_obj_set_style_radius(btn, 8, LV_PART_MAIN);
            lv_obj_set_style_pad_hor(btn, 14, LV_PART_MAIN);
            lv_obj_set_style_pad_ver(btn, 8, LV_PART_MAIN);
            lv_obj_set_style_shadow_width(btn, 0, LV_PART_MAIN);
            return btn;
        });

    add(makeSpec("ImageButton", {"src", "disabled", "style", "class"}, false, S::None, "button", {}, true, {}, {}, {"activate"}),
        [](const ViewBuildContext& ctx) {
            return lv_imagebutton_create(ctx.parentObj);
        });

    add(makeSpec("Switch", {"checked", "isOn", "disabled", "style", "class"}, true, S::Checked, "switch", {}, false, {"checked"}, {}, {"change"}),
        [](const ViewBuildContext& ctx) {
            return lv_switch_create(ctx.parentObj);
        });

    add(makeSpec("Checkbox", {"checked", "label", "disabled", "style", "class"}, true, S::Checked, "checkbox", {}, false, {"checked"}, {}, {"change"}),
        [](const ViewBuildContext& ctx) {
            const auto pal = themeColors(ctx.darkMode);
            lv_obj_t* cb = lv_checkbox_create(ctx.parentObj);
            lv_obj_set_style_text_font(cb, &lv_font_montserrat_16, LV_PART_MAIN);
            lv_obj_set_style_text_color(cb, lv_color_hex(pal.textBody), LV_PART_MAIN);
            return cb;
        });

    add(makeSpec("Slider", {"value", "min", "max", "in", "step", "disabled", "style", "class"}, true, S::Numeric, "slider", {}, false, {"value"}, {}, {"change"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* sl = lv_slider_create(ctx.parentObj);
            lv_obj_set_width(sl, 220);
            return sl;
        });

    add(makeSpec("Arc", {"value", "min", "max", "in", "startAngle", "endAngle", "interactive", "animate", "style", "class"}, true, S::Numeric, "slider", {}, true, {"value"}, {}, {"change"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* arc = lv_arc_create(ctx.parentObj);
            lv_obj_set_size(arc, 120, 120);
            return arc;
        });

    add(makeSpec("Bar", {"value", "min", "max", "style", "class"}, false, S::Numeric, "progressbar"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* bar = lv_bar_create(ctx.parentObj);
            lv_obj_set_size(bar, 240, 14);
            return bar;
        });

    add(makeSpec("ProgressView", {"value", "min", "max", "total", "style", "class"}, false, S::Numeric, "progressbar"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* bar = lv_bar_create(ctx.parentObj);
            lv_obj_set_size(bar, 240, 14);
            return bar;
        });

    add(makeSpec("Spinner", {"animTime", "arcLength", "style", "class"}, false, S::None, "progressbar", {}, true),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* sp = lv_spinner_create(ctx.parentObj);
            lv_obj_set_size(sp, 44, 44);
            return sp;
        });

    add(makeSpec("Roller", {"options", "selected", "visibleRows", "style", "class"}, true, S::Selection, "listbox", {}, false, {"value"}, {}, {"change"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* r = lv_roller_create(ctx.parentObj);
            lv_roller_set_visible_row_count(r, 3);
            return r;
        });

    add(makeSpec("Dropdown", {"options", "selected", "style", "class"}, true, S::Selection, "combobox", {}, false, {"value"}, {}, {"change"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* dd = lv_dropdown_create(ctx.parentObj);
            lv_obj_set_width(dd, 200);
            return dd;
        });

    add(makeSpec("Spinbox", {"value", "min", "max", "digits", "step", "style", "class"}, true, S::Numeric, "spinbutton", {}, false, {"value"}, {}, {"change"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* wrap = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_ROW, 4, 6);
            lv_obj_set_flex_align(wrap, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

            lv_obj_t* decBtn = lv_button_create(wrap);
            lv_obj_set_size(decBtn, 36, 36);
            lv_obj_set_style_bg_color(decBtn, lv_color_hex(0x2563EB), LV_PART_MAIN);
            lv_obj_set_style_radius(decBtn, 6, LV_PART_MAIN);
            lv_obj_set_style_shadow_width(decBtn, 0, LV_PART_MAIN);
            lv_obj_t* decLbl = lv_label_create(decBtn);
            lv_label_set_text(decLbl, "-");
            lv_obj_set_style_text_color(decLbl, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
            lv_obj_center(decLbl);

            lv_obj_t* sb = lv_spinbox_create(wrap);
            lv_obj_set_width(sb, 96);

            lv_obj_t* incBtn = lv_button_create(wrap);
            lv_obj_set_size(incBtn, 36, 36);
            lv_obj_set_style_bg_color(incBtn, lv_color_hex(0x2563EB), LV_PART_MAIN);
            lv_obj_set_style_radius(incBtn, 6, LV_PART_MAIN);
            lv_obj_set_style_shadow_width(incBtn, 0, LV_PART_MAIN);
            lv_obj_t* incLbl = lv_label_create(incBtn);
            lv_label_set_text(incLbl, "+");
            lv_obj_set_style_text_color(incLbl, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
            lv_obj_center(incLbl);

            return wrap;
        });

    add(makeSpec("TextArea", {"value", "placeholder", "password", "oneLine", "maxLength", "style", "class"}, true, S::Text, "textbox", {}, false, {"value"}, {"focus"}, {"input", "change"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* ta = lv_textarea_create(ctx.parentObj);
            lv_obj_set_size(ta, 320, 92);
            return ta;
        });

    add(makeSpec("TextField", {"value", "placeholder", "password", "maxLength", "style", "class"}, true, S::Text, "textbox", {}, false, {"value"}, {"focus"}, {"input", "change"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* ta = lv_textarea_create(ctx.parentObj);
            lv_textarea_set_one_line(ta, true);
            lv_obj_set_width(ta, 240);
            return ta;
        });

    add(makeSpec("Keyboard", {"mode", "targetId", "style", "class"}, false, S::None, "group"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* kb = lv_keyboard_create(ctx.parentObj);
            lv_obj_set_size(kb, lv_pct(100), 160);
            return kb;
        });

    add(makeSpec("Calendar", {"year", "month", "day", "style", "class"}, true, S::Date, "grid", {}, false, {"value"}, {}, {"change"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* cal = lv_calendar_create(ctx.parentObj);
            lv_obj_set_size(cal, 280, 250);
            (void)lv_calendar_header_arrow_create(cal);
            return cal;
        });

    // Data Visualization, Graphics & Embedded Telemetry Widgets (10)
    add(makeSpec("Chart", {"type", "points", "min", "max", "color", "style", "class"}, false, S::None, "img", {}, true),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* chart = lv_chart_create(ctx.parentObj);
            lv_obj_set_size(chart, 280, 148);
            return chart;
        });

    add(makeSpec("Table", {"headers", "data", "style", "class"}, false, S::None, "table"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* tbl = lv_table_create(ctx.parentObj);
            lv_obj_set_width(tbl, lv_pct(100));
            return tbl;
        });

    add(makeSpec("Scale", {"mode", "min", "max", "ticks", "majorEvery", "style", "class"}, false, S::None, "meter", {}, true),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* sc = lv_scale_create(ctx.parentObj);
            lv_obj_set_size(sc, 260, 52);
            return sc;
        });

    add(makeSpec("Canvas", {"width", "height", "fill", "style", "class"}, false, S::None, "img", {}, true),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* cv = lv_canvas_create(ctx.parentObj);
            lv_obj_set_style_radius(cv, 8, LV_PART_MAIN);
            lv_obj_set_style_clip_corner(cv, true, LV_PART_MAIN);
            lv_obj_set_scrollable(cv, false);
            return cv;
        });

    add(makeSpec("Line", {"points", "width", "color", "style", "class"}, false, S::None, "presentation", {}, true),
        [](const ViewBuildContext& ctx) {
            return lv_line_create(ctx.parentObj);
        });

    add(makeSpec("Led", {"color", "brightness", "on", "style", "class"}, false, S::None, "status"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* led = lv_led_create(ctx.parentObj);
            lv_obj_set_size(led, 18, 18);
            return led;
        });

    add(makeSpec("Badge", {"text", "color", "style", "class"}, false, S::None, "status", {}, true),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* box = lv_obj_create(ctx.parentObj);
            lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
            lv_obj_set_style_bg_color(box, lv_color_hex(0x0EA5E9), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_radius(box, 999, LV_PART_MAIN);
            lv_obj_set_style_border_width(box, 0, LV_PART_MAIN);
            lv_obj_set_style_pad_hor(box, 10, LV_PART_MAIN);
            lv_obj_set_style_pad_ver(box, 4, LV_PART_MAIN);
            lv_obj_set_scrollable(box, false);
            return box;
        });

    // Media, Fonts, Links, Overlays & Shapes (11)
    add(makeSpec("Image", {"src", "alt", "width", "height", "style", "class"}, false, S::None, "img", {}, true),
        [](const ViewBuildContext& ctx) {
            return lv_image_create(ctx.parentObj);
        });

    add(makeSpec("AsyncImage", {"src", "alt", "width", "height", "style", "class"}, false, S::None, "img",
                 {"phase.empty", "phase.success", "phase.failure"}, true),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 4, 4);
            return obj;
        });

    add(makeSpec("FontFace", {"family", "src", "weight", "style", "display", "data"}, false, S::None, "none", {}, false, {}, {}, {"load", "error"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = lv_obj_create(ctx.parentObj);
            lv_obj_set_size(obj, 0, 0);
            lv_obj_set_hidden(obj, true);
            return obj;
        });

    // PascalCase <Link> — explicitly valid dialect element distinct from lowercase <link> envelope tag!
    add(makeSpec("Link", {"href", "destination", "title", "style", "class"}, false, S::None, "link", {}, true, {}, {}, {"activate"}),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* btn = lv_button_create(ctx.parentObj);
            lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_style_shadow_width(btn, 0, LV_PART_MAIN);
            lv_obj_set_style_pad_all(btn, 4, LV_PART_MAIN);
            return btn;
        });

    add(makeSpec("Modal", {"open", "title", "presentation", "style", "class"}, false, S::None, "dialog", {"content"}, false, {"open"}, {}, {"dismiss"}),
        [](const ViewBuildContext& ctx) {
            const auto pal = themeColors(ctx.darkMode);
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 8, 8);
            lv_obj_set_style_bg_color(obj, lv_color_hex(pal.modalBg), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 2, LV_PART_MAIN);
            lv_obj_set_style_border_color(obj, lv_color_hex(0x38BDF8), LV_PART_MAIN);
            lv_obj_set_style_radius(obj, 14, LV_PART_MAIN);
            lv_obj_set_style_pad_all(obj, 16, LV_PART_MAIN);
            return obj;
        });

    add(makeSpec("Dialog", {"title", "message", "open", "style", "class"}, false, S::None, "dialog"),
        [](const ViewBuildContext& ctx) {
            const auto pal = themeColors(ctx.darkMode);
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 8, 8);
            lv_obj_set_style_bg_color(obj, lv_color_hex(pal.dialogBg), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 1, LV_PART_MAIN);
            lv_obj_set_style_border_color(obj, lv_color_hex(pal.dialogBorder), LV_PART_MAIN);
            lv_obj_set_style_radius(obj, 12, LV_PART_MAIN);
            lv_obj_set_style_pad_all(obj, 14, LV_PART_MAIN);
            return obj;
        });

    add(makeSpec("ContentUnavailableView", {"title", "description", "symbol", "style", "class"}, false, S::None, "status"),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = makeFlexContainer(ctx.parentObj, LV_FLEX_FLOW_COLUMN, 6, 6);
            lv_obj_set_width(obj, lv_pct(100));
            lv_obj_set_flex_align(obj, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_all(obj, 20, LV_PART_MAIN);
            return obj;
        });

    add(makeSpec("Rectangle", {"width", "height", "fill", "stroke", "style", "class"}, false, S::None, "presentation", {}, true),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = lv_obj_create(ctx.parentObj);
            lv_obj_set_size(obj, 64, 48);
            lv_obj_set_style_radius(obj, 0, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
            lv_obj_set_style_bg_color(obj, lv_color_hex(0x38BDF8), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_scrollable(obj, false);
            return obj;
        });

    add(makeSpec("RoundedRectangle", {"width", "height", "cornerRadius", "fill", "stroke", "animate", "style", "class"}, false, S::None, "presentation", {}, true),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = lv_obj_create(ctx.parentObj);
            lv_obj_set_size(obj, 72, 48);
            lv_obj_set_style_radius(obj, 12, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
            lv_obj_set_style_bg_color(obj, lv_color_hex(0x6366F1), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_scrollable(obj, false);
            return obj;
        });

    add(makeSpec("Circle", {"size", "diameter", "fill", "stroke", "style", "class"}, false, S::None, "presentation", {}, true),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = lv_obj_create(ctx.parentObj);
            lv_obj_set_size(obj, 48, 48);
            lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
            lv_obj_set_style_bg_color(obj, lv_color_hex(0x22C55E), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_scrollable(obj, false);
            return obj;
        });

    add(makeSpec("Capsule", {"width", "height", "fill", "stroke", "style", "class"}, false, S::None, "presentation", {}, true),
        [](const ViewBuildContext& ctx) {
            lv_obj_t* obj = lv_obj_create(ctx.parentObj);
            lv_obj_set_size(obj, 96, 36);
            lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, LV_PART_MAIN);
            lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
            lv_obj_set_style_bg_color(obj, lv_color_hex(0xF97316), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_scrollable(obj, false);
            return obj;
        });
}

bool FyreElementRegistry::registerView(
    std::string tagName,
    bridge::ElementDefinitionSpec spec,
    ViewBuilderFn builder,
    FyreDiagnostics* diag) {
    if (m_frozen.load(std::memory_order_acquire)) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Tag,
                DiagCode::kTagSlotOrReserved,
                "Cannot register view <" + tagName + "> after FyreEngine::start() (manifest is boot-immutable)");
        }
        return false;
    }
    if (!isValidDialectTagName(tagName)) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Tag,
                DiagCode::kTagSlotOrReserved,
                "Rejected invalid or reserved envelope tag name <" + tagName + ">");
        }
        return false;
    }
    spec.tagName = tagName;

    std::lock_guard<std::mutex> lock(m_mutex);
    const bool isNew = (m_views.find(tagName) == m_views.end());
    m_views[tagName] = ViewEntry{std::move(spec), std::move(builder)};
    if (isNew) {
        m_elementOrder.push_back(tagName);
    }
    const std::string lower = toLowerAscii(tagName);
    // First canonical casing wins in O(1) suggestion index (`SPEC.md` §3.4).
    if (m_lowerCaseIndex.find(lower) == m_lowerCaseIndex.end()) {
        m_lowerCaseIndex.emplace(lower, tagName);
    }
    return true;
}

bool FyreElementRegistry::registerThrowingView(
    std::string tagName,
    bridge::ElementDefinitionSpec spec,
    ViewBuilderFn throwingBuilder,
    FyreDiagnostics* diag) {
    const std::string capturedTag = tagName;
    ViewBuilderFn isolated = [capturedTag, fn = std::move(throwingBuilder)](const ViewBuildContext& ctx) -> lv_obj_t* {
        try {
            if (fn) {
                return fn(ctx);
            }
        } catch (const std::exception& ex) {
            if (ctx.diagnostics != nullptr) {
                ctx.diagnostics->emit(
                    DiagnosticSeverity::Error,
                    DiagnosticCategory::View,
                    DiagCode::kViewBuilderFault,
                    std::string("View builder for <") + capturedTag + "> threw exception: " + ex.what(),
                    "<" + capturedTag + ">");
            }
        } catch (...) {
            if (ctx.diagnostics != nullptr) {
                ctx.diagnostics->emit(
                    DiagnosticSeverity::Error,
                    DiagnosticCategory::View,
                    DiagCode::kViewBuilderFault,
                    std::string("View builder for <") + capturedTag + "> threw unknown exception",
                    "<" + capturedTag + ">");
            }
        }
        // Isolated fallback placeholder preserving sibling subtrees
        lv_obj_t* fallback = lv_obj_create(ctx.parentObj);
        lv_obj_set_size(fallback, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(fallback, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(fallback, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(fallback, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(fallback, false);
        return fallback;
    };
    return registerView(std::move(tagName), std::move(spec), std::move(isolated), diag);
}

bool FyreElementRegistry::registerModifier(
    std::string name,
    CustomModifierHandler handler,
    std::vector<std::string> allowedTags) {
    if (m_frozen.load(std::memory_order_acquire) || name.empty() || !handler) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_customModifiers[std::move(name)].push_back(
            RegisteredModifierEntry{std::move(handler), std::move(allowedTags)});
    }
    m_modifierGeneration.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

bool FyreElementRegistry::unregisterModifier(std::string_view name) {
    if (m_frozen.load(std::memory_order_acquire)) {
        return false;
    }
    bool erased = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        erased = m_customModifiers.erase(std::string(name)) > 0;
    }
    if (erased) {
        m_modifierGeneration.fetch_add(1, std::memory_order_acq_rel);
    }
    return erased;
}

bool FyreElementRegistry::registerFunction(std::string name, NativeFunctionHandler fn) {
    if (m_frozen.load(std::memory_order_acquire) || name.empty() || !fn) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_functions[std::move(name)] = std::move(fn);
    return true;
}

bool FyreElementRegistry::unregisterFunction(std::string_view name) {
    if (m_frozen.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_functions.erase(std::string(name)) > 0;
}

bool FyreElementRegistry::registerCapability(std::shared_ptr<FyreCapabilityProvider> provider) {
    if (m_frozen.load(std::memory_order_acquire) || !provider) {
        return false;
    }
    const std::string id(provider->capabilityId());
    if (id.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_capabilities[id] = std::move(provider);
    return true;
}

bool FyreElementRegistry::unregisterCapability(std::string_view capabilityId) {
    if (m_frozen.load(std::memory_order_acquire)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_capabilities.erase(std::string(capabilityId)) > 0;
}

std::shared_ptr<FyreCapabilityProvider> FyreElementRegistry::capability(
    std::string_view capabilityId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_capabilities.find(std::string(capabilityId));
    return it != m_capabilities.end() ? it->second : nullptr;
}

void FyreElementRegistry::freeze() {
    m_frozen.store(true, std::memory_order_release);
}

const ViewBuilderFn* FyreElementRegistry::lookupView(std::string_view tagName) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_views.find(std::string(tagName));
    return it != m_views.end() ? &it->second.builder : nullptr;
}

const bridge::ElementDefinitionSpec* FyreElementRegistry::lookupSpec(std::string_view tagName) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_views.find(std::string(tagName));
    return it != m_views.end() ? &it->second.spec : nullptr;
}

std::optional<std::string> FyreElementRegistry::suggestTagName(std::string_view tagName) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_lowerCaseIndex.find(toLowerAscii(tagName));
    if (it != m_lowerCaseIndex.end() && it->second != tagName) {
        return it->second;
    }
    return std::nullopt;
}

bool FyreElementRegistry::hasCustomModifier(std::string_view name) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_customModifiers.find(std::string(name));
    return it != m_customModifiers.end() && !it->second.empty();
}

bool FyreElementRegistry::applyCustomModifier(
    const ParsedModifierCall& call,
    const FyreNode& node,
    lv_obj_t* obj,
    FyreDiagnostics* diag) const {
    std::vector<RegisteredModifierEntry> entries;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto it = m_customModifiers.find(call.name);
        if (it == m_customModifiers.end() || it->second.empty()) {
            return false;
        }
        entries = it->second;
    }

    // LIFO override order with graceful fallback (`SPEC.md` §7.2)
    bool sawTagMismatch = false;
    for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
        if (!it->allowedTags.empty()) {
            const bool allowed = std::find(
                it->allowedTags.begin(), it->allowedTags.end(), node.tagName) != it->allowedTags.end();
            if (!allowed) {
                sawTagMismatch = true;
                continue;
            }
        }
        if (it->handler && it->handler(call, node, obj)) {
            return true;
        }
    }

    if (sawTagMismatch && diag != nullptr) {
        diag->emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Modifier,
            DiagCode::kModContextViolation,
            "Custom modifier '" + call.name + "' is restricted and incompatible with <" + node.tagName + ">",
            "<" + node.tagName + "#" + std::to_string(node.id) + ">");
        return true; // handled as context violation rather than unknown modifier
    }
    return false;
}

std::string FyreElementRegistry::invokeFunction(
    bridge::TabId tabId,
    bridge::NodeId nodeId,
    std::string_view name,
    std::string_view argumentJson) const {
    NativeFunctionHandler fn;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto it = m_functions.find(std::string(name));
        if (it != m_functions.end()) {
            fn = it->second;
        }
    }
    if (!fn) {
        return std::string(R"({"ok":false,"error":"unregistered native function: )")
            + jsonEscape(name) + "\"}";
    }
    try {
        return fn(tabId, nodeId, argumentJson);
    } catch (const std::exception& ex) {
        return std::string(R"({"ok":false,"error":")") + jsonEscape(ex.what()) + "\"}";
    } catch (...) {
        return R"({"ok":false,"error":"native function threw unknown exception"})";
    }
}

std::string FyreElementRegistry::invokeCapability(
    std::string_view capabilityId,
    std::string_view method,
    std::string_view payloadJson) const {
    auto provider = capability(capabilityId);
    if (!provider) {
        return std::string(R"({"ok":false,"error":"unregistered capability: )")
            + jsonEscape(capabilityId) + "\"}";
    }
    try {
        return provider->invoke(method, payloadJson);
    } catch (const std::exception& ex) {
        return std::string(R"({"ok":false,"error":")") + jsonEscape(ex.what()) + "\"}";
    } catch (...) {
        return R"({"ok":false,"error":"capability threw unknown exception"})";
    }
}

bridge::DialectManifest FyreElementRegistry::buildDialectManifest() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    bridge::DialectManifest manifest;
    manifest.dialect = std::string(kDialectName);
    manifest.contentType = std::string(kVmlMediaType);
    manifest.vssMediaType = std::string(kVssMediaType);

    manifest.elements.reserve(m_elementOrder.size());
    for (const std::string& tag : m_elementOrder) {
        if (const auto it = m_views.find(tag); it != m_views.end()) {
            manifest.elements.push_back(it->second.spec);
        }
    }

    std::unordered_set<std::string> modSet;
    for (const std::string& m : ModifierParser::builtInModifierNames()) {
        modSet.insert(m);
    }
    for (const auto& [name, entries] : m_customModifiers) {
        if (!entries.empty()) {
            modSet.insert(name);
        }
    }
    manifest.modifiers.assign(modSet.begin(), modSet.end());
    std::sort(manifest.modifiers.begin(), manifest.modifiers.end());

    manifest.nativeFunctions.reserve(m_functions.size());
    for (const auto& [fnName, fn] : m_functions) {
        (void)fn;
        manifest.nativeFunctions.push_back(fnName);
    }
    std::sort(manifest.nativeFunctions.begin(), manifest.nativeFunctions.end());

    manifest.capabilityIds.reserve(m_capabilities.size());
    for (const auto& [cid, prov] : m_capabilities) {
        (void)prov;
        manifest.capabilityIds.push_back(cid);
    }
    std::sort(manifest.capabilityIds.begin(), manifest.capabilityIds.end());

    return manifest;
}

bridge::DialectCapabilities FyreElementRegistry::buildDialectCapabilities() const {
    const bridge::DialectManifest manifest = buildDialectManifest();
    bridge::DialectCapabilities caps;
    caps.dialect = manifest.dialect;
    caps.hasSignatureProbe = true;
    caps.supportedElements.reserve(manifest.elements.size());
    for (const auto& el : manifest.elements) {
        caps.supportedElements.push_back(el.tagName);
    }
    caps.supportedModifiers = manifest.modifiers;
    return caps;
}

std::vector<std::string> FyreElementRegistry::registeredCapabilityIds() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::string> ids;
    ids.reserve(m_capabilities.size());
    for (const auto& [cid, prov] : m_capabilities) {
        (void)prov;
        ids.push_back(cid);
    }
    std::sort(ids.begin(), ids.end());
    return ids;
}

} // namespace fyre::lvgl
