// Linear DMA-heap allocator for the Ace5 display bring-up.
// Implements the unmodified OpenHarmony 6.0 IDisplayBufferVdi ABI.
#include "idisplay_buffer_vdi.h"
#include "buffer_meta.h"
#include "log.h"
#include <cerrno>
#include <dlfcn.h>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <sched.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <dirent.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace OHOS::HDI::Display::Buffer::V1_0 {
namespace {
constexpr int32_t OK = 0, FAIL = -1, INVALID = -3, UNSUPPORTED = -5;
// 14 and 15: BUFFER_USAGE_VIDEO_ENCODER and _DECODER. The encoder's input buffers (HCodec's, and the camera's video
// stream into its surface) are copied into msm_video's own (platform/qcom/media/omx_core.c): linear memory will do.
constexpr uint64_t SUPPORTED_USAGE = 3 | (1ULL << 3) | (1ULL << 4) |
    (1ULL << 6) | (1ULL << 7) | (1ULL << 8) | (1ULL << 9) |
    (1ULL << 10) | (1ULL << 14) | (1ULL << 15) | (1ULL << 16) | (1ULL << 26) | (1ULL << 27);
#ifndef ACE5_LINEAR_STRIDE_ALIGNMENT
#define ACE5_LINEAR_STRIDE_ALIGNMENT 256
#endif
constexpr uint32_t STRIDE_ALIGNMENT = ACE5_LINEAR_STRIDE_ALIGNMENT;
static_assert(STRIDE_ALIGNMENT && !(STRIDE_ALIGNMENT & (STRIDE_ALIGNMENT-1)));
constexpr uint64_t MAX_SIZE = 256ULL * 1024 * 1024;
constexpr uint64_t CACHED_MEDIA = 1ULL << 5;
constexpr uint64_t PREFER_NO_PADDING = 1ULL << 26;
// BUFFER_USAGE_VENDOR_PRI19: the Vulkan swapchain layer marks a window's buffers with it when the app draws them
// unrotated in a rotated window (Zink, for web pages in landscape), for Huawei's display subsystem. Nothing here
// rotates in scanout, and render_service composes those layers itself: the flag needs no different memory.
constexpr uint64_t VENDOR_ROTATED = 1ULL << 63;
bool IsPlanar420(uint32_t format) { return format == 28 || format == 29; }
bool IsYuv420(uint32_t format) { return format == 24 || format == 25 || IsPlanar420(format); }
unsigned BytesPerPixel(uint32_t format)
{
    switch (format) {
        case 3: return 2; // PIXEL_FMT_RGB_565
        case 11: case 12: case 19: case 20: return 4;
        default: return 0;
    }
}
bool Layout(uint32_t width, uint32_t height, uint64_t usage, uint32_t format,
    uint32_t &stride, uint64_t &size)
{
    const bool yuv = IsYuv420(format);
    unsigned bpp = yuv ? 1 : BytesPerPixel(format);
    // The native software video decoder requests DMA | MMZ_CACHE. The system
    // DMA heap is cached and synchronized through DMA_BUF_IOCTL_SYNC. This does
    // not provide MMZ/physical-contiguous memory or protected allocations.
    uint64_t allowed = SUPPORTED_USAGE | VENDOR_ROTATED;
    if (usage & (1ULL << 3)) allowed |= CACHED_MEDIA;
    // BLOB width is a byte count (ASTC backing storage), not image pixels.
    // It must remain a one-dimensional, non-renderable byte allocation.
    if (format == 38) {
        if (!width || height != 1 || width > MAX_SIZE ||
            (usage & ~allowed) || (usage & (7ULL << 8))) return false;
        stride = width; size = width;
        return true;
    }
    if (!width || !height || width > 16384 || height > 16384 || !bpp ||
        (usage & ~allowed) || (yuv && ((width | height) & 1))) return false;
    // Image decoding requests PREFER_NO_PADDING and ALLOC_NO_IPC. The latter
    // is a caller-side allocation-routing hint, with no extra memory layout.
    // CPU-decoded images can later become GPU textures. PREFER_NO_PADDING
    // is a preference; preserve the linear GPU pitch requirement in all RGB/YUV buffers.
    stride = (width * bpp + STRIDE_ALIGNMENT - 1) & ~(STRIDE_ALIGNMENT - 1);
    // Turnip's linear RGB layout pads the backing slice to four rows.
    // Keep visible dimensions unchanged; allocate the complete backing slice.
    const uint32_t backingHeight = yuv ? height : (height + 3) & ~3U;
    size = uint64_t(stride) * backingHeight;
    if (yuv) size += uint64_t(stride) * (height / 2);
    return size <= MAX_SIZE;
}
// asteroids: UBWC screen buffers (docs/baseline/2026-12-16-graphics.md, "UBWC screen buffers"; gaps L15).
// render_service asks for exactly HW_RENDER|HW_TEXTURE|HW_COMPOSER|MEM_DMA (no CPU access) on its screen buffers when
// rosen.afbc.enabled (default on): OpenHarmony's request for the vendor's compressed layout (AFBC on Kirin). Here that
// is Qualcomm's UBWC, which Turnip renders (its Android path: tu_image_init's force_ubwc) and SDE scans out
// (AB24/5/1); a MISR check showed SDE decoding Turnip's UBWC exactly. The handle says so in two reserve ints: the
// DRM format modifier (the role Qualcomm's gralloc private handle plays). Turnip's OHOS import and the composer
// read it. Linear instead when /data/asteroids/no-ubwc exists, or when the composer or Turnip left a failure marker
// in /data/asteroids/ubwc (made at boot, writable by them).
constexpr uint64_t UBWC_USAGE = (1ULL << 3) | (1ULL << 8) | (1ULL << 9) | (1ULL << 10);
constexpr uint64_t MOD_UBWC = (5ULL << 56) | 1, MOD_LINEAR = 0, MOD_INVALID = 0x00ffffffffffffffULL;
uint64_t UbwcSize(uint32_t w, uint32_t h, uint32_t &stride)
{
    // Turnip's fdl6 layout and SDE's for RGBA8888 UBWC: metadata (a byte per 16x4 tile; 64 tiles a row, rows in 16s)
    // then pixels (width in 64s, height in 16s), each 4 KiB aligned. 1080x2392: 77,824 + 10,444,800.
    stride = ((w + 63) & ~63U) * 4;
    const uint64_t meta = (uint64_t((((w + 15) / 16) + 63) & ~63U) * ((((h + 3) / 4) + 15) & ~15U) + 4095) & ~4095ULL;
    return meta + ((uint64_t(stride) * ((h + 15) & ~15U) + 4095) & ~4095ULL);
}
uint64_t Modifier(const BufferHandle &h)
{
    if (h.reserveFds) return MOD_INVALID;
    if (!h.reserveInts) return MOD_LINEAR;
    const uint64_t m = uint64_t(uint32_t(h.reserve[0])) | (uint64_t(uint32_t(h.reserve[1])) << 32);
    return h.reserveInts == 2 && m == MOD_UBWC && (h.format == 11 || h.format == 12) ? m : MOD_INVALID;
}
// Why not UBWC now, or nullptr: checked per screen-buffer allocation (a few per render_service start).
const char *UbwcRefusal()
{
    if (!access("/data/asteroids/no-ubwc", F_OK)) return "off-switch /data/asteroids/no-ubwc";
    DIR *d = opendir("/data/asteroids/ubwc");
    if (!d) return nullptr;
    const char *why = nullptr;
    static char name[64];
    while (dirent *e = readdir(d))
        if (!strncmp(e->d_name, "failed-", 7)) { snprintf(name, sizeof(name), "marker %s", e->d_name); why = name; break; }
    closedir(d);
    return why;
}
bool WantUbwc(uint32_t width, uint32_t height, uint64_t usage, uint32_t format)
{
    if (usage != UBWC_USAGE || (format != 11 && format != 12) || width > 5120 || height > 5120) return false;
    const char *why = UbwcRefusal();
    static const char *logged = reinterpret_cast<const char *>(1);
    if (why != logged) {
        Ace5Log(why ? "UBWC_FALLBACK allocator: screen buffers linear (%s)" : "UBWC allocator: screen buffers UBWC%s",
            why ? why : "");
        logged = why;
    }
    return !why;
}
// Pixel bytes of a handle as laid out (before the metadata page).
bool HandleLayout(const BufferHandle &h, uint32_t &stride, uint64_t &size)
{
    const uint64_t m = Modifier(h);
    if (m == MOD_UBWC) { size = UbwcSize(h.width, h.height, stride); return true; }
    return m == MOD_LINEAR && Layout(h.width, h.height, h.usage, h.format, stride, size);
}
bool Valid(const BufferHandle &h)
{
    uint32_t stride; uint64_t size;
    if (h.fd < 0 || h.size < 0 || uint64_t(h.size) > MAX_SIZE ||
        !HandleLayout(h, stride, size)) return false;
    if (h.stride == int32_t(stride) && h.size >= int64_t(size)) return true;
    // Buffers from the anco guest's gralloc (gralloc_priv.cpp) have Adreno's pitch: a wider row, aligned to 64 bytes,
    // and no backing rows beyond the image.
    const bool yuv = IsYuv420(h.format);
    const uint64_t row = uint64_t(h.width) * (yuv ? 1 : BytesPerPixel(h.format));
    const uint64_t rows = yuv ? uint64_t(h.height) * 3 / 2 : uint64_t(h.height);
    return h.stride > 0 && uint64_t(h.stride) >= row && !(h.stride % 64) && uint64_t(h.size) >= uint64_t(h.stride) * rows;
}
// The broker registers the same copy every frame. Ask the already loaded converter to
// refresh it. Other processes have no converter or no matching entry in its private table.
void RefreshAncoCopy(const BufferHandle &h)
{
    if (h.format != 24 || h.size < 8192 || h.size % 4096) return;
    using Refresh = int (*)(const BufferHandle *);
    static Refresh refresh;
    Refresh fn = __atomic_load_n(&refresh, __ATOMIC_ACQUIRE);
    if (!fn) {
        void *lib = dlopen("/vendor/lib64/passthrough/libgralloc_priv.z.so", RTLD_NOW | RTLD_NOLOAD);
        if (!lib) return;
        fn = reinterpret_cast<Refresh>(dlsym(lib, "anco_refresh_copy"));
        Refresh empty = nullptr;
        if (!fn || !__atomic_compare_exchange_n(&refresh, &empty, fn, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED))
            dlclose(lib);
    }
    if (fn) fn(&h);
}
int32_t Sync(const BufferHandle &h, uint64_t flags)
{
    if (!Valid(h)) return INVALID;
    dma_buf_sync sync{flags};
    int rc;
    do { rc = ioctl(h.fd, DMA_BUF_IOCTL_SYNC, &sync); } while (rc < 0 && errno == EINTR);
    return rc == 0 ? OK : FAIL;
}
// The pixel allocation retains its original stride and offsets. New RGB/YUV
// pixel buffers carry a page-aligned CPU metadata page, outside all pixels.
// No extra handle FD/integer fields or GPU/display format changes are needed.
// CropStore, CROP_*: buffer_meta.h (shared with gralloc_priv.cpp).
bool KnownMetadata(uint32_t key) { return (key >= 1 && key <= 9) || key == 12; }
bool ValidMetadata(uint32_t key, size_t size) {
    switch (key) {
        case 1: case 7: return size == 16;
        case 2: case 3: case 6: case 8: case 9: case 12: return size == 4;
        case 4: return size > 0 && size <= 256;
        case 5: return size > 0 && size <= 1024;
        default: return false;
    }
}
class CropMapping {
public:
    CropStore *store = nullptr;
    bool locked = false;
    explicit CropMapping(const BufferHandle &h) {
        uint32_t stride; uint64_t pixels;
        if (!Valid(h) || h.format == 38 ||
            !HandleLayout(h, stride, pixels) ||
            uint64_t(h.size) < ((pixels + 4095) & ~4095ULL) + 4096 || h.size % 4096) return;
        void *p = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, h.fd, h.size - 4096);
        if (p == MAP_FAILED) return;
        store = static_cast<CropStore *>(p);
        if (store->magic != CROP_MAGIC || store->version != CROP_VERSION) return;
        for (int i = 0; i < 32; ++i) {
            uint32_t expected = 0;
            if (__atomic_compare_exchange_n(&store->locked, &expected, 1, false,
                __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) { locked = true; break; }
            sched_yield();
        }
    }
    ~CropMapping() {
        if (locked) __atomic_store_n(&store->locked, 0, __ATOMIC_RELEASE);
        if (store) munmap(store, 4096);
    }
};
class LinearBuffer final : public IDisplayBufferVdi {
public:
    int32_t AllocMem(const AllocInfo &info, BufferHandle *&handle) const override
    {
        handle = nullptr;
        Ace5Log("AllocMem width=%u height=%u format=%u usage=0x%llx expected=%u",
            info.width, info.height, info.format, (unsigned long long)info.usage, info.expectedSize);
        uint32_t stride; uint64_t size;
        if (!Layout(info.width, info.height, info.usage, info.format, stride, size)) {
            Ace5Log("AllocMem unsupported layout/usage");
            return UNSUPPORTED;
        }
        const bool ubwc = WantUbwc(info.width, info.height, info.usage, info.format);
        if (ubwc) size = UbwcSize(info.width, info.height, stride);
        if (info.usage & (1ULL << 7)) {
            if (info.expectedSize < size || info.expectedSize > MAX_SIZE) return INVALID;
            size = info.expectedSize;
        }
        size = (size + 4095) & ~4095ULL;
        if (info.format != 38) size += 4096;
        if (size > MAX_SIZE) return INVALID;
        int heap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
        if (heap < 0) {
            const int openError = errno;
            struct stat st{};
            const int statResult = stat("/dev/dma_heap/system", &st);
            const int statError = statResult ? errno : 0;
            char context[160]{};
            const ssize_t contextLength = getxattr("/dev/dma_heap/system", "security.selinux", context, sizeof(context)-1);
            const int contextError = contextLength < 0 ? errno : 0;
            Ace5Log("AllocMem heap open errno=%d stat=%d stat_errno=%d uid=%u gid=%u mode=%o context=%s context_errno=%d",
                openError, statResult, statError, st.st_uid, st.st_gid, st.st_mode & 07777, context, contextError);
            return FAIL;
        }
        dma_heap_allocation_data request{};
        request.len = size; request.fd_flags = O_RDWR | O_CLOEXEC;
        int rc = ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &request);
        int allocError = errno;
        close(heap);
        if (rc) { Ace5Log("AllocMem heap ioctl errno=%d size=%llu", allocError,
            (unsigned long long)size); return FAIL; }
        auto *h = static_cast<BufferHandle *>(calloc(1, sizeof(BufferHandle) + (ubwc ? 2 * sizeof(int32_t) : 0)));
        if (!h) { close(request.fd); return FAIL; }
        h->fd = request.fd; h->width = info.width; h->height = info.height;
        h->stride = stride; h->size = size; h->format = info.format; h->usage = info.usage;
        if (ubwc) { h->reserveInts = 2; h->reserve[0] = int32_t(uint32_t(MOD_UBWC)); h->reserve[1] = int32_t(uint32_t(MOD_UBWC >> 32)); }
        if (info.format != 38) {
            void *p = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, h->fd, size - 4096);
            if (p == MAP_FAILED) { close(h->fd); free(h); return FAIL; }
            memset(p, 0, 4096);
            auto *meta = static_cast<CropStore *>(p);
            meta->magic = CROP_MAGIC; meta->version = CROP_VERSION;
            munmap(p, 4096);
        }
        handle = h;
        Ace5Log("AllocMem success fd=%d stride=%u size=%llu", h->fd, stride,
            (unsigned long long)size);
        return OK;
    }
    void FreeMem(const BufferHandle &handle) const override
    {
        // The VDI owns both the FD and malloc-allocated handle, as in GbmFreeMem.
        auto &h = const_cast<BufferHandle &>(handle);
        if (h.virAddr && h.virAddr != MAP_FAILED && h.size > 0) munmap(h.virAddr, h.size);
        if (h.fd >= 0) close(h.fd);
        for (uint32_t i = 0; i < h.reserveFds; ++i)
            if (h.reserve[i] >= 0) close(h.reserve[i]);
        free(&h);
    }
    void *Mmap(const BufferHandle &handle) const override
    {
        if (!Valid(handle)) return nullptr;
        if (Modifier(handle) == MOD_UBWC) {
            // Compressed: the bytes aren't pixels. render_service maps every buffer it allocates (SurfaceBuffer) and
            // fails the allocation if the map fails, though it never reads or writes a GPU-only screen buffer on the
            // CPU; so the map is given and logged (gaps L15: a CPU reader would see UBWC bytes, not pixels).
            static int logged;
            if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 4)
                Ace5Log("UBWC Mmap: %dx%d usage=0x%llx is compressed; CPU access sees UBWC bytes (gaps L15)",
                    handle.width, handle.height, (unsigned long long)handle.usage);
        }
        auto &h = const_cast<BufferHandle &>(handle);
        if (h.virAddr && h.virAddr != MAP_FAILED) return h.virAddr;
        void *p = mmap(nullptr, h.size, PROT_READ | PROT_WRITE, MAP_SHARED, h.fd, 0);
        if (p == MAP_FAILED) return nullptr;
        h.virAddr = p;
        return p;
    }
    int32_t Unmap(const BufferHandle &handle) const override
    {
        if (!Valid(handle) || !handle.virAddr || handle.virAddr == MAP_FAILED) return INVALID;
        auto &h = const_cast<BufferHandle &>(handle);
        if (munmap(h.virAddr, h.size)) return FAIL;
        h.virAddr = nullptr;
        return OK;
    }
    int32_t FlushCache(const BufferHandle &h) const override
    { return Sync(h, DMA_BUF_SYNC_END | DMA_BUF_SYNC_RW); }
    int32_t InvalidateCache(const BufferHandle &h) const override
    { return Sync(h, DMA_BUF_SYNC_START | DMA_BUF_SYNC_RW); }
    int32_t IsSupportedAlloc(const std::vector<VerifyAllocInfo> &infos,
        std::vector<bool> &supported) const override
    {
        supported.clear();
        for (const auto &i : infos) {
            uint32_t stride; uint64_t size;
            supported.push_back(Layout(i.width, i.height, i.usage, i.format, stride, size));
        }
        return OK;
    }
    int32_t RegisterBuffer(const BufferHandle &h) override
    {
        if (Valid(h) && fcntl(h.fd, F_GETFD) >= 0) {  // ours: linear, or UBWC with its modifier
            RefreshAncoCopy(h);
            return OK;
        }
        // Buffers from other allocators (the anco guest's gralloc) land here when their layout isn't ours. Every
        // frame would repeat it: the first 32 per process are enough.
        static int logged;
        if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 32) Ace5Log("RegisterBuffer rejected fd=%d width=%d height=%d format=%d stride=%d size=%lld usage=0x%llx "
            "reserveFds=%u reserveInts=%u", h.fd, h.width, h.height, h.format, h.stride, (long long)h.size,
            (unsigned long long)h.usage, h.reserveFds, h.reserveInts);
        return INVALID;
    }
    int32_t SetMetadata(const BufferHandle &h, uint32_t key, const std::vector<uint8_t> &value) override
    {
        if (!KnownMetadata(key)) return UNSUPPORTED;
        if (!ValidMetadata(key, value.size())) return INVALID;
        if (key == 12) {
            int32_t alpha; memcpy(&alpha, value.data(), sizeof(alpha));
            if (alpha < -1 || alpha > 255) return INVALID;
        }
        if (key == CROP_KEY) {
            uint32_t rect[4]; memcpy(rect, value.data(), sizeof(rect));
            if (!rect[2] || !rect[3] || uint64_t(rect[0]) + rect[2] > uint32_t(h.width) ||
                uint64_t(rect[1]) + rect[3] > uint32_t(h.height)) return INVALID;
        }
        CropMapping m(h);
        if (!m.locked) return UNSUPPORTED;
        memcpy(m.store->Value(key), value.data(), value.size());
        m.store->Length(key) = value.size(); m.store->present |= 1u << (key - 1);
        return OK;
    }
    int32_t GetMetadata(const BufferHandle &h, uint32_t key, std::vector<uint8_t> &value) override
    {
        if (!KnownMetadata(key)) return UNSUPPORTED;
        CropMapping m(h);
        if (!m.locked || !(m.store->present & (1u << (key - 1)))) return UNSUPPORTED;
        const size_t length = m.store->Length(key);
        if (!ValidMetadata(key, length)) return INVALID;
        const auto *p = m.store->Value(key); value.assign(p, p + length); return OK;
    }
    int32_t ListMetadataKeys(const BufferHandle &h, std::vector<uint32_t> &keys) override
    {
        CropMapping m(h);
        if (!m.locked) return UNSUPPORTED;
        keys.clear();
        for (uint32_t key : {1u,2u,3u,4u,5u,6u,7u,8u,9u,12u})
            if (m.store->present & (1u << (key - 1))) keys.push_back(key);
        return OK;
    }
    int32_t EraseMetadataKey(const BufferHandle &h, uint32_t key) override
    {
        if (!KnownMetadata(key)) return UNSUPPORTED;
        CropMapping m(h);
        if (!m.locked) return UNSUPPORTED;
        m.store->present &= ~(1u << (key - 1)); m.store->Length(key) = 0;
        memset(m.store->Value(key), 0, key == 12 ? 4 : key == 5 ? 1024 : 256); return OK;
    }
    int32_t GetImageLayout(const BufferHandle &h, V1_2::ImageLayout &layout) const override
    {
        if (!Valid(h)) return INVALID;
        layout.pixelFormat = h.format;
        // asteroids: HarmonyOS's convention, as its image framework reads it (native_image.cpp, ext_decoder.cpp):
        // hStride is the step between samples and vStride the row stride in bytes (surface_buffer_impl hands them
        // on as rowStride/columnStride), and YUV is always Y, U, V, whatever the memory order: NV21's plane 2 (V)
        // starts the interleaved chroma and its plane 1 (U) is one byte later. The old layout (swapped strides,
        // NV12/NV21 as two planes) made the decoder write a photo's chroma elsewhere, and it showed green.
        const uint32_t pixelStride = IsYuv420(h.format) || h.format == 38 ? 1 : BytesPerPixel(h.format);
        layout.planes = {{0, pixelStride, uint32_t(h.stride)}};
        if (IsYuv420(h.format)) {
            const uint32_t luma = uint32_t(h.stride) * uint32_t(h.height);
            if (IsPlanar420(h.format)) {
                const uint32_t chromaStride = uint32_t(h.stride / 2);
                const uint32_t chromaSize = chromaStride * uint32_t(h.height / 2);
                const bool vFirst = h.format == 29;  // YCRCB_420_P: Y, V, U in memory
                layout.planes.push_back({luma + (vFirst ? chromaSize : 0), 1, chromaStride});
                layout.planes.push_back({luma + (vFirst ? 0 : chromaSize), 1, chromaStride});
            } else {
                const bool vFirst = h.format == 25;  // YCRCB_420_SP (NV21): V, U interleaved
                layout.planes.push_back({luma + (vFirst ? 1 : 0), 2, uint32_t(h.stride)});
                layout.planes.push_back({luma + (vFirst ? 0 : 1), 2, uint32_t(h.stride)});
            }
        }
        return OK;
    }
};
static_assert(sizeof(BufferHandle) == 56);
static_assert(sizeof(AllocInfo) == 24);
static_assert(sizeof(V1_2::ImagePlane) == 16);
}
extern "C" IDisplayBufferVdi *CreateDisplayBufferVdi() { return new LinearBuffer; }
extern "C" void DestroyDisplayBufferVdi(IDisplayBufferVdi *vdi) { delete vdi; }
}
