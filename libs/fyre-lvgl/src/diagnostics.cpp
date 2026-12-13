#include "fyre/lvgl/diagnostics.h"

#include <chrono>
#include <iostream>

namespace fyre::lvgl {

std::string_view severityName(DiagnosticSeverity s) noexcept {
    switch (s) {
    case DiagnosticSeverity::Info: return "INFO";
    case DiagnosticSeverity::Warning: return "WARNING";
    case DiagnosticSeverity::Error: return "ERROR";
    }
    return "WARNING";
}

std::string_view categoryName(DiagnosticCategory c) noexcept {
    switch (c) {
    case DiagnosticCategory::Tag: return "tag";
    case DiagnosticCategory::Modifier: return "modifier";
    case DiagnosticCategory::Attribute: return "attribute";
    case DiagnosticCategory::View: return "view";
    case DiagnosticCategory::Event: return "event";
    case DiagnosticCategory::Bridge: return "bridge";
    case DiagnosticCategory::Environment: return "environment";
    case DiagnosticCategory::Navigation: return "navigation";
    case DiagnosticCategory::Network: return "network";
    case DiagnosticCategory::Media: return "media";
    case DiagnosticCategory::Console: return "console";
    case DiagnosticCategory::General: return "general";
    }
    return "general";
}

FyreDiagnostics::FyreDiagnostics()
#ifndef NDEBUG
    : m_minSeverity(DiagnosticSeverity::Warning)
    , m_mirrorToStderr(true)
#else
    : m_minSeverity(DiagnosticSeverity::Error)
    , m_mirrorToStderr(false)
#endif
{}

void FyreDiagnostics::setMinimumSeverity(DiagnosticSeverity severity) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_minSeverity = severity;
}

DiagnosticSeverity FyreDiagnostics::minimumSeverity() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_minSeverity;
}

void FyreDiagnostics::setMirrorToStderr(bool enabled) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_mirrorToStderr = enabled;
}

bool FyreDiagnostics::mirrorToStderr() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_mirrorToStderr;
}

FyreDiagnostics::ObserverToken FyreDiagnostics::addObserver(ObserverFn observer) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const ObserverToken token = m_nextToken++;
    m_observers.emplace(token, std::move(observer));
    return token;
}

void FyreDiagnostics::removeObserver(ObserverToken token) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_observers.erase(token);
}

bool FyreDiagnostics::emit(
    DiagnosticSeverity severity,
    DiagnosticCategory category,
    std::string_view code,
    std::string_view message,
    std::string_view nodeSummary,
    std::string_view hint) {
    FyreDiagnosticEvent ev;
    std::vector<ObserverFn> observersCopy;
    bool shouldMirror = false;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::string key;
        key.reserve(code.size() + nodeSummary.size() + message.size() + 2);
        key.append(code);
        key.push_back('\x1f');
        key.append(nodeSummary);
        key.push_back('\x1f');
        key.append(message);

        if (m_dedupSet.find(key) != m_dedupSet.end()) {
            return false;
        }
        if (m_dedupOrder.size() >= kDedupRingCapacity) {
            m_dedupSet.erase(m_dedupOrder.front());
            m_dedupOrder.pop_front();
        }
        m_dedupSet.insert(key);
        m_dedupOrder.push_back(std::move(key));

        const auto nowMs = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count());

        ev.id = m_nextEventId++;
        ev.timestampMs = nowMs;
        ev.severity = severity;
        ev.category = category;
        ev.code = std::string(code);
        ev.nodeSummary = std::string(nodeSummary);
        ev.message = std::string(message);
        ev.hint = std::string(hint);

        if (m_history.size() >= kHistoryCapacity) {
            m_history.pop_front();
        }
        m_history.push_back(ev);

        shouldMirror = m_mirrorToStderr && static_cast<uint8_t>(severity) >= static_cast<uint8_t>(m_minSeverity);

        observersCopy.reserve(m_observers.size());
        for (const auto& [tok, fn] : m_observers) {
            (void)tok;
            if (fn) {
                observersCopy.push_back(fn);
            }
        }
    }

    if (shouldMirror) {
        std::cerr << "[Fyre " << severityName(ev.severity) << "][" << ev.code << "]["
                  << categoryName(ev.category) << "]";
        if (!ev.nodeSummary.empty()) {
            std::cerr << " " << ev.nodeSummary << ":";
        }
        std::cerr << " " << ev.message;
        if (!ev.hint.empty()) {
            std::cerr << " (" << ev.hint << ")";
        }
        std::cerr << "\n";
    }

    for (const ObserverFn& fn : observersCopy) {
        fn(ev);
    }
    return true;
}

void FyreDiagnostics::resetDeduplication() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_dedupOrder.clear();
    m_dedupSet.clear();
}

void FyreDiagnostics::clearHistory() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_history.clear();
}

std::vector<FyreDiagnosticEvent> FyreDiagnostics::recentEvents() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return std::vector<FyreDiagnosticEvent>(m_history.begin(), m_history.end());
}

size_t FyreDiagnostics::dedupCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_dedupSet.size();
}

} // namespace fyre::lvgl
