#include "fyre/lvgl/lifecycle.h"

#include "fyre/bridge/vml_parser.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstring>
#include <fstream>
#include <sstream>

namespace fyre::lvgl {

namespace {

uint32_t rotr(uint32_t x, uint32_t n) noexcept {
    return (x >> n) | (x << (32u - n));
}

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20u) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

std::optional<std::string> extractJsonString(std::string_view json, std::string_view key, size_t startPos = 0) {
    const std::string needle = "\"" + std::string(key) + "\"";
    const size_t pos = json.find(needle, startPos);
    if (pos == std::string_view::npos) return std::nullopt;
    size_t i = json.find(':', pos + needle.size());
    if (i == std::string_view::npos) return std::nullopt;
    ++i;
    while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
    if (i >= json.size() || json[i] != '"') return std::nullopt;
    ++i;
    std::string val;
    while (i < json.size()) {
        const char ch = json[i++];
        if (ch == '"') return val;
        if (ch == '\\' && i < json.size()) {
            const char esc = json[i++];
            switch (esc) {
            case 'n': val.push_back('\n'); break;
            case 'r': val.push_back('\r'); break;
            case 't': val.push_back('\t'); break;
            case '"': val.push_back('"'); break;
            case '\\': val.push_back('\\'); break;
            default: val.push_back(esc); break;
            }
        } else {
            val.push_back(ch);
        }
    }
    return std::nullopt;
}

std::optional<uint64_t> extractJsonUint(std::string_view json, std::string_view key) {
    const std::string needle = "\"" + std::string(key) + "\"";
    const size_t pos = json.find(needle);
    if (pos == std::string_view::npos) return std::nullopt;
    size_t i = json.find(':', pos + needle.size());
    if (i == std::string_view::npos) return std::nullopt;
    ++i;
    while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
    if (i >= json.size() || !std::isdigit(static_cast<unsigned char>(json[i]))) return std::nullopt;
    uint64_t val = 0;
    while (i < json.size() && std::isdigit(static_cast<unsigned char>(json[i]))) {
        val = val * 10u + static_cast<uint64_t>(json[i] - '0');
        ++i;
    }
    return val;
}

std::string_view kindKey(bridge::LifecycleTemplateKind kind) noexcept {
    switch (kind) {
    case bridge::LifecycleTemplateKind::Launch: return "launch";
    case bridge::LifecycleTemplateKind::Connecting: return "connecting";
    case bridge::LifecycleTemplateKind::Disconnected: return "disconnected";
    case bridge::LifecycleTemplateKind::Error: return "error";
    }
    return "launch";
}

std::string_view presKey(bridge::LifecyclePresentation p) noexcept {
    switch (p) {
    case bridge::LifecyclePresentation::Automatic: return "automatic";
    case bridge::LifecyclePresentation::Overlay: return "overlay";
    case bridge::LifecyclePresentation::Replace: return "replace";
    }
    return "automatic";
}

bridge::LifecyclePresentation parsePres(std::string_view s) noexcept {
    if (s == "overlay") return bridge::LifecyclePresentation::Overlay;
    if (s == "replace") return bridge::LifecyclePresentation::Replace;
    return bridge::LifecyclePresentation::Automatic;
}

ResolvedLifecycleTemplate makeBuiltInFallback(bridge::LifecycleTemplateKind kind) {
    ResolvedLifecycleTemplate out;
    out.kind = kind;
    out.tier = LifecycleTemplateTier::BuiltIn;
    out.presentation = bridge::LifecyclePresentation::Overlay;
    switch (kind) {
    case bridge::LifecycleTemplateKind::Launch:
        out.vmlMarkup = R"VML(<VStack style=".pad_all(20)"><Heading>Fyre LVGL</Heading><Spinner/><Text>Initializing session...</Text></VStack>)VML";
        break;
    case bridge::LifecycleTemplateKind::Connecting:
        out.vmlMarkup = R"VML(<VStack style=".pad_all(20)"><Spinner/><Text>Connecting to host...</Text></VStack>)VML";
        break;
    case bridge::LifecycleTemplateKind::Disconnected:
        out.vmlMarkup = R"VML(<VStack style=".pad_all(20)"><Heading>Offline</Heading><Text context="errorMessage">Connection lost.</Text><HStack><Button action="retry">Retry</Button><Button action="back">Back</Button></HStack></VStack>)VML";
        break;
    case bridge::LifecycleTemplateKind::Error:
        out.vmlMarkup = R"VML(<VStack style=".pad_all(20)"><Heading>Unable to Load</Heading><Text context="errorMessage">Navigation failed.</Text><HStack><Button action="retry">Retry</Button><Button action="reload">Reload</Button><Button action="back">Back</Button></HStack></VStack>)VML";
        break;
    }
    bridge::NodeId nextId = 1;
    auto parsed = bridge::parseVmlSubtree(out.vmlMarkup, nextId);
    if (parsed.ok()) {
        out.root = std::move(*parsed.root);
    }
    return out;
}

uint64_t nowMs() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
}

} // namespace

std::string sha256Hex(std::string_view input) {
    static constexpr std::array<uint32_t, 64> kK = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };

    std::array<uint32_t, 8> h = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };

    std::vector<uint8_t> msg(input.begin(), input.end());
    const uint64_t bitLen = static_cast<uint64_t>(msg.size()) * 8ull;
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u) {
        msg.push_back(0x00u);
    }
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<uint8_t>((bitLen >> (i * 8)) & 0xFFu));
    }

    for (size_t chunk = 0; chunk < msg.size(); chunk += 64u) {
        uint32_t w[64];
        for (size_t i = 0; i < 16; ++i) {
            const size_t o = chunk + i * 4u;
            w[i] = (static_cast<uint32_t>(msg[o]) << 24u)
                | (static_cast<uint32_t>(msg[o + 1]) << 16u)
                | (static_cast<uint32_t>(msg[o + 2]) << 8u)
                | static_cast<uint32_t>(msg[o + 3]);
        }
        for (size_t i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7u) ^ rotr(w[i - 15], 18u) ^ (w[i - 15] >> 3u);
            const uint32_t s1 = rotr(w[i - 2], 17u) ^ rotr(w[i - 2], 19u) ^ (w[i - 2] >> 10u);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (size_t i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr(e, 6u) ^ rotr(e, 11u) ^ rotr(e, 25u);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = hh + S1 + ch + kK[i] + w[i];
            const uint32_t S0 = rotr(a, 2u) ^ rotr(a, 13u) ^ rotr(a, 22u);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = S0 + maj;
            hh = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(64);
    for (uint32_t v : h) {
        for (int shift = 28; shift >= 0; shift -= 4) {
            hex.push_back(kHex[(v >> shift) & 0xFu]);
        }
    }
    return hex;
}

std::string normalizeOrigin(std::string_view url) {
    const size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string_view::npos) {
        return "https://fyre.local";
    }
    const size_t hostStart = schemeEnd + 3;
    size_t hostEnd = url.find_first_of("/?#", hostStart);
    if (hostEnd == std::string_view::npos) {
        hostEnd = url.size();
    }
    std::string origin(url.substr(0, hostEnd));
    std::transform(origin.begin(), origin.end(), origin.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return origin;
}

FyreLifecycleTemplateStore::FyreLifecycleTemplateStore(std::filesystem::path cacheDir)
    : m_cacheDir(std::move(cacheDir)) {}

void FyreLifecycleTemplateStore::setCacheDirectory(std::filesystem::path cacheDir) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cacheDir = std::move(cacheDir);
}

std::filesystem::path FyreLifecycleTemplateStore::originCacheFilePath(std::string_view origin) const {
    const std::string norm = normalizeOrigin(origin);
    return m_cacheDir / (sha256Hex(norm) + ".json");
}

void FyreLifecycleTemplateStore::touchOriginLruLocked(const std::string& origin) {
    m_originLruOrder.remove(origin);
    m_originLruOrder.push_front(origin);
    evictDiskLruLocked();
}

void FyreLifecycleTemplateStore::evictDiskLruLocked() {
    while (m_originLruOrder.size() > kMaxOriginsLru) {
        const std::string victim = m_originLruOrder.back();
        m_originLruOrder.pop_back();
        m_diskTier2Cache.erase(victim);
        if (!m_cacheDir.empty()) {
            std::error_code ec;
            std::filesystem::remove(m_cacheDir / (sha256Hex(victim) + ".json"), ec);
        }
    }
}

bool FyreLifecycleTemplateStore::persistOriginLocked(const OriginBucket& bucket, FyreDiagnostics* diag) {
    if (m_cacheDir.empty()) {
        return true;
    }
    std::error_code ec;
    std::filesystem::create_directories(m_cacheDir, ec);
    if (ec) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Network,
                DiagCode::kLifecycleCache,
                "Failed to create lifecycle cache directory: " + ec.message());
        }
        return false;
    }

    std::string json = "{\"schemaVersion\":1,\"origin\":\"" + jsonEscape(bucket.origin)
        + "\",\"updatedAt\":" + std::to_string(bucket.updatedAtMs) + ",\"templates\":{";
    bool first = true;
    for (const auto& [k, tmpl] : bucket.templates) {
        if (!first) json += ',';
        first = false;
        json += "\"" + std::string(kindKey(static_cast<bridge::LifecycleTemplateKind>(k)))
            + "\":{\"presentation\":\"" + std::string(presKey(tmpl.presentation))
            + "\",\"vml\":\"" + jsonEscape(tmpl.vmlMarkup) + "\"}";
    }
    json += "}}";

    if (json.size() > kMaxOriginBytes) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Network,
                DiagCode::kLifecycleCache,
                "Lifecycle cache payload for '" + bucket.origin + "' exceeded 128 KiB limit; skipped persist");
        }
        return false;
    }

    const std::filesystem::path target = m_cacheDir / (sha256Hex(bucket.origin) + ".json");
    const std::filesystem::path tmp = target.string() + ".tmp";
    std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Network,
                DiagCode::kLifecycleCache,
                "Failed to write Tier-2 lifecycle cache file");
        }
        return false;
    }
    ofs.write(json.data(), static_cast<std::streamsize>(json.size()));
    ofs.close();
    if (!ofs) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    std::filesystem::rename(tmp, target, ec);
    return !ec;
}

std::optional<FyreLifecycleTemplateStore::OriginBucket> FyreLifecycleTemplateStore::loadOriginFromDiskLocked(
    const std::string& origin,
    FyreDiagnostics* diag) {
    if (m_cacheDir.empty()) {
        return std::nullopt;
    }
    const std::filesystem::path file = m_cacheDir / (sha256Hex(origin) + ".json");
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return std::nullopt;
    }
    const auto sz = std::filesystem::file_size(file, ec);
    if (ec || sz == 0 || sz > kMaxOriginBytes) {
        std::filesystem::remove(file, ec);
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Network,
                DiagCode::kLifecycleCache,
                "Discarded oversized or empty Tier-2 lifecycle cache for '" + origin + "'");
        }
        return std::nullopt;
    }

    std::ifstream ifs(file, std::ios::binary);
    if (!ifs.is_open()) {
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string content = ss.str();

    const auto ver = extractJsonUint(content, "schemaVersion");
    if (!ver.has_value() || *ver != kDiskSchemaVersion) {
        std::filesystem::remove(file, ec);
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Network,
                DiagCode::kLifecycleCache,
                "Discarded corrupt or incompatible schemaVersion in Tier-2 lifecycle cache for '" + origin + "'");
        }
        return std::nullopt;
    }

    OriginBucket bucket;
    bucket.origin = origin;
    bucket.updatedAtMs = extractJsonUint(content, "updatedAt").value_or(0);

    const std::array<bridge::LifecycleTemplateKind, 4> kinds = {
        bridge::LifecycleTemplateKind::Launch,
        bridge::LifecycleTemplateKind::Connecting,
        bridge::LifecycleTemplateKind::Disconnected,
        bridge::LifecycleTemplateKind::Error,
    };

    for (auto kind : kinds) {
        const std::string keyNeedle = "\"" + std::string(kindKey(kind)) + "\"";
        const size_t kpos = content.find(keyNeedle);
        if (kpos == std::string::npos) {
            continue;
        }
        const auto vmlOpt = extractJsonString(content, "vml", kpos);
        if (!vmlOpt.has_value() || vmlOpt->empty()) {
            continue;
        }
        const auto presOpt = extractJsonString(content, "presentation", kpos);
        ResolvedLifecycleTemplate tmpl;
        tmpl.kind = kind;
        tmpl.presentation = parsePres(presOpt.value_or("automatic"));
        tmpl.tier = LifecycleTemplateTier::PersistedRemoteHead;
        tmpl.vmlMarkup = *vmlOpt;
        bridge::NodeId nextId = 1;
        auto parsed = bridge::parseVmlSubtree(tmpl.vmlMarkup, nextId);
        if (!parsed.ok()) {
            std::filesystem::remove(file, ec);
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::Network,
                    DiagCode::kLifecycleCache,
                    "Discarded malformed VML in Tier-2 lifecycle cache for '" + origin + "'");
            }
            return std::nullopt;
        }
        tmpl.root = std::move(*parsed.root);
        bucket.templates.emplace(static_cast<uint8_t>(kind), std::move(tmpl));
    }

    if (bucket.templates.empty()) {
        std::filesystem::remove(file, ec);
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Network,
                DiagCode::kLifecycleCache,
                "Discarded Tier-2 lifecycle cache with no valid templates for '" + origin + "'");
        }
        return std::nullopt;
    }

    return bucket;
}

void FyreLifecycleTemplateStore::updateFromLiveHead(
    std::string_view originUrl,
    const std::vector<bridge::LifecycleTemplate>& templates,
    FyreDiagnostics* diag) {
    // Non-destructive merge rule (`SPEC.md` §9.3):
    // A page whose <head> omits lifecycle templates MUST NOT wipe previously cached Tier-2 templates.
    if (templates.empty()) {
        return;
    }
    const std::string origin = normalizeOrigin(originUrl);
    std::lock_guard<std::mutex> lock(m_mutex);

    auto& liveBucket = m_liveTier1[origin];
    liveBucket.origin = origin;
    liveBucket.updatedAtMs = nowMs();

    auto& diskBucket = m_diskTier2Cache[origin];
    if (diskBucket.origin.empty()) {
        if (auto loaded = loadOriginFromDiskLocked(origin, diag); loaded.has_value()) {
            diskBucket = std::move(*loaded);
        } else {
            diskBucket.origin = origin;
        }
    }
    diskBucket.updatedAtMs = liveBucket.updatedAtMs;

    for (const bridge::LifecycleTemplate& t : templates) {
        const auto xmlOpt = bridge::serializeVmlSubtree(t.root);
        if (!xmlOpt.has_value()) {
            continue;
        }
        ResolvedLifecycleTemplate liveItem;
        liveItem.kind = t.kind;
        liveItem.presentation = t.presentation;
        liveItem.tier = LifecycleTemplateTier::LiveRemoteHead;
        liveItem.vmlMarkup = *xmlOpt;
        liveItem.root = t.root.cloneIterative();

        ResolvedLifecycleTemplate diskItem = liveItem;
        diskItem.tier = LifecycleTemplateTier::PersistedRemoteHead;

        liveBucket.templates[static_cast<uint8_t>(t.kind)] = std::move(liveItem);
        diskBucket.templates[static_cast<uint8_t>(t.kind)] = std::move(diskItem);
    }

    touchOriginLruLocked(origin);
    (void)persistOriginLocked(diskBucket, diag);
}

bool FyreLifecycleTemplateStore::registerBundledVml(std::string_view vml, FyreDiagnostics* diag) {
    bridge::NodeId nextId = 1;
    auto env = bridge::parseVmlEnvelope(vml, nextId);
    if (!env.ok()) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Network,
                DiagCode::kLifecycleCache,
                "Failed to parse bundled Tier-3 VML lifecycle templates: "
                    + (env.error ? env.error->message : std::string("unknown")));
        }
        return false;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    for (const bridge::LifecycleTemplate& t : env.envelope->lifecycleTemplates) {
        const auto xmlOpt = bridge::serializeVmlSubtree(t.root);
        if (!xmlOpt.has_value()) {
            continue;
        }
        ResolvedLifecycleTemplate item;
        item.kind = t.kind;
        item.presentation = t.presentation;
        item.tier = LifecycleTemplateTier::Bundled;
        item.vmlMarkup = *xmlOpt;
        item.root = t.root.cloneIterative();
        m_bundledTier3[static_cast<uint8_t>(t.kind)] = std::move(item);
    }
    return true;
}

ResolvedLifecycleTemplate FyreLifecycleTemplateStore::resolve(
    bridge::LifecycleTemplateKind kind,
    std::string_view originUrl,
    FyreDiagnostics* diag) {
    const std::string origin = normalizeOrigin(originUrl);
    const uint8_t key = static_cast<uint8_t>(kind);
    std::lock_guard<std::mutex> lock(m_mutex);

    // Tier 1: LiveRemoteHead
    if (const auto it = m_liveTier1.find(origin); it != m_liveTier1.end()) {
        if (const auto tit = it->second.templates.find(key); tit != it->second.templates.end()) {
            return tit->second;
        }
    }

    // Tier 2: PersistedRemoteHead (in-memory mirror or lazy disk read)
    auto dit = m_diskTier2Cache.find(origin);
    if (dit == m_diskTier2Cache.end()) {
        if (auto loaded = loadOriginFromDiskLocked(origin, diag); loaded.has_value()) {
            auto [insertedIt, ok] = m_diskTier2Cache.emplace(origin, std::move(*loaded));
            (void)ok;
            dit = insertedIt;
            touchOriginLruLocked(origin);
        }
    }
    if (dit != m_diskTier2Cache.end()) {
        if (const auto tit = dit->second.templates.find(key); tit != dit->second.templates.end()) {
            return tit->second;
        }
    }

    // Tier 3: Bundled
    if (const auto bit = m_bundledTier3.find(key); bit != m_bundledTier3.end()) {
        return bit->second;
    }

    // Tier 4: BuiltIn
    return makeBuiltInFallback(kind);
}

void FyreLifecycleTemplateStore::flushDiskCache(FyreDiagnostics* diag) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [origin, bucket] : m_diskTier2Cache) {
        (void)origin;
        (void)persistOriginLocked(bucket, diag);
    }
}

void FyreLifecycleTemplateStore::clearMemoryCache() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_liveTier1.clear();
    m_diskTier2Cache.clear();
}

std::string FyreLifecycleTemplateStore::resolveContextText(
    std::string_view contextAttr,
    std::string_view fallbackText,
    const LifecycleContextValues& values) {
    if (contextAttr == "errorMessage" && values.errorMessage.has_value()) {
        return *values.errorMessage;
    }
    if (contextAttr == "statusCode" && values.statusCode.has_value()) {
        return std::to_string(*values.statusCode);
    }
    if (contextAttr == "failedURL" && values.failedUrl.has_value()) {
        return *values.failedUrl;
    }
    return std::string(fallbackText);
}

// ============================================================================
// FyreReachabilityMonitor
// ============================================================================

void FyreReachabilityMonitor::setCallback(ChangeCallback cb) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_callback = std::move(cb);
}

void FyreReachabilityMonitor::updateReachability(bridge::ReachabilityState next) {
    ChangeCallback cbCopy;
    bool reconnected = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        reconnected = (!m_state.isConnected && next.isConnected);
        m_state = next;
        cbCopy = m_callback;
    }
    if (cbCopy) {
        cbCopy(next, reconnected);
    }
}

bridge::ReachabilityState FyreReachabilityMonitor::current() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_state;
}

} // namespace fyre::lvgl
