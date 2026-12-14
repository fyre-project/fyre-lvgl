#pragma once

#include "fyre/bridge/node_store.hpp"
#include "fyre/bridge/types.hpp"
#include "fyre/lvgl/diagnostics.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fyre::lvgl {

enum class ModifierContext : uint8_t {
    Generic = 0,
    Text = 1,
    Arc = 2,
    Shape = 3,
    Image = 4,
};

struct ModifierArg {
    enum class Kind : uint8_t {
        Number,
        Percent,
        Color,
        String,
        Identifier,
        Slot,
        AttrRef,
        Bool,
    };

    Kind kind = Kind::Identifier;
    std::string label;     // optional labeled arg (e.g., `content: :badge`)
    std::string rawText;
    double numberValue = 0.0;
    uint32_t colorArgb = 0;
    bool boolValue = false;
    std::string fallbackText; // optional fallback for attr(name, fallback)
};

struct ParsedModifierCall {
    std::string name;
    std::vector<ModifierArg> args;
    ModifierContext context = ModifierContext::Generic;
};

struct ModifierParseResult {
    std::vector<ParsedModifierCall> calls;
    bool hadBudgetOrSyntaxError = false;
    bool hasDynamicAttr = false;
    bool fromCache = false;
    std::vector<std::string> issues;
};

// Zero-dependency LVGL modifier lexer/parser with 512-entry LRU cache & DoS budgets (`SPEC.md` §6).
// Strictly unidirectional: one-way `attr(name [type(...)][, fallback])` is supported;
// two-way `$` binding syntax is rejected cleanly with FYRE-MOD-004.
class ModifierParser {
public:
    static constexpr size_t kMaxInputBytes = 32u * 1024u;
    static constexpr size_t kMaxModifiersPerStyle = 128u;
    static constexpr size_t kMaxNestingDepth = 64u;
    static constexpr size_t kMaxAstNodes = 1024u;
    static constexpr size_t kMaxIssues = 32u;
    static constexpr size_t kLruCapacity = 512u;

    ModifierParser();

    [[nodiscard]] ModifierParseResult parse(
        std::string_view styleText,
        uint64_t modifierGeneration = 0,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    // Parses & partitions VSS statements per VSS 1.1 §11 (context-specific before generic across statements,
    // enforcing intra-statement barrier violation FYRE-MOD-003).
    [[nodiscard]] std::vector<ParsedModifierCall> parseAndPartitionStatements(
        const std::vector<std::string>& statements,
        std::string_view targetTagName,
        const bridge::AttributeMap& nodeAttributes,
        uint64_t modifierGeneration,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    // Pure lock-free signature check for `@supports (...)` probe (`SPEC.md` §6.4).
    [[nodiscard]] bool probeSignature(
        std::string_view statement,
        const std::function<bool(std::string_view)>& hasCustomModifier = {}) const;

    void clearCache();
    [[nodiscard]] size_t cacheSize() const;

    [[nodiscard]] static bool isBuiltInModifier(std::string_view name) noexcept;
    [[nodiscard]] static ModifierContext modifierContextFor(std::string_view name) noexcept;
    [[nodiscard]] static bool isTagCompatibleWithContext(std::string_view tagName, ModifierContext ctx) noexcept;
    [[nodiscard]] static std::vector<std::string> builtInModifierNames();

private:
    struct CacheEntry {
        std::string key;
        uint64_t generation = 0;
        ModifierParseResult result;
    };

    ModifierParseResult parseUncached(
        std::string_view styleText,
        FyreDiagnostics* diag,
        std::string_view nodeSummary) const;

    mutable std::mutex m_cacheMutex;
    std::list<CacheEntry> m_lruList;
    std::unordered_map<std::string, std::list<CacheEntry>::iterator> m_lruIndex;
};

} // namespace fyre::lvgl
