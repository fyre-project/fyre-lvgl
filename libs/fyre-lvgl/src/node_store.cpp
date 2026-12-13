#include "fyre/lvgl/node_store.h"

#include <algorithm>
#include <limits>
#include <unordered_set>

namespace fyre::lvgl {

std::optional<std::string_view> FyreNode::attribute(std::string_view name) const {
    for (const bridge::KeyValue& kv : attributes) {
        if (kv.key == name) {
            return kv.value;
        }
    }
    return std::nullopt;
}

void FyreNode::setAttribute(std::string name, std::string value) {
    for (bridge::KeyValue& kv : attributes) {
        if (kv.key == name) {
            kv.value = std::move(value);
            ++revision;
            return;
        }
    }
    attributes.push_back(bridge::KeyValue{std::move(name), std::move(value)});
    ++revision;
}

bool FyreNode::removeAttribute(std::string_view name) {
    for (auto it = attributes.begin(); it != attributes.end(); ++it) {
        if (it->key == name) {
            attributes.erase(it);
            ++revision;
            return true;
        }
    }
    return false;
}

const FyreNode* FyreNodeStore::findNode(bridge::NodeId id) const {
    const auto it = m_nodes.find(id);
    return it != m_nodes.end() ? &it->second : nullptr;
}

FyreNode* FyreNodeStore::findNodeMutable(bridge::NodeId id) {
    const auto it = m_nodes.find(id);
    return it != m_nodes.end() ? &it->second : nullptr;
}

std::string FyreNodeStore::collectTextContent(bridge::NodeId id) const {
    const FyreNode* root = findNode(id);
    if (root == nullptr) {
        return {};
    }
    if (root->kind == bridge::NodeKind::Text) {
        return root->textValue;
    }
    std::string out;
    std::vector<bridge::NodeId> stack;
    for (size_t i = root->childIds.size(); i > 0; --i) {
        stack.push_back(root->childIds[i - 1]);
    }
    while (!stack.empty()) {
        const bridge::NodeId cid = stack.back();
        stack.pop_back();
        const FyreNode* n = findNode(cid);
        if (n == nullptr) continue;
        if (n->kind == bridge::NodeKind::Text) {
            out += n->textValue;
        } else if (n->kind == bridge::NodeKind::Element || n->kind == bridge::NodeKind::DocumentFragment) {
            if (!n->attribute("template").has_value()) {
                for (size_t i = n->childIds.size(); i > 0; --i) {
                    stack.push_back(n->childIds[i - 1]);
                }
            }
        }
    }
    return out;
}

void FyreNodeStore::clear() {
    m_rootId.reset();
    m_focusedNodeId.reset();
    m_nodes.clear();
}

void FyreNodeStore::shrinkIfNeeded() {
    if (m_nodes.empty()) {
        std::unordered_map<bridge::NodeId, FyreNode>{}.swap(m_nodes);
    } else if (m_nodes.bucket_count() > m_nodes.size() * 4u + 64u) {
        m_nodes.rehash(m_nodes.size() * 2u);
    }
}

void FyreNodeStore::setOptimisticAttribute(
    bridge::NodeId nodeId,
    std::string name,
    std::string value) {
    if (FyreNode* node = findNodeMutable(nodeId)) {
        node->setAttribute(std::move(name), std::move(value));
    }
}

FyreNodeSnapshot FyreNodeStore::createSnapshot(std::string url, std::string title) const {
    FyreNodeSnapshot snap;
    snap.url = std::move(url);
    snap.title = std::move(title);
    if (!m_rootId.has_value()) {
        return snap;
    }
    snap.rootId = *m_rootId;
    snap.nodes.reserve(m_nodes.size());

    // Iterative traversal from rootId (depth 2,000+ safe)
    std::vector<bridge::NodeId> stack;
    stack.push_back(*m_rootId);
    while (!stack.empty()) {
        const bridge::NodeId curId = stack.back();
        stack.pop_back();
        const FyreNode* cur = findNode(curId);
        if (cur == nullptr || snap.nodes.find(curId) != snap.nodes.end()) {
            continue;
        }
        snap.nodes.emplace(curId, *cur);
        for (size_t i = cur->childIds.size(); i > 0; --i) {
            stack.push_back(cur->childIds[i - 1]);
        }
    }
    return snap;
}

bool FyreNodeStore::insertSubtreeIterative(
    const bridge::SubtreeNode& subtree,
    bridge::NodeId parentId,
    std::optional<bridge::NodeId> prevSibId,
    std::vector<bridge::NodeId>& outInserted,
    FyreDiagnostics* diag) {
    // 1. Pre-validate intra-subtree uniqueness & non-zero IDs AND no collision with live store
    std::unordered_set<bridge::NodeId> batchIds;
    std::vector<const bridge::SubtreeNode*> scanStack;
    scanStack.push_back(&subtree);
    while (!scanStack.empty()) {
        const bridge::SubtreeNode* cur = scanStack.back();
        scanStack.pop_back();
        if (cur->id == bridge::kInvalidNodeId
            || !batchIds.insert(cur->id).second
            || m_nodes.find(cur->id) != m_nodes.end()) {
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Error,
                    DiagnosticCategory::Bridge,
                    DiagCode::kBridgeProtocol,
                    "Duplicate or invalid NodeID in subtree (possible DAG cycle): "
                        + std::to_string(cur->id));
            }
            return false;
        }
        for (size_t i = cur->children.size(); i > 0; --i) {
            scanStack.push_back(&cur->children[i - 1]);
        }
    }

    if (parentId != bridge::kInvalidNodeId && m_nodes.find(parentId) == m_nodes.end()) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Error,
                DiagnosticCategory::Bridge,
                DiagCode::kBridgeProtocol,
                "InsertSubtree parent NodeID does not exist: " + std::to_string(parentId));
        }
        return false;
    }

    // 2. Iterative insertion into m_nodes
    struct WorkItem {
        const bridge::SubtreeNode* node = nullptr;
        bridge::NodeId parent = bridge::kInvalidNodeId;
    };
    std::vector<WorkItem> stack;
    stack.push_back(WorkItem{&subtree, parentId});

    while (!stack.empty()) {
        const WorkItem item = stack.back();
        stack.pop_back();
        const bridge::SubtreeNode* src = item.node;

        FyreNode dst;
        dst.id = src->id;
        dst.kind = src->kind;
        dst.tagName = src->tagName;
        dst.textValue = src->textValue;
        dst.attributes = src->attributes;
        dst.controlState = src->controlState;
        dst.interactionStates = src->interactionStates;
        dst.resolvedStyleStatements = src->resolvedStyleStatements;
        dst.parentId = item.parent;
        dst.childIds.reserve(src->children.size());
        for (const bridge::SubtreeNode& c : src->children) {
            dst.childIds.push_back(c.id);
        }

        m_nodes.emplace(dst.id, std::move(dst));
        outInserted.push_back(src->id);

        for (size_t i = src->children.size(); i > 0; --i) {
            stack.push_back(WorkItem{&src->children[i - 1], src->id});
        }
    }

    // 3. Attach root of subtree to parent's childIds at the exact requested sibling position
    if (parentId != bridge::kInvalidNodeId) {
        FyreNode& parent = m_nodes.at(parentId);
        if (!prevSibId.has_value()) {
            parent.childIds.insert(parent.childIds.begin(), subtree.id);
        } else {
            auto it = std::find(parent.childIds.begin(), parent.childIds.end(), *prevSibId);
            if (it != parent.childIds.end()) {
                parent.childIds.insert(std::next(it), subtree.id);
            } else {
                parent.childIds.push_back(subtree.id);
            }
        }
        ++parent.revision;
    }

    return true;
}

void FyreNodeStore::removeSubtreeIterative(
    bridge::NodeId rootToRemove,
    std::vector<bridge::NodeId>& outRemoved) {
    const auto it = m_nodes.find(rootToRemove);
    if (it == m_nodes.end()) {
        return;
    }
    const bridge::NodeId parentId = it->second.parentId;
    if (parentId != bridge::kInvalidNodeId) {
        if (FyreNode* parent = findNodeMutable(parentId)) {
            auto& children = parent->childIds;
            children.erase(std::remove(children.begin(), children.end(), rootToRemove), children.end());
            ++parent->revision;
        }
    } else if (m_rootId.has_value() && *m_rootId == rootToRemove) {
        m_rootId.reset();
    }

    std::vector<bridge::NodeId> stack;
    stack.push_back(rootToRemove);
    while (!stack.empty()) {
        const bridge::NodeId cur = stack.back();
        stack.pop_back();
        const auto curIt = m_nodes.find(cur);
        if (curIt == m_nodes.end()) {
            continue;
        }
        for (bridge::NodeId cid : curIt->second.childIds) {
            stack.push_back(cid);
        }
        if (m_focusedNodeId.has_value() && *m_focusedNodeId == cur) {
            m_focusedNodeId.reset();
        }
        m_nodes.erase(curIt);
        outRemoved.push_back(cur);
    }
}

CommitApplyResult FyreNodeStore::applyCommit(
    const bridge::RenderCommit& commit,
    FyreDiagnostics* diag) {
    CommitApplyResult result;

    // Strict commit sequencing (`SPEC.md` §4.4): sequence == 0 is forbidden; u64::MAX wraps to 1.
    if (commit.sequence == 0) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Error,
                DiagnosticCategory::Bridge,
                DiagCode::kBridgeProtocol,
                "Rejected RenderCommit with invalid sequence == 0; requesting resync");
        }
        result.needsResync = true;
        return result;
    }

    const bool startsWithReset = !commit.ops.empty()
        && commit.ops.front().tag == bridge::RenderOp::Tag::ResetDocument;

    if (m_lastAppliedSequence != 0 && !startsWithReset) {
        const uint64_t expected = (m_lastAppliedSequence == std::numeric_limits<uint64_t>::max())
            ? 1ull
            : (m_lastAppliedSequence + 1ull);
        if (commit.sequence != expected) {
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Error,
                    DiagnosticCategory::Bridge,
                    DiagCode::kBridgeProtocol,
                    "RenderCommit sequence gap: expected " + std::to_string(expected)
                        + ", got " + std::to_string(commit.sequence) + "; requesting resync");
            }
            result.needsResync = true;
            return result;
        }
    }

    // Pre-validate ResetDocument / InsertSubtree DAG & duplicate IDs before mutating state
    for (const bridge::RenderOp& op : commit.ops) {
        if (op.tag == bridge::RenderOp::Tag::ResetDocument
            || op.tag == bridge::RenderOp::Tag::InsertSubtree) {
            if (op.subtree.hasDuplicateOrInvalidIds()) {
                if (diag != nullptr) {
                    diag->emit(
                        DiagnosticSeverity::Error,
                        DiagnosticCategory::Bridge,
                        DiagCode::kBridgeProtocol,
                        "Rejected RenderCommit containing duplicate/invalid NodeID or DAG cycle");
                }
                result.needsResync = true;
                return result;
            }
        }
    }

    for (const bridge::RenderOp& op : commit.ops) {
        switch (op.tag) {
        case bridge::RenderOp::Tag::ResetDocument: {
            m_nodes.clear();
            m_rootId.reset();
            m_focusedNodeId.reset();
            if (!insertSubtreeIterative(
                    op.subtree,
                    bridge::kInvalidNodeId,
                    std::nullopt,
                    result.insertedNodes,
                    diag)) {
                result.needsResync = true;
                return result;
            }
            m_rootId = op.subtree.id;
            result.documentReset = true;
            break;
        }
        case bridge::RenderOp::Tag::InsertSubtree: {
            if (!insertSubtreeIterative(
                    op.subtree,
                    op.parentId,
                    op.optionalNodeId,
                    result.insertedNodes,
                    diag)) {
                result.needsResync = true;
                return result;
            }
            break;
        }
        case bridge::RenderOp::Tag::RemoveNode: {
            removeSubtreeIterative(op.nodeId, result.removedNodes);
            break;
        }
        case bridge::RenderOp::Tag::SetAttribute: {
            if (FyreNode* node = findNodeMutable(op.nodeId)) {
                node->setAttribute(op.name, op.value);
                result.updatedNodes.push_back(op.nodeId);
            }
            break;
        }
        case bridge::RenderOp::Tag::RemoveAttribute: {
            if (FyreNode* node = findNodeMutable(op.nodeId)) {
                if (node->removeAttribute(op.name)) {
                    result.updatedNodes.push_back(op.nodeId);
                }
            }
            break;
        }
        case bridge::RenderOp::Tag::SetText: {
            if (FyreNode* node = findNodeMutable(op.nodeId)) {
                node->textValue = op.value;
                ++node->revision;
                result.updatedNodes.push_back(op.nodeId);
                if (node->parentId != bridge::kInvalidNodeId) {
                    result.updatedNodes.push_back(node->parentId);
                }
            }
            break;
        }
        case bridge::RenderOp::Tag::SetControlState: {
            if (FyreNode* node = findNodeMutable(op.nodeId)) {
                node->controlState = op.controlState;
                ++node->revision;
                result.updatedNodes.push_back(op.nodeId);
            }
            break;
        }
        case bridge::RenderOp::Tag::SetFocus: {
            if (!op.optionalNodeId.has_value() || findNode(*op.optionalNodeId) != nullptr) {
                m_focusedNodeId = op.optionalNodeId;
                result.focusChanged = true;
                result.focusTarget = op.optionalNodeId;
            }
            break;
        }
        case bridge::RenderOp::Tag::SetInteractionStates: {
            if (FyreNode* node = findNodeMutable(op.nodeId)) {
                node->interactionStates = op.interactionStates;
                ++node->revision;
                result.updatedNodes.push_back(op.nodeId);
            }
            break;
        }
        case bridge::RenderOp::Tag::ScrollTo: {
            result.scrollRequests.push_back(CommitApplyResult::ScrollRequest{
                op.nodeId, false, op.scrollX, op.scrollY, bridge::ScrollAnchor::Nearest, op.animated,
            });
            break;
        }
        case bridge::RenderOp::Tag::ScrollIntoView: {
            result.scrollRequests.push_back(CommitApplyResult::ScrollRequest{
                op.nodeId, true, 0.0, 0.0, op.scrollAnchor, op.animated,
            });
            break;
        }
        case bridge::RenderOp::Tag::SetResolvedStyles: {
            if (FyreNode* node = findNodeMutable(op.nodeId)) {
                node->resolvedStyleStatements = op.styleStatements;
                ++node->revision;
                result.updatedNodes.push_back(op.nodeId);
            }
            break;
        }
        case bridge::RenderOp::Tag::SetInternedStyles: {
            if (FyreNode* node = findNodeMutable(op.nodeId)) {
                std::vector<std::string> resolved;
                resolved.reserve(op.styleIndices.size());
                for (uint32_t idx : op.styleIndices) {
                    if (idx < commit.styleTable.size()) {
                        resolved.push_back(commit.styleTable[idx]);
                    } else if (diag != nullptr) {
                        diag->emit(
                            DiagnosticSeverity::Error,
                            DiagnosticCategory::Bridge,
                            DiagCode::kBridgeProtocol,
                            "Out-of-bounds style_table index " + std::to_string(idx)
                                + " (table size " + std::to_string(commit.styleTable.size()) + ")");
                    }
                }
                node->resolvedStyleStatements = std::move(resolved);
                ++node->revision;
                result.updatedNodes.push_back(op.nodeId);
            }
            break;
        }
        }
    }

    m_lastAppliedSequence = commit.sequence;
    result.applied = true;
    return result;
}

} // namespace fyre::lvgl
