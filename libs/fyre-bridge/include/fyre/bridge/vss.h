#pragma once

#include "fyre/bridge/types.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace fyre::bridge {

using SupportsProbeFn = std::function<bool(std::string_view modifierStatement)>;

// All VSS Core helpers delegate strictly to crane_vss_* in libcrane_mock.a.
[[nodiscard]] std::optional<std::string> stripVssComments(std::string_view css);

[[nodiscard]] std::optional<std::string> resolveVssUrl(
    std::string_view rawUrl,
    std::string_view baseUrl,
    bool allowDataScheme = false);

[[nodiscard]] std::optional<VssParsedStylesheet> parseVssStylesheet(
    std::string_view css,
    std::string_view baseUrl = {});

[[nodiscard]] std::optional<VssInlineStyle> parseVssInlineStyle(std::string_view styleText);

[[nodiscard]] std::optional<VssResolveResult> resolveVssDocument(
    const VssResolveRequest& request,
    const SupportsProbeFn& probe = {});

} // namespace fyre::bridge
