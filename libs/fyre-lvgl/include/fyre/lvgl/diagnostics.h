#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fyre::lvgl {

// All 22 normative FYRE-* diagnostic codes (`SPEC.md` §11.1).
namespace DiagCode {
inline constexpr std::string_view kTagUnknown = "FYRE-TAG-001";
inline constexpr std::string_view kTagCaseMismatch = "FYRE-TAG-002";
inline constexpr std::string_view kTagSlotOrReserved = "FYRE-TAG-003";
inline constexpr std::string_view kModUnknown = "FYRE-MOD-001";
inline constexpr std::string_view kModInvalidArgs = "FYRE-MOD-002";
inline constexpr std::string_view kModContextViolation = "FYRE-MOD-003";
inline constexpr std::string_view kModSyntaxOrBudget = "FYRE-MOD-004";
inline constexpr std::string_view kAttrInvalid = "FYRE-ATTR-001";
inline constexpr std::string_view kViewBuilderFault = "FYRE-VIEW-001";
inline constexpr std::string_view kViewConstraint = "FYRE-VIEW-002";
inline constexpr std::string_view kEvtInvalidJson = "FYRE-EVT-001";
inline constexpr std::string_view kEvtSuppressed = "FYRE-EVT-002";
inline constexpr std::string_view kBridgeProtocol = "FYRE-BRIDGE-001";
inline constexpr std::string_view kEnvMissing = "FYRE-ENV-001";
inline constexpr std::string_view kNavMountTimeout = "FYRE-NAV-001";
inline constexpr std::string_view kNavStaleRoute = "FYRE-NAV-002";
inline constexpr std::string_view kNavFailureOrDeepLink = "FYRE-NAV-003";
inline constexpr std::string_view kLifecycleCache = "FYRE-LIFECYCLE-001";
inline constexpr std::string_view kFontFailed = "FYRE-FONT-001";
inline constexpr std::string_view kFontWoffUnsupported = "FYRE-FONT-002";
inline constexpr std::string_view kConsole = "FYRE-CONSOLE-001";
inline constexpr std::string_view kDevToolsFailed = "FYRE-DEVTOOLS-001";
} // namespace DiagCode

enum class DiagnosticSeverity : uint8_t {
    Info = 0,
    Warning = 1,
    Error = 2,
};

enum class DiagnosticCategory : uint8_t {
    Tag = 0,
    Modifier = 1,
    Attribute = 2,
    View = 3,
    Event = 4,
    Bridge = 5,
    Environment = 6,
    Navigation = 7,
    Network = 8,
    Media = 9,
    Console = 10,
    General = 11,
};

struct FyreDiagnosticEvent {
    uint64_t id = 0;
    uint64_t timestampMs = 0;
    DiagnosticSeverity severity = DiagnosticSeverity::Warning;
    DiagnosticCategory category = DiagnosticCategory::General;
    std::string code;
    std::string nodeSummary;
    std::string message;
    std::string hint;
};

[[nodiscard]] std::string_view severityName(DiagnosticSeverity s) noexcept;
[[nodiscard]] std::string_view categoryName(DiagnosticCategory c) noexcept;

// Structured diagnostic bus with 1,024-key FIFO deduplication ring (`SPEC.md` §11.2).
class FyreDiagnostics {
public:
    static constexpr size_t kDedupRingCapacity = 1024;
    static constexpr size_t kHistoryCapacity = 256;

    using ObserverToken = uint64_t;
    using ObserverFn = std::function<void(const FyreDiagnosticEvent&)>;

    FyreDiagnostics();

    void setMinimumSeverity(DiagnosticSeverity severity);
    [[nodiscard]] DiagnosticSeverity minimumSeverity() const;

    void setMirrorToStderr(bool enabled);
    [[nodiscard]] bool mirrorToStderr() const;

    ObserverToken addObserver(ObserverFn observer);
    void removeObserver(ObserverToken token);

    bool emit(
        DiagnosticSeverity severity,
        DiagnosticCategory category,
        std::string_view code,
        std::string_view message,
        std::string_view nodeSummary = {},
        std::string_view hint = {});

    void resetDeduplication();
    void clearHistory();
    [[nodiscard]] std::vector<FyreDiagnosticEvent> recentEvents() const;
    [[nodiscard]] size_t dedupCount() const;

private:
    mutable std::mutex m_mutex;
    DiagnosticSeverity m_minSeverity;
    bool m_mirrorToStderr;
    uint64_t m_nextEventId = 1;
    ObserverToken m_nextToken = 1;
    std::deque<std::string> m_dedupOrder;
    std::unordered_set<std::string> m_dedupSet;
    std::deque<FyreDiagnosticEvent> m_history;
    std::unordered_map<ObserverToken, ObserverFn> m_observers;
};

} // namespace fyre::lvgl
