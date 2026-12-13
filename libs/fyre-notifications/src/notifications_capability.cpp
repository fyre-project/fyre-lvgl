#include "fyre/notifications/notifications_capability.h"

#include <optional>

namespace fyre::notifications {

namespace {

std::optional<std::string> readField(std::string_view json, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\"";
    const size_t pos = json.find(needle);
    if (pos == std::string_view::npos) return std::nullopt;
    size_t i = json.find(':', pos + needle.size());
    if (i == std::string_view::npos) return std::nullopt;
    ++i;
    while (i < json.size() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\n' || json[i] == '\r')) ++i;
    if (i >= json.size() || json[i] != '"') return std::nullopt;
    ++i;
    std::string val;
    while (i < json.size()) {
        const char ch = json[i++];
        if (ch == '"') return val;
        if (ch == '\\' && i < json.size()) val.push_back(json[i++]);
        else val.push_back(ch);
    }
    return std::nullopt;
}

} // namespace

FyreNotificationsCapability::FyreNotificationsCapability(DeliveryHandler handler)
    : m_handler(std::move(handler)) {}

void FyreNotificationsCapability::setDeliveryHandler(DeliveryHandler handler) {
    m_handler = std::move(handler);
}

std::string FyreNotificationsCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method == "requestPermission") {
        m_permissionGranted = true;
        return R"({"ok":true,"granted":true})";
    }
    if (method == "post") {
        if (!m_permissionGranted) {
            return R"({"ok":false,"error":"notification permission not granted"})";
        }
        const std::string title = readField(payloadJson, "title").value_or("Fyre");
        const std::string body = readField(payloadJson, "body").value_or("");
        m_posted.push_back(PostedNotification{title, body});
        if (m_handler) {
            (void)m_handler(title, body);
        }
        return R"({"ok":true,"delivered":true})";
    }
    return R"({"ok":false,"error":"unsupported notifications method"})";
}

} // namespace fyre::notifications
