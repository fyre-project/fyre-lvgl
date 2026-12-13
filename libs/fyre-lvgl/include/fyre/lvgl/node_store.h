#pragma once

#include "fyre/bridge/types.h"
#include "fyre/lvgl/diagnostics.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fyre::lvgl {

struct FyreNode {
    bridge::NodeId id = bridge::kInvalidNodeId;
    bridge::NodeKind kind = bridge::NodeKind::Element;
    std::string tagName;
    std::string textValue;
    std::vector<bridge::KeyValue> attributes;
    bridge::ControlState controlState;
    uint32_t interactionStates = bridge::InteractionBits::kNone;
    std::optional<std::vector<std::string>> resolvedStyleStatements;
    bridge::NodeId parentId = bridge::kInvalidNodeId;
    std::vector<bridge::NodeId> childIds;
    uint64_t revision = 1;

    [[nodiscard]] std::optional<std::string_view> attribute(std::string_view name) const;
    void setAttribute(std::string name, std::string value);
    bool removeAttribute(std::string_view name);
};

// Immutable deep back-stack freeze (`SPEC.md` §4.1 & §9.1).
struct FyreNodeSnapshot {
    bridge::NodeId rootId = bridge::kInvalidNodeId;
    std::unordered_map<bridge::NodeId, FyreNode> nodes;
    std::string url;
    std::string title;

    [[nodiscard]] const FyreNode* find(bridge::NodeId id) const {
        const auto it = nodes.find(id);
        return it != nodes.end() ? &it->second : nullptr;
    }
};

struct CommitApplyResult {
    bool applied = false;
    bool needsResync = false;
    bool documentReset = false;
    std::vector<bridge::NodeId> removedNodes;
    std::vector<bridge::NodeId> insertedNodes;
    std::vector<bridge::NodeId> updatedNodes;
    bool focusChanged = false;
    std::optional<bridge::NodeId> focusTarget;

    struct ScrollRequest {
        bridge::NodeId nodeId = bridge::kInvalidNodeId;
        bool isIntoView = false;
        double x = 0.0;
        double y = 0.0;
        bridge::ScrollAnchor anchor = bridge::ScrollAnchor::Nearest;
        bool animated = false;
    };
    std::vector<ScrollRequest> scrollRequests;
};

// Reactive document mirror applying atomic sequenced RenderCommits (`SPEC.md` §4.1 & §4.4).
class FyreNodeStore {
public:
    CommitApplyResult applyCommit(
        const bridge::RenderCommit& commit,
        FyreDiagnostics* diag = nullptr);

    void clear();
    void shrinkIfNeeded();

    [[nodiscard]] std::optional<bridge::NodeId> rootId() const noexcept { return m_rootId; }
    [[nodiscard]] std::optional<bridge::NodeId> focusedNodeId() const noexcept { return m_focusedNodeId; }
    [[nodiscard]] uint64_t lastAppliedSequence() const noexcept { return m_lastAppliedSequence; }
    [[nodiscard]] size_t nodeCount() const noexcept { return m_nodes.size(); }

    [[nodiscard]] const FyreNode* findNode(bridge::NodeId id) const;
    [[nodiscard]] FyreNode* findNodeMutable(bridge::NodeId id);
    [[nodiscard]] std::string collectTextContent(bridge::NodeId id) const;

    // Iterative deep snapshot safe to depth 2,000+.
    [[nodiscard]] FyreNodeSnapshot createSnapshot(std::string url = {}, std::string title = {}) const;

    void setLocalFocus(std::optional<bridge::NodeId> nodeId) noexcept { m_focusedNodeId = nodeId; }
    void setOptimisticAttribute(bridge::NodeId nodeId, std::string name, std::string value);

private:
    bool insertSubtreeIterative(
        const bridge::SubtreeNode& subtree,
        bridge::NodeId parentId,
        std::optional<bridge::NodeId> prevSibId,
        std::vector<bridge::NodeId>& outInserted,
        FyreDiagnostics* diag);

    void removeSubtreeIterative(
        bridge::NodeId rootToRemove,
        std::vector<bridge::NodeId>& outRemoved);

    std::optional<bridge::NodeId> m_rootId;
    std::optional<bridge::NodeId> m_focusedNodeId;
    uint64_t m_lastAppliedSequence = 0;
    std::unordered_map<bridge::NodeId, FyreNode> m_nodes;
};

} // namespace fyre::lvgl
