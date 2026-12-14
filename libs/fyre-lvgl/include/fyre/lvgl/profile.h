#pragma once

#include "fyre/bridge/types.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace fyre::lvgl {

inline constexpr std::string_view kDialectName = "lvgl";
inline constexpr std::string_view kVmlMediaType = "text/lvgl+vml";
inline constexpr std::string_view kLegacyVmlMediaType = "application/lvgl+vml";
inline constexpr std::string_view kVssMediaType = "text/lvgl+vss";
inline constexpr std::string_view kSharedVssMediaType = "text/vss";

enum class LvglTargetPreset : uint8_t {
    Kiosk = 0,
    Automotive = 1,
    Watch = 2,
    IotTft = 3,
    DesktopSim = 4,
};

[[nodiscard]] std::string_view presetName(LvglTargetPreset preset) noexcept;
[[nodiscard]] std::optional<LvglTargetPreset> parsePresetName(std::string_view name) noexcept;

// Builds a canonical LVGL ClientProfile carrying embedded/kiosk/automotive/watch/desktop-sim params.
[[nodiscard]] bridge::ClientProfile makeLvglProfile(LvglTargetPreset preset);
[[nodiscard]] bridge::ClientProfile makeCustomLvglProfile(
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

} // namespace fyre::lvgl
