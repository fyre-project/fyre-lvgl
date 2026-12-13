#include "fyre/location/location_capability.h"

#include <sstream>

namespace fyre::location {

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
    if (method != "requestCurrentPosition" && method != "getCurrentPosition") {
        return R"({"ok":false,"error":"unsupported geolocation method"})";
    }
    std::optional<GeoPosition> pos;
    if (m_provider) {
        pos = m_provider();
    } else if (m_mockPosition.has_value()) {
        pos = m_mockPosition;
    }
    if (!pos.has_value()) {
        return R"({"ok":false,"error":"geolocation unavailable or permission denied"})";
    }
    std::ostringstream ss;
    ss << "{\"ok\":true,\"latitude\":" << pos->latitude
       << ",\"longitude\":" << pos->longitude
       << ",\"accuracy\":" << pos->accuracy;
    if (pos->altitude.has_value()) ss << ",\"altitude\":" << *pos->altitude;
    if (pos->altitudeAccuracy.has_value()) ss << ",\"altitudeAccuracy\":" << *pos->altitudeAccuracy;
    if (pos->heading.has_value()) ss << ",\"heading\":" << *pos->heading;
    if (pos->speed.has_value()) ss << ",\"speed\":" << *pos->speed;
    ss << "}";
    return ss.str();
}

} // namespace fyre::location
