#include "fyre/lvgl/image_loader.h"

#include "fyre/lvgl/safe_attributes.h"

#include <lvgl.h>

extern "C" {
unsigned lodepng_decode32(
    unsigned char** out,
    unsigned* w,
    unsigned* h,
    const unsigned char* in,
    size_t insize);
}

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fyre::lvgl {

namespace {

std::optional<std::vector<uint8_t>> decodeBase64(std::string_view input) {
    static constexpr int8_t kTable[128] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-2,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
    };
    std::vector<uint8_t> out;
    out.reserve((input.size() * 3u) / 4u);
    uint32_t val = 0;
    int valb = -8;
    for (unsigned char c : input) {
        if (std::isspace(c)) continue;
        if (c >= 128u || kTable[c] == -1) return std::nullopt;
        if (kTable[c] == -2) break;
        val = (val << 6u) + static_cast<uint32_t>(kTable[c]);
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFFu));
            valb -= 8;
        }
    }
    return out;
}

DecodedImageBuffer downsampleIfNeeded(
    const uint8_t* rgba,
    uint32_t w,
    uint32_t h,
    uint32_t maxDim) {
    uint32_t outW = w;
    uint32_t outH = h;
    if (w > maxDim || h > maxDim) {
        const double scale = static_cast<double>(maxDim) / static_cast<double>(std::max(w, h));
        outW = std::max<uint32_t>(1u, static_cast<uint32_t>(std::floor(w * scale)));
        outH = std::max<uint32_t>(1u, static_cast<uint32_t>(std::floor(h * scale)));
    }

    DecodedImageBuffer buf;
    buf.width = outW;
    buf.height = outH;
    buf.argb8888.resize(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4u);

    for (uint32_t y = 0; y < outH; ++y) {
        const uint32_t srcY = std::min(h - 1u, static_cast<uint32_t>((static_cast<uint64_t>(y) * h) / outH));
        for (uint32_t x = 0; x < outW; ++x) {
            const uint32_t srcX = std::min(w - 1u, static_cast<uint32_t>((static_cast<uint64_t>(x) * w) / outW));
            const size_t sIdx = (static_cast<size_t>(srcY) * w + srcX) * 4u;
            const size_t dIdx = (static_cast<size_t>(y) * outW + x) * 4u;
            // Convert RGBA -> LV_COLOR_FORMAT_ARGB8888 (little-endian BGRA)
            buf.argb8888[dIdx + 0] = rgba[sIdx + 2]; // B
            buf.argb8888[dIdx + 1] = rgba[sIdx + 1]; // G
            buf.argb8888[dIdx + 2] = rgba[sIdx + 0]; // R
            buf.argb8888[dIdx + 3] = rgba[sIdx + 3]; // A
        }
    }
    return buf;
}

std::optional<DecodedImageBuffer> decodeBmp24Or32(
    const uint8_t* data,
    size_t len,
    uint32_t maxDim) {
    if (len < 54 || data[0] != 'B' || data[1] != 'M') {
        return std::nullopt;
    }
    auto u32 = [&](size_t o) -> uint32_t {
        return static_cast<uint32_t>(data[o])
            | (static_cast<uint32_t>(data[o + 1]) << 8u)
            | (static_cast<uint32_t>(data[o + 2]) << 16u)
            | (static_cast<uint32_t>(data[o + 3]) << 24u);
    };
    const uint32_t pixelOffset = u32(10);
    const int32_t rawW = static_cast<int32_t>(u32(18));
    const int32_t rawH = static_cast<int32_t>(u32(22));
    const uint16_t bpp = static_cast<uint16_t>(data[28] | (data[29] << 8u));
    if (rawW <= 0 || rawH == 0 || (bpp != 24 && bpp != 32)) {
        return std::nullopt;
    }
    const uint32_t w = static_cast<uint32_t>(rawW);
    const uint32_t h = static_cast<uint32_t>(std::abs(rawH));
    if (w > 16384u || h > 16384u) {
        return std::nullopt;
    }
    const uint32_t bytesPerPx = bpp / 8u;
    const uint32_t stride = ((w * bytesPerPx) + 3u) & ~3u;
    if (pixelOffset + static_cast<uint64_t>(stride) * h > len) {
        return std::nullopt;
    }
    std::vector<uint8_t> rgba(static_cast<size_t>(w) * h * 4u);
    const bool topDown = rawH < 0;
    for (uint32_t y = 0; y < h; ++y) {
        const uint32_t srcRow = topDown ? y : (h - 1u - y);
        const uint8_t* rowPtr = data + pixelOffset + static_cast<size_t>(srcRow) * stride;
        for (uint32_t x = 0; x < w; ++x) {
            const size_t dIdx = (static_cast<size_t>(y) * w + x) * 4u;
            rgba[dIdx + 0] = rowPtr[x * bytesPerPx + 2]; // R
            rgba[dIdx + 1] = rowPtr[x * bytesPerPx + 1]; // G
            rgba[dIdx + 2] = rowPtr[x * bytesPerPx + 0]; // B
            rgba[dIdx + 3] = (bytesPerPx == 4u) ? rowPtr[x * 4u + 3] : 255u;
        }
    }
    return downsampleIfNeeded(rgba.data(), w, h, maxDim);
}

} // namespace

FyreImageLoader::FyreImageLoader(uint32_t maxDimension)
    : m_maxDimension(maxDimension) {}

FyreImageLoader::~FyreImageLoader() {
    {
        std::lock_guard<std::mutex> lock(m_workerMutex);
        m_stopWorker = true;
        m_pendingRequests.clear();
        m_completedResults.clear();
    }
    m_workerCv.notify_all();
    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }
}

void FyreImageLoader::setFetcher(std::shared_ptr<FyreImageResourceFetcher> fetcher) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_fetcher = std::move(fetcher);
}

void FyreImageLoader::setAssetBaseDir(std::string dir) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_assetBaseDir = std::move(dir);
}

std::optional<DecodedImageBuffer> FyreImageLoader::decodeImageBytes(
    const uint8_t* data,
    size_t len,
    uint32_t maxDimension) {
    if (data == nullptr || len < 8) {
        return std::nullopt;
    }
    // PNG signature check (in LVGL 9.6.0, lodepng_decode32 returns an lv_draw_buf_t* via *out)
    static constexpr uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (std::equal(kPngSig, kPngSig + 8, data)) {
        lv_draw_buf_t* decodedBuf = nullptr;
        unsigned w = 0;
        unsigned h = 0;
        const unsigned err = lodepng_decode32(
            reinterpret_cast<unsigned char**>(&decodedBuf), &w, &h, data, len);
        if (err != 0 || decodedBuf == nullptr || decodedBuf->data == nullptr || w == 0 || h == 0) {
            if (decodedBuf != nullptr) {
                lv_draw_buf_destroy(decodedBuf);
            }
            return std::nullopt;
        }
        DecodedImageBuffer buf = downsampleIfNeeded(decodedBuf->data, w, h, maxDimension);
        lv_draw_buf_destroy(decodedBuf);
        return buf;
    }
    return decodeBmp24Or32(data, len, maxDimension);
}

std::optional<DecodedImageBuffer> FyreImageLoader::generateProcedural(std::string_view uri) const {
    if (uri == "fyre://broken" || uri == "fyre://error") {
        return std::nullopt;
    }
    uint32_t c0 = 0xFF0EA5E9u;
    uint32_t c1 = 0xFF6366F1u;
    if (uri == "fyre://sunset") {
        c0 = 0xFFF97316u;
        c1 = 0xFFEC4899u;
    } else if (uri == "fyre://emerald") {
        c0 = 0xFF10B981u;
        c1 = 0xFF06B6D4u;
    } else if (uri == "fyre://aurora") {
        c0 = 0xFF38BDF8u;
        c1 = 0xFFA855F7u;
    } else {
        return std::nullopt;
    }

    constexpr uint32_t kW = 160;
    constexpr uint32_t kH = 96;
    DecodedImageBuffer buf;
    buf.width = kW;
    buf.height = kH;
    buf.argb8888.resize(static_cast<size_t>(kW) * kH * 4u);

    auto chan = [](uint32_t argb, int shift) -> double {
        return static_cast<double>((argb >> shift) & 0xFFu);
    };
    for (uint32_t y = 0; y < kH; ++y) {
        const double ty = static_cast<double>(y) / static_cast<double>(kH - 1u);
        for (uint32_t x = 0; x < kW; ++x) {
            const double tx = static_cast<double>(x) / static_cast<double>(kW - 1u);
            const double t = std::clamp(0.65 * tx + 0.35 * ty, 0.0, 1.0);
            const uint8_t r = static_cast<uint8_t>(chan(c0, 16) * (1.0 - t) + chan(c1, 16) * t);
            const uint8_t g = static_cast<uint8_t>(chan(c0, 8) * (1.0 - t) + chan(c1, 8) * t);
            const uint8_t b = static_cast<uint8_t>(chan(c0, 0) * (1.0 - t) + chan(c1, 0) * t);
            const size_t idx = (static_cast<size_t>(y) * kW + x) * 4u;
            buf.argb8888[idx + 0] = b;
            buf.argb8888[idx + 1] = g;
            buf.argb8888[idx + 2] = r;
            buf.argb8888[idx + 3] = 255u;
        }
    }
    return buf;
}

std::shared_ptr<const DecodedImageBuffer> FyreImageLoader::lookupCacheLocked(const std::string& key) {
    if (const auto it = m_lruIndex.find(key); it != m_lruIndex.end()) {
        m_lruList.splice(m_lruList.begin(), m_lruList, it->second);
        return it->second->buffer;
    }
    return nullptr;
}

void FyreImageLoader::insertCacheLocked(
    const std::string& key,
    const std::shared_ptr<const DecodedImageBuffer>& buf) {
    if (!buf) return;
    if (m_lruIndex.find(key) == m_lruIndex.end()) {
        if (m_lruList.size() >= kMaxCacheEntries) {
            m_lruIndex.erase(m_lruList.back().key);
            m_lruList.pop_back();
        }
        m_lruList.push_front(CacheItem{key, buf});
        m_lruIndex.emplace(key, m_lruList.begin());
    }
}

std::optional<DecodedImageBuffer> FyreImageLoader::decodeSlowSource(const std::string& key) {
    if (key.starts_with("http://") || key.starts_with("https://")) {
        std::shared_ptr<FyreImageResourceFetcher> fetcherCopy;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            fetcherCopy = m_fetcher;
        }
        if (fetcherCopy) {
            const FetchedResource res = fetcherCopy->fetchImageData(key, kMaxDownloadBytes);
            if (res.ok && !res.data.empty()) {
                return decodeImageBytes(res.data.data(), res.data.size(), m_maxDimension);
            }
        }
        return std::nullopt;
    }

    // Local asset path
    std::string baseDir;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        baseDir = m_assetBaseDir;
    }
    std::filesystem::path p(key);
    if (!p.is_absolute() && !baseDir.empty()) {
        p = std::filesystem::path(baseDir) / p;
    }
    std::ifstream ifs(p, std::ios::binary);
    if (ifs.is_open()) {
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        if (!bytes.empty() && bytes.size() <= kMaxDownloadBytes) {
            return decodeImageBytes(bytes.data(), bytes.size(), m_maxDimension);
        }
    }
    return std::nullopt;
}

std::shared_ptr<const DecodedImageBuffer> FyreImageLoader::tryLoadInstant(
    std::string_view rawUrl,
    bool& outIsInstant,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    outIsInstant = true;
    const auto safeUrl = SafeAttributes::sanitizeUrl(rawUrl, true, true, diag, nodeSummary);
    if (!safeUrl.has_value()) {
        return nullptr;
    }

    const std::string key = *safeUrl;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (auto cached = lookupCacheLocked(key)) {
            return cached;
        }
    }

    std::optional<DecodedImageBuffer> decoded;
    if (key.starts_with("fyre://")) {
        decoded = generateProcedural(key);
    } else if (key.starts_with("data:image/")) {
        const size_t comma = key.find(',');
        if (comma != std::string::npos) {
            const auto bytes = decodeBase64(std::string_view(key).substr(comma + 1));
            if (bytes.has_value()) {
                decoded = decodeImageBytes(bytes->data(), bytes->size(), m_maxDimension);
            }
        }
    } else {
        outIsInstant = false;
        return nullptr;
    }

    if (!decoded.has_value()) {
        return nullptr;
    }
    auto shared = std::make_shared<const DecodedImageBuffer>(std::move(*decoded));
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        insertCacheLocked(key, shared);
    }
    return shared;
}

std::shared_ptr<const DecodedImageBuffer> FyreImageLoader::load(
    std::string_view rawUrl,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    bool isInstant = false;
    auto instant = tryLoadInstant(rawUrl, isInstant, diag, nodeSummary);
    if (isInstant) {
        return instant;
    }

    const auto safeUrl = SafeAttributes::sanitizeUrl(rawUrl, true, true, nullptr, nodeSummary);
    if (!safeUrl.has_value()) {
        return nullptr;
    }
    const std::string key = *safeUrl;
    auto decoded = decodeSlowSource(key);
    if (!decoded.has_value()) {
        return nullptr;
    }
    auto shared = std::make_shared<const DecodedImageBuffer>(std::move(*decoded));
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        insertCacheLocked(key, shared);
    }
    return shared;
}

void FyreImageLoader::ensureWorkerStartedLocked() {
    if (!m_workerStarted) {
        m_workerStarted = true;
        m_stopWorker = false;
        m_workerThread = std::thread(&FyreImageLoader::workerLoop, this);
    }
}

void FyreImageLoader::workerLoop() {
    while (true) {
        AsyncRequest req;
        {
            std::unique_lock<std::mutex> lock(m_workerMutex);
            m_workerCv.wait(lock, [this] {
                return m_stopWorker || !m_pendingRequests.empty();
            });
            if (m_stopWorker) {
                return;
            }
            req = std::move(m_pendingRequests.front());
            m_pendingRequests.pop_front();
        }

        std::shared_ptr<const DecodedImageBuffer> result;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            result = lookupCacheLocked(req.key);
        }
        if (!result) {
            if (auto decoded = decodeSlowSource(req.key); decoded.has_value()) {
                result = std::make_shared<const DecodedImageBuffer>(std::move(*decoded));
                std::lock_guard<std::mutex> lock(m_mutex);
                insertCacheLocked(req.key, result);
            }
        }

        {
            std::lock_guard<std::mutex> lock(m_workerMutex);
            if (!m_stopWorker && req.callback) {
                m_completedResults.push_back(AsyncCompletion{std::move(result), std::move(req.callback)});
            }
        }
    }
}

void FyreImageLoader::loadAsync(
    std::string_view rawUrl,
    AsyncLoadCallback onComplete,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    bool isInstant = false;
    auto instant = tryLoadInstant(rawUrl, isInstant, diag, nodeSummary);
    if (isInstant) {
        if (onComplete) {
            onComplete(std::move(instant));
        }
        return;
    }
    const auto safeUrl = SafeAttributes::sanitizeUrl(rawUrl, true, true, nullptr, nodeSummary);
    if (!safeUrl.has_value()) {
        if (onComplete) {
            onComplete(nullptr);
        }
        return;
    }

    std::lock_guard<std::mutex> lock(m_workerMutex);
    ensureWorkerStartedLocked();
    m_pendingRequests.push_back(AsyncRequest{*safeUrl, std::move(onComplete)});
    m_workerCv.notify_one();
}

size_t FyreImageLoader::pollAsyncCompletions() {
    std::deque<AsyncCompletion> ready;
    {
        std::lock_guard<std::mutex> lock(m_workerMutex);
        ready.swap(m_completedResults);
    }
    const size_t count = ready.size();
    for (auto& item : ready) {
        if (item.callback) {
            item.callback(std::move(item.buffer));
        }
    }
    return count;
}

void FyreImageLoader::clearCache() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lruList.clear();
    m_lruIndex.clear();
}

size_t FyreImageLoader::cacheSize() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lruList.size();
}

} // namespace fyre::lvgl
