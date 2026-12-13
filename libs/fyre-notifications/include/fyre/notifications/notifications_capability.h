#pragma once

#include "fyre/lvgl/capabilities.h"

#include <functional>
#include <string>
#include <vector>

namespace fyre::notifications {

struct PostedNotification {
    std::string title;
    std::string body;
};

// Layer 3 Privacy-Isolated Opt-In Notifications Capability (`fyre.notifications`, `SPEC.md` §8.2).
class FyreNotificationsCapability final : public lvgl::FyreCapabilityProvider {
public:
    using DeliveryHandler = std::function<bool(std::string_view title, std::string_view body)>;

    explicit FyreNotificationsCapability(DeliveryHandler handler = {});

    [[nodiscard]] std::string_view capabilityId() const override { return "fyre.notifications"; }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setPermissionGranted(bool granted) noexcept { m_permissionGranted = granted; }
    [[nodiscard]] bool permissionGranted() const noexcept { return m_permissionGranted; }
    void setDeliveryHandler(DeliveryHandler handler);
    [[nodiscard]] const std::vector<PostedNotification>& posted() const noexcept { return m_posted; }

private:
    bool m_permissionGranted = false;
    DeliveryHandler m_handler;
    std::vector<PostedNotification> m_posted;
};

} // namespace fyre::notifications
