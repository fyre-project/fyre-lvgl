#pragma once

#include "fyre/lvgl/capabilities.h"
#include "fyre/lvgl/diagnostics.h"

#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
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

// Bounded LRU image loader with downsampling cap and inline/procedural/PNG/BMP/data-URI support (`SPEC.md` §10.2).
class FyreImageLoader {
public:
    static constexpr size_t kMaxCacheEntries = 64;
    static constexpr size_t kMaxDownloadBytes = 16u * 1024u * 1024u;
    static constexpr uint32_t kDefaultMaxDimension = 4096;
    static constexpr uint32_t kLowMemMaxDimension = 1024;

    explicit FyreImageLoader(uint32_t maxDimension = kDefaultMaxDimension);

    void setMaxDimension(uint32_t maxDim) noexcept { m_maxDimension = maxDim; }
    [[nodiscard]] uint32_t maxDimension() const noexcept { return m_maxDimension; }
    void setFetcher(std::shared_ptr<FyreImageResourceFetcher> fetcher);
    void setAssetBaseDir(std::string dir);

    // Loads & caches an image (supports `fyre://aurora|sunset|emerald|brand`, `data:image/...`,
    // local files, or injectable FyreImageResourceFetcher).
    [[nodiscard]] std::shared_ptr<const DecodedImageBuffer> load(
        std::string_view rawUrl,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    void clearCache();
    [[nodiscard]] size_t cacheSize() const;

    // Decodes raw PNG or BMP bytes into ARGB8888 (downsampling if larger than maxDimension).
    [[nodiscard]] static std::optional<DecodedImageBuffer> decodeImageBytes(
        const uint8_t* data,
        size_t len,
        uint32_t maxDimension);

private:
    struct CacheItem {
        std::string key;
        std::shared_ptr<const DecodedImageBuffer> buffer;
    };

    std::optional<DecodedImageBuffer> generateProcedural(std::string_view uri) const;

    mutable std::mutex m_mutex;
    uint32_t m_maxDimension;
    std::string m_assetBaseDir;
    std::shared_ptr<FyreImageResourceFetcher> m_fetcher;
    std::list<CacheItem> m_lruList;
    std::unordered_map<std::string, std::list<CacheItem>::iterator> m_lruIndex;
};

} // namespace fyre::lvgl
