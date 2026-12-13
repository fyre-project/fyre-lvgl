#include "fyre/bridge/vss.h"

#include "fyre/bridge/wire.h"
#include "crane_mock.h"

namespace fyre::bridge {

namespace {

bool probeTrampoline(void* ctx, crane_bytes_t stmt) {
    if (ctx == nullptr) {
        return false;
    }
    const auto* fn = static_cast<const SupportsProbeFn*>(ctx);
    if (!(*fn)) {
        return false;
    }
    std::string_view sv;
    if (stmt.ptr != nullptr && stmt.len > 0) {
        sv = std::string_view(reinterpret_cast<const char*>(stmt.ptr), stmt.len);
    }
    return (*fn)(sv);
}

} // namespace

std::optional<std::string> stripVssComments(std::string_view css) {
    crane_bytes_t input{reinterpret_cast<const uint8_t*>(css.data()), css.size()};
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_vss_strip_comments(input, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    std::string result;
    if (out.ptr != nullptr && out.len > 0) {
        result.assign(reinterpret_cast<const char*>(out.ptr), out.len);
    }
    crane_bytes_free(out);
    return result;
}

std::optional<std::string> resolveVssUrl(
    std::string_view rawUrl,
    std::string_view baseUrl,
    bool allowDataScheme) {
    crane_bytes_t raw{reinterpret_cast<const uint8_t*>(rawUrl.data()), rawUrl.size()};
    crane_bytes_t base{reinterpret_cast<const uint8_t*>(baseUrl.data()), baseUrl.size()};
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_vss_resolve_url_ex(raw, base, allowDataScheme, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    std::string result;
    if (out.ptr != nullptr && out.len > 0) {
        result.assign(reinterpret_cast<const char*>(out.ptr), out.len);
    }
    crane_bytes_free(out);
    return result;
}

std::optional<VssParsedStylesheet> parseVssStylesheet(
    std::string_view css,
    std::string_view baseUrl) {
    crane_bytes_t input{reinterpret_cast<const uint8_t*>(css.data()), css.size()};
    crane_bytes_t base{reinterpret_cast<const uint8_t*>(baseUrl.data()), baseUrl.size()};
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_vss_parse(input, base, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    WireDecoder dec(out.ptr, out.len);
    VssParsedStylesheet sheet;
    const bool ok = dec.readVssParsedStylesheet(sheet);
    crane_bytes_free(out);
    if (!ok) {
        return std::nullopt;
    }
    return sheet;
}

std::optional<VssInlineStyle> parseVssInlineStyle(std::string_view styleText) {
    crane_bytes_t input{reinterpret_cast<const uint8_t*>(styleText.data()), styleText.size()};
    crane_owned_bytes_t out{nullptr, 0};
    if (crane_vss_parse_inline_style(input, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    WireDecoder dec(out.ptr, out.len);
    VssInlineStyle parsed;
    const bool ok = dec.readVssInlineStyle(parsed);
    crane_bytes_free(out);
    if (!ok) {
        return std::nullopt;
    }
    return parsed;
}

std::optional<VssResolveResult> resolveVssDocument(
    const VssResolveRequest& request,
    const SupportsProbeFn& probe) {
    WireEncoder enc;
    enc.writeVssResolveRequest(request);
    crane_bytes_t reqWire{enc.bytes().data(), enc.bytes().size()};
    crane_owned_bytes_t out{nullptr, 0};

    crane_supports_probe_fn cProbe = probe ? &probeTrampoline : nullptr;
    void* cCtx = probe ? const_cast<SupportsProbeFn*>(&probe) : nullptr;
    if (crane_vss_resolve(reqWire, cProbe, cCtx, &out) != CRANE_MOCK_OK) {
        crane_bytes_free(out);
        return std::nullopt;
    }
    WireDecoder dec(out.ptr, out.len);
    VssResolveResult result;
    const bool ok = dec.readVssResolveResult(result);
    crane_bytes_free(out);
    if (!ok) {
        return std::nullopt;
    }
    return result;
}

} // namespace fyre::bridge
