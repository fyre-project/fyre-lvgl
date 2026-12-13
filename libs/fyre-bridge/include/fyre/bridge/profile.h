#pragma once

#include "fyre/bridge/types.h"

#include <optional>
#include <string>
#include <string_view>

namespace fyre::bridge {

enum class LvglTargetPreset {
    Kiosk,
    Automotive,
    Watch,
    IotTft,
    DesktopSim,
};

struct ParsedAcceptProfile {
    ClientProfile profile;
    double quality = 1.0;
};

[[nodiscard]] std::string_view presetName(LvglTargetPreset preset) noexcept;
[[nodiscard]] std::optional<LvglTargetPreset> parsePresetName(std::string_view name) noexcept;

// Builds a canonical LVGL ClientProfile carrying embedded/kiosk/automotive/watch/desktop-sim params.
[[nodiscard]] ClientProfile makeLvglProfile(LvglTargetPreset preset);
[[nodiscard]] ClientProfile makeCustomLvglProfile(
    std::string target,
    int width,
    int height,
    int dpi = 160,
    std::string colorDepth = "32",
    bool touch = true,
    bool encoder = false,
    bool keypad = false,
    std::string screenShape = "rect",
    std::string colorScheme = "dark",
    bool reducedMotion = false,
    std::string locale = "en-US",
    std::string dir = "ltr",
    std::string osVersion = "9.6");

// Delegates RFC 9110 Accept serialization directly to crane_accept_format.
[[nodiscard]] std::optional<std::string> formatAcceptHeader(const ClientProfile& profile);

// Delegates RFC 9110 Accept parsing directly to crane_accept_parse_detailed (accepts legacy application/lvgl+vml).
[[nodiscard]] std::optional<ParsedAcceptProfile> parseAcceptHeader(
    std::string_view header,
    std::string_view dialectFilter = kDialectName);

} // namespace fyre::bridge
