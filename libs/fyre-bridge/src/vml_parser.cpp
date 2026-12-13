#include "fyre/bridge/vml_parser.h"

#include "fyre/bridge/wire.h"
#include "crane_mock.h"

namespace fyre::bridge {

namespace {

std::string consumeOwnedString(crane_owned_bytes_t bytes) {
    std::string out;
    if (bytes.ptr != nullptr && bytes.len > 0) {
        out.assign(reinterpret_cast<const char*>(bytes.ptr), bytes.len);
    }
    crane_bytes_free(bytes);
    return out;
}

} // namespace

VmlSubtreeParseOutcome parseVmlSubtree(std::string_view vml, NodeId& ioNextNodeId) {
    VmlSubtreeParseOutcome outcome;
    crane_bytes_t input{reinterpret_cast<const uint8_t*>(vml.data()), vml.size()};
    crane_owned_bytes_t outWire{nullptr, 0};
    crane_owned_bytes_t outErr{nullptr, 0};
    uint32_t errLine = 0;
    uint32_t errCol = 0;

    const crane_mock_status st = crane_vml_parse_ex(
        input,
        &ioNextNodeId,
        false,
        &outWire,
        &outErr,
        &errLine,
        &errCol);

    if (st != CRANE_MOCK_OK) {
        crane_bytes_free(outWire);
        outcome.error = VmlParseError{
            consumeOwnedString(outErr),
            errLine,
            errCol,
            static_cast<Status>(st),
        };
        return outcome;
    }

    crane_bytes_free(outErr);
    WireDecoder dec(outWire.ptr, outWire.len);
    SubtreeNode root;
    const bool decoded = dec.readSubtreeNode(root, false);
    crane_bytes_free(outWire);
    if (!decoded) {
        outcome.error = VmlParseError{"Failed to decode VML SubtreeNode wire frame", 0, 0, Status::ParseFailed};
        return outcome;
    }
    outcome.root = std::move(root);
    return outcome;
}

VmlEnvelopeParseOutcome parseVmlEnvelope(std::string_view vml, NodeId& ioNextNodeId) {
    VmlEnvelopeParseOutcome outcome;
    crane_bytes_t input{reinterpret_cast<const uint8_t*>(vml.data()), vml.size()};
    crane_owned_bytes_t outWire{nullptr, 0};
    crane_owned_bytes_t outErr{nullptr, 0};
    uint32_t errLine = 0;
    uint32_t errCol = 0;

    const crane_mock_status st = crane_vml_parse_ex(
        input,
        &ioNextNodeId,
        true,
        &outWire,
        &outErr,
        &errLine,
        &errCol);

    if (st != CRANE_MOCK_OK) {
        crane_bytes_free(outWire);
        outcome.error = VmlParseError{
            consumeOwnedString(outErr),
            errLine,
            errCol,
            static_cast<Status>(st),
        };
        return outcome;
    }

    crane_bytes_free(outErr);
    WireDecoder dec(outWire.ptr, outWire.len);
    VmlEnvelopeResult env;
    const bool decoded = dec.readEnvelopeResult(env);
    crane_bytes_free(outWire);
    if (!decoded) {
        outcome.error = VmlParseError{"Failed to decode VML EnvelopeResult wire frame", 0, 0, Status::ParseFailed};
        return outcome;
    }
    outcome.envelope = std::move(env);
    return outcome;
}

std::optional<std::string> serializeVmlSubtree(const SubtreeNode& node) {
    WireEncoder enc;
    if (!enc.writeSubtreeNodeChecked(node)) {
        return std::nullopt;
    }
    crane_bytes_t wire{enc.bytes().data(), enc.bytes().size()};
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_vml_serialize(wire, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    return consumeOwnedString(out);
}

} // namespace fyre::bridge
