// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure header-only AVCC (avcC) / HVCC (hvcC) / Annex-B bitstream conversion and
// bounded linear NV12 plane copy helpers for PicassoVenusVT.
#ifndef PICASSO_VENUS_BITSTREAM_H
#define PICASSO_VENUS_BITSTREAM_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <vector>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

static inline uint16_t venus_be16(const uint8_t *p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

static inline uint32_t venus_be32(const uint8_t *p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

static inline void venus_append_startcode_nal(std::vector<uint8_t> &out, const uint8_t *nal, size_t nalLen) {
    if (!nal || !nalLen) return;
    static const uint8_t sc[4] = { 0x00, 0x00, 0x00, 0x01 };
    size_t oldSz = out.size();
    out.resize(oldSz + 4u + nalLen);
    memcpy(out.data() + oldSz, sc, 4u);
    memcpy(out.data() + oldSz + 4u, nal, nalLen);
}

static inline bool venus_convert_avcc_extradata(const uint8_t *avcC, size_t len,
                                                std::vector<uint8_t> &annexBOut,
                                                uint8_t *nalLenSizeOut) {
    annexBOut.clear();
    if (!avcC || len < 7u) return false;
    if (avcC[0] != 1u) return false;
    uint8_t nalLenSize = static_cast<uint8_t>((avcC[4] & 0x03u) + 1u);
    if (nalLenSize != 1u && nalLenSize != 2u && nalLenSize != 4u) return false;

    size_t pos = 5u;
    uint8_t numSps = avcC[pos++] & 0x1fu;
    for (uint8_t i = 0; i < numSps; ++i) {
        if (pos + 2u > len) return false;
        uint16_t nlen = venus_be16(avcC + pos);
        pos += 2u;
        if (!nlen || pos + nlen > len) return false;
        venus_append_startcode_nal(annexBOut, avcC + pos, nlen);
        pos += nlen;
    }

    if (pos >= len) return false;
    uint8_t numPps = avcC[pos++];
    for (uint8_t i = 0; i < numPps; ++i) {
        if (pos + 2u > len) return false;
        uint16_t nlen = venus_be16(avcC + pos);
        pos += 2u;
        if (!nlen || pos + nlen > len) return false;
        venus_append_startcode_nal(annexBOut, avcC + pos, nlen);
        pos += nlen;
    }
    if (nalLenSizeOut) *nalLenSizeOut = nalLenSize;
    return !annexBOut.empty();
}

static inline bool venus_convert_hvcc_extradata(const uint8_t *hvcC, size_t len,
                                                std::vector<uint8_t> &annexBOut,
                                                uint8_t *nalLenSizeOut) {
    annexBOut.clear();
    if (!hvcC || len < 23u) return false;
    if (hvcC[0] != 1u) return false;
    uint8_t nalLenSize = static_cast<uint8_t>((hvcC[21] & 0x03u) + 1u);
    if (nalLenSize != 1u && nalLenSize != 2u && nalLenSize != 4u) return false;

    size_t pos = 22u;
    uint8_t numArrays = hvcC[pos++];
    for (uint8_t a = 0; a < numArrays; ++a) {
        if (pos + 3u > len) return false;
        pos += 1u; // array_completeness + NAL_unit_type
        uint16_t numNalus = venus_be16(hvcC + pos);
        pos += 2u;
        for (uint16_t i = 0; i < numNalus; ++i) {
            if (pos + 2u > len) return false;
            uint16_t nlen = venus_be16(hvcC + pos);
            pos += 2u;
            if (!nlen || pos + nlen > len) return false;
            venus_append_startcode_nal(annexBOut, hvcC + pos, nlen);
            pos += nlen;
        }
    }
    if (nalLenSizeOut) *nalLenSizeOut = nalLenSize;
    return !annexBOut.empty();
}

static inline bool venus_convert_length_prefixed_au(const uint8_t *src, size_t srcLen,
                                                    uint8_t nalLenSize,
                                                    const std::vector<uint8_t> *prefixConfig,
                                                    std::vector<uint8_t> &annexBOut,
                                                    bool isHevc, bool *isSyncOut) {
    annexBOut.clear();
    bool sync = false;
    if (!src || !srcLen) return false;
    if (nalLenSize != 1u && nalLenSize != 2u && nalLenSize != 4u) return false;

    if (prefixConfig && !prefixConfig->empty()) {
        annexBOut.insert(annexBOut.end(), prefixConfig->begin(), prefixConfig->end());
    }

    size_t pos = 0;
    bool gotNal = false;
    while (pos < srcLen) {
        if (pos + nalLenSize > srcLen) return false;
        uint32_t nalSize = 0;
        if (nalLenSize == 4u) nalSize = venus_be32(src + pos);
        else if (nalLenSize == 2u) nalSize = venus_be16(src + pos);
        else nalSize = src[pos];
        pos += nalLenSize;

        if (!nalSize || nalSize > srcLen - pos) return false;
        uint8_t h0 = src[pos];
        if (isHevc) {
            uint8_t nt = (h0 >> 1) & 0x3fu;
            if (nt >= 16u && nt <= 21u) sync = true;
        } else {
            uint8_t nt = h0 & 0x1fu;
            if (nt == 5u) sync = true;
        }
        venus_append_startcode_nal(annexBOut, src + pos, nalSize);
        pos += nalSize;
        gotNal = true;
    }
    if (isSyncOut) *isSyncOut = sync;
    return gotNal;
}

static inline bool venus_copy_nv12_planes(const uint8_t *srcBase, size_t srcAvailBytes,
                                          uint32_t srcYStride, uint32_t srcUvOffset, uint32_t srcUvStride,
                                          uint32_t cropW, uint32_t cropH,
                                          uint8_t *dstY, size_t dstYStride, size_t dstYRows,
                                          uint8_t *dstUV, size_t dstUvStride, size_t dstUvRows) {
    if (!srcBase || !dstY || !dstUV || !cropW || !cropH) return false;
    uint32_t chromaW = (cropW + 1u) & ~1u;
    uint32_t chromaH = (cropH + 1u) >> 1u;
    if (dstYRows < cropH || dstUvRows < chromaH) return false;
    if (dstYStride < cropW || dstUvStride < chromaW) return false;
    if (srcYStride < cropW || srcUvStride < chromaW) return false;

    size_t yEnd = static_cast<size_t>(cropH - 1u) * srcYStride + cropW;
    size_t uvEnd = static_cast<size_t>(srcUvOffset) + static_cast<size_t>(chromaH - 1u) * srcUvStride + chromaW;
    if (yEnd > srcAvailBytes || uvEnd > srcAvailBytes) return false;

    for (uint32_t r = 0; r < cropH; ++r) {
        memcpy(dstY + static_cast<size_t>(r) * dstYStride,
               srcBase + static_cast<size_t>(r) * srcYStride,
               cropW);
    }
    const uint8_t *srcUv = srcBase + srcUvOffset;
    for (uint32_t r = 0; r < chromaH; ++r) {
        memcpy(dstUV + static_cast<size_t>(r) * dstUvStride,
               srcUv + static_cast<size_t>(r) * srcUvStride,
               chromaW);
    }
    return true;
}

static inline bool venus_nv12_to_bgra(const uint8_t *srcBase, size_t srcAvailBytes,
                                      uint32_t srcYStride, uint32_t srcUvOffset, uint32_t srcUvStride,
                                      uint32_t cropW, uint32_t cropH,
                                      uint8_t *dstBgra, size_t dstStride, size_t dstRows) {
    if (!srcBase || !dstBgra || !cropW || !cropH) return false;
    uint32_t chromaW = (cropW + 1u) & ~1u;
    uint32_t chromaH = (cropH + 1u) >> 1u;
    if (dstRows < cropH || dstStride < static_cast<size_t>(cropW) * 4u) return false;
    if (srcYStride < cropW || srcUvStride < chromaW) return false;

    size_t yEnd = static_cast<size_t>(cropH - 1u) * srcYStride + cropW;
    size_t uvEnd = static_cast<size_t>(srcUvOffset) + static_cast<size_t>(chromaH - 1u) * srcUvStride + chromaW;
    if (yEnd > srcAvailBytes || uvEnd > srcAvailBytes) return false;

    const uint8_t *srcUv = srcBase + srcUvOffset;
    for (uint32_t y = 0; y < cropH; ++y) {
        const uint8_t *yRow = srcBase + static_cast<size_t>(y) * srcYStride;
        const uint8_t *uvRow = srcUv + static_cast<size_t>(y >> 1u) * srcUvStride;
        uint8_t *dstRow = dstBgra + static_cast<size_t>(y) * dstStride;
        uint32_t x = 0;
#if defined(__aarch64__)
        const uint8x8_t v16 = vdup_n_u8(16);
        const uint8x8_t v255 = vdup_n_u8(255);
        const int16x8_t v128 = vdupq_n_s16(128);
        const int32x4_t round128 = vdupq_n_s32(128);
        for (; x + 8u <= cropW; x += 8u) {
            uint8x8_t y8 = vld1_u8(yRow + x);
            uint8x8_t uvRaw = vld1_u8(uvRow + x);
            uint8x8x2_t uvSep = vuzp_u8(uvRaw, uvRaw);
            uint8x8_t u8 = vzip_u8(uvSep.val[0], uvSep.val[0]).val[0];
            uint8x8_t v8 = vzip_u8(uvSep.val[1], uvSep.val[1]).val[0];

            int16x8_t c16 = vreinterpretq_s16_u16(vmovl_u8(vqsub_u8(y8, v16)));
            int16x8_t d16 = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(u8)), v128);
            int16x8_t e16 = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(v8)), v128);

            int32x4_t cLo = vmlal_n_s16(round128, vget_low_s16(c16), 298);
            int32x4_t cHi = vmlal_n_s16(round128, vget_high_s16(c16), 298);

            int32x4_t rLo = vmlal_n_s16(cLo, vget_low_s16(e16), 409);
            int32x4_t rHi = vmlal_n_s16(cHi, vget_high_s16(e16), 409);

            int32x4_t gLo = vmlal_n_s16(vmlal_n_s16(cLo, vget_low_s16(d16), -100), vget_low_s16(e16), -208);
            int32x4_t gHi = vmlal_n_s16(vmlal_n_s16(cHi, vget_high_s16(d16), -100), vget_high_s16(e16), -208);

            int32x4_t bLo = vmlal_n_s16(cLo, vget_low_s16(d16), 516);
            int32x4_t bHi = vmlal_n_s16(cHi, vget_high_s16(d16), 516);

            uint8x8_t r8 = vqmovun_s16(vcombine_s16(vshrn_n_s32(rLo, 8), vshrn_n_s32(rHi, 8)));
            uint8x8_t g8 = vqmovun_s16(vcombine_s16(vshrn_n_s32(gLo, 8), vshrn_n_s32(gHi, 8)));
            uint8x8_t b8 = vqmovun_s16(vcombine_s16(vshrn_n_s32(bLo, 8), vshrn_n_s32(bHi, 8)));

            uint8x8x4_t bgra = {{ b8, g8, r8, v255 }};
            vst4_u8(dstRow + static_cast<size_t>(x) * 4u, bgra);
        }
#endif
        for (; x < cropW; ++x) {
            int32_t c = static_cast<int32_t>(yRow[x]) - 16;
            if (c < 0) c = 0;
            uint32_t uvIdx = (x & ~1u);
            int32_t d = static_cast<int32_t>(uvRow[uvIdx]) - 128;
            int32_t e = static_cast<int32_t>(uvRow[uvIdx + 1u]) - 128;
            int32_t r = (298 * c + 409 * e + 128) >> 8;
            int32_t g = (298 * c - 100 * d - 208 * e + 128) >> 8;
            int32_t b = (298 * c + 516 * d + 128) >> 8;
            dstRow[static_cast<size_t>(x) * 4u + 0u] = static_cast<uint8_t>(b < 0 ? 0 : (b > 255 ? 255 : b));
            dstRow[static_cast<size_t>(x) * 4u + 1u] = static_cast<uint8_t>(g < 0 ? 0 : (g > 255 ? 255 : g));
            dstRow[static_cast<size_t>(x) * 4u + 2u] = static_cast<uint8_t>(r < 0 ? 0 : (r > 255 ? 255 : r));
            dstRow[static_cast<size_t>(x) * 4u + 3u] = 255u;
        }
    }
    return true;
}

#endif // PICASSO_VENUS_BITSTREAM_H
