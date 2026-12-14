#pragma once

#include "fyre/bridge/types.hpp"
#include "fyre/lvgl/capabilities.h"
#include "fyre/lvgl/diagnostics.h"
#include "fyre/lvgl/modifier_parser.h"
#include "fyre/lvgl/node_store.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct _lv_obj_t;
typedef struct _lv_obj_t lv_obj_t;

namespace fyre::lvgl {

struct ViewBuildContext {
    const FyreNode* node = nullptr;
    lv_obj_t* parentObj = nullptr;
    FyreDiagnostics* diagnostics = nullptr;
    bool isFrozenSnapshot = false;
    bool darkMode = true;
};

using ViewBuilderFn = std::function<lv_obj_t*(const ViewBuildContext&)>;
using CustomModifierHandler = std::function<bool(
    const ParsedModifierCall& call,
    const FyreNode& node,
    lv_obj_t* obj)>;
using NativeFunctionHandler = std::function<std::string(
    bridge::TabId tabId,
    bridge::NodeId nodeId,
    std::string_view argumentJson)>;

struct RegisteredModifierEntry {
    CustomModifierHandler handler;
    std::vector<std::string> allowedTags; // empty = generic (all tags)
};

// Boot-time immutable element, modifier, native-function, and capability registry (`SPEC.md` §3 & §7).
class FyreElementRegistry {
public:
    FyreElementRegistry();

    void registerBuiltInElements();

    [[nodiscard]] static bool isReservedEnvelopeTag(std::string_view tagName) noexcept;
    [[nodiscard]] static bool isValidDialectTagName(std::string_view tagName) noexcept;

    // Must be called before freeze() (which executes once during FyreEngine::start()).
    bool registerView(
        std::string tagName,
        bridge::ElementDefinitionSpec spec,
        ViewBuilderFn builder,
        FyreDiagnostics* diag = nullptr);

    // Wraps a throwing C++ view builder in try/catch -> emits FYRE-VIEW-001 on exception!
    bool registerThrowingView(
        std::string tagName,
        bridge::ElementDefinitionSpec spec,
        ViewBuilderFn throwingBuilder,
        FyreDiagnostics* diag = nullptr);

    // LIFO custom modifier registration; increments modifierGeneration atomically.
    bool registerModifier(
        std::string name,
        CustomModifierHandler handler,
        std::vector<std::string> allowedTags = {});
    bool unregisterModifier(std::string_view name);

    bool registerFunction(std::string name, NativeFunctionHandler fn);
    bool unregisterFunction(std::string_view name);

    bool registerCapability(std::shared_ptr<FyreCapabilityProvider> provider);
    bool unregisterCapability(std::string_view capabilityId);
    [[nodiscard]] std::shared_ptr<FyreCapabilityProvider> capability(std::string_view capabilityId) const;

    // Called once by FyreEngine::start() to enforce boot-time immutability (`SPEC.md` §3.5).
    void freeze();
    [[nodiscard]] bool isFrozen() const noexcept { return m_frozen.load(std::memory_order_acquire); }

    // Exact case-sensitive tag lookup + O(1) ASCII case-insensitive typo hint (`FYRE-TAG-002`).
    [[nodiscard]] const ViewBuilderFn* lookupView(std::string_view tagName) const;
    [[nodiscard]] const bridge::ElementDefinitionSpec* lookupSpec(std::string_view tagName) const;
    [[nodiscard]] std::optional<std::string> suggestTagName(std::string_view tagName) const;

    // Custom modifier evaluation (LIFO order with fallback).
    [[nodiscard]] bool hasCustomModifier(std::string_view name) const;
    [[nodiscard]] bool applyCustomModifier(
        const ParsedModifierCall& call,
        const FyreNode& node,
        lv_obj_t* obj,
        FyreDiagnostics* diag = nullptr) const;

    [[nodiscard]] uint64_t modifierGeneration() const noexcept {
        return m_modifierGeneration.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::string invokeFunction(
        bridge::TabId tabId,
        bridge::NodeId nodeId,
        std::string_view name,
        std::string_view argumentJson) const;

    [[nodiscard]] std::string invokeCapability(
        std::string_view capabilityId,
        std::string_view method,
        std::string_view payloadJson) const;

    [[nodiscard]] bridge::DialectManifest buildDialectManifest() const;
    [[nodiscard]] bridge::DialectCapabilities buildDialectCapabilities() const;
    [[nodiscard]] std::vector<std::string> registeredCapabilityIds() const;

private:
    struct ViewEntry {
        bridge::ElementDefinitionSpec spec;
        ViewBuilderFn builder;
    };

    mutable std::mutex m_mutex;
    std::atomic<bool> m_frozen{false};
    std::atomic<uint64_t> m_modifierGeneration{1};

    std::vector<std::string> m_elementOrder;
    std::unordered_map<std::string, ViewEntry> m_views;
    std::unordered_map<std::string, std::string> m_lowerCaseIndex; // lowercase -> first canonical casing
    std::unordered_map<std::string, std::vector<RegisteredModifierEntry>> m_customModifiers;
    std::unordered_map<std::string, NativeFunctionHandler> m_functions;
    std::unordered_map<std::string, std::shared_ptr<FyreCapabilityProvider>> m_capabilities;
};

} // namespace fyre::lvgl
