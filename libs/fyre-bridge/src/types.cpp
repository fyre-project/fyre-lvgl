#include "fyre/bridge/types.h"

#include "crane_mock.h"

#include <algorithm>
#include <unordered_set>

namespace fyre::bridge {

SubtreeNode::~SubtreeNode() {
    if (children.empty()) {
        return;
    }
    // Iterative teardown so 2,000+ deep trees never overflow the call stack.
    std::vector<std::vector<SubtreeNode>> work;
    work.push_back(std::move(children));
    while (!work.empty()) {
        std::vector<SubtreeNode> batch = std::move(work.back());
        work.pop_back();
        for (SubtreeNode& child : batch) {
            if (!child.children.empty()) {
                work.push_back(std::move(child.children));
            }
        }
    }
}

SubtreeNode::SubtreeNode(const SubtreeNode& other) {
    *this = other.cloneIterative();
}

SubtreeNode& SubtreeNode::operator=(const SubtreeNode& other) {
    if (this != &other) {
        *this = other.cloneIterative();
    }
    return *this;
}

SubtreeNode& SubtreeNode::operator=(SubtreeNode&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    // Iteratively clear existing children first.
    if (!children.empty()) {
        std::vector<std::vector<SubtreeNode>> work;
        work.push_back(std::move(children));
        while (!work.empty()) {
            std::vector<SubtreeNode> batch = std::move(work.back());
            work.pop_back();
            for (SubtreeNode& child : batch) {
                if (!child.children.empty()) {
                    work.push_back(std::move(child.children));
                }
            }
        }
    }
    id = other.id;
    kind = other.kind;
    tagName = std::move(other.tagName);
    textValue = std::move(other.textValue);
    attributes = std::move(other.attributes);
    controlState = std::move(other.controlState);
    interactionStates = other.interactionStates;
    resolvedStyleStatements = std::move(other.resolvedStyleStatements);
    children = std::move(other.children);
    return *this;
}

std::optional<std::string_view> SubtreeNode::attribute(std::string_view name) const {
    for (const KeyValue& kv : attributes) {
        if (kv.key == name) {
            return kv.value;
        }
    }
    return std::nullopt;
}

void SubtreeNode::setAttribute(std::string name, std::string value) {
    for (KeyValue& kv : attributes) {
        if (kv.key == name) {
            kv.value = std::move(value);
            return;
        }
    }
    attributes.push_back(KeyValue{std::move(name), std::move(value)});
}

const SubtreeNode* SubtreeNode::findById(NodeId targetId) const {
    std::vector<const SubtreeNode*> stack;
    stack.push_back(this);
    while (!stack.empty()) {
        const SubtreeNode* cur = stack.back();
        stack.pop_back();
        if (cur->id == targetId) {
            return cur;
        }
        for (size_t i = cur->children.size(); i > 0; --i) {
            stack.push_back(&cur->children[i - 1]);
        }
    }
    return nullptr;
}

SubtreeNode* SubtreeNode::findById(NodeId targetId) {
    std::vector<SubtreeNode*> stack;
    stack.push_back(this);
    while (!stack.empty()) {
        SubtreeNode* cur = stack.back();
        stack.pop_back();
        if (cur->id == targetId) {
            return cur;
        }
        for (size_t i = cur->children.size(); i > 0; --i) {
            stack.push_back(&cur->children[i - 1]);
        }
    }
    return nullptr;
}

bool SubtreeNode::hasDuplicateOrInvalidIds() const {
    std::unordered_set<NodeId> seen;
    std::vector<const SubtreeNode*> stack;
    stack.push_back(this);
    while (!stack.empty()) {
        const SubtreeNode* cur = stack.back();
        stack.pop_back();
        if (cur->id == kInvalidNodeId || !seen.insert(cur->id).second) {
            return true;
        }
        for (size_t i = cur->children.size(); i > 0; --i) {
            stack.push_back(&cur->children[i - 1]);
        }
    }
    return false;
}

size_t SubtreeNode::nodeCount() const {
    size_t count = 0;
    std::vector<const SubtreeNode*> stack;
    stack.push_back(this);
    while (!stack.empty()) {
        const SubtreeNode* cur = stack.back();
        stack.pop_back();
        ++count;
        for (size_t i = cur->children.size(); i > 0; --i) {
            stack.push_back(&cur->children[i - 1]);
        }
    }
    return count;
}

size_t SubtreeNode::maxDepth() const {
    size_t best = 0;
    std::vector<std::pair<const SubtreeNode*, size_t>> stack;
    stack.emplace_back(this, 1);
    while (!stack.empty()) {
        auto [cur, depth] = stack.back();
        stack.pop_back();
        best = std::max(best, depth);
        for (size_t i = cur->children.size(); i > 0; --i) {
            stack.emplace_back(&cur->children[i - 1], depth + 1);
        }
    }
    return best;
}

SubtreeNode SubtreeNode::cloneIterative() const {
    struct CopyFrame {
        const SubtreeNode* src = nullptr;
        SubtreeNode dst;
        size_t nextChild = 0;
    };

    auto copyShallow = [](const SubtreeNode& s) {
        SubtreeNode d;
        d.id = s.id;
        d.kind = s.kind;
        d.tagName = s.tagName;
        d.textValue = s.textValue;
        d.attributes = s.attributes;
        d.controlState = s.controlState;
        d.interactionStates = s.interactionStates;
        d.resolvedStyleStatements = s.resolvedStyleStatements;
        d.children.reserve(s.children.size());
        return d;
    };

    std::vector<CopyFrame> stack;
    stack.push_back(CopyFrame{this, copyShallow(*this), 0});

    while (!stack.empty()) {
        CopyFrame& top = stack.back();
        if (top.nextChild < top.src->children.size()) {
            const SubtreeNode* childSrc = &top.src->children[top.nextChild++];
            stack.push_back(CopyFrame{childSrc, copyShallow(*childSrc), 0});
        } else {
            SubtreeNode finished = std::move(top.dst);
            stack.pop_back();
            if (stack.empty()) {
                return finished;
            }
            stack.back().dst.children.push_back(std::move(finished));
        }
    }
    return {};
}

std::optional<std::string_view> ClientProfile::param(std::string_view key) const {
    for (const KeyValue& kv : params) {
        if (kv.key == key) {
            return kv.value;
        }
    }
    return std::nullopt;
}

void ClientProfile::setParam(std::string key, std::string value) {
    for (KeyValue& kv : params) {
        if (kv.key == key) {
            kv.value = std::move(value);
            return;
        }
    }
    params.push_back(KeyValue{std::move(key), std::move(value)});
}

std::string craneMockVersion() {
    const char* v = crane_mock_version();
    return v != nullptr ? std::string(v) : std::string{};
}

} // namespace fyre::bridge
