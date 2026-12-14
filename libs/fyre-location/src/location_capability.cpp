#include "fyre/location/location_capability.h"

#include <chrono>
#include <cmath>
#include <sstream>

namespace fyre::location {

namespace {

double currentEpochMs() {
    return static_cast<double>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
}

} // namespace

FyreLocationCapability::FyreLocationCapability(PositionProvider provider)
    : m_provider(std::move(provider)) {}

void FyreLocationCapability::setProvider(PositionProvider provider) {
    m_provider = std::move(provider);
}

void FyreLocationCapability::setMockPosition(GeoPosition pos) {
    m_mockPosition = pos;
}

std::string FyreLocationCapability::invoke(std::string_view method, std::string_view payloadJson) {
    (void)payloadJson;
    if (method != "getCurrentPosition") {
        return R"({"error":"unsupported_method"})";
    }
    std::optional<GeoPosition> pos;
    if (m_provider) {
        pos = m_provider();
    } else if (m_mockPosition.has_value()) {
        pos = m_mockPosition;
    }
    if (!pos.has_value()) {
        return R"({"error":"unavailable"})";
    }

    const double ts = (pos->timestamp > 0.0) ? pos->timestamp : currentEpochMs();
    if (!std::isfinite(pos->latitude) || !std::isfinite(pos->longitude)
        || !std::isfinite(pos->accuracy) || !std::isfinite(ts)
        || pos->latitude < -90.0 || pos->latitude > 90.0
        || pos->longitude < -180.0 || pos->longitude > 180.0
        || pos->accuracy < 0.0) {
        return R"({"error":"invalid_reading"})";
    }

    if ((pos->altitude.has_value() && !std::isfinite(*pos->altitude))
        || (pos->altitudeAccuracy.has_value() && !std::isfinite(*pos->altitudeAccuracy))
        || (pos->heading.has_value() && !std::isfinite(*pos->heading))
        || (pos->speed.has_value() && !std::isfinite(*pos->speed))) {
        return R"({"error":"invalid_reading"})";
    }

    std::ostringstream ss;
    ss << "{\"latitude\":" << pos->latitude
       << ",\"longitude\":" << pos->longitude
       << ",\"accuracy\":" << pos->accuracy
       << ",\"timestamp\":" << ts;
    if (pos->altitude.has_value()) ss << ",\"altitude\":" << *pos->altitude;
    if (pos->altitudeAccuracy.has_value()) ss << ",\"altitudeAccuracy\":" << *pos->altitudeAccuracy;
    if (pos->heading.has_value()) ss << ",\"heading\":" << *pos->heading;
    if (pos->speed.has_value()) ss << ",\"speed\":" << *pos->speed;
    ss << "}";
    return ss.str();
}

} // namespace fyre::location
