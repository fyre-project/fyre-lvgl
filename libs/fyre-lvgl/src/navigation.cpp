#include "fyre/lvgl/navigation.h"

#include "fyre/bridge/url_sanitizer.hpp"
#include "fyre/lvgl/safe_attributes.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

namespace fyre::lvgl {

namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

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
            if (c >= 0x20u) {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

bool containsDotSegment(std::string_view path) {
    size_t pos = 0;
    while (pos <= path.size()) {
        size_t next = path.find('/', pos);
        const std::string_view seg = (next == std::string_view::npos)
            ? path.substr(pos)
            : path.substr(pos, next - pos);
        if (seg == "." || seg == "..") {
            return true;
        }
        if (next == std::string_view::npos) {
            break;
        }
        pos = next + 1;
    }
    return false;
}

} // namespace

// ============================================================================
// NavigationCoordinator
// ============================================================================

std::optional<int64_t> NavigationCoordinator::clampHistoryDelta(int64_t delta) noexcept {
    if (delta == 0) {
        return std::nullopt;
    }
    return std::clamp(delta, -kMaxHistoryDelta, kMaxHistoryDelta);
}

void NavigationCoordinator::captureFrozenSnapshot(std::string entryKey, FyreNodeSnapshot snapshot) {
    if (entryKey.empty()) {
        return;
    }
    if (const auto it = m_snapshotIndex.find(entryKey); it != m_snapshotIndex.end()) {
        it->second->snapshot = std::move(snapshot);
        m_snapshotLru.splice(m_snapshotLru.begin(), m_snapshotLru, it->second);
        return;
    }
    if (m_snapshotLru.size() >= kFrozenSnapshotLruCapacity) {
        m_snapshotIndex.erase(m_snapshotLru.back().key);
        m_snapshotLru.pop_back();
    }
    m_snapshotLru.push_front(SnapshotEntry{entryKey, std::move(snapshot)});
    m_snapshotIndex.emplace(std::move(entryKey), m_snapshotLru.begin());
}

std::optional<FyreNodeSnapshot> NavigationCoordinator::lookupFrozenSnapshot(std::string_view entryKey) {
    const auto it = m_snapshotIndex.find(std::string(entryKey));
    if (it == m_snapshotIndex.end()) {
        return std::nullopt;
    }
    m_snapshotLru.splice(m_snapshotLru.begin(), m_snapshotLru, it->second);
    return it->second->snapshot;
}

void NavigationCoordinator::clearFrozenSnapshots() {
    m_snapshotLru.clear();
    m_snapshotIndex.clear();
}

void NavigationCoordinator::applyNavigationEvent(const bridge::NavigationEvent& event) {
    HistoryEntry entry;
    entry.entryIndex = event.entryIndex;
    entry.entryKey = event.entryKey;
    entry.url = event.url;
    entry.title = event.title.value_or("");
    entry.presentationHint = event.presentationHint;

    switch (event.kind) {
    case bridge::NavigationKind::Committed:
    case bridge::NavigationKind::SameDocumentPush: {
        if (event.presentationHint == bridge::PresentationHint::Replace && m_currentIndex >= 0
            && static_cast<size_t>(m_currentIndex) < m_entries.size()) {
            m_entries[static_cast<size_t>(m_currentIndex)] = entry;
        } else if (event.presentationHint == bridge::PresentationHint::PopToRoot) {
            m_entries.clear();
            m_entries.push_back(entry);
            m_currentIndex = 0;
            m_activeSheet.reset();
            m_activeFullScreenCover.reset();
        } else {
            if (m_currentIndex >= 0 && static_cast<size_t>(m_currentIndex + 1) < m_entries.size()) {
                m_entries.erase(m_entries.begin() + (m_currentIndex + 1), m_entries.end());
            }
            m_entries.push_back(entry);
            m_currentIndex = static_cast<int32_t>(m_entries.size()) - 1;
        }
        break;
    }
    case bridge::NavigationKind::SameDocumentReplace: {
        if (m_currentIndex >= 0 && static_cast<size_t>(m_currentIndex) < m_entries.size()) {
            m_entries[static_cast<size_t>(m_currentIndex)] = entry;
        } else {
            m_entries.push_back(entry);
            m_currentIndex = static_cast<int32_t>(m_entries.size()) - 1;
        }
        break;
    }
    case bridge::NavigationKind::SameDocumentTraverse: {
        int32_t found = -1;
        for (size_t i = 0; i < m_entries.size(); ++i) {
            if ((!event.entryKey.empty() && m_entries[i].entryKey == event.entryKey)
                || m_entries[i].entryIndex == event.entryIndex) {
                found = static_cast<int32_t>(i);
                break;
            }
        }
        if (found >= 0) {
            m_currentIndex = found;
        } else if (event.entryIndex >= 0 && static_cast<size_t>(event.entryIndex) < m_entries.size()) {
            m_currentIndex = event.entryIndex;
        }
        break;
    }
    }

    if (event.presentationHint == bridge::PresentationHint::Sheet) {
        m_activeSheet = ActiveModalPresentation{
            bridge::PresentationHint::Sheet, event.url, event.entryKey, true};
    } else if (event.presentationHint == bridge::PresentationHint::FullScreenCover) {
        m_activeFullScreenCover = ActiveModalPresentation{
            bridge::PresentationHint::FullScreenCover, event.url, event.entryKey, true};
    } else if (event.presentationHint == bridge::PresentationHint::PopToRoot) {
        m_activeSheet.reset();
        m_activeFullScreenCover.reset();
    }
}

const HistoryEntry* NavigationCoordinator::currentEntry() const noexcept {
    if (m_currentIndex < 0 || static_cast<size_t>(m_currentIndex) >= m_entries.size()) {
        return nullptr;
    }
    return &m_entries[static_cast<size_t>(m_currentIndex)];
}

std::optional<int64_t> NavigationCoordinator::popToRootDelta() const noexcept {
    if (m_currentIndex <= 0) {
        return std::nullopt;
    }
    return clampHistoryDelta(-static_cast<int64_t>(m_currentIndex));
}

void NavigationCoordinator::dismissSheet() {
    m_activeSheet.reset();
}

void NavigationCoordinator::dismissFullScreenCover() {
    m_activeFullScreenCover.reset();
}

void NavigationCoordinator::reportMountTimeout(std::string_view url, FyreDiagnostics* diag) {
    if (diag != nullptr) {
        diag->emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Navigation,
            DiagCode::kNavMountTimeout,
            "Navigation destination failed to mount within watchdog timeout: " + std::string(url),
            {},
            "Verify no colliding modal or sheet is blocking presentation");
    }
}

void NavigationCoordinator::reportStalePoppedRoute(std::string_view url, FyreDiagnostics* diag) {
    if (diag != nullptr) {
        diag->emit(
            DiagnosticSeverity::Warning,
            DiagnosticCategory::Navigation,
            DiagCode::kNavStaleRoute,
            "Popped navigation destination remained mounted: " + std::string(url));
    }
}

// ============================================================================
// FyreDeepLinkConfiguration & FyreDeepLinkRouter
// ============================================================================

std::optional<std::string> FyreDeepLinkConfiguration::resolve(
    std::string_view incomingUrl,
    FyreDiagnostics* diag) const {
    auto reject = [&](std::string_view reason) -> std::optional<std::string> {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Navigation,
                DiagCode::kNavFailureOrDeepLink,
                "Rejected unsafe deep link '" + std::string(incomingUrl) + "': " + std::string(reason));
        }
        return std::nullopt;
    };

    // First enforce shared fyre::bridge::sanitizeUrl baseline (rejects control chars, %2e, %5c,
    // userinfo, javascript:, file:, intent:, protocol-relative, dot segments, etc.)
    const auto baseSanitized = bridge::sanitizeUrl(incomingUrl, bridge::UrlContext::DeepLink);
    if (!baseSanitized.has_value()) {
        return reject("failed canonical DeepLink URL sanitization");
    }
    const std::string& safeIn = *baseSanitized;
    const std::string lower = toLowerAscii(safeIn);

    const size_t schemeSep = lower.find("://");
    if (schemeSep == std::string::npos) {
        return reject("missing scheme separator '://'");
    }
    const std::string scheme = lower.substr(0, schemeSep);

    const std::string_view afterScheme = std::string_view(safeIn).substr(schemeSep + 3u);
    const size_t pathPos = afterScheme.find_first_of("/?#");
    const std::string_view authority = (pathPos == std::string_view::npos)
        ? afterScheme
        : afterScheme.substr(0, pathPos);
    const std::string_view pathAndRest = (pathPos == std::string_view::npos)
        ? std::string_view{}
        : afterScheme.substr(pathPos);

    if (authority.empty() || authority == "." || authority == ".."
        || authority.find('@') != std::string_view::npos) {
        return reject("invalid or traversal authority segment");
    }

    const size_t qPos = pathAndRest.find_first_of("?#");
    const std::string_view pathOnly = (qPos == std::string_view::npos)
        ? pathAndRest
        : pathAndRest.substr(0, qPos);
    if (containsDotSegment(pathOnly)) {
        return reject("dot-segment path traversal is forbidden");
    }

    // Custom scheme rewrite (e.g. fyre://counter -> https://fyre.local/counter).
    // Strictly rejects port overrides, dot-segment authority (`fyre://../admin`), and re-validates final URL!
    if (const auto mapIt = customSchemeToOrigin.find(scheme); mapIt != customSchemeToOrigin.end()) {
        if (authority.find(':') != std::string_view::npos) {
            return reject("port overrides are forbidden on custom-scheme deep links");
        }
        if (containsDotSegment(authority)) {
            return reject("dot-segment path traversal in custom-scheme authority is forbidden");
        }
        std::string rewritten = mapIt->second;
        while (!rewritten.empty() && rewritten.back() == '/') {
            rewritten.pop_back();
        }
        rewritten += "/";
        rewritten.append(authority);
        rewritten.append(pathAndRest);

        const auto finalSanitized = bridge::sanitizeUrl(rewritten, bridge::UrlContext::Navigation);
        if (!finalSanitized.has_value()) {
            return reject("rewritten custom-scheme URL failed Navigation sanitization");
        }
        return finalSanitized;
    }

    const bool schemeAllowed = std::find(allowedSchemes.begin(), allowedSchemes.end(), scheme)
        != allowedSchemes.end();
    if (!schemeAllowed) {
        return reject("scheme '" + scheme + "' is not in allowedSchemes");
    }

    if (!allowedHosts.empty()) {
        std::string host(authority);
        const size_t colon = host.find(':');
        if (colon != std::string::npos) {
            host = host.substr(0, colon);
        }
        host = toLowerAscii(host);
        bool hostOk = false;
        for (const std::string& allowed : allowedHosts) {
            if (toLowerAscii(allowed) == host) {
                hostOk = true;
                break;
            }
        }
        if (!hostOk) {
            return reject("host '" + host + "' is not in allowedHosts");
        }
    }

    return safeIn;
}

FyreDeepLinkRouter::FyreDeepLinkRouter(FyreDeepLinkConfiguration config)
    : m_config(std::move(config)) {}

std::optional<std::string> FyreDeepLinkRouter::route(
    std::string_view incomingUrl,
    FyreDiagnostics* diag) const {
    return m_config.resolve(incomingUrl, diag);
}

// ============================================================================
// FyreRestorableSessionState
// ============================================================================

std::optional<std::string> FyreRestorableSessionState::encodeJson(FyreDiagnostics* diag) const {
    std::string out = "{\"schemaVersion\":" + std::to_string(schemaVersion)
        + ",\"url\":\"" + jsonEscape(url)
        + "\",\"title\":\"" + jsonEscape(title)
        + "\",\"scrollOffsets\":{";
    bool first = true;
    for (const auto& [nid, xy] : scrollOffsets) {
        if (!std::isfinite(xy.first) || !std::isfinite(xy.second)) {
            continue;
        }
        if (!first) out += ',';
        first = false;
        out += "\"" + std::to_string(nid) + "\":["
            + std::to_string(xy.first) + "," + std::to_string(xy.second) + "]";
    }
    out += "}}";
    if (out.size() > kMaxEncodedBytes) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Navigation,
                DiagCode::kNavFailureOrDeepLink,
                "Encoded FyreRestorableSessionState exceeded 64 KiB cap; dropped");
        }
        return std::nullopt;
    }
    return out;
}

std::optional<FyreRestorableSessionState> FyreRestorableSessionState::decodeJson(
    std::string_view json,
    FyreDiagnostics* diag) {
    auto fail = [&](std::string_view reason) -> std::optional<FyreRestorableSessionState> {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Navigation,
                DiagCode::kNavFailureOrDeepLink,
                "Dropped invalid FyreRestorableSessionState: " + std::string(reason));
        }
        return std::nullopt;
    };

    if (json.empty() || json.size() > kMaxEncodedBytes) {
        return fail("payload empty or exceeds 64 KiB cap");
    }
    if (!SafeAttributes::validateCustomEventJson(json, nullptr)) {
        return fail("corrupt JSON");
    }

    const size_t svPos = json.find("\"schemaVersion\"");
    if (svPos == std::string_view::npos) return fail("missing schemaVersion");
    size_t colon = json.find(':', svPos);
    if (colon == std::string_view::npos) return fail("missing schemaVersion value");
    ++colon;
    while (colon < json.size() && std::isspace(static_cast<unsigned char>(json[colon]))) ++colon;
    uint32_t ver = 0;
    while (colon < json.size() && std::isdigit(static_cast<unsigned char>(json[colon]))) {
        ver = ver * 10u + static_cast<uint32_t>(json[colon] - '0');
        ++colon;
    }
    if (ver != kSchemaVersion) {
        return fail("unsupported schemaVersion");
    }

    auto readStrField = [&](std::string_view key) -> std::optional<std::string> {
        const std::string needle = "\"" + std::string(key) + "\"";
        const size_t pos = json.find(needle);
        if (pos == std::string_view::npos) return std::nullopt;
        size_t i = json.find(':', pos + needle.size());
        if (i == std::string_view::npos) return std::nullopt;
        ++i;
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (i >= json.size() || json[i] != '"') return std::nullopt;
        ++i;
        std::string val;
        while (i < json.size()) {
            const char ch = json[i++];
            if (ch == '"') return val;
            if (ch == '\\' && i < json.size()) {
                val.push_back(json[i++]);
            } else {
                val.push_back(ch);
            }
        }
        return std::nullopt;
    };

    const auto urlOpt = readStrField("url");
    if (!urlOpt.has_value()) {
        return fail("missing url");
    }
    FyreDeepLinkConfiguration cfg;
    cfg.allowedSchemes = {"https", "http"};
    if (!cfg.resolve(*urlOpt, nullptr).has_value()) {
        return fail("url failed http/https allowlist validation");
    }

    FyreRestorableSessionState out;
    out.schemaVersion = ver;
    out.url = *urlOpt;
    out.title = readStrField("title").value_or("");
    return out;
}

} // namespace fyre::lvgl
