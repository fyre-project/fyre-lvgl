#pragma once

#include "fyre/lvgl/capabilities.h"
#include "fyre/lvgl/diagnostics.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace fyre::lvgl {

enum class AsyncImagePhase : uint8_t {
    Empty = 0,
    Success = 1,
    Failure = 2,
};

struct DecodedImageBuffer {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> argb8888; // BGRA byte order matching LV_COLOR_FORMAT_ARGB8888
};

// Bounded LRU image loader with pure C++20 thread-safe PNG/BMP decoding (ZERO LVGL allocator calls
// on worker threads!), pre-decode header dimension caps, sandboxed bundled asset root,
// and off-thread background worker for network/bundled fetches (`SPEC.md` §10.2).
class FyreImageLoader {
public:
    static constexpr size_t kMaxCacheEntries = 64;
    static constexpr size_t kMaxDownloadBytes = 16u * 1024u * 1024u;
    static constexpr uint32_t kDefaultMaxDimension = 4096;
    static constexpr uint32_t kLowMemMaxDimension = 1024;

    using AsyncLoadCallback = std::function<void(std::shared_ptr<const DecodedImageBuffer>)>;

    explicit FyreImageLoader(
        uint32_t maxHeaderDimension = kDefaultMaxDimension,
        uint32_t targetDownsampleDimension = 0);
    ~FyreImageLoader();

    FyreImageLoader(const FyreImageLoader&) = delete;
    FyreImageLoader& operator=(const FyreImageLoader&) = delete;

    void setMaxDimension(uint32_t maxDim) noexcept { m_maxDimension = maxDim; }
    [[nodiscard]] uint32_t maxDimension() const noexcept { return m_maxDimension; }
    void setTargetDownsampleDimension(uint32_t targetDim) noexcept { m_targetDownsampleDimension = targetDim; }
    [[nodiscard]] uint32_t targetDownsampleDimension() const noexcept { return m_targetDownsampleDimension; }
    void setFetcher(std::shared_ptr<FyreImageResourceFetcher> fetcher);
    void setAssetBaseDir(std::string dir);

    // Synchronous load & cache for untrusted VML URLs (procedural whitelist, validated http/https,
    // safe raster data:image/*, or jailed bundled asset paths under assetBaseDir).
    [[nodiscard]] std::shared_ptr<const DecodedImageBuffer> load(
        std::string_view rawUrl,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    // Trusted host-only helper for loading a named bundled asset strictly inside `assetBaseDir`.
    [[nodiscard]] std::shared_ptr<const DecodedImageBuffer> loadBundledAsset(
        std::string_view relativeAssetPath,
        FyreDiagnostics* diag = nullptr);

    // Non-blocking lookup: returns cached/instant procedural/data-URI result without touching network/disk.
    // Returns true in `outIsInstant` if resolved immediately (even if procedural URL is known broken).
    [[nodiscard]] std::shared_ptr<const DecodedImageBuffer> tryLoadInstant(
        std::string_view rawUrl,
        bool& outIsInstant,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    // Schedules off-thread network/bundled fetch + pure C++20 decode; completion callback runs on main thread
    // when `pollAsyncCompletions()` is called.
    void loadAsync(
        std::string_view rawUrl,
        AsyncLoadCallback onComplete,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    // Drains completed background image loads on the UI thread (returns count processed).
    size_t pollAsyncCompletions();

    void clearCache();
    [[nodiscard]] size_t cacheSize() const;

    // Thread-safe pure C++20 PNG & BMP decoder (ZERO LVGL calls!).
    // Rejects images whose header dimensions exceed `maxHeaderDimension` BEFORE decoding pixels,
    // and optionally downsamples to `targetDownsampleDimension` (0 = keep decoded size).
    [[nodiscard]] static std::optional<DecodedImageBuffer> decodeImageBytes(
        const uint8_t* data,
        size_t len,
        uint32_t maxHeaderDimension,
        uint32_t targetDownsampleDimension = 0);

private:
    struct CacheItem {
        std::string key;
        std::shared_ptr<const DecodedImageBuffer> buffer;
    };

    struct AsyncRequest {
        std::string key;
        AsyncLoadCallback callback;
    };

    struct AsyncCompletion {
        std::shared_ptr<const DecodedImageBuffer> buffer;
        AsyncLoadCallback callback;
    };

    static std::optional<std::string> sanitizeImageSource(
        std::string_view rawUrl,
        FyreDiagnostics* diag,
        std::string_view nodeSummary);
    std::optional<DecodedImageBuffer> generateProcedural(std::string_view uri) const;
    std::shared_ptr<const DecodedImageBuffer> lookupCacheLocked(const std::string& key);
    void insertCacheLocked(const std::string& key, const std::shared_ptr<const DecodedImageBuffer>& buf);
    std::optional<DecodedImageBuffer> decodeSlowSource(const std::string& key);
    std::optional<DecodedImageBuffer> decodeBundledFile(std::string_view relPath) const;
    void ensureWorkerStartedLocked();
    void workerLoop();

    mutable std::mutex m_mutex;
    uint32_t m_maxDimension;
    uint32_t m_targetDownsampleDimension = 0;
    std::string m_assetBaseDir;
    std::shared_ptr<FyreImageResourceFetcher> m_fetcher;
    std::list<CacheItem> m_lruList;
    std::unordered_map<std::string, std::list<CacheItem>::iterator> m_lruIndex;

    std::mutex m_workerMutex;
    std::condition_variable m_workerCv;
    std::deque<AsyncRequest> m_pendingRequests;
    std::deque<AsyncCompletion> m_completedResults;
    std::thread m_workerThread;
    bool m_stopWorker = false;
    bool m_workerStarted = false;
};

} // namespace fyre::lvgl
