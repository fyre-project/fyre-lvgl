#pragma once

#include "fyre/bridge/types.hpp"
#include "fyre/lvgl/diagnostics.h"
#include "fyre/lvgl/node_store.h"

#include <cstdint>
#include <deque>
#include <list>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fyre::lvgl {

struct HistoryEntry {
    int32_t entryIndex = 0;
    std::string entryKey;
    std::string url;
    std::string title;
    bridge::PresentationHint presentationHint = bridge::PresentationHint::None;
};

struct ActiveModalPresentation {
    bridge::PresentationHint kind = bridge::PresentationHint::Sheet; // Sheet or FullScreenCover
    std::string url;
    std::string entryKey;
    bool mounted = true;
};

// Navigation stack, bounded history traversal, modals, and 16-entry LRU frozen snapshots (`SPEC.md` §9.1–§9.2).
class NavigationCoordinator {
public:
    static constexpr int64_t kMaxHistoryDelta = 1024;
    static constexpr size_t kFrozenSnapshotLruCapacity = 16;

    // Clamps delta into [-1024, +1024]; returns std::nullopt if delta == 0.
    [[nodiscard]] static std::optional<int64_t> clampHistoryDelta(int64_t delta) noexcept;

    void captureFrozenSnapshot(std::string entryKey, FyreNodeSnapshot snapshot);
    [[nodiscard]] std::optional<FyreNodeSnapshot> lookupFrozenSnapshot(std::string_view entryKey);
    void clearFrozenSnapshots();
    [[nodiscard]] size_t frozenSnapshotCount() const noexcept { return m_snapshotLru.size(); }

    void applyNavigationEvent(const bridge::NavigationEvent& event);

    [[nodiscard]] const std::vector<HistoryEntry>& entries() const noexcept { return m_entries; }
    [[nodiscard]] int32_t currentIndex() const noexcept { return m_currentIndex; }
    [[nodiscard]] const HistoryEntry* currentEntry() const noexcept;
    [[nodiscard]] bool canGoBack() const noexcept { return m_currentIndex > 0; }
    [[nodiscard]] bool canGoForward() const noexcept {
        return m_currentIndex >= 0 && static_cast<size_t>(m_currentIndex + 1) < m_entries.size();
    }
    [[nodiscard]] std::optional<int64_t> popToRootDelta() const noexcept;

    [[nodiscard]] const std::optional<ActiveModalPresentation>& activeSheet() const noexcept {
        return m_activeSheet;
    }
    [[nodiscard]] const std::optional<ActiveModalPresentation>& activeFullScreenCover() const noexcept {
        return m_activeFullScreenCover;
    }
    void dismissSheet();
    void dismissFullScreenCover();

    void reportMountTimeout(std::string_view url, FyreDiagnostics* diag);
    void reportStalePoppedRoute(std::string_view url, FyreDiagnostics* diag);

private:
    struct SnapshotEntry {
        std::string key;
        FyreNodeSnapshot snapshot;
    };

    std::vector<HistoryEntry> m_entries;
    int32_t m_currentIndex = -1;
    std::optional<ActiveModalPresentation> m_activeSheet;
    std::optional<ActiveModalPresentation> m_activeFullScreenCover;
    std::list<SnapshotEntry> m_snapshotLru;
    std::unordered_map<std::string, std::list<SnapshotEntry>::iterator> m_snapshotIndex;
};

// Deep-link sanitizer & router (`SPEC.md` §4.4 & §5.3).
struct FyreDeepLinkConfiguration {
    std::vector<std::string> allowedSchemes = {"https", "http"};
    std::vector<std::string> allowedHosts; // empty = allow any host
    std::unordered_map<std::string, std::string> customSchemeToOrigin; // e.g. "fyre" -> "https://fyre.local"

    [[nodiscard]] std::optional<std::string> resolve(
        std::string_view incomingUrl,
        FyreDiagnostics* diag = nullptr) const;
};

class FyreDeepLinkRouter {
public:
    explicit FyreDeepLinkRouter(FyreDeepLinkConfiguration config = {});
    void setConfiguration(FyreDeepLinkConfiguration config) { m_config = std::move(config); }
    [[nodiscard]] const FyreDeepLinkConfiguration& configuration() const noexcept { return m_config; }

    [[nodiscard]] std::optional<std::string> route(
        std::string_view incomingUrl,
        FyreDiagnostics* diag = nullptr) const;

private:
    FyreDeepLinkConfiguration m_config;
};

// Bounded 64 KiB restorable session state (`SPEC.md` §4.4).
struct FyreRestorableSessionState {
    static constexpr uint32_t kSchemaVersion = 1;
    static constexpr size_t kMaxEncodedBytes = 64u * 1024u;

    uint32_t schemaVersion = kSchemaVersion;
    std::string url;
    std::string title;
    std::unordered_map<bridge::NodeId, std::pair<double, double>> scrollOffsets;

    [[nodiscard]] std::optional<std::string> encodeJson(FyreDiagnostics* diag = nullptr) const;
    [[nodiscard]] static std::optional<FyreRestorableSessionState> decodeJson(
        std::string_view json,
        FyreDiagnostics* diag = nullptr);
};

} // namespace fyre::lvgl
