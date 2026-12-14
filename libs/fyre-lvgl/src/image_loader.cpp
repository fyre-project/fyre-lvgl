#include "fyre/lvgl/image_loader.h"

#include "fyre/bridge/url_sanitizer.hpp"
#include "fyre/lvgl/safe_attributes.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <vector>

namespace fyre::lvgl {

namespace {

constexpr size_t kMaxDecodedRawBytes = 64u * 1024u * 1024u; // Hard cap on inflated raw PNG buffer

std::optional<std::vector<uint8_t>> decodeBase64(std::string_view input, size_t maxBytes) {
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
    const size_t estBytes = (input.size() * 3u) / 4u + 4u;
    if (estBytes > maxBytes + 64u) {
        return std::nullopt;
    }
    std::vector<uint8_t> out;
    out.reserve(std::min(estBytes, maxBytes));
    uint32_t val = 0;
    int valb = -8;
    for (unsigned char c : input) {
        if (std::isspace(c)) continue;
        if (c >= 128u || kTable[c] == -1) return std::nullopt;
        if (kTable[c] == -2) break;
        val = (val << 6u) + static_cast<uint32_t>(kTable[c]);
        valb += 6;
        if (valb >= 0) {
            if (out.size() >= maxBytes) {
                return std::nullopt;
            }
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFFu));
            valb -= 8;
        }
    }
    return out;
}

DecodedImageBuffer convertRgbaToBgraAndDownsample(
    const uint8_t* rgba,
    uint32_t w,
    uint32_t h,
    uint32_t targetMaxDim) {
    uint32_t outW = w;
    uint32_t outH = h;
    if (targetMaxDim > 0 && (w > targetMaxDim || h > targetMaxDim)) {
        const double scale = static_cast<double>(targetMaxDim) / static_cast<double>(std::max(w, h));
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

// ============================================================================
// Pure C++20 Thread-Safe RFC 1950 / RFC 1951 DEFLATE Inflate + PNG Decoder
// (Strictly uses std::vector — ZERO lv_malloc / LVGL allocator calls!)
// ============================================================================

struct BitReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t bytePos = 0;
    uint32_t bitBuf = 0;
    int bitCount = 0;

    bool ensureBits(int n) noexcept {
        while (bitCount < n) {
            if (bytePos >= size) {
                return false;
            }
            bitBuf |= static_cast<uint32_t>(data[bytePos++]) << static_cast<unsigned>(bitCount);
            bitCount += 8;
        }
        return true;
    }

    bool readBits(int n, uint32_t& out) noexcept {
        if (n == 0) {
            out = 0;
            return true;
        }
        if (!ensureBits(n)) {
            return false;
        }
        out = bitBuf & ((1u << static_cast<unsigned>(n)) - 1u);
        bitBuf >>= static_cast<unsigned>(n);
        bitCount -= n;
        return true;
    }

    void alignToByte() noexcept {
        const int discard = bitCount & 7;
        bitBuf >>= static_cast<unsigned>(discard);
        bitCount -= discard;
    }

    bool readAlignedBytes(uint8_t* dst, size_t n) noexcept {
        alignToByte();
        while (n > 0 && bitCount >= 8) {
            *dst++ = static_cast<uint8_t>(bitBuf & 0xFFu);
            bitBuf >>= 8u;
            bitCount -= 8;
            --n;
        }
        if (n > size - bytePos) {
            return false;
        }
        if (n > 0) {
            std::memcpy(dst, data + bytePos, n);
            bytePos += n;
        }
        return true;
    }
};

struct HuffmanTree {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::array<int, kMaxBits + 1> firstCode{};
    std::array<int, kMaxBits + 1> firstSymbol{};
    std::vector<uint16_t> symbols;

    bool build(const uint8_t* lengths, size_t numSymbols) {
        count.fill(0);
        size_t total = 0;
        for (size_t i = 0; i < numSymbols; ++i) {
            if (lengths[i] > kMaxBits) {
                return false;
            }
            if (lengths[i] > 0) {
                ++count[lengths[i]];
                ++total;
            }
        }
        if (total == 0) {
            return false;
        }

        // Validate code tree is not over-subscribed
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) {
                return false;
            }
        }

        int code = 0;
        int idx = 0;
        std::array<int, kMaxBits + 1> offsets{};
        for (int len = 1; len <= kMaxBits; ++len) {
            firstCode[len] = code;
            firstSymbol[len] = idx;
            offsets[len] = idx;
            idx += count[len];
            code = (code + count[len]) << 1;
        }

        symbols.assign(total, 0u);
        for (size_t s = 0; s < numSymbols; ++s) {
            const uint8_t len = lengths[s];
            if (len > 0) {
                symbols[static_cast<size_t>(offsets[len]++)] = static_cast<uint16_t>(s);
            }
        }
        return true;
    }

    bool decode(BitReader& br, uint16_t& outSym) const noexcept {
        int code = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            uint32_t bit = 0;
            if (!br.readBits(1, bit)) {
                return false;
            }
            code = (code << 1) | static_cast<int>(bit);
            const int delta = code - firstCode[len];
            if (delta >= 0 && delta < count[len]) {
                outSym = symbols[static_cast<size_t>(firstSymbol[len] + delta)];
                return true;
            }
        }
        return false;
    }
};

bool inflateZlib(const std::vector<uint8_t>& zlibData, size_t maxOutBytes, std::vector<uint8_t>& out) {
    if (zlibData.size() < 6) {
        return false;
    }
    const uint8_t cmf = zlibData[0];
    const uint8_t flg = zlibData[1];
    if ((cmf & 0x0Fu) != 8u || ((cmf >> 4u) > 7u)) {
        return false;
    }
    if ((((static_cast<uint32_t>(cmf) << 8u) | flg) % 31u) != 0u) {
        return false;
    }
    if ((flg & 0x20u) != 0u) {
        return false; // Preset dictionary not permitted in PNG
    }

    BitReader br{zlibData.data() + 2, zlibData.size() - 2, 0, 0, 0};
    out.clear();

    static constexpr uint16_t kLenBase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static constexpr uint8_t kLenExtra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static constexpr uint16_t kDistBase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static constexpr uint8_t kDistExtra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    static constexpr uint8_t kCodeLenOrder[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };

    bool bfinal = false;
    while (!bfinal) {
        uint32_t finalBit = 0;
        uint32_t btype = 0;
        if (!br.readBits(1, finalBit) || !br.readBits(2, btype)) {
            return false;
        }
        bfinal = (finalBit != 0);

        if (btype == 0u) {
            uint8_t hdr[4]{};
            if (!br.readAlignedBytes(hdr, 4)) {
                return false;
            }
            const uint16_t len = static_cast<uint16_t>(hdr[0] | (static_cast<uint16_t>(hdr[1]) << 8u));
            const uint16_t nlen = static_cast<uint16_t>(hdr[2] | (static_cast<uint16_t>(hdr[3]) << 8u));
            if (static_cast<uint16_t>(~len) != nlen) {
                return false;
            }
            if (len > maxOutBytes - out.size()) {
                return false;
            }
            const size_t oldSz = out.size();
            out.resize(oldSz + len);
            if (len > 0 && !br.readAlignedBytes(out.data() + oldSz, len)) {
                return false;
            }
        } else if (btype == 1u || btype == 2u) {
            HuffmanTree litTree;
            HuffmanTree distTree;
            if (btype == 1u) {
                std::array<uint8_t, 288> litLens{};
                for (size_t i = 0; i <= 143; ++i) litLens[i] = 8;
                for (size_t i = 144; i <= 255; ++i) litLens[i] = 9;
                for (size_t i = 256; i <= 279; ++i) litLens[i] = 7;
                for (size_t i = 280; i <= 287; ++i) litLens[i] = 8;
                std::array<uint8_t, 32> distLens{};
                distLens.fill(5);
                if (!litTree.build(litLens.data(), litLens.size())
                    || !distTree.build(distLens.data(), distLens.size())) {
                    return false;
                }
            } else {
                uint32_t hlitRaw = 0, hdistRaw = 0, hclenRaw = 0;
                if (!br.readBits(5, hlitRaw) || !br.readBits(5, hdistRaw) || !br.readBits(4, hclenRaw)) {
                    return false;
                }
                const size_t hlit = hlitRaw + 257u;
                const size_t hdist = hdistRaw + 1u;
                const size_t hclen = hclenRaw + 4u;
                if (hlit > 286u || hdist > 30u) {
                    return false;
                }

                std::array<uint8_t, 19> codeLens{};
                for (size_t i = 0; i < hclen; ++i) {
                    uint32_t v = 0;
                    if (!br.readBits(3, v)) return false;
                    codeLens[kCodeLenOrder[i]] = static_cast<uint8_t>(v);
                }
                HuffmanTree clTree;
                if (!clTree.build(codeLens.data(), codeLens.size())) {
                    return false;
                }

                std::vector<uint8_t> allLens;
                allLens.reserve(hlit + hdist);
                while (allLens.size() < hlit + hdist) {
                    uint16_t sym = 0;
                    if (!clTree.decode(br, sym)) return false;
                    if (sym < 16u) {
                        allLens.push_back(static_cast<uint8_t>(sym));
                    } else if (sym == 16u) {
                        if (allLens.empty()) return false;
                        uint32_t rep = 0;
                        if (!br.readBits(2, rep)) return false;
                        const uint8_t prev = allLens.back();
                        for (uint32_t r = 0; r < rep + 3u; ++r) {
                            if (allLens.size() >= hlit + hdist) return false;
                            allLens.push_back(prev);
                        }
                    } else if (sym == 17u) {
                        uint32_t rep = 0;
                        if (!br.readBits(3, rep)) return false;
                        for (uint32_t r = 0; r < rep + 3u; ++r) {
                            if (allLens.size() >= hlit + hdist) return false;
                            allLens.push_back(0u);
                        }
                    } else if (sym == 18u) {
                        uint32_t rep = 0;
                        if (!br.readBits(7, rep)) return false;
                        for (uint32_t r = 0; r < rep + 11u; ++r) {
                            if (allLens.size() >= hlit + hdist) return false;
                            allLens.push_back(0u);
                        }
                    } else {
                        return false;
                    }
                }
                if (!litTree.build(allLens.data(), hlit)) {
                    return false;
                }
                // Distance tree may legally be empty if block uses only literals
                bool hasDist = false;
                for (size_t i = hlit; i < hlit + hdist; ++i) {
                    if (allLens[i] > 0) {
                        hasDist = true;
                        break;
                    }
                }
                if (hasDist && !distTree.build(allLens.data() + hlit, hdist)) {
                    return false;
                }
            }

            while (true) {
                uint16_t sym = 0;
                if (!litTree.decode(br, sym)) {
                    return false;
                }
                if (sym < 256u) {
                    if (out.size() >= maxOutBytes) {
                        return false;
                    }
                    out.push_back(static_cast<uint8_t>(sym));
                } else if (sym == 256u) {
                    break;
                } else {
                    if (sym > 285u) {
                        return false;
                    }
                    const size_t lenIdx = sym - 257u;
                    uint32_t extra = 0;
                    if (!br.readBits(kLenExtra[lenIdx], extra)) {
                        return false;
                    }
                    const size_t matchLen = kLenBase[lenIdx] + extra;

                    uint16_t distSym = 0;
                    if (distTree.symbols.empty() || !distTree.decode(br, distSym) || distSym >= 30u) {
                        return false;
                    }
                    uint32_t distExtra = 0;
                    if (!br.readBits(kDistExtra[distSym], distExtra)) {
                        return false;
                    }
                    const size_t dist = kDistBase[distSym] + distExtra;
                    if (dist == 0 || dist > out.size() || matchLen > maxOutBytes - out.size()) {
                        return false;
                    }
                    for (size_t k = 0; k < matchLen; ++k) {
                        out.push_back(out[out.size() - dist]);
                    }
                }
            }
        } else {
            return false; // BTYPE == 3 reserved/invalid
        }
    }
    return true;
}

uint8_t paethPredictor(int a, int b, int c) noexcept {
    const int p = a + b - c;
    const int pa = std::abs(p - a);
    const int pb = std::abs(p - b);
    const int pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return static_cast<uint8_t>(a);
    if (pb <= pc) return static_cast<uint8_t>(b);
    return static_cast<uint8_t>(c);
}

bool unfilterScanlines(
    const uint8_t* src,
    size_t srcLen,
    uint32_t w,
    uint32_t h,
    size_t stride,
    size_t bpp,
    std::vector<uint8_t>& dst) {
    const uint64_t expectedSrc = static_cast<uint64_t>(h) * (static_cast<uint64_t>(stride) + 1u);
    if (srcLen < expectedSrc || static_cast<uint64_t>(h) * stride > kMaxDecodedRawBytes) {
        return false;
    }
    dst.assign(static_cast<size_t>(h) * stride, 0u);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* inRow = src + static_cast<size_t>(y) * (stride + 1u);
        const uint8_t filter = inRow[0];
        const uint8_t* raw = inRow + 1;
        uint8_t* outRow = dst.data() + static_cast<size_t>(y) * stride;
        const uint8_t* prevRow = (y > 0) ? (dst.data() + static_cast<size_t>(y - 1u) * stride) : nullptr;
        switch (filter) {
        case 0:
            std::memcpy(outRow, raw, stride);
            break;
        case 1:
            for (size_t x = 0; x < stride; ++x) {
                const uint8_t a = (x >= bpp) ? outRow[x - bpp] : 0u;
                outRow[x] = static_cast<uint8_t>(raw[x] + a);
            }
            break;
        case 2:
            for (size_t x = 0; x < stride; ++x) {
                const uint8_t b = (prevRow != nullptr) ? prevRow[x] : 0u;
                outRow[x] = static_cast<uint8_t>(raw[x] + b);
            }
            break;
        case 3:
            for (size_t x = 0; x < stride; ++x) {
                const int a = (x >= bpp) ? outRow[x - bpp] : 0;
                const int b = (prevRow != nullptr) ? prevRow[x] : 0;
                outRow[x] = static_cast<uint8_t>(raw[x] + ((a + b) >> 1));
            }
            break;
        case 4:
            for (size_t x = 0; x < stride; ++x) {
                const int a = (x >= bpp) ? outRow[x - bpp] : 0;
                const int b = (prevRow != nullptr) ? prevRow[x] : 0;
                const int c = (x >= bpp && prevRow != nullptr) ? prevRow[x - bpp] : 0;
                outRow[x] = static_cast<uint8_t>(raw[x] + paethPredictor(a, b, c));
            }
            break;
        default:
            return false;
        }
    }
    (void)w;
    return true;
}

uint8_t sampleSubByte(const uint8_t* row, uint32_t x, uint8_t bitDepth) noexcept {
    const uint32_t pixelsPerByte = 8u / bitDepth;
    const uint8_t byteVal = row[x / pixelsPerByte];
    const uint32_t shift = (pixelsPerByte - 1u - (x % pixelsPerByte)) * bitDepth;
    const uint8_t mask = static_cast<uint8_t>((1u << bitDepth) - 1u);
    return static_cast<uint8_t>((byteVal >> shift) & mask);
}

uint8_t scaleGraySample(uint8_t val, uint8_t bitDepth) noexcept {
    switch (bitDepth) {
    case 1: return val ? 255u : 0u;
    case 2: return static_cast<uint8_t>(val * 85u);
    case 4: return static_cast<uint8_t>(val * 17u);
    default: return val;
    }
}

bool decodeScanlinePixelToRgba(
    const uint8_t* row,
    uint32_t x,
    uint8_t colorType,
    uint8_t bitDepth,
    const std::vector<uint8_t>& plte,
    const std::vector<uint8_t>& trns,
    uint8_t outRgba[4]) noexcept {
    if (colorType == 6u) { // RGBA
        if (bitDepth == 8u) {
            outRgba[0] = row[x * 4u + 0u];
            outRgba[1] = row[x * 4u + 1u];
            outRgba[2] = row[x * 4u + 2u];
            outRgba[3] = row[x * 4u + 3u];
            return true;
        }
        if (bitDepth == 16u) {
            outRgba[0] = row[x * 8u + 0u];
            outRgba[1] = row[x * 8u + 2u];
            outRgba[2] = row[x * 8u + 4u];
            outRgba[3] = row[x * 8u + 6u];
            return true;
        }
        return false;
    }
    if (colorType == 2u) { // RGB
        uint16_t r16 = 0, g16 = 0, b16 = 0;
        if (bitDepth == 8u) {
            outRgba[0] = row[x * 3u + 0u];
            outRgba[1] = row[x * 3u + 1u];
            outRgba[2] = row[x * 3u + 2u];
            r16 = outRgba[0]; g16 = outRgba[1]; b16 = outRgba[2];
        } else if (bitDepth == 16u) {
            r16 = static_cast<uint16_t>((static_cast<uint16_t>(row[x * 6u + 0u]) << 8u) | row[x * 6u + 1u]);
            g16 = static_cast<uint16_t>((static_cast<uint16_t>(row[x * 6u + 2u]) << 8u) | row[x * 6u + 3u]);
            b16 = static_cast<uint16_t>((static_cast<uint16_t>(row[x * 6u + 4u]) << 8u) | row[x * 6u + 5u]);
            outRgba[0] = static_cast<uint8_t>(r16 >> 8u);
            outRgba[1] = static_cast<uint8_t>(g16 >> 8u);
            outRgba[2] = static_cast<uint8_t>(b16 >> 8u);
        } else {
            return false;
        }
        outRgba[3] = 255u;
        if (trns.size() >= 6u) {
            const uint16_t tr = static_cast<uint16_t>((static_cast<uint16_t>(trns[0]) << 8u) | trns[1]);
            const uint16_t tg = static_cast<uint16_t>((static_cast<uint16_t>(trns[2]) << 8u) | trns[3]);
            const uint16_t tb = static_cast<uint16_t>((static_cast<uint16_t>(trns[4]) << 8u) | trns[5]);
            if (r16 == tr && g16 == tg && b16 == tb) {
                outRgba[3] = 0u;
            }
        }
        return true;
    }
    if (colorType == 3u) { // Indexed palette
        const uint8_t idx = (bitDepth == 8u) ? row[x] : sampleSubByte(row, x, bitDepth);
        if (static_cast<size_t>(idx) * 3u + 2u >= plte.size()) {
            return false;
        }
        outRgba[0] = plte[static_cast<size_t>(idx) * 3u + 0u];
        outRgba[1] = plte[static_cast<size_t>(idx) * 3u + 1u];
        outRgba[2] = plte[static_cast<size_t>(idx) * 3u + 2u];
        outRgba[3] = (idx < trns.size()) ? trns[idx] : 255u;
        return true;
    }
    if (colorType == 0u) { // Grayscale
        uint16_t gRaw = 0;
        uint8_t g8 = 0;
        if (bitDepth < 8u) {
            const uint8_t s = sampleSubByte(row, x, bitDepth);
            gRaw = s;
            g8 = scaleGraySample(s, bitDepth);
        } else if (bitDepth == 8u) {
            gRaw = row[x];
            g8 = row[x];
        } else if (bitDepth == 16u) {
            gRaw = static_cast<uint16_t>((static_cast<uint16_t>(row[x * 2u]) << 8u) | row[x * 2u + 1u]);
            g8 = static_cast<uint8_t>(gRaw >> 8u);
        } else {
            return false;
        }
        outRgba[0] = g8;
        outRgba[1] = g8;
        outRgba[2] = g8;
        outRgba[3] = 255u;
        if (trns.size() >= 2u) {
            const uint16_t tg = static_cast<uint16_t>((static_cast<uint16_t>(trns[0]) << 8u) | trns[1]);
            if (gRaw == tg) outRgba[3] = 0u;
        }
        return true;
    }
    if (colorType == 4u) { // Grayscale + Alpha
        if (bitDepth == 8u) {
            const uint8_t g = row[x * 2u + 0u];
            outRgba[0] = g;
            outRgba[1] = g;
            outRgba[2] = g;
            outRgba[3] = row[x * 2u + 1u];
            return true;
        }
        if (bitDepth == 16u) {
            const uint8_t g = row[x * 4u + 0u];
            outRgba[0] = g;
            outRgba[1] = g;
            outRgba[2] = g;
            outRgba[3] = row[x * 4u + 2u];
            return true;
        }
        return false;
    }
    return false;
}

std::optional<DecodedImageBuffer> decodePngPureCpp(
    const uint8_t* data,
    size_t len,
    uint32_t maxHeaderDim,
    uint32_t targetDownsampleDim) {
    static constexpr uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (len < 33 || !std::equal(kPngSig, kPngSig + 8, data)) {
        return std::nullopt;
    }
    auto be32 = [&](size_t o) -> uint32_t {
        return (static_cast<uint32_t>(data[o]) << 24u)
            | (static_cast<uint32_t>(data[o + 1]) << 16u)
            | (static_cast<uint32_t>(data[o + 2]) << 8u)
            | static_cast<uint32_t>(data[o + 3]);
    };

    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t bitDepth = 0;
    uint8_t colorType = 0;
    uint8_t interlace = 0;
    bool seenIhdr = false;
    bool seenIend = false;

    std::vector<uint8_t> plte;
    std::vector<uint8_t> trns;
    std::vector<uint8_t> idat;

    size_t pos = 8;
    while (pos + 12u <= len) {
        const uint32_t chunkLen = be32(pos);
        if (chunkLen > FyreImageLoader::kMaxDownloadBytes || chunkLen > len - pos - 12u) {
            return std::nullopt;
        }
        const char* type = reinterpret_cast<const char*>(data + pos + 4u);
        const uint8_t* chunkData = data + pos + 8u;
        pos += 12u + static_cast<size_t>(chunkLen);

        if (std::memcmp(type, "IHDR", 4) == 0) {
            if (seenIhdr || chunkLen != 13u) {
                return std::nullopt;
            }
            seenIhdr = true;
            width = (static_cast<uint32_t>(chunkData[0]) << 24u)
                | (static_cast<uint32_t>(chunkData[1]) << 16u)
                | (static_cast<uint32_t>(chunkData[2]) << 8u)
                | static_cast<uint32_t>(chunkData[3]);
            height = (static_cast<uint32_t>(chunkData[4]) << 24u)
                | (static_cast<uint32_t>(chunkData[5]) << 16u)
                | (static_cast<uint32_t>(chunkData[6]) << 8u)
                | static_cast<uint32_t>(chunkData[7]);
            bitDepth = chunkData[8];
            colorType = chunkData[9];
            const uint8_t compression = chunkData[10];
            const uint8_t filterMethod = chunkData[11];
            interlace = chunkData[12];

            // Pre-decode IHDR header bounds check BEFORE inflating any pixel data!
            if (width == 0 || height == 0 || width > maxHeaderDim || height > maxHeaderDim) {
                return std::nullopt;
            }
            if (static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4u > kMaxDecodedRawBytes) {
                return std::nullopt;
            }
            if (compression != 0 || filterMethod != 0 || (interlace != 0 && interlace != 1)) {
                return std::nullopt;
            }
            const bool validDepth =
                (colorType == 0 && (bitDepth == 1 || bitDepth == 2 || bitDepth == 4 || bitDepth == 8 || bitDepth == 16))
                || (colorType == 2 && (bitDepth == 8 || bitDepth == 16))
                || (colorType == 3 && (bitDepth == 1 || bitDepth == 2 || bitDepth == 4 || bitDepth == 8))
                || (colorType == 4 && (bitDepth == 8 || bitDepth == 16))
                || (colorType == 6 && (bitDepth == 8 || bitDepth == 16));
            if (!validDepth) {
                return std::nullopt;
            }
        } else if (std::memcmp(type, "PLTE", 4) == 0) {
            if (!seenIhdr || (chunkLen % 3u) != 0u || chunkLen > 768u) {
                return std::nullopt;
            }
            plte.assign(chunkData, chunkData + chunkLen);
        } else if (std::memcmp(type, "tRNS", 4) == 0) {
            if (!seenIhdr || chunkLen > 256u) {
                return std::nullopt;
            }
            trns.assign(chunkData, chunkData + chunkLen);
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            if (!seenIhdr) {
                return std::nullopt;
            }
            if (chunkLen > FyreImageLoader::kMaxDownloadBytes - idat.size()) {
                return std::nullopt;
            }
            idat.insert(idat.end(), chunkData, chunkData + chunkLen);
        } else if (std::memcmp(type, "IEND", 4) == 0) {
            seenIend = true;
            break;
        }
    }

    if (!seenIhdr || !seenIend || idat.empty()) {
        return std::nullopt;
    }
    if (colorType == 3u && plte.empty()) {
        return std::nullopt;
    }

    const size_t channels = (colorType == 0u || colorType == 3u) ? 1u
        : (colorType == 2u) ? 3u
        : (colorType == 4u) ? 2u : 4u;
    const size_t bitsPerPx = channels * bitDepth;
    const size_t bpp = std::max<size_t>(1u, (bitsPerPx + 7u) / 8u);

    auto rowStride = [&](uint32_t rowWidth) -> size_t {
        return static_cast<size_t>((static_cast<uint64_t>(rowWidth) * bitsPerPx + 7u) / 8u);
    };

    uint64_t expectedInflated = 0;
    if (interlace == 0) {
        expectedInflated = static_cast<uint64_t>(height) * (static_cast<uint64_t>(rowStride(width)) + 1u);
    } else {
        static constexpr uint32_t kX0[7] = {0, 4, 0, 2, 0, 1, 0};
        static constexpr uint32_t kDx[7] = {8, 8, 4, 4, 2, 2, 1};
        static constexpr uint32_t kY0[7] = {0, 0, 4, 0, 2, 0, 1};
        static constexpr uint32_t kDy[7] = {8, 8, 8, 4, 4, 2, 2};
        for (int p = 0; p < 7; ++p) {
            if (width <= kX0[p] || height <= kY0[p]) continue;
            const uint32_t pw = (width - kX0[p] + kDx[p] - 1u) / kDx[p];
            const uint32_t ph = (height - kY0[p] + kDy[p] - 1u) / kDy[p];
            expectedInflated += static_cast<uint64_t>(ph) * (static_cast<uint64_t>(rowStride(pw)) + 1u);
        }
    }
    if (expectedInflated == 0 || expectedInflated > kMaxDecodedRawBytes) {
        return std::nullopt;
    }

    std::vector<uint8_t> inflated;
    if (!inflateZlib(idat, static_cast<size_t>(expectedInflated), inflated)
        || inflated.size() < expectedInflated) {
        return std::nullopt;
    }

    std::vector<uint8_t> rgba(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 0u);

    if (interlace == 0) {
        const size_t stride = rowStride(width);
        std::vector<uint8_t> scanlines;
        if (!unfilterScanlines(inflated.data(), inflated.size(), width, height, stride, bpp, scanlines)) {
            return std::nullopt;
        }
        for (uint32_t y = 0; y < height; ++y) {
            const uint8_t* row = scanlines.data() + static_cast<size_t>(y) * stride;
            for (uint32_t x = 0; x < width; ++x) {
                uint8_t px[4]{};
                if (!decodeScanlinePixelToRgba(row, x, colorType, bitDepth, plte, trns, px)) {
                    return std::nullopt;
                }
                const size_t dIdx = (static_cast<size_t>(y) * width + x) * 4u;
                std::memcpy(rgba.data() + dIdx, px, 4u);
            }
        }
    } else {
        static constexpr uint32_t kX0[7] = {0, 4, 0, 2, 0, 1, 0};
        static constexpr uint32_t kDx[7] = {8, 8, 4, 4, 2, 2, 1};
        static constexpr uint32_t kY0[7] = {0, 0, 4, 0, 2, 0, 1};
        static constexpr uint32_t kDy[7] = {8, 8, 8, 4, 4, 2, 2};
        size_t offset = 0;
        for (int p = 0; p < 7; ++p) {
            if (width <= kX0[p] || height <= kY0[p]) continue;
            const uint32_t pw = (width - kX0[p] + kDx[p] - 1u) / kDx[p];
            const uint32_t ph = (height - kY0[p] + kDy[p] - 1u) / kDy[p];
            const size_t stride = rowStride(pw);
            const size_t passBytes = static_cast<size_t>(ph) * (stride + 1u);
            if (offset + passBytes > inflated.size()) {
                return std::nullopt;
            }
            std::vector<uint8_t> passLines;
            if (!unfilterScanlines(inflated.data() + offset, passBytes, pw, ph, stride, bpp, passLines)) {
                return std::nullopt;
            }
            offset += passBytes;
            for (uint32_t py = 0; py < ph; ++py) {
                const uint32_t dstY = kY0[p] + py * kDy[p];
                const uint8_t* row = passLines.data() + static_cast<size_t>(py) * stride;
                for (uint32_t pxIdx = 0; pxIdx < pw; ++pxIdx) {
                    const uint32_t dstX = kX0[p] + pxIdx * kDx[p];
                    uint8_t px[4]{};
                    if (!decodeScanlinePixelToRgba(row, pxIdx, colorType, bitDepth, plte, trns, px)) {
                        return std::nullopt;
                    }
                    const size_t dIdx = (static_cast<size_t>(dstY) * width + dstX) * 4u;
                    std::memcpy(rgba.data() + dIdx, px, 4u);
                }
            }
        }
    }

    return convertRgbaToBgraAndDownsample(rgba.data(), width, height, targetDownsampleDim);
}

// ============================================================================
// Overflow-Safe Pure C++20 BMP 24/32 Decoder (Fixes std::abs(INT32_MIN) UB!)
// ============================================================================

std::optional<DecodedImageBuffer> decodeBmp24Or32(
    const uint8_t* data,
    size_t len,
    uint32_t maxHeaderDim,
    uint32_t targetDownsampleDim) {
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
    const uint32_t dibHeaderSize = u32(14);
    const int32_t rawW = static_cast<int32_t>(u32(18));
    const int32_t rawH = static_cast<int32_t>(u32(22));
    const uint16_t planes = static_cast<uint16_t>(data[26] | (data[27] << 8u));
    const uint16_t bpp = static_cast<uint16_t>(data[28] | (data[29] << 8u));
    const uint32_t compression = u32(30);

    // Reject INT32_MIN explicitly before negation (prevents signed integer overflow UB!).
    if (dibHeaderSize < 40u || planes != 1u || compression != 0u
        || rawW <= 0 || rawH == 0 || rawH == std::numeric_limits<int32_t>::min()
        || (bpp != 24u && bpp != 32u)) {
        return std::nullopt;
    }
    const int64_t absH = (rawH < 0) ? -static_cast<int64_t>(rawH) : static_cast<int64_t>(rawH);
    const uint64_t w = static_cast<uint64_t>(rawW);
    const uint64_t h = static_cast<uint64_t>(absH);
    if (w > maxHeaderDim || h > maxHeaderDim) {
        return std::nullopt;
    }
    if (w * h * 4u > kMaxDecodedRawBytes) {
        return std::nullopt;
    }

    const uint64_t bytesPerPx = bpp / 8u;
    const uint64_t rowBytes = w * bytesPerPx;
    const uint64_t stride = (rowBytes + 3u) & ~uint64_t{3u};
    const uint64_t totalPixelBytes = stride * h;
    if (pixelOffset < 54u || pixelOffset > len || totalPixelBytes > len - pixelOffset) {
        return std::nullopt;
    }

    std::vector<uint8_t> rgba(static_cast<size_t>(w * h * 4u));
    const bool topDown = rawH < 0;
    for (uint64_t y = 0; y < h; ++y) {
        const uint64_t srcRow = topDown ? y : (h - 1u - y);
        const uint8_t* rowPtr = data + pixelOffset + static_cast<size_t>(srcRow * stride);
        for (uint64_t x = 0; x < w; ++x) {
            const size_t dIdx = static_cast<size_t>((y * w + x) * 4u);
            rgba[dIdx + 0] = rowPtr[x * bytesPerPx + 2]; // R
            rgba[dIdx + 1] = rowPtr[x * bytesPerPx + 1]; // G
            rgba[dIdx + 2] = rowPtr[x * bytesPerPx + 0]; // B
            rgba[dIdx + 3] = (bytesPerPx == 4u) ? rowPtr[x * 4u + 3] : 255u;
        }
    }
    return convertRgbaToBgraAndDownsample(
        rgba.data(), static_cast<uint32_t>(w), static_cast<uint32_t>(h), targetDownsampleDim);
}

bool isWhitelistedProceduralUri(std::string_view uri) noexcept {
    return uri == "fyre://aurora"
        || uri == "fyre://sunset"
        || uri == "fyre://emerald"
        || uri == "fyre://broken"
        || uri == "fyre://error";
}

bool readRegularFileBounded(
    const std::filesystem::path& filePath,
    size_t maxBytes,
    std::vector<uint8_t>& out) {
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(filePath, ec);
    if (ec || !std::filesystem::is_regular_file(st)) {
        return false; // Rejects /dev/zero, FIFOs, symlinks, directories, devices!
    }
    const auto fileSz = std::filesystem::file_size(filePath, ec);
    if (ec || fileSz == 0 || fileSz > maxBytes) {
        return false;
    }

    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }
    out.clear();
    out.reserve(static_cast<size_t>(fileSz));
    std::array<char, 8192> chunk{};
    while (ifs) {
        ifs.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const std::streamsize got = ifs.gcount();
        if (got <= 0) {
            break;
        }
        const size_t n = static_cast<size_t>(got);
        if (n > maxBytes - out.size()) {
            out.clear();
            return false;
        }
        out.insert(
            out.end(),
            reinterpret_cast<const uint8_t*>(chunk.data()),
            reinterpret_cast<const uint8_t*>(chunk.data()) + n);
    }
    return !out.empty();
}

} // namespace

FyreImageLoader::FyreImageLoader(uint32_t maxHeaderDimension, uint32_t targetDownsampleDimension)
    : m_maxDimension(maxHeaderDimension)
    , m_targetDownsampleDimension(targetDownsampleDimension) {}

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
    uint32_t maxHeaderDimension,
    uint32_t targetDownsampleDimension) {
    if (data == nullptr || len < 8 || len > kMaxDownloadBytes || maxHeaderDimension == 0) {
        return std::nullopt;
    }
    static constexpr uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (std::equal(kPngSig, kPngSig + 8, data)) {
        return decodePngPureCpp(data, len, maxHeaderDimension, targetDownsampleDimension);
    }
    return decodeBmp24Or32(data, len, maxHeaderDimension, targetDownsampleDimension);
}

std::optional<std::string> FyreImageLoader::sanitizeImageSource(
    std::string_view rawUrl,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    // Allow strictly whitelisted procedural showcase URIs first
    if (isWhitelistedProceduralUri(rawUrl)) {
        return std::string(rawUrl);
    }
    return SafeAttributes::sanitizeUrl(rawUrl, bridge::UrlContext::Image, diag, nodeSummary);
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

std::optional<DecodedImageBuffer> FyreImageLoader::decodeBundledFile(std::string_view relPath) const {
    std::string baseDir;
    uint32_t maxDim = kDefaultMaxDimension;
    uint32_t targetDim = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        baseDir = m_assetBaseDir;
        maxDim = m_maxDimension;
        targetDim = m_targetDownsampleDimension;
    }
    if (baseDir.empty() || relPath.empty()) {
        return std::nullopt;
    }

    // Strip leading '/' for root-anchored bundled paths (e.g. "/fyre-mark-128.png")
    while (!relPath.empty() && relPath.front() == '/') {
        relPath.remove_prefix(1);
    }
    if (relPath.empty()) {
        return std::nullopt;
    }
    for (unsigned char c : relPath) {
        if (c < 0x20u || c == 0x7Fu || c == '\\') {
            return std::nullopt;
        }
    }

    const std::filesystem::path relFsPath(relPath);
    if (relFsPath.is_absolute()) {
        return std::nullopt;
    }
    for (const auto& part : relFsPath) {
        if (part == "." || part == "..") {
            return std::nullopt;
        }
    }

    std::error_code ec;
    const std::filesystem::path canonicalBase = std::filesystem::weakly_canonical(baseDir, ec);
    if (ec || canonicalBase.empty() || !std::filesystem::is_directory(canonicalBase, ec)) {
        return std::nullopt;
    }
    const std::filesystem::path candidate = std::filesystem::weakly_canonical(canonicalBase / relFsPath, ec);
    if (ec) {
        return std::nullopt;
    }

    // Strictly verify candidate stays jailed inside canonicalBase (blocks symlink & traversal escape!)
    auto baseIt = canonicalBase.begin();
    auto candIt = candidate.begin();
    for (; baseIt != canonicalBase.end(); ++baseIt, ++candIt) {
        if (candIt == candidate.end() || *baseIt != *candIt) {
            return std::nullopt;
        }
    }
    if (candIt == candidate.end()) {
        return std::nullopt; // Points to base dir itself, not a file
    }

    std::vector<uint8_t> bytes;
    if (!readRegularFileBounded(candidate, kMaxDownloadBytes, bytes)) {
        return std::nullopt;
    }
    return decodeImageBytes(bytes.data(), bytes.size(), maxDim, targetDim);
}

std::optional<DecodedImageBuffer> FyreImageLoader::decodeSlowSource(const std::string& key) {
    if (key.starts_with("http://") || key.starts_with("https://")) {
        std::shared_ptr<FyreImageResourceFetcher> fetcherCopy;
        uint32_t maxDim = kDefaultMaxDimension;
        uint32_t targetDim = 0;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            fetcherCopy = m_fetcher;
            maxDim = m_maxDimension;
            targetDim = m_targetDownsampleDimension;
        }
        if (fetcherCopy) {
            const FetchedResource res = fetcherCopy->fetchImageData(key, kMaxDownloadBytes);
            if (res.ok && !res.data.empty() && res.data.size() <= kMaxDownloadBytes) {
                return decodeImageBytes(res.data.data(), res.data.size(), maxDim, targetDim);
            }
        }
        return std::nullopt;
    }

    // ONLY jailed bundled assets under explicit m_assetBaseDir (NEVER arbitrary local file paths!)
    if (key.starts_with("/")) {
        return decodeBundledFile(key);
    }
    return std::nullopt;
}

std::shared_ptr<const DecodedImageBuffer> FyreImageLoader::loadBundledAsset(
    std::string_view relativeAssetPath,
    FyreDiagnostics* diag) {
    const std::string cacheKey = "asset://" + std::string(relativeAssetPath);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (auto cached = lookupCacheLocked(cacheKey)) {
            return cached;
        }
    }
    auto decoded = decodeBundledFile(relativeAssetPath);
    if (!decoded.has_value()) {
        if (diag != nullptr) {
            diag->emit(
                DiagnosticSeverity::Warning,
                DiagnosticCategory::Media,
                DiagCode::kAttrInvalid,
                "Failed to load bundled asset '" + std::string(relativeAssetPath) + "'");
        }
        return nullptr;
    }
    auto shared = std::make_shared<const DecodedImageBuffer>(std::move(*decoded));
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        insertCacheLocked(cacheKey, shared);
    }
    return shared;
}

std::shared_ptr<const DecodedImageBuffer> FyreImageLoader::tryLoadInstant(
    std::string_view rawUrl,
    bool& outIsInstant,
    FyreDiagnostics* diag,
    std::string_view nodeSummary) {
    outIsInstant = true;
    const auto safeUrl = sanitizeImageSource(rawUrl, diag, nodeSummary);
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
            const auto bytes = decodeBase64(std::string_view(key).substr(comma + 1), kMaxDownloadBytes);
            if (bytes.has_value()) {
                uint32_t maxDim = kDefaultMaxDimension;
                uint32_t targetDim = 0;
                {
                    std::lock_guard<std::mutex> lock(m_mutex);
                    maxDim = m_maxDimension;
                    targetDim = m_targetDownsampleDimension;
                }
                decoded = decodeImageBytes(bytes->data(), bytes->size(), maxDim, targetDim);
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

    const auto safeUrl = sanitizeImageSource(rawUrl, nullptr, nodeSummary);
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
    const auto safeUrl = sanitizeImageSource(rawUrl, nullptr, nodeSummary);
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
