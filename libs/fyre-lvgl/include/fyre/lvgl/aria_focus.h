#pragma once

#include "fyre/bridge/types.hpp"
#include "fyre/lvgl/diagnostics.h"
#include "fyre/lvgl/node_store.h"

#include <cstdint>
#include <optional>
#include <string>

namespace fyre::lvgl {

// Complete 13-attribute WAI-ARIA + aria-live metadata (`SPEC.md` §10.4).
struct AriaMetadata {
    std::string role;
    std::string label;
    std::string hint;
    bool hidden = false;
    std::optional<int32_t> level;
    std::string checked;   // "true" | "false" | "mixed" | ""
    std::optional<bool> selected;
    std::optional<bool> expanded;
    bool disabled = false;
    std::optional<double> valueNow;
    std::optional<double> valueMin;
    std::optional<double> valueMax;
    std::string valueText;
    std::string live;      // "off" | "polite" | "assertive"

    [[nodiscard]] static AriaMetadata fromNode(
        const FyreNode& node,
        std::string_view defaultRole = {},
        FyreDiagnostics* diag = nullptr);
};

} // namespace fyre::lvgl
