#include "fyre/lvgl/aria_focus.h"

#include "fyre/lvgl/safe_attributes.h"

namespace fyre::lvgl {

AriaMetadata AriaMetadata::fromNode(
    const FyreNode& node,
    std::string_view defaultRole,
    FyreDiagnostics* diag) {
    AriaMetadata aria;
    const std::string summary = "<" + node.tagName + "#" + std::to_string(node.id) + ">";

    // 1. role
    if (const auto r = node.attribute("role"); r.has_value() && !r->empty()) {
        aria.role = std::string(*r);
    } else {
        aria.role = std::string(defaultRole);
    }

    // 2. aria-label (falls back to `alt` on Image/AsyncImage for accessible image description)
    if (const auto lbl = node.attribute("aria-label"); lbl.has_value()) {
        aria.label = std::string(*lbl);
    } else if (const auto alt = node.attribute("alt"); alt.has_value()
               && (node.tagName == "Image" || node.tagName == "AsyncImage")) {
        aria.label = std::string(*alt);
    }

    // 3. aria-hint / aria-description
    if (const auto hint = node.attribute("aria-hint"); hint.has_value()) {
        aria.hint = std::string(*hint);
    } else if (const auto desc = node.attribute("aria-description"); desc.has_value()) {
        aria.hint = std::string(*desc);
    }

    // 4. aria-hidden
    aria.hidden = SafeAttributes::parseExplicitBool(node.attribute("aria-hidden"), false);

    // 5. aria-level (1..6)
    if (const auto lvl = node.attribute("aria-level"); lvl.has_value()) {
        aria.level = SafeAttributes::parseInt(lvl, 1, 1, 6, diag, summary);
    }

    // 6. aria-checked ("true" | "false" | "mixed")
    if (const auto chk = node.attribute("aria-checked"); chk.has_value()) {
        if (*chk == "true" || *chk == "false" || *chk == "mixed") {
            aria.checked = std::string(*chk);
        }
    }

    // 7. aria-selected
    if (const auto sel = node.attribute("aria-selected"); sel.has_value()) {
        aria.selected = SafeAttributes::parseExplicitBool(sel, false);
    }

    // 8. aria-expanded
    if (const auto exp = node.attribute("aria-expanded"); exp.has_value()) {
        aria.expanded = SafeAttributes::parseExplicitBool(exp, false);
    }

    // 9. aria-disabled
    aria.disabled = SafeAttributes::parseExplicitBool(node.attribute("aria-disabled"), false)
        || SafeAttributes::parsePresenceBool(node.attribute("disabled"), "disabled")
        || ((node.interactionStates & bridge::InteractionBits::kDisabled) != 0);

    // 10. aria-valuenow
    if (const auto now = node.attribute("aria-valuenow"); now.has_value()) {
        aria.valueNow = SafeAttributes::parseFiniteDouble(now, 0.0, diag, summary);
    }

    // 11. aria-valuemin
    if (const auto mn = node.attribute("aria-valuemin"); mn.has_value()) {
        aria.valueMin = SafeAttributes::parseFiniteDouble(mn, 0.0, diag, summary);
    }

    // 12. aria-valuemax
    if (const auto mx = node.attribute("aria-valuemax"); mx.has_value()) {
        aria.valueMax = SafeAttributes::parseFiniteDouble(mx, 100.0, diag, summary);
    }

    // 13. aria-valuetext
    if (const auto vt = node.attribute("aria-valuetext"); vt.has_value()) {
        aria.valueText = std::string(*vt);
    }

    // (+14) aria-live
    if (const auto lv = node.attribute("aria-live"); lv.has_value()) {
        aria.live = std::string(*lv);
    } else if (aria.role == "alert") {
        aria.live = "assertive";
    } else if (aria.role == "status") {
        aria.live = "polite";
    } else {
        aria.live = "off";
    }

    return aria;
}

} // namespace fyre::lvgl
