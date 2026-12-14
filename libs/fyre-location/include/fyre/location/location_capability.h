#pragma once

#include "fyre/lvgl/capabilities.h"

#include <functional>
#include <optional>
#include <string>

namespace fyre::location {

struct GeoPosition {
    double latitude = 0.0;
    double longitude = 0.0;
    double accuracy = 10.0;
    double timestamp = 0.0;
    std::optional<double> altitude;
    std::optional<double> altitudeAccuracy;
    std::optional<double> heading;
    std::optional<double> speed;
};

// Layer 3 Privacy-Isolated Opt-In Geolocation Capability (`fyre.geolocation`, `SPEC.md` §8.2).
// NEVER linked into fyre_lvgl core, showcase, or starter unless the host app explicitly opts in.
// Returns honest {"error":"unavailable"} when no real/injected hardware provider is present.
class FyreLocationCapability final : public lvgl::FyreCapabilityProvider {
public:
    using PositionProvider = std::function<std::optional<GeoPosition>()>;

    explicit FyreLocationCapability(PositionProvider provider = {});

    [[nodiscard]] std::string_view capabilityId() const override { return "fyre.geolocation"; }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setProvider(PositionProvider provider);
    void setMockPosition(GeoPosition pos);
    void clearMockPosition() noexcept { m_mockPosition.reset(); }

private:
    PositionProvider m_provider;
    std::optional<GeoPosition> m_mockPosition;
};

} // namespace fyre::location
