#include "fyre/notifications/notifications_capability.h"

#include <cstdio>
#include <optional>

namespace fyre::notifications {

namespace {

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20u) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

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

FyreNotificationsCapability::FyreNotificationsCapability(
    DeliveryHandler handler,
    PermissionHandler permissionHandler)
    : m_handler(std::move(handler))
    , m_permissionHandler(std::move(permissionHandler)) {}

void FyreNotificationsCapability::setPermissionHandler(PermissionHandler handler) {
    m_permissionHandler = std::move(handler);
}

void FyreNotificationsCapability::setDeliveryHandler(DeliveryHandler handler) {
    m_handler = std::move(handler);
}

std::string FyreNotificationsCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method == "requestPermission") {
        std::string status = m_permissionGranted ? "granted" : "denied";
        if (m_permissionHandler) {
            const std::string resp = m_permissionHandler();
            if (resp == "granted" || resp == "denied" || resp == "undetermined") {
                status = resp;
            } else {
                status = "denied";
            }
            m_permissionGranted = (status == "granted");
        }
        return std::string(R"({"status":")") + status + "\"}";
    }
    if (method == "post") {
        const auto titleOpt = readField(payloadJson, "title");
        if (!titleOpt.has_value() || titleOpt->empty()) {
            return R"({"delivered":false,"error":"invalid_arguments"})";
        }
        if (!m_permissionGranted) {
            return R"({"delivered":false,"error":"permission_denied"})";
        }
        const std::string id = readField(payloadJson, "id")
            .value_or("notif-" + std::to_string(m_nextId++));
        const std::string body = readField(payloadJson, "body").value_or("");
        bool delivered = true;
        if (m_handler) {
            delivered = m_handler(*titleOpt, body);
        }
        if (delivered) {
            m_posted.push_back(PostedNotification{id, *titleOpt, body});
            return std::string(R"({"delivered":true,"id":")") + jsonEscape(id) + "\"}";
        }
        return R"({"delivered":false,"error":"unavailable"})";
    }
    return R"({"error":"unsupported_method"})";
}

} // namespace fyre::notifications
