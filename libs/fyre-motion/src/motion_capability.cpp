#include "fyre/motion/motion_capability.h"

#include <sstream>

namespace fyre::motion {

FyreMotionCapability::FyreMotionCapability(MotionProvider provider)
    : m_provider(std::move(provider)) {}

void FyreMotionCapability::setProvider(MotionProvider provider) {
    m_provider = std::move(provider);
}

void FyreMotionCapability::setMockSample(MotionSample sample) {
    m_mockSample = sample;
}

std::string FyreMotionCapability::invoke(std::string_view method, std::string_view payloadJson) {
    (void)payloadJson;
    if (method != "requestCurrentMotion" && method != "sample") {
        return R"({"ok":false,"error":"unsupported motion method"})";
    }
    std::optional<MotionSample> s;
    if (m_provider) {
        s = m_provider();
    } else if (m_mockSample.has_value()) {
        s = m_mockSample;
    }
    if (!s.has_value()) {
        return R"({"ok":false,"error":"motion sensor unavailable"})";
    }
    std::ostringstream ss;
    ss << "{\"ok\":true,\"acceleration\":{\"x\":" << s->accelX
       << ",\"y\":" << s->accelY << ",\"z\":" << s->accelZ
       << "},\"rotationRate\":{\"alpha\":" << s->rotAlpha
       << ",\"beta\":" << s->rotBeta << ",\"gamma\":" << s->rotGamma
       << "},\"attitude\":{\"roll\":" << s->roll
       << ",\"pitch\":" << s->pitch << ",\"yaw\":" << s->yaw
       << "},\"timestamp\":" << s->timestamp << "}";
    return ss.str();
}

} // namespace fyre::motion
