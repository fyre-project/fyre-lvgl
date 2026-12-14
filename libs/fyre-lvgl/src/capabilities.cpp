#include "fyre/lvgl/capabilities.h"

#include "fyre/bridge/url_sanitizer.hpp"

#if defined(FYRE_LVGL_USE_SDL) && FYRE_LVGL_USE_SDL
#include <SDL.h>
#endif

#include <cstdio>
#include <string>
#include <vector>

namespace fyre::lvgl {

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

std::optional<std::string> extractJsonStringField(std::string_view json, std::string_view fieldName) {
    const std::string needle = "\"" + std::string(fieldName) + "\"";
    const size_t keyPos = json.find(needle);
    if (keyPos == std::string_view::npos) {
        return std::nullopt;
    }
    size_t colon = json.find(':', keyPos + needle.size());
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    size_t pos = colon + 1;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\n' || json[pos] == '\r')) {
        ++pos;
    }
    if (pos >= json.size() || json[pos] != '"') {
        return std::nullopt;
    }
    ++pos;
    std::string val;
    while (pos < json.size()) {
        const char ch = json[pos++];
        if (ch == '"') {
            return val;
        }
        if (ch == '\\' && pos < json.size()) {
            const char esc = json[pos++];
            switch (esc) {
            case 'n': val.push_back('\n'); break;
            case 'r': val.push_back('\r'); break;
            case 't': val.push_back('\t'); break;
            case '"': val.push_back('"'); break;
            case '\\': val.push_back('\\'); break;
            case '/': val.push_back('/'); break;
            default: val.push_back(esc); break;
            }
        } else {
            val.push_back(ch);
        }
    }
    return std::nullopt;
}

std::vector<std::string> extractJsonStringArrayOrSingle(std::string_view json, std::string_view fieldName) {
    std::vector<std::string> out;
    if (auto single = extractJsonStringField(json, fieldName); single.has_value()) {
        out.push_back(std::move(*single));
        return out;
    }
    const std::string needle = "\"" + std::string(fieldName) + "\"";
    const size_t keyPos = json.find(needle);
    if (keyPos == std::string_view::npos) return out;
    size_t pos = json.find(':', keyPos + needle.size());
    if (pos == std::string_view::npos) return out;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\n' || json[pos] == '\r')) ++pos;
    if (pos >= json.size() || json[pos] != '[') return out;
    ++pos;
    while (pos < json.size()) {
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == ',' || json[pos] == '\t' || json[pos] == '\n' || json[pos] == '\r')) ++pos;
        if (pos >= json.size() || json[pos] == ']') break;
        if (json[pos] != '"') break;
        ++pos;
        std::string item;
        while (pos < json.size()) {
            const char ch = json[pos++];
            if (ch == '"') {
                out.push_back(std::move(item));
                break;
            }
            if (ch == '\\' && pos < json.size()) {
                item.push_back(json[pos++]);
            } else {
                item.push_back(ch);
            }
        }
    }
    return out;
}

bool extractJsonBoolField(std::string_view json, std::string_view fieldName, bool defaultValue) {
    const std::string needle = "\"" + std::string(fieldName) + "\"";
    const size_t keyPos = json.find(needle);
    if (keyPos == std::string_view::npos) {
        return defaultValue;
    }
    size_t pos = json.find(':', keyPos + needle.size());
    if (pos == std::string_view::npos) {
        return defaultValue;
    }
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\n' || json[pos] == '\r')) {
        ++pos;
    }
    if (json.substr(pos).starts_with("true")) {
        return true;
    }
    if (json.substr(pos).starts_with("false")) {
        return false;
    }
    return defaultValue;
}

bool isAllowedHapticStyle(std::string_view style) noexcept {
    return style == "light"
        || style == "medium"
        || style == "heavy"
        || style == "selection"
        || style == "success"
        || style == "warning"
        || style == "error";
}

} // namespace

// ============================================================================
// LvglClipboardCapability (`fyre.clipboard`)
// ============================================================================

LvglClipboardCapability::LvglClipboardCapability(ReadBackend readBackend, WriteBackend writeBackend)
    : m_readBackend(std::move(readBackend))
    , m_writeBackend(std::move(writeBackend)) {}

std::string LvglClipboardCapability::readText() const {
    if (m_readBackend) {
        if (auto v = m_readBackend(); v.has_value()) {
            return *v;
        }
    }
#if defined(FYRE_LVGL_USE_SDL) && FYRE_LVGL_USE_SDL
    if ((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) != 0 && SDL_HasClipboardText() == SDL_TRUE) {
        char* txt = SDL_GetClipboardText();
        if (txt != nullptr) {
            std::string res(txt);
            SDL_free(txt);
            return res;
        }
    }
#endif
    return m_fallbackBuffer;
}

bool LvglClipboardCapability::writeText(std::string_view text) {
    m_fallbackBuffer = std::string(text);
    if (m_writeBackend) {
        return m_writeBackend(text);
    }
#if defined(FYRE_LVGL_USE_SDL) && FYRE_LVGL_USE_SDL
    if ((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) != 0) {
        return SDL_SetClipboardText(m_fallbackBuffer.c_str()) == 0;
    }
#endif
    return true;
}

std::string LvglClipboardCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method == "read") {
        return std::string(R"({"text":")") + jsonEscape(readText()) + "\"}";
    }
    if (method == "write") {
        const auto txt = extractJsonStringField(payloadJson, "text");
        if (!txt.has_value()) {
            return R"({"ok":false,"error":"missing required 'text' string"})";
        }
        const bool ok = writeText(*txt);
        return ok ? R"({"ok":true})" : R"({"ok":false,"error":"clipboard write failed"})";
    }
    return R"({"ok":false,"error":"unsupported clipboard method"})";
}

// ============================================================================
// LvglFilePickerCapability (`fyre.filePicker` — user-initiated pick ONLY!)
// ============================================================================

LvglFilePickerCapability::LvglFilePickerCapability(PickHandler handler)
    : m_handler(std::move(handler)) {}

void LvglFilePickerCapability::setPickHandler(PickHandler handler) {
    m_handler = std::move(handler);
}

std::string LvglFilePickerCapability::invoke(std::string_view method, std::string_view payloadJson) {
    // Directory listing methods are unconditionally forbidden per SPEC.md §8.2 & fyre-tck!
    if (method == "list" || method == "listDirectory" || method == "readdir" || method == "scan") {
        return R"({"error":"forbidden_method"})";
    }
    if (method != "pick") {
        return R"({"error":"unsupported_method"})";
    }
    if (!m_handler) {
        return R"({"files":[],"cancelled":true,"error":"unavailable"})";
    }

    const std::vector<std::string> accept = extractJsonStringArrayOrSingle(payloadJson, "accept");
    const bool multiple = extractJsonBoolField(payloadJson, "multiple", false);
    const std::vector<PickedFileInfo> files = m_handler(accept, multiple);

    std::string out = R"({"files":[)";
    for (size_t i = 0; i < files.size(); ++i) {
        if (i > 0) out += ',';
        out += R"({"name":")" + jsonEscape(files[i].name)
            + R"(","uri":")" + jsonEscape(files[i].uri) + "\"";
        if (files[i].mimeType.has_value()) {
            out += R"(,"mimeType":")" + jsonEscape(*files[i].mimeType) + "\"";
        }
        if (files[i].size.has_value()) {
            out += ",\"size\":" + std::to_string(*files[i].size);
        }
        out += '}';
    }
    out += "],\"cancelled\":";
    out += files.empty() ? "true}" : "false}";
    return out;
}

// ============================================================================
// LvglHapticsCapability (`fyre.haptics`)
// ============================================================================

LvglHapticsCapability::LvglHapticsCapability(PulseHook hook)
    : m_hook(std::move(hook)) {}

void LvglHapticsCapability::setPulseHook(PulseHook hook) {
    m_hook = std::move(hook);
}

std::string LvglHapticsCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method != "trigger") {
        return R"({"ok":false,"error":"unsupported_method"})";
    }
    const auto styleOpt = extractJsonStringField(payloadJson, "style");
    if (!styleOpt.has_value() || !isAllowedHapticStyle(*styleOpt)) {
        return R"({"ok":false,"error":"invalid_style"})";
    }
    ++m_triggerCount;
    m_lastStyle = *styleOpt;
    if (m_hook) {
        m_hook(m_lastStyle);
    }
    return std::string(R"({"ok":true,"style":")") + jsonEscape(m_lastStyle) + "\"}";
}

// ============================================================================
// LvglShareCapability (`fyre.share` — strictly http/https URLs ONLY!)
// ============================================================================

LvglShareCapability::LvglShareCapability(ShareTransport transport)
    : m_transport(std::move(transport)) {}

void LvglShareCapability::setTransport(ShareTransport transport) {
    m_transport = std::move(transport);
}

std::string LvglShareCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method != "share") {
        return R"({"shared":false,"cancelled":false,"error":"unsupported_method"})";
    }
    const std::string title = extractJsonStringField(payloadJson, "title").value_or("");
    const std::string text = extractJsonStringField(payloadJson, "text").value_or("");
    const auto urlOpt = extractJsonStringField(payloadJson, "url");

    std::string validatedUrl;
    if (urlOpt.has_value() && !urlOpt->empty()) {
        const auto safeUrl = bridge::sanitizeUrl(*urlOpt, bridge::UrlContext::Share);
        if (!safeUrl.has_value()) {
            return R"({"shared":false,"cancelled":false,"error":"invalid_url"})";
        }
        validatedUrl = *safeUrl;
    }

    if (!m_transport) {
        return R"({"shared":false,"cancelled":false,"error":"unavailable"})";
    }
    const bool ok = m_transport(title, text, validatedUrl);
    return ok ? R"({"shared":true,"cancelled":false})"
              : R"({"shared":false,"cancelled":true})";
}

} // namespace fyre::lvgl
