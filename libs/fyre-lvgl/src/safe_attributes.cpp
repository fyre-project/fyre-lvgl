#include "fyre/lvgl/safe_attributes.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <unordered_map>

namespace fyre::lvgl {

namespace {

std::string_view trimAscii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bool parseStrictDecimalDouble(std::string_view raw, double& out) {
    const std::string_view s = trimAscii(raw);
    if (s.empty()) {
        return false;
    }
    // Reject hex floats (0x...) and non-decimal tokens like NaN/Inf explicitly
    const std::string lower = toLowerAscii(s);
    if (lower.find("0x") != std::string::npos
        || lower.find("nan") != std::string::npos
        || lower.find("inf") != std::string::npos) {
        return false;
    }

    std::string buf(s);
    char* endPtr = nullptr;
    const double val = std::strtod(buf.c_str(), &endPtr);
    if (endPtr == buf.c_str() || endPtr != buf.c_str() + buf.size() || !std::isfinite(val)) {
        return false;
    }
    out = val;
    return true;
}

uint32_t clampByte(double v) {
    if (!std::isfinite(v) || v <= 0.0) return 0u;
    if (v >= 255.0) return 255u;
    return static_cast<uint32_t>(std::lround(v));
}

// Strict RFC 8259 JSON validator (iterative depth-capped, rejects NaN/Infinity/trailing garbage).
class StrictJsonValidator {
public:
    explicit StrictJsonValidator(std::string_view s) : m_s(s) {}

    bool validate() {
        skipWs();
        if (!parseValue(0)) {
            return false;
        }
        skipWs();
        return m_pos == m_s.size();
    }

private:
    static constexpr int kMaxDepth = 64;

    void skipWs() {
        while (m_pos < m_s.size()) {
            const char c = m_s[m_pos];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++m_pos;
            } else {
                break;
            }
        }
    }

    bool parseValue(int depth) {
        if (depth > kMaxDepth || m_pos >= m_s.size()) {
            return false;
        }
        const char c = m_s[m_pos];
        if (c == '{') return parseObject(depth + 1);
        if (c == '[') return parseArray(depth + 1);
        if (c == '"') return parseString();
        if (c == 't') return consumeLiteral("true");
        if (c == 'f') return consumeLiteral("false");
        if (c == 'n') return consumeLiteral("null");
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        return false;
    }

    bool consumeLiteral(std::string_view lit) {
        if (m_pos + lit.size() > m_s.size()) {
            return false;
        }
        if (m_s.substr(m_pos, lit.size()) != lit) {
            return false;
        }
        m_pos += lit.size();
        return true;
    }

    bool parseString() {
        if (m_pos >= m_s.size() || m_s[m_pos] != '"') {
            return false;
        }
        ++m_pos;
        while (m_pos < m_s.size()) {
            const unsigned char ch = static_cast<unsigned char>(m_s[m_pos++]);
            if (ch == '"') {
                return true;
            }
            if (ch < 0x20u) {
                return false;
            }
            if (ch == '\\') {
                if (m_pos >= m_s.size()) {
                    return false;
                }
                const char esc = m_s[m_pos++];
                if (esc == '"' || esc == '\\' || esc == '/' || esc == 'b'
                    || esc == 'f' || esc == 'n' || esc == 'r' || esc == 't') {
                    continue;
                }
                if (esc == 'u') {
                    if (m_pos + 4 > m_s.size()) {
                        return false;
                    }
                    for (int i = 0; i < 4; ++i) {
                        if (!std::isxdigit(static_cast<unsigned char>(m_s[m_pos++]))) {
                            return false;
                        }
                    }
                    continue;
                }
                return false;
            }
        }
        return false;
    }

    bool parseNumber() {
        const size_t start = m_pos;
        if (m_s[m_pos] == '-') {
            ++m_pos;
            if (m_pos >= m_s.size()) return false;
        }
        if (m_s[m_pos] == '0') {
            ++m_pos;
        } else if (m_s[m_pos] >= '1' && m_s[m_pos] <= '9') {
            while (m_pos < m_s.size() && std::isdigit(static_cast<unsigned char>(m_s[m_pos]))) {
                ++m_pos;
            }
        } else {
            return false;
        }
        if (m_pos < m_s.size() && m_s[m_pos] == '.') {
            ++m_pos;
            if (m_pos >= m_s.size() || !std::isdigit(static_cast<unsigned char>(m_s[m_pos]))) {
                return false;
            }
            while (m_pos < m_s.size() && std::isdigit(static_cast<unsigned char>(m_s[m_pos]))) {
                ++m_pos;
            }
        }
        if (m_pos < m_s.size() && (m_s[m_pos] == 'e' || m_s[m_pos] == 'E')) {
            ++m_pos;
            if (m_pos < m_s.size() && (m_s[m_pos] == '+' || m_s[m_pos] == '-')) {
                ++m_pos;
            }
            if (m_pos >= m_s.size() || !std::isdigit(static_cast<unsigned char>(m_s[m_pos]))) {
                return false;
            }
            while (m_pos < m_s.size() && std::isdigit(static_cast<unsigned char>(m_s[m_pos]))) {
                ++m_pos;
            }
        }
        std::string numStr(m_s.substr(start, m_pos - start));
        char* endPtr = nullptr;
        const double val = std::strtod(numStr.c_str(), &endPtr);
        return endPtr == numStr.c_str() + numStr.size() && std::isfinite(val);
    }

    bool parseObject(int depth) {
        ++m_pos; // '{'
        skipWs();
        if (m_pos < m_s.size() && m_s[m_pos] == '}') {
            ++m_pos;
            return true;
        }
        while (m_pos < m_s.size()) {
            skipWs();
            if (!parseString()) return false;
            skipWs();
            if (m_pos >= m_s.size() || m_s[m_pos] != ':') return false;
            ++m_pos;
            skipWs();
            if (!parseValue(depth)) return false;
            skipWs();
            if (m_pos >= m_s.size()) return false;
            if (m_s[m_pos] == '}') {
                ++m_pos;
                return true;
            }
            if (m_s[m_pos] != ',') return false;
            ++m_pos;
        }
        return false;
    }

    bool parseArray(int depth) {
        ++m_pos; // '['
        skipWs();
        if (m_pos < m_s.size() && m_s[m_pos] == ']') {
            ++m_pos;
            return true;
        }
        while (m_pos < m_s.size()) {
            skipWs();
            if (!parseValue(depth)) return false;
            skipWs();
            if (m_pos >= m_s.size()) return false;
            if (m_s[m_pos] == ']') {
                ++m_pos;
                return true;
            }
            if (m_s[m_pos] != ',') return false;
            ++m_pos;
        }
        return false;
    }

    std::string_view m_s;
    size_t m_pos = 0;
};

} // namespace

double SafeAttributes::parseFiniteDouble(
    std::optional<std::string_view> raw,
    double defaultValue,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    if (!raw.has_value()) {
        return defaultValue;
    }
    double val = defaultValue;
    if (!parseStrictDecimalDouble(*raw, val)) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                DiagCode::kAttrInvalid,
                "Invalid non-finite or malformed numeric attribute value: '" + std::string(*raw) + "'",
                nodeSummary,
                "Expected finite decimal number");
        }
        return defaultValue;
    }
    return val;
}

double SafeAttributes::parseNonNegativeExtent(
    std::optional<std::string_view> raw,
    double defaultValue,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    if (!raw.has_value()) {
        return defaultValue;
    }
    std::string_view trimmed = trimAscii(*raw);
    if (trimmed.size() > 2 && trimmed.substr(trimmed.size() - 2) == "px") {
        trimmed.remove_suffix(2);
    }
    double val = defaultValue;
    if (!parseStrictDecimalDouble(trimmed, val) || val < 0.0) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                DiagCode::kAttrInvalid,
                "Negative or invalid extent attribute value: '" + std::string(*raw) + "'",
                nodeSummary,
                "Expected finite extent >= 0");
        }
        return defaultValue;
    }
    return val;
}

int32_t SafeAttributes::parseInt(
    std::optional<std::string_view> raw,
    int32_t defaultValue,
    int32_t minValue,
    int32_t maxValue,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    if (!raw.has_value()) {
        return defaultValue;
    }
    double val = static_cast<double>(defaultValue);
    if (!parseStrictDecimalDouble(*raw, val)) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                DiagCode::kAttrInvalid,
                "Malformed integer attribute value: '" + std::string(*raw) + "'",
                nodeSummary);
        }
        return defaultValue;
    }
    const auto clamped = std::clamp(
        static_cast<int64_t>(std::llround(val)),
        static_cast<int64_t>(minValue),
        static_cast<int64_t>(maxValue));
    return static_cast<int32_t>(clamped);
}

SafeRange SafeAttributes::parseRange(
    std::optional<std::string_view> minAttr,
    std::optional<std::string_view> maxAttr,
    std::optional<std::string_view> inAttr,
    double defaultMin,
    double defaultMax,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    double lo = defaultMin;
    double hi = defaultMax;

    if (inAttr.has_value()) {
        const std::string_view trimmed = trimAscii(*inAttr);
        size_t sep = trimmed.find("...");
        size_t sepLen = 3;
        if (sep == std::string_view::npos) {
            sep = trimmed.find("..");
            sepLen = 2;
        }
        if (sep != std::string_view::npos) {
            lo = parseFiniteDouble(trimmed.substr(0, sep), defaultMin, diag, nodeSummary);
            hi = parseFiniteDouble(trimmed.substr(sep + sepLen), defaultMax, diag, nodeSummary);
        } else if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                DiagCode::kAttrInvalid,
                "Invalid range expression in attribute 'in': '" + std::string(*inAttr) + "'",
                nodeSummary,
                "Expected 'min...max' or 'min..max'");
        }
    }

    if (minAttr.has_value()) {
        lo = parseFiniteDouble(minAttr, lo, diag, nodeSummary);
    }
    if (maxAttr.has_value()) {
        hi = parseFiniteDouble(maxAttr, hi, diag, nodeSummary);
    }
    if (lo > hi) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                DiagCode::kAttrInvalid,
                "Inverted numeric range (min > max); normalizing bounds safely",
                nodeSummary);
        }
        std::swap(lo, hi);
    }
    return SafeRange{lo, hi};
}

bool SafeAttributes::parsePresenceBool(
    std::optional<std::string_view> raw,
    std::string_view attrName) {
    if (!raw.has_value()) {
        return false;
    }
    const std::string lowered = toLowerAscii(trimAscii(*raw));
    if (lowered == "false" || lowered == "0") {
        return false;
    }
    if (lowered.empty() || lowered == "true" || lowered == "1") {
        return true;
    }
    if (!attrName.empty() && lowered == toLowerAscii(attrName)) {
        return true;
    }
    return false;
}

bool SafeAttributes::parseExplicitBool(
    std::optional<std::string_view> raw,
    bool defaultValue) {
    if (!raw.has_value()) {
        return defaultValue;
    }
    const std::string lowered = toLowerAscii(trimAscii(*raw));
    if (lowered == "true") return true;
    if (lowered == "false") return false;
    return defaultValue;
}

std::optional<std::string> SafeAttributes::sanitizeUrl(
    std::optional<std::string_view> raw,
    bool allowDataScheme,
    bool allowLocalAsset,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    if (!raw.has_value()) {
        return std::nullopt;
    }
    const std::string_view trimmed = trimAscii(*raw);
    if (trimmed.empty()) {
        return std::nullopt;
    }

    auto reject = [&](std::string_view reason) -> std::optional<std::string> {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Attribute,
                DiagCode::kAttrInvalid,
                std::string("Rejected unsafe URL '") + std::string(trimmed) + "': " + std::string(reason),
                nodeSummary);
        }
        return std::nullopt;
    };

    for (unsigned char c : trimmed) {
        if (c < 0x20u || c == 0x7Fu || c == '\\') {
            return reject("contains control characters or backslash");
        }
    }
    const std::string lower = toLowerAscii(trimmed);
    if (lower.find("%00") != std::string::npos || lower.find("%5c") != std::string::npos) {
        return reject("contains encoded null byte or backslash");
    }
    if (lower.find("/../") != std::string::npos
        || lower.ends_with("/..")
        || lower.starts_with("../")
        || lower == "..") {
        return reject("contains dot-segment path traversal");
    }

    const size_t colon = lower.find(':');
    if (colon != std::string::npos) {
        const std::string_view scheme(lower.data(), colon);
        if (scheme == "http" || scheme == "https" || scheme == "fyre") {
            return std::string(trimmed);
        }
        if (scheme == "data") {
            if (allowDataScheme) {
                return std::string(trimmed);
            }
            return reject("data: scheme is not allowed in this context");
        }
        if (scheme == "javascript" || scheme == "vbscript" || scheme == "file") {
            return reject("forbidden URL scheme");
        }
        return reject("unsupported URL scheme");
    }

    // Relative path or local asset
    if (allowLocalAsset || trimmed.starts_with('/')) {
        return std::string(trimmed);
    }
    return reject("relative URL not permitted here");
}

bool SafeAttributes::validateCustomEventJson(
    std::string_view json,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    StrictJsonValidator validator(json);
    if (!validator.validate()) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Event,
                DiagCode::kEvtInvalidJson,
                "CustomEvent / AttributeMutation detail JSON is malformed or contains non-finite numbers",
                nodeSummary);
        }
        return false;
    }
    return true;
}

std::optional<uint32_t> SafeAttributes::parseColorArgb(std::string_view text) {
    const std::string lower = toLowerAscii(trimAscii(text));
    if (lower.empty()) {
        return std::nullopt;
    }

    if (lower.front() == '#') {
        const std::string_view hex = std::string_view(lower).substr(1);
        auto hexVal = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            return -1;
        };
        for (char c : hex) {
            if (hexVal(c) < 0) return std::nullopt;
        }
        if (hex.size() == 3) {
            const uint32_t r = static_cast<uint32_t>(hexVal(hex[0]) * 17);
            const uint32_t g = static_cast<uint32_t>(hexVal(hex[1]) * 17);
            const uint32_t b = static_cast<uint32_t>(hexVal(hex[2]) * 17);
            return 0xFF000000u | (r << 16u) | (g << 8u) | b;
        }
        if (hex.size() == 6) {
            const uint32_t r = static_cast<uint32_t>((hexVal(hex[0]) << 4) | hexVal(hex[1]));
            const uint32_t g = static_cast<uint32_t>((hexVal(hex[2]) << 4) | hexVal(hex[3]));
            const uint32_t b = static_cast<uint32_t>((hexVal(hex[4]) << 4) | hexVal(hex[5]));
            return 0xFF000000u | (r << 16u) | (g << 8u) | b;
        }
        if (hex.size() == 8) {
            const uint32_t r = static_cast<uint32_t>((hexVal(hex[0]) << 4) | hexVal(hex[1]));
            const uint32_t g = static_cast<uint32_t>((hexVal(hex[2]) << 4) | hexVal(hex[3]));
            const uint32_t b = static_cast<uint32_t>((hexVal(hex[4]) << 4) | hexVal(hex[5]));
            const uint32_t a = static_cast<uint32_t>((hexVal(hex[6]) << 4) | hexVal(hex[7]));
            return (a << 24u) | (r << 16u) | (g << 8u) | b;
        }
        return std::nullopt;
    }

    if (lower.starts_with("rgb(") || lower.starts_with("rgba(")) {
        const size_t open = lower.find('(');
        const size_t close = lower.rfind(')');
        if (open == std::string::npos || close == std::string::npos || close <= open) {
            return std::nullopt;
        }
        std::string_view inner = std::string_view(lower).substr(open + 1, close - open - 1);
        std::vector<double> comps;
        size_t pos = 0;
        while (pos < inner.size()) {
            const size_t comma = inner.find(',', pos);
            const std::string_view tok = trimAscii(
                comma == std::string_view::npos ? inner.substr(pos) : inner.substr(pos, comma - pos));
            double v = 0.0;
            if (!parseStrictDecimalDouble(tok, v)) {
                return std::nullopt;
            }
            comps.push_back(v);
            if (comma == std::string_view::npos) break;
            pos = comma + 1;
        }
        if (comps.size() != 3 && comps.size() != 4) {
            return std::nullopt;
        }
        const uint32_t r = clampByte(comps[0]);
        const uint32_t g = clampByte(comps[1]);
        const uint32_t b = clampByte(comps[2]);
        const uint32_t a = comps.size() == 4
            ? clampByte(comps[3] <= 1.0 ? comps[3] * 255.0 : comps[3])
            : 255u;
        return (a << 24u) | (r << 16u) | (g << 8u) | b;
    }

    if (lower.starts_with("hsl(")) {
        const size_t open = lower.find('(');
        const size_t close = lower.rfind(')');
        if (open == std::string::npos || close == std::string::npos || close <= open) {
            return std::nullopt;
        }
        std::string_view inner = std::string_view(lower).substr(open + 1, close - open - 1);
        std::vector<double> comps;
        size_t pos = 0;
        while (pos < inner.size()) {
            const size_t comma = inner.find(',', pos);
            std::string_view tok = trimAscii(
                comma == std::string_view::npos ? inner.substr(pos) : inner.substr(pos, comma - pos));
            if (!tok.empty() && tok.back() == '%') tok.remove_suffix(1);
            if (tok.ends_with("deg")) tok.remove_suffix(3);
            double v = 0.0;
            if (!parseStrictDecimalDouble(tok, v)) return std::nullopt;
            comps.push_back(v);
            if (comma == std::string_view::npos) break;
            pos = comma + 1;
        }
        if (comps.size() != 3) return std::nullopt;
        const double h = std::fmod(std::fmod(comps[0], 360.0) + 360.0, 360.0);
        const double s = std::clamp(comps[1] / 100.0, 0.0, 1.0);
        const double l = std::clamp(comps[2] / 100.0, 0.0, 1.0);
        const double c = (1.0 - std::abs(2.0 * l - 1.0)) * s;
        const double x = c * (1.0 - std::abs(std::fmod(h / 60.0, 2.0) - 1.0));
        const double m = l - c / 2.0;
        double r1 = 0, g1 = 0, b1 = 0;
        if (h < 60) { r1 = c; g1 = x; }
        else if (h < 120) { r1 = x; g1 = c; }
        else if (h < 180) { g1 = c; b1 = x; }
        else if (h < 240) { g1 = x; b1 = c; }
        else if (h < 300) { r1 = x; b1 = c; }
        else { r1 = c; b1 = x; }
        return 0xFF000000u
            | (clampByte((r1 + m) * 255.0) << 16u)
            | (clampByte((g1 + m) * 255.0) << 8u)
            | clampByte((b1 + m) * 255.0);
    }

    static const std::unordered_map<std::string, uint32_t> kNamed = {
        {"transparent", 0x00000000u},
        {"black", 0xFF000000u},
        {"white", 0xFFFFFFFFu},
        {"red", 0xFFEF4444u},
        {"green", 0xFF22C55Eu},
        {"blue", 0xFF3B82F6u},
        {"cyan", 0xFF06B6D4u},
        {"amber", 0xFFF59E0Bu},
        {"orange", 0xFFF97316u},
        {"yellow", 0xFFEAB308u},
        {"purple", 0xFFA855F7u},
        {"pink", 0xFFEC4899u},
        {"gray", 0xFF64748Bu},
        {"grey", 0xFF64748Bu},
        {"slate", 0xFF1E293Bu},
        {"primary", 0xFF38BDF8u},
        {"secondary", 0xFF94A3B8u},
        {"accent", 0xFFF97316u},
        {"surface", 0xFF161E2Eu},
        {"danger", 0xFFEF4444u},
        {"destructive", 0xFFEF4444u},
        {"success", 0xFF22C55Eu},
        {"warning", 0xFFF59E0Bu},
    };
    const std::string key = (!lower.empty() && lower.front() == '.') ? lower.substr(1) : lower;
    if (const auto it = kNamed.find(key); it != kNamed.end()) {
        return it->second;
    }
    return std::nullopt;
}

} // namespace fyre::lvgl
