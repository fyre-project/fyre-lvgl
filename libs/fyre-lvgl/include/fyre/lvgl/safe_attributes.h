#pragma once

#include "fyre/bridge/url_sanitizer.hpp"
#include "fyre/lvgl/diagnostics.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace fyre::lvgl {

struct SafeRange {
    double min = 0.0;
    double max = 100.0;
};

// Centralized attribute sanitization (`SPEC.md` §5.3 & §7.4).
class SafeAttributes {
public:
    static double parseFiniteDouble(
        std::optional<std::string_view> raw,
        double defaultValue,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    static double parseNonNegativeExtent(
        std::optional<std::string_view> raw,
        double defaultValue,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    static int32_t parseInt(
        std::optional<std::string_view> raw,
        int32_t defaultValue,
        int32_t minValue,
        int32_t maxValue,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    static SafeRange parseRange(
        std::optional<std::string_view> minAttr,
        std::optional<std::string_view> maxAttr,
        std::optional<std::string_view> inAttr,
        double defaultMin,
        double defaultMax,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    // Presence boolean: absent/"false"/"0" -> false; ""/attrName/"true"/"1" -> true.
    static bool parsePresenceBool(
        std::optional<std::string_view> raw,
        std::string_view attrName = {});

    // Explicit boolean: requires explicit "true" or "false".
    static bool parseExplicitBool(
        std::optional<std::string_view> raw,
        bool defaultValue);

    // Context-aware URL sanitization delegating to shared fyre::bridge::sanitizeUrl + custom-scheme authority guard.
    static std::optional<std::string> sanitizeUrl(
        std::optional<std::string_view> raw,
        bridge::UrlContext context,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    // Strict RFC 8259 UTF-8 JSON validation (rejects NaN, Infinity, malformed JSON -> FYRE-EVT-001).
    static bool validateCustomEventJson(
        std::string_view json,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    // Parses hex (#RGB, #RRGGBB, #RRGGBBAA), rgb(), rgba(), hsl(), or named CSS color -> 0xAARRGGBB.
    static std::optional<uint32_t> parseColorArgb(std::string_view text);
};

} // namespace fyre::lvgl
