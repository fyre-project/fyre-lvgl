#include "fyre/lvgl/capabilities.h"

#if defined(FYRE_LVGL_USE_SDL) && FYRE_LVGL_USE_SDL
#include <SDL.h>
#endif

#include <filesystem>
#include <string>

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
                out += ' ';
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
            default: val.push_back(esc); break;
            }
        } else {
            val.push_back(ch);
        }
    }
    return std::nullopt;
}

bool extractJsonBoolField(std::string_view json, std::string_view fieldName, bool defaultValue) {
    const std::string needle = "\"" + std::string(fieldName) + "\"";
    const size_t keyPos = json.find(needle);
    if (keyPos == std::string_view::npos) {
        return defaultValue;
    }
    const size_t colon = json.find(':', keyPos + needle.size());
    if (colon == std::string_view::npos) {
        return defaultValue;
    }
    const std::string_view tail = json.substr(colon + 1);
    const size_t t = tail.find("true");
    const size_t f = tail.find("false");
    if (t != std::string_view::npos && (f == std::string_view::npos || t < f)) {
        return true;
    }
    if (f != std::string_view::npos) {
        return false;
    }
    return defaultValue;
}

} // namespace

// ============================================================================
// LvglClipboardCapability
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
    if (method == "read" || method == "readString") {
        return std::string(R"({"ok":true,"text":")") + jsonEscape(readText()) + "\"}";
    }
    if (method == "write" || method == "writeString") {
        const auto txt = extractJsonStringField(payloadJson, "text");
        const bool ok = writeText(txt.value_or(""));
        return ok ? R"({"ok":true})" : R"({"ok":false,"error":"clipboard write failed"})";
    }
    return R"({"ok":false,"error":"unsupported clipboard method"})";
}

// ============================================================================
// LvglFilePickerCapability
// ============================================================================

LvglFilePickerCapability::LvglFilePickerCapability(PickHandler handler, std::string rootDir)
    : m_handler(std::move(handler))
    , m_rootDir(std::move(rootDir)) {}

void LvglFilePickerCapability::setPickHandler(PickHandler handler) {
    m_handler = std::move(handler);
}

std::string LvglFilePickerCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method == "pick" || method == "pickFiles") {
        const std::string accept = extractJsonStringField(payloadJson, "accept").value_or("*");
        const bool multiple = extractJsonBoolField(payloadJson, "multiple", false);
        std::vector<std::string> files;
        if (m_handler) {
            files = m_handler(accept, multiple);
        }
        std::string out = R"({"ok":true,"files":[)";
        for (size_t i = 0; i < files.size(); ++i) {
            if (i > 0) out += ',';
            out += '"';
            out += jsonEscape(files[i]);
            out += '"';
        }
        out += "]}";
        return out;
    }
    if (method == "list") {
        std::string out = R"({"ok":true,"entries":[)";
        std::error_code ec;
        size_t count = 0;
        for (const auto& entry : std::filesystem::directory_iterator(m_rootDir, ec)) {
            if (count >= 64) break;
            if (count > 0) out += ',';
            out += '"';
            out += jsonEscape(entry.path().filename().string());
            out += '"';
            ++count;
        }
        out += "]}";
        return out;
    }
    return R"({"ok":false,"error":"unsupported filePicker method"})";
}

// ============================================================================
// LvglHapticsCapability
// ============================================================================

LvglHapticsCapability::LvglHapticsCapability(PulseHook hook)
    : m_hook(std::move(hook)) {}

void LvglHapticsCapability::setPulseHook(PulseHook hook) {
    m_hook = std::move(hook);
}

std::string LvglHapticsCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method == "trigger" || method == "impact") {
        std::string style = extractJsonStringField(payloadJson, "style")
            .value_or(extractJsonStringField(payloadJson, "kind").value_or("medium"));
        ++m_triggerCount;
        m_lastStyle = style;
        if (m_hook) {
            m_hook(style);
        }
        return std::string(R"({"ok":true,"style":")") + jsonEscape(style) + "\"}";
    }
    return R"({"ok":false,"error":"unsupported haptics method"})";
}

// ============================================================================
// LvglShareCapability
// ============================================================================

LvglShareCapability::LvglShareCapability(ShareTransport transport)
    : m_transport(std::move(transport)) {}

void LvglShareCapability::setTransport(ShareTransport transport) {
    m_transport = std::move(transport);
}

std::string LvglShareCapability::invoke(std::string_view method, std::string_view payloadJson) {
    if (method != "share") {
        return R"({"ok":false,"error":"unsupported share method"})";
    }
    if (!m_transport) {
        return R"({"ok":false,"error":"share transport unavailable on headless LVGL target"})";
    }
    const std::string title = extractJsonStringField(payloadJson, "title").value_or("");
    const std::string text = extractJsonStringField(payloadJson, "text").value_or("");
    const std::string url = extractJsonStringField(payloadJson, "url").value_or("");
    const bool ok = m_transport(title, text, url);
    return ok ? R"({"ok":true})" : R"({"ok":false,"error":"share transport rejected payload"})";
}

} // namespace fyre::lvgl
