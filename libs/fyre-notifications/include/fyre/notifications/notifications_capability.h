#pragma once

#include "fyre/lvgl/capabilities.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fyre::notifications {

struct PostedNotification {
    std::string id;
    std::string title;
    std::string body;
};

// Layer 3 Privacy-Isolated Opt-In Notifications Capability (`fyre.notifications`, `SPEC.md` §8.2).
// NEVER auto-grants permission silently; defaults to "denied" unless a host permission handler
// or explicit grant authorizes notifications.
class FyreNotificationsCapability final : public lvgl::FyreCapabilityProvider {
public:
    using DeliveryHandler = std::function<bool(std::string_view title, std::string_view body)>;
    // Returns "granted", "denied", or "undetermined"
    using PermissionHandler = std::function<std::string()>;

    explicit FyreNotificationsCapability(
        DeliveryHandler handler = {},
        PermissionHandler permissionHandler = {});

    [[nodiscard]] std::string_view capabilityId() const override { return "fyre.notifications"; }
    [[nodiscard]] std::string invoke(std::string_view method, std::string_view payloadJson) override;

    void setPermissionGranted(bool granted) noexcept { m_permissionGranted = granted; }
    [[nodiscard]] bool permissionGranted() const noexcept { return m_permissionGranted; }
    void setPermissionHandler(PermissionHandler handler);
    void setDeliveryHandler(DeliveryHandler handler);
    [[nodiscard]] const std::vector<PostedNotification>& posted() const noexcept { return m_posted; }

private:
    bool m_permissionGranted = false;
    DeliveryHandler m_handler;
    PermissionHandler m_permissionHandler;
    uint64_t m_nextId = 1;
    std::vector<PostedNotification> m_posted;
};

} // namespace fyre::notifications
