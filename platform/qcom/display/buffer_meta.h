#pragma once
// The metadata page of our allocator's buffers (buffer_vdi.cpp): the last 4 KiB of every RGB/YUV pixel allocation,
// outside the pixels, holding HarmonyOS buffer metadata (SetMetadata/GetMetadata, BufferHandleMetaKeyType keys 1-9
// and 12). Shared with gralloc_priv.cpp, which makes buffers in the same layout for the Android container's video
// (gaps L22). Turnip reads key 1 (ATTRKEY_COLORSPACE_INFO) from the same page for its YCbCr suggestion
// (platform/qcom/gpu/patches/turnip-asteroids.patch, tu_ohos.cc): keep the three in step.
#include <cstdint>
#include <sched.h>

constexpr uint32_t CROP_KEY = 7, CROP_MAGIC = 0x53435250, CROP_VERSION = 3;
struct CropStore {
    uint32_t magic, version, locked, present, lengths[9];
    uint8_t values[8][256], dynamicHdr[1024];
    uint32_t forceAlphaLength; int32_t forceAlpha;
    uint8_t *Value(uint32_t key) { return key == 12 ? reinterpret_cast<uint8_t *>(&forceAlpha) : key == 5 ? dynamicHdr : values[key > 5 ? key - 2 : key - 1]; }
    uint32_t &Length(uint32_t key) { return key == 12 ? forceAlphaLength : lengths[key - 1]; }
};
static_assert(sizeof(CropStore) <= 4096);

// drivers_interface display/graphic/common/v1_0: ATTRKEY_COLORSPACE_INFO = 1 (CM_ColorSpaceInfo, four enums),
// ATTRKEY_COLORSPACE_TYPE = 2 (CM_ColorSpaceType: primaries | transfunc << 8 | matrix << 16 | range << 21).
constexpr uint32_t ATTRKEY_COLORSPACE_INFO = 1, ATTRKEY_COLORSPACE_TYPE = 2;
struct CmColorSpaceInfo { uint32_t primaries, transfunc, matrix, range; };
// CMColorSpace.idl values used here.
constexpr uint32_t CM_PRIMARIES_BT709 = 1, CM_PRIMARIES_BT601_P = 2, CM_PRIMARIES_BT601_N = 3, CM_PRIMARIES_BT2020 = 4;
constexpr uint32_t CM_TRANSFUNC_BT709 = 1, CM_TRANSFUNC_SRGB = 2, CM_TRANSFUNC_LINEAR = 3, CM_TRANSFUNC_PQ = 4,
    CM_TRANSFUNC_HLG = 5;
constexpr uint32_t CM_MATRIX_BT709 = 1, CM_MATRIX_BT601_P = 2, CM_MATRIX_BT601_N = 3, CM_MATRIX_BT2020 = 4;
constexpr uint32_t CM_RANGE_FULL = 1, CM_RANGE_LIMITED = 2;

// Only diagnostics are shared. Source descriptors and layout stay in gralloc_priv's locked copy table.
constexpr uint32_t ANCO_SOURCE_MAGIC = 0x32315659;
constexpr uint32_t ANCO_SOURCE_OFFSET = 4096 - 128;
struct VideoStats { uint32_t magic, frames; };
static_assert(sizeof(CropStore) <= ANCO_SOURCE_OFFSET && sizeof(VideoStats) <= 128);
struct AncoVideoSource {
    int width, height, pitch;
    uint64_t crOffset, cbOffset, cpitch, sourceSize, copyStride;
};

// YV12 (Y, then Cr, then Cb planes) into NV12 (Y, then interleaved Cb Cr) at the copy's pitch.
inline void RepackYv12(const uint8_t *s, uint8_t *d, const AncoVideoSource &v)
{
    for (int y = 0; y < v.height; ++y)
        __builtin_memcpy(d + v.copyStride * y, s + uint64_t(v.pitch) * y, uint64_t(v.width));
    uint8_t *uv = d + v.copyStride * v.height;
    for (int y = 0; y < v.height / 2; ++y) {
        const uint8_t *cr = s + v.crOffset + v.cpitch * y, *cb = s + v.cbOffset + v.cpitch * y;
        uint8_t *o = uv + v.copyStride * y;
        for (int x = 0; x < v.width / 2; ++x) { o[2 * x] = cb[x]; o[2 * x + 1] = cr[x]; }
    }
}

// The guest's colour description (QTI ColorMetaData at MetaData_t + 40: colorPrimaries, range, transfer,
// matrixCoefficients; H.273 code points, QtiGrallocPriv.h and color_metadata.h) as HarmonyOS CM_ColorSpaceInfo.
// QTI's gralloc starts every buffer at its sRGB defaults (1, 1, 1, 0: full range) and the producer's dataspace lands
// later, after the first queue: read it again for every frame. Instagram's videos read 1, 0, 6, 0 (BT.709 primaries,
// limited range, SMPTE 170M). Matrix 0 (identity) is no YUV matrix: it follows the primaries, as H.273 pairs them;
// unknown primaries mean BT.709 at 720 rows and up, BT.601 below.
constexpr unsigned QTI_META_COLOR = 40;
inline CmColorSpaceInfo QtiColour(const uint32_t c[4], int height)
{
    CmColorSpaceInfo out{};
    switch (c[0]) {
        case 1: out.primaries = CM_PRIMARIES_BT709; break;
        case 5: out.primaries = CM_PRIMARIES_BT601_P; break;
        case 6: out.primaries = CM_PRIMARIES_BT601_N; break;
        case 9: out.primaries = CM_PRIMARIES_BT2020; break;
        default: out.primaries = height >= 720 ? CM_PRIMARIES_BT709 : CM_PRIMARIES_BT601_N; break;
    }
    out.range = c[1] == 1 ? CM_RANGE_FULL : CM_RANGE_LIMITED;
    switch (c[2]) {
        case 13: out.transfunc = CM_TRANSFUNC_SRGB; break;
        case 8: out.transfunc = CM_TRANSFUNC_LINEAR; break;
        case 16: out.transfunc = CM_TRANSFUNC_PQ; break;
        case 18: out.transfunc = CM_TRANSFUNC_HLG; break;
        default: out.transfunc = CM_TRANSFUNC_BT709; break;  // 1, 6, 14, 15 and unknown: the BT.709 curve
    }
    switch (c[3]) {
        case 1: out.matrix = CM_MATRIX_BT709; break;
        case 5: out.matrix = CM_MATRIX_BT601_P; break;
        case 6: out.matrix = CM_MATRIX_BT601_N; break;
        case 9: case 10: out.matrix = CM_MATRIX_BT2020; break;
        default:
            out.matrix = out.primaries == CM_PRIMARIES_BT709 ? CM_MATRIX_BT709 :
                out.primaries == CM_PRIMARIES_BT2020 ? CM_MATRIX_BT2020 :
                out.primaries == CM_PRIMARIES_BT601_P ? CM_MATRIX_BT601_P : CM_MATRIX_BT601_N;
            break;
    }
    return out;
}

// Writes ATTRKEY_COLORSPACE_INFO and _TYPE into a metadata page if they changed, under the page's lock.
inline void StoreColour(CropStore *meta, const CmColorSpaceInfo &info)
{
    const uint32_t present = (1u << (ATTRKEY_COLORSPACE_INFO - 1)) | (1u << (ATTRKEY_COLORSPACE_TYPE - 1));
    if ((meta->present & present) == present && !__builtin_memcmp(meta->Value(ATTRKEY_COLORSPACE_INFO), &info, sizeof(info)))
        return;
    for (int i = 0; i < 64; ++i) {
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&meta->locked, &expected, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            const uint32_t type = info.primaries | (info.transfunc << 8) | (info.matrix << 16) | (info.range << 21);
            __builtin_memcpy(meta->Value(ATTRKEY_COLORSPACE_INFO), &info, sizeof(info));
            meta->Length(ATTRKEY_COLORSPACE_INFO) = sizeof(info);
            __builtin_memcpy(meta->Value(ATTRKEY_COLORSPACE_TYPE), &type, sizeof(type));
            meta->Length(ATTRKEY_COLORSPACE_TYPE) = sizeof(type);
            meta->present |= present;
            __atomic_store_n(&meta->locked, 0, __ATOMIC_RELEASE);
            return;
        }
        sched_yield();
    }
}
