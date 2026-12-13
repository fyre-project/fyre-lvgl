#pragma once

#include "fyre/bridge/types.h"
#include "fyre/lvgl/diagnostics.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fyre::lvgl {

enum class LifecycleTemplateTier : uint8_t {
    LiveRemoteHead = 1,
    PersistedRemoteHead = 2,
    Bundled = 3,
    BuiltIn = 4,
};

struct ResolvedLifecycleTemplate {
    bridge::LifecycleTemplateKind kind = bridge::LifecycleTemplateKind::Launch;
    bridge::LifecyclePresentation presentation = bridge::LifecyclePresentation::Automatic;
    LifecycleTemplateTier tier = LifecycleTemplateTier::BuiltIn;
    std::string vmlMarkup;
    std::optional<bridge::SubtreeNode> root;
};

struct LifecycleContextValues {
    std::optional<std::string> errorMessage;
    std::optional<int32_t> statusCode;
    std::optional<std::string> failedUrl;
};

// Pure C++20 SHA-256 hex digest (zero OpenSSL/CommonCrypto dependency).
[[nodiscard]] std::string sha256Hex(std::string_view input);

// Normalizes a URL into `scheme://host[:port]` origin key.
[[nodiscard]] std::string normalizeOrigin(std::string_view url);

// 4-tier `<head>` lifecycle template cascade + per-origin SHA-256 disk JSON cache (`SPEC.md` §9.3).
class FyreLifecycleTemplateStore {
public:
    static constexpr uint32_t kDiskSchemaVersion = 1;
    static constexpr size_t kMaxOriginBytes = 128u * 1024u;
    static constexpr size_t kMaxOriginsLru = 32u;

    explicit FyreLifecycleTemplateStore(std::filesystem::path cacheDir = {});

    void setCacheDirectory(std::filesystem::path cacheDir);
    [[nodiscard]] const std::filesystem::path& cacheDirectory() const noexcept { return m_cacheDir; }

    // Tier 1 + Tier 2 non-destructive merge from live `<head>` templates.
    void updateFromLiveHead(
        std::string_view originUrl,
        const std::vector<bridge::LifecycleTemplate>& templates,
        FyreDiagnostics* diag = nullptr);

    // Tier 3 bundled VML registration (delegates parsing to crane_vml_parse_ex).
    bool registerBundledVml(std::string_view vml, FyreDiagnostics* diag = nullptr);

    // Resolves (kind, origin) in strict priority Tier 1 -> Tier 2 -> Tier 3 -> Tier 4.
    [[nodiscard]] ResolvedLifecycleTemplate resolve(
        bridge::LifecycleTemplateKind kind,
        std::string_view originUrl,
        FyreDiagnostics* diag = nullptr);

    void flushDiskCache(FyreDiagnostics* diag = nullptr);
    void clearMemoryCache();

    // Evaluates `<Text context="errorMessage|statusCode|failedURL">fallback</Text>`.
    [[nodiscard]] static std::string resolveContextText(
        std::string_view contextAttr,
        std::string_view fallbackText,
        const LifecycleContextValues& values);

    [[nodiscard]] std::filesystem::path originCacheFilePath(std::string_view origin) const;

private:
    struct OriginBucket {
        std::string origin;
        uint64_t updatedAtMs = 0;
        std::unordered_map<uint8_t, ResolvedLifecycleTemplate> templates;
    };

    void touchOriginLruLocked(const std::string& origin);
    bool persistOriginLocked(const OriginBucket& bucket, FyreDiagnostics* diag);
    std::optional<OriginBucket> loadOriginFromDiskLocked(
        const std::string& origin,
        FyreDiagnostics* diag);
    void evictDiskLruLocked();

    mutable std::mutex m_mutex;
    std::filesystem::path m_cacheDir;
    std::unordered_map<std::string, OriginBucket> m_liveTier1;
    std::unordered_map<std::string, OriginBucket> m_diskTier2Cache;
    std::list<std::string> m_originLruOrder;
    std::unordered_map<uint8_t, ResolvedLifecycleTemplate> m_bundledTier3;
};

// OS reachability monitor forwarding `ReachabilityState` to host (`SPEC.md` §9.4).
class FyreReachabilityMonitor {
public:
    using ChangeCallback = std::function<void(const bridge::ReachabilityState&, bool reconnected)>;

    void setCallback(ChangeCallback cb);
    void updateReachability(bridge::ReachabilityState next);
    [[nodiscard]] bridge::ReachabilityState current() const;

private:
    mutable std::mutex m_mutex;
    bridge::ReachabilityState m_state;
    ChangeCallback m_callback;
};

} // namespace fyre::lvgl
