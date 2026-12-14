#include "fyre/lvgl/font_registry.h"

#include "fyre/bridge/url_sanitizer.hpp"
#include "fyre/lvgl/safe_attributes.h"

#include <lvgl.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <unordered_set>

namespace fyre::lvgl {

namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

bool isWoffMagic(const std::vector<uint8_t>& bytes) {
    if (bytes.size() < 4) return false;
    const bool isWoff1 = (bytes[0] == 'w' && bytes[1] == 'O' && bytes[2] == 'F' && bytes[3] == 'F');
    const bool isWoff2 = (bytes[0] == 'w' && bytes[1] == 'O' && bytes[2] == 'F' && bytes[3] == '2');
    return isWoff1 || isWoff2;
}

bool isValidSfntMagic(const std::vector<uint8_t>& bytes) {
    if (bytes.size() < 12) return false;
    const bool ttf = (bytes[0] == 0x00 && bytes[1] == 0x01 && bytes[2] == 0x00 && bytes[3] == 0x00);
    const bool otf = (bytes[0] == 'O' && bytes[1] == 'T' && bytes[2] == 'T' && bytes[3] == 'O');
    const bool ttc = (bytes[0] == 't' && bytes[1] == 't' && bytes[2] == 'c' && bytes[3] == 'f');
    const bool macTrue = (bytes[0] == 't' && bytes[1] == 'r' && bytes[2] == 'u' && bytes[3] == 'e');
    return ttf || otf || ttc || macTrue;
}

int32_t clampFontPixelSize(int32_t px) noexcept {
    if (px <= 0) return 16;
    return std::clamp(px, 8, 96);
}

bool hasSafeUrlFontExtensionIfPresent(std::string_view url) {
    if (url.starts_with("data:")) {
        return true;
    }
    const size_t qf = url.find_first_of("?#");
    const std::string_view pathPart = (qf == std::string_view::npos) ? url : url.substr(0, qf);
    const size_t slash = pathPart.rfind('/');
    const std::string_view leaf = (slash == std::string_view::npos) ? pathPart : pathPart.substr(slash + 1u);
    const size_t dot = leaf.rfind('.');
    if (dot == std::string_view::npos || dot + 1u >= leaf.size()) {
        return true; // Extensionless URL endpoint (e.g. /api/font?id=1) validated by SFNT magic bytes
    }
    return bridge::isSafeFontExtension(leaf.substr(dot + 1u));
}

void collectFaceFontPtrs(
    const std::vector<std::unique_ptr<RegisteredFontFace>>& faces,
    std::unordered_set<const lv_font_t*>& outPtrs) {
    for (const auto& facePtr : faces) {
        if (!facePtr) continue;
        if (facePtr->lvglFont != nullptr) {
            outPtrs.insert(facePtr->lvglFont);
        }
        for (const auto& [sz, font] : facePtr->sizedFonts) {
            (void)sz;
            if (font != nullptr) {
                outPtrs.insert(font);
            }
        }
    }
}

void scrubWidgetSubtreeFonts(lv_obj_t* root, const std::unordered_set<const lv_font_t*>& doomedFonts) {
    if (root == nullptr || doomedFonts.empty()) {
        return;
    }
    std::vector<lv_obj_t*> stack;
    stack.push_back(root);
    while (!stack.empty()) {
        lv_obj_t* obj = stack.back();
        stack.pop_back();
        if (obj == nullptr) {
            continue;
        }
        const lv_font_t* cur = lv_obj_get_style_text_font(obj, LV_PART_MAIN);
        if (cur != nullptr && doomedFonts.find(cur) != doomedFonts.end()) {
            lv_obj_set_style_text_font(obj, &lv_font_montserrat_16, LV_PART_MAIN);
        }
        if (lv_obj_check_type(obj, &lv_spangroup_class)) {
            const uint32_t spanCount = lv_spangroup_get_span_count(obj);
            for (uint32_t i = 0; i < spanCount; ++i) {
                lv_span_t* sp = lv_spangroup_get_child(obj, static_cast<int32_t>(i));
                if (sp != nullptr) {
                    lv_style_t* st = lv_span_get_style(sp);
                    lv_style_value_t val{};
                    if (st != nullptr && lv_style_get_prop(st, LV_STYLE_TEXT_FONT, &val) == LV_STYLE_RES_FOUND) {
                        const auto* spanFont = static_cast<const lv_font_t*>(val.ptr);
                        if (spanFont != nullptr && doomedFonts.find(spanFont) != doomedFonts.end()) {
                            lv_style_set_text_font(st, &lv_font_montserrat_16);
                        }
                    }
                }
            }
        }
        const uint32_t cnt = lv_obj_get_child_count(obj);
        for (uint32_t i = 0; i < cnt; ++i) {
            if (lv_obj_t* ch = lv_obj_get_child(obj, static_cast<int32_t>(i))) {
                stack.push_back(ch);
            }
        }
    }
}

void scrubAllActiveDisplays(const std::unordered_set<const lv_font_t*>& doomedFonts) {
    if (doomedFonts.empty() || !lv_is_initialized()) {
        return;
    }
    for (lv_display_t* disp = lv_display_get_next(nullptr);
         disp != nullptr;
         disp = lv_display_get_next(disp)) {
        scrubWidgetSubtreeFonts(lv_display_get_screen_active(disp), doomedFonts);
        scrubWidgetSubtreeFonts(lv_display_get_layer_top(disp), doomedFonts);
        scrubWidgetSubtreeFonts(lv_display_get_layer_sys(disp), doomedFonts);
    }
}

void destroyFaceFonts(RegisteredFontFace& face) {
#if LV_USE_TINY_TTF
    if (lv_is_initialized()) {
        for (auto& [sz, font] : face.sizedFonts) {
            (void)sz;
            if (font != nullptr) {
                lv_tiny_ttf_destroy(font);
            }
        }
    }
#endif
    face.sizedFonts.clear();
    face.lvglFont = nullptr;
}

} // namespace

FyreFontRegistry::~FyreFontRegistry() {
    clear();
}

void FyreFontRegistry::setFetcher(std::shared_ptr<FyreFontResourceFetcher> fetcher) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_fetcher = std::move(fetcher);
}

std::optional<std::vector<uint8_t>> FyreFontRegistry::decodeBase64FontData(std::string_view input) {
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
    const size_t maxAllowed = kMaxFontBytes + 1u;
    std::vector<uint8_t> out;
    out.reserve(std::min((input.size() * 3u) / 4u + 4u, maxAllowed));
    uint32_t val = 0;
    int valb = -8;
    for (unsigned char c : input) {
        if (std::isspace(c)) continue;
        if (c >= 128u || kTable[c] == -1) return std::nullopt;
        if (kTable[c] == -2) break;
        val = (val << 6u) + static_cast<uint32_t>(kTable[c]);
        valb += 6;
        if (valb >= 0) {
            if (out.size() >= maxAllowed) {
                return std::nullopt;
            }
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFFu));
            valb -= 8;
        }
    }
    return out;
}

bool FyreFontRegistry::registerFontFace(
    const bridge::FontFacePayload& payload,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    if (payload.family.empty()) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                DiagCode::kFontFailed,
                "FontFace missing required family name",
                nodeSummary);
        }
        return false;
    }

    std::vector<uint8_t> bytes;
    if (payload.fontBytes.has_value() && !payload.fontBytes->empty()) {
        bytes = *payload.fontBytes;
    } else if (payload.srcUrl.has_value() && !payload.srcUrl->empty()) {
        const auto safeUrl = SafeAttributes::sanitizeUrl(
            payload.srcUrl, bridge::UrlContext::Font, diag, nodeSummary);
        if (!safeUrl.has_value() || !hasSafeUrlFontExtensionIfPresent(*safeUrl)) {
            if (diag != nullptr) {
                diag->emit(
                    DiagnosticSeverity::Warning,
                    DiagnosticCategory::Media,
                    DiagCode::kFontFailed,
                    "FontFace URL or extension rejected for family '" + payload.family + "'",
                    nodeSummary);
            }
            return false;
        }
        if (safeUrl->starts_with("data:")) {
            const size_t comma = safeUrl->find(',');
            if (comma != std::string::npos) {
                const std::string_view b64 = std::string_view(*safeUrl).substr(comma + 1u);
                if (auto dec = decodeBase64FontData(b64); dec.has_value()) {
                    bytes = std::move(*dec);
                }
            }
        } else {
            std::shared_ptr<FyreFontResourceFetcher> fetcherCopy;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                fetcherCopy = m_fetcher;
            }
            if (fetcherCopy) {
                const FetchedResource fetched = fetcherCopy->fetchFontData(*safeUrl, kMaxFontBytes + 1u);
                if (fetched.ok) {
                    bytes = fetched.data;
                }
            }
        }
    }

    if (bytes.empty()) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                DiagCode::kFontFailed,
                "Unable to load font payload for family '" + payload.family + "'",
                nodeSummary);
        }
        return false;
    }

    return registerFontBytes(
        payload.family,
        payload.weight == 0 ? 400u : payload.weight,
        payload.style,
        payload.display,
        std::move(bytes),
        16,
        diag,
        nodeSummary);
}

bool FyreFontRegistry::registerFontBytes(
    std::string family,
    uint16_t weight,
    bridge::FontStyle style,
    bridge::FontDisplay display,
    std::vector<uint8_t> bytes,
    int32_t pixelSize,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    if (bytes.size() > kMaxFontBytes) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                DiagCode::kFontFailed,
                "Font '" + family + "' exceeded 16 MiB size cap (" + std::to_string(bytes.size()) + " bytes)",
                nodeSummary);
        }
        return false;
    }

    if (isWoffMagic(bytes)) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                DiagCode::kFontWoffUnsupported,
                "Un-decoded WOFF/WOFF2 container received for font '" + family + "'",
                nodeSummary,
                "Serve SFNT (.ttf/.otf) or decode WOFF/WOFF2 in Crane before passing to LVGL");
        }
        return false;
    }

    if (!isValidSfntMagic(bytes)) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                DiagCode::kFontFailed,
                "Corrupt or unrecognized SFNT font container for family '" + family + "'",
                nodeSummary);
        }
        return false;
    }

    const int32_t clampedPx = clampFontPixelSize(pixelSize);
    auto face = std::make_unique<RegisteredFontFace>();
    face->family = std::move(family);
    face->weight = weight;
    face->style = style;
    face->display = display;
    face->sfntBytes = std::move(bytes);
    face->pixelSize = clampedPx;

#if LV_USE_TINY_TTF
    if (lv_is_initialized()) {
        lv_font_t* created = lv_tiny_ttf_create_data(
            face->sfntBytes.data(),
            face->sfntBytes.size(),
            clampedPx);
        if (created != nullptr) {
            face->lvglFont = created;
            face->sizedFonts[clampedPx] = created;
        }
    }
#endif

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const std::string lowerFamily = toLowerAscii(face->family);
        for (auto& existing : m_faces) {
            if (existing && toLowerAscii(existing->family) == lowerFamily
                && existing->weight == face->weight && existing->style == face->style) {
                // Retire previous face safely (NEVER call lv_tiny_ttf_destroy while live LVGL
                // widgets may still hold a pointer to the old lv_font_t*!).
                m_retiredFaces.push_back(std::move(existing));
                existing = std::move(face);
                return true;
            }
        }
        m_faces.push_back(std::move(face));
    }
    return true;
}

void FyreFontRegistry::reclaimRetiredFonts() {
    std::vector<std::unique_ptr<RegisteredFontFace>> toDestroy;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_retiredFaces.empty()) {
            return;
        }
        toDestroy.swap(m_retiredFaces);
    }

    std::unordered_set<const lv_font_t*> doomedPtrs;
    collectFaceFontPtrs(toDestroy, doomedPtrs);
    scrubAllActiveDisplays(doomedPtrs);

    for (auto& facePtr : toDestroy) {
        if (facePtr) {
            destroyFaceFonts(*facePtr);
        }
    }
}

size_t FyreFontRegistry::retiredCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_retiredFaces.size();
}

const lv_font_t* FyreFontRegistry::builtInFontForSize(int32_t pixelSize) noexcept {
    if (pixelSize <= 11) return &lv_font_montserrat_10;
    if (pixelSize <= 13) return &lv_font_montserrat_12;
    if (pixelSize <= 15) return &lv_font_montserrat_14;
    if (pixelSize <= 17) return &lv_font_montserrat_16;
    if (pixelSize <= 19) return &lv_font_montserrat_18;
    if (pixelSize <= 21) return &lv_font_montserrat_20;
    if (pixelSize <= 23) return &lv_font_montserrat_22;
    if (pixelSize <= 25) return &lv_font_montserrat_24;
    if (pixelSize <= 27) return &lv_font_montserrat_26;
    if (pixelSize <= 30) return &lv_font_montserrat_28;
    if (pixelSize <= 34) return &lv_font_montserrat_32;
    return &lv_font_montserrat_36;
}

const lv_font_t* FyreFontRegistry::resolveFont(
    std::string_view family,
    uint16_t weight,
    bridge::FontStyle style,
    int32_t pixelSize) const {
    const std::string targetLower = toLowerAscii(family);
    const int32_t clampedPx = clampFontPixelSize(pixelSize);
    std::lock_guard<std::mutex> lock(m_mutex);

    const RegisteredFontFace* best = nullptr;
    int bestScore = 1000000;
    for (const auto& facePtr : m_faces) {
        if (!facePtr || toLowerAscii(facePtr->family) != targetLower) {
            continue;
        }
        int score = std::abs(static_cast<int>(facePtr->weight) - static_cast<int>(weight));
        if (facePtr->style != style) {
            score += 500;
        }
        if (score < bestScore) {
            bestScore = score;
            best = facePtr.get();
        }
    }
    if (best != nullptr) {
        if (const auto it = best->sizedFonts.find(clampedPx); it != best->sizedFonts.end() && it->second != nullptr) {
            return it->second;
        }
#if LV_USE_TINY_TTF
        if (lv_is_initialized() && !best->sfntBytes.empty()) {
            lv_font_t* sized = lv_tiny_ttf_create_data(
                best->sfntBytes.data(),
                best->sfntBytes.size(),
                clampedPx);
            if (sized != nullptr) {
                best->sizedFonts[clampedPx] = sized;
                return sized;
            }
        }
#endif
        if (best->lvglFont != nullptr) {
            return best->lvglFont;
        }
    }
    return builtInFontForSize(clampedPx);
}

bool FyreFontRegistry::hasRegisteredFamily(std::string_view family) const {
    const std::string targetLower = toLowerAscii(family);
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& facePtr : m_faces) {
        if (facePtr && toLowerAscii(facePtr->family) == targetLower) {
            return true;
        }
    }
    return false;
}

size_t FyreFontRegistry::registeredCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_faces.size();
}

void FyreFontRegistry::clear() {
    std::vector<std::unique_ptr<RegisteredFontFace>> allFaces;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        allFaces.reserve(m_faces.size() + m_retiredFaces.size());
        for (auto& f : m_faces) allFaces.push_back(std::move(f));
        for (auto& f : m_retiredFaces) allFaces.push_back(std::move(f));
        m_faces.clear();
        m_retiredFaces.clear();
    }

    std::unordered_set<const lv_font_t*> doomedPtrs;
    collectFaceFontPtrs(allFaces, doomedPtrs);
    scrubAllActiveDisplays(doomedPtrs);

    for (auto& facePtr : allFaces) {
        if (facePtr) {
            destroyFaceFonts(*facePtr);
        }
    }
}

} // namespace fyre::lvgl
