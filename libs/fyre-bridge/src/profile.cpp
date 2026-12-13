#include "fyre/bridge/profile.h"

#include "fyre/bridge/wire.h"
#include "crane_mock.h"

#include <algorithm>
#include <cctype>

namespace fyre::bridge {

namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

} // namespace

std::string_view presetName(LvglTargetPreset preset) noexcept {
    switch (preset) {
    case LvglTargetPreset::Kiosk: return "kiosk";
    case LvglTargetPreset::Automotive: return "automotive";
    case LvglTargetPreset::Watch: return "watch";
    case LvglTargetPreset::IotTft: return "iot-tft";
    case LvglTargetPreset::DesktopSim: return "desktop-sim";
    }
    return "desktop-sim";
}

std::optional<LvglTargetPreset> parsePresetName(std::string_view name) noexcept {
    const std::string lower = toLowerAscii(name);
    if (lower == "kiosk") return LvglTargetPreset::Kiosk;
    if (lower == "automotive" || lower == "auto") return LvglTargetPreset::Automotive;
    if (lower == "watch" || lower == "round-watch") return LvglTargetPreset::Watch;
    if (lower == "iot-tft" || lower == "embedded" || lower == "tft" || lower == "iot") {
        return LvglTargetPreset::IotTft;
    }
    if (lower == "desktop-sim" || lower == "desktop" || lower == "sim") {
        return LvglTargetPreset::DesktopSim;
    }
    return std::nullopt;
}

ClientProfile makeCustomLvglProfile(
    std::string target,
    int width,
    int height,
    int dpi,
    std::string colorDepth,
    bool touch,
    bool encoder,
    bool keypad,
    std::string screenShape,
    std::string colorScheme,
    bool reducedMotion,
    std::string locale,
    std::string dir,
    std::string osVersion) {
    ClientProfile p;
    p.dialect = std::string(kDialectName);
    p.mediaType = std::string(kVmlMediaType);

    std::string primaryInput = "touch";
    if (!touch && encoder) {
        primaryInput = "crown";
    } else if (!touch && keypad) {
        primaryInput = "keyboard";
    } else if (target == "desktop-sim") {
        primaryInput = "pointer";
    }

    p.params = {
        {"target", std::move(target)},
        {"os", std::move(osVersion)},
        {"input", std::move(primaryInput)},
        {"dpi", std::to_string(dpi)},
        {"color-depth", std::move(colorDepth)},
        {"touch", touch ? "true" : "false"},
        {"encoder", encoder ? "true" : "false"},
        {"keypad", keypad ? "true" : "false"},
        {"screen-shape", std::move(screenShape)},
        {"width", std::to_string(width)},
        {"height", std::to_string(height)},
        {"scale", "1"},
        {"color-scheme", std::move(colorScheme)},
        {"contrast", "standard"},
        {"reduced-motion", reducedMotion ? "true" : "false"},
        {"locale", std::move(locale)},
        {"dir", std::move(dir)},
    };
    return p;
}

ClientProfile makeLvglProfile(LvglTargetPreset preset) {
    switch (preset) {
    case LvglTargetPreset::Kiosk:
        return makeCustomLvglProfile(
            "kiosk", 1024, 600, 145, "32", true, false, false, "rect", "dark");
    case LvglTargetPreset::Automotive:
        return makeCustomLvglProfile(
            "automotive", 1280, 480, 170, "32", true, true, true, "rect", "dark");
    case LvglTargetPreset::Watch:
        return makeCustomLvglProfile(
            "watch", 360, 360, 326, "16", true, true, false, "round", "dark");
    case LvglTargetPreset::IotTft:
        return makeCustomLvglProfile(
            "embedded", 480, 320, 165, "16", true, false, true, "rect", "dark");
    case LvglTargetPreset::DesktopSim:
        return makeCustomLvglProfile(
            "desktop-sim", 1280, 800, 130, "32", true, true, true, "rect", "dark");
    }
    return makeCustomLvglProfile(
        "desktop-sim", 1280, 800, 130, "32", true, true, true, "rect", "dark");
}

std::optional<std::string> formatAcceptHeader(const ClientProfile& profile) {
    WireEncoder enc;
    enc.writeClientProfile(profile);
    crane_bytes_t wire{enc.bytes().data(), enc.bytes().size()};
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_accept_format(wire, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    std::string header;
    if (out.ptr != nullptr && out.len > 0) {
        header.assign(reinterpret_cast<const char*>(out.ptr), out.len);
    }
    crane_bytes_free(out);
    return header;
}

std::optional<ParsedAcceptProfile> parseAcceptHeader(
    std::string_view header,
    std::string_view dialectFilter) {
    crane_bytes_t hdr{reinterpret_cast<const uint8_t*>(header.data()), header.size()};
    crane_bytes_t flt{reinterpret_cast<const uint8_t*>(dialectFilter.data()), dialectFilter.size()};
    crane_owned_bytes_t out{nullptr, 0};
    double quality = 0.0;
    if (crane_accept_parse_detailed(hdr, flt, &out, &quality) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    WireDecoder dec(out.ptr, out.len);
    ClientProfile prof;
    const bool ok = dec.readClientProfile(prof);
    crane_bytes_free(out);
    if (!ok) {
        return std::nullopt;
    }
    return ParsedAcceptProfile{std::move(prof), quality};
}

} // namespace fyre::bridge
