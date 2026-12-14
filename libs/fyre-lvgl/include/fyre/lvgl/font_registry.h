#pragma once

#include "fyre/bridge/types.h"
#include "fyre/lvgl/capabilities.h"
#include "fyre/lvgl/diagnostics.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct _lv_font_t;
typedef struct _lv_font_t lv_font_t;

namespace fyre::lvgl {

struct RegisteredFontFace {
    std::string family;
    uint16_t weight = 400;
    bridge::FontStyle style = bridge::FontStyle::Normal;
    bridge::FontDisplay display = bridge::FontDisplay::Swap;
    std::vector<uint8_t> sfntBytes;
    lv_font_t* lvglFont = nullptr; // default-size TinyTTF instance (owned via sizedFonts)
    int32_t pixelSize = 16;
    mutable std::unordered_map<int32_t, lv_font_t*> sizedFonts;
};

// Remote & inline `<FontFace>` / `@font-face` registry (`SPEC.md` §10.1).
// Enforces 16 MiB cap (FYRE-FONT-001) and rejects raw WOFF/WOFF2 (FYRE-FONT-002).
class FyreFontRegistry {
public:
    static constexpr size_t kMaxFontBytes = 16u * 1024u * 1024u;

    FyreFontRegistry() = default;
    ~FyreFontRegistry();

    FyreFontRegistry(const FyreFontRegistry&) = delete;
    FyreFontRegistry& operator=(const FyreFontRegistry&) = delete;

    void setFetcher(std::shared_ptr<FyreFontResourceFetcher> fetcher);

    // Registers a font from FontFacePayload (inline data / data-URI / fetcher).
    // Returns true on success; emits FYRE-FONT-001 or FYRE-FONT-002 on error.
    bool registerFontFace(
        const bridge::FontFacePayload& payload,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    // Direct registration of raw font bytes for testing or embedded bundled SFNT fonts.
    bool registerFontBytes(
        std::string family,
        uint16_t weight,
        bridge::FontStyle style,
        bridge::FontDisplay display,
        std::vector<uint8_t> bytes,
        int32_t pixelSize = 16,
        FyreDiagnostics* diag = nullptr,
        std::string_view nodeSummary = {});

    // CSS Fonts Level 4 family/weight/slant match respecting requested pixelSize;
    // falls back to LVGL built-in Montserrat scale.
    [[nodiscard]] const lv_font_t* resolveFont(
        std::string_view family,
        uint16_t weight = 400,
        bridge::FontStyle style = bridge::FontStyle::Normal,
        int32_t pixelSize = 16) const;

    [[nodiscard]] static const lv_font_t* builtInFontForSize(int32_t pixelSize) noexcept;
    [[nodiscard]] bool hasRegisteredFamily(std::string_view family) const;
    [[nodiscard]] size_t registeredCount() const;
    void clear();

private:
    mutable std::mutex m_mutex;
    std::shared_ptr<FyreFontResourceFetcher> m_fetcher;
    // Heap-allocated faces ensure sfntBytes.data() stays address-stable for lv_tiny_ttf_create_data.
    std::vector<std::unique_ptr<RegisteredFontFace>> m_faces;
};

} // namespace fyre::lvgl
