#pragma once

#include "fyre/lvgl/capabilities.h"

#include <functional>
#include <optional>
#include <string>

namespace fyre::motion {

struct MotionSample {
    double accelX = 0.0;
    double accelY = 0.0;
    double accelZ = -9.81;
    double rotAlpha = 0.0;
    double rotBeta = 0.0;
    double rotGamma = 0.0;
    double roll = 0.0;
    double pitch = 0.0;
    double yaw = 0.0;
    double timestamp = 0.0;
};

// Layer 3 Privacy-Isolated Opt-In Motion/IMU Capability (`fyre.motion`, `SPEC.md` §8.2).
class FyreMotionCapability final : public lvgl::FyreCapabilityProvider {
public:
    using MotionProvider = std::function<std::optional<MotionSample>()>;

    explicit FyreMotionCapability(MotionProvider provider = {});

    [[nodiscard]] std::string_view capabilityId() const override { return "fyre.motion"; }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setProvider(MotionProvider provider);
    void setMockSample(MotionSample sample);

private:
    MotionProvider m_provider;
    std::optional<MotionSample> m_mockSample;
};

} // namespace fyre::motion
