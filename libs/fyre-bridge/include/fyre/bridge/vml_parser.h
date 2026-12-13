#pragma once

#include "fyre/bridge/types.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace fyre::bridge {

struct VmlParseError {
    std::string message;
    uint32_t line = 0;
    uint32_t column = 0;
    Status status = Status::ParseFailed;
};

struct VmlSubtreeParseOutcome {
    std::optional<SubtreeNode> root;
    std::optional<VmlParseError> error;

    [[nodiscard]] bool ok() const noexcept { return root.has_value(); }
};

struct VmlEnvelopeParseOutcome {
    std::optional<VmlEnvelopeResult> envelope;
    std::optional<VmlParseError> error;

    [[nodiscard]] bool ok() const noexcept { return envelope.has_value(); }
};

// All VML parsing & serialization delegates strictly to crane_vml_parse_ex / crane_vml_serialize.
[[nodiscard]] VmlSubtreeParseOutcome parseVmlSubtree(
    std::string_view vml,
    NodeId& ioNextNodeId);

[[nodiscard]] VmlEnvelopeParseOutcome parseVmlEnvelope(
    std::string_view vml,
    NodeId& ioNextNodeId);

[[nodiscard]] std::optional<std::string> serializeVmlSubtree(const SubtreeNode& node);

} // namespace fyre::bridge
