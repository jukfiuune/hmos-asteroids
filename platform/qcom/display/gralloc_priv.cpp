// libgralloc_priv.z.so for the anco (Android container) display path: anco_service_broker's libdelegator dlopens it
// and calls convert_buffer_handle() on each new guest buffer, to turn the guest's gralloc handle
// into a HarmonyOS BufferHandle for the window's surface. Kirin's version reads Kirin's gralloc handle; the guest here
// runs Nothing's QTI gralloc (common/apps/build-anco-adreno.sh), so this reads QTI's private_handle_t (commonsys-intf
// display gralloc/QtiGrallocPriv.h): linear buffers only (the guest's anco_spec turns UBWC off).
//   RGB (RGBA/RGBX_8888, RGB_565, BGRA_8888): handed on as they are, zero copy. The result has to pass our allocator's
//     RegisterBuffer (buffer_vdi.cpp), so it carries no reserved fds or ints; the metadata fd stays with the guest.
//   YV12 (gaps L22): 8-bit video as Instagram's Reels deliver it, the one app measured (2026-12-21). Other players
//     may use other codecs and formats: the guest's codec list also names OMX.hisi decoders (not seen in use).
//     The CPU writes Y with the handle's pitch (16-aligned: 720 for a 720-wide video), then Cr and Cb with a pitch
//     of align(pitch / 2, 16) (368), as QTI lays it out.
//     Adreno samples a linear plane only at a pitch that is a multiple of 64 bytes (fdl6_layout), so these can't be
//     imported in place: each is repacked into NV12 in a buffer of our allocator's own layout (128-byte pitch, the
//     metadata page last, buffer_meta.h), one per guest buffer id, reused while the guest cycles its buffers. The
//     colour space comes from the guest's QTI metadata (MetaData_t.color) into ATTRKEY_COLORSPACE_INFO, where
//     Turnip's YCbCr suggestion and render_service read it.
//   NV12 and P010 as the video decoder writes them (gaps O11: Qualcomm's Codec2 in the container, Venus layout: pitch
//     aligned to 128 bytes, luma rows to 32): copied the same way, because the rows between luma and chroma have no
//     place in our NV12 handle (1080 rows sit in 1088). P010 loses its low two bits (gaps O10).
//   Anything else: refused, with one ACE5_DISPLAY warning per format and reason (fourcc, size, usage) and a marker
//     /data/asteroids/anco-video/unsupported-<format> that health reports. The old version refused YV12 300 times a
//     second without a word, which kept L22 hidden from the first commit on.
// libdelegator frees the result with FreeBufferHandle (close the fd, free()).
#include "buffer_handle.h"
#include "buffer_meta.h"
#include "log.h"
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <pthread.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
// native_handle_t: version (its own size, 12), numFds, numInts, then the fds and the ints.
struct NativeHandle { int version, numFds, numInts, data[]; };
// private_handle_t after the native_handle_t head, up to the fields read here (the rest varies by build). The head is
// 12 bytes, so the 64-bit fields are 4 bytes off their natural alignment here: packed, as they sit in the handle.
struct __attribute__((packed, aligned(4))) QtiHandle {
    int fd, fd_metadata, magic, flags;
    int width, height;                      // allocated (aligned): width is the row pitch in pixels
    int unaligned_width, unaligned_height;  // what the client asked for
    int format, buffer_type;
    unsigned layer_count;
    uint64_t id, usage;
    unsigned size, offset;
};
static_assert(offsetof(QtiHandle, id) == 44 && offsetof(QtiHandle, offset) == 64);  // id at 56 in private_handle_t
constexpr int QTI_MAGIC = 'gmsm';
// Kirin's handle was new'd at this size and libdelegator may copy it whole: allocate as much, zeroed.
constexpr size_t OUT_SIZE = 320;
constexpr int HAL_YV12 = 0x32315659;
constexpr int HAL_NV12_VENUS = 0x7FA30C04, HAL_P010 = 0x36, HAL_P010_VENUS = 0x7FA30C0A;
constexpr int QTI_UBWC = 0x08000000;              // PRIV_FLAGS_UBWC_ALIGNED
constexpr int32_t PIXEL_FMT_YCBCR_420_SP = 24;    // NV12
constexpr uint32_t HOST_STRIDE_ALIGNMENT = 128;   // buffer_vdi's ACE5_LINEAR_STRIDE_ALIGNMENT (build-vdi.sh)

// Android HAL pixel formats to HarmonyOS PixelFormat, with bytes per pixel. Android and HarmonyOS name byte orders
// the same way (RGBA_8888: R first in memory).
bool Format(int hal, int32_t &format, int &bpp)
{
    switch (hal) {
        case 1: format = 12; bpp = 4; return true;  // RGBA_8888
        case 2: format = 11; bpp = 4; return true;  // RGBX_8888
        case 4: format = 3; bpp = 2; return true;   // RGB_565
        case 5: format = 20; bpp = 4; return true;  // BGRA_8888
        default: return false;
    }
}

// Android gralloc usage to HarmonyOS buffer usage: DMA memory the host composes and samples.
uint64_t Usage(uint64_t usage)
{
    uint64_t u = (1ULL << 3) | (1ULL << 9) | (1ULL << 10);  // MEM_DMA, HW_TEXTURE, HW_COMPOSER
    if (usage & 0xF) u |= 1ULL << 0;      // SW_READ → CPU_READ
    if (usage & 0xF0) u |= 1ULL << 1;     // SW_WRITE → CPU_WRITE
    if (usage & 0x200) u |= 1ULL << 8;    // GPU_RENDER_TARGET → HW_RENDER
    return u;
}

// One warning per (reason, format), and a marker file per format. A refused buffer is a frame lost for good: the
// guest's queue reports the failure as a dequeue error ("SurfaceDelegator client transact error -1").
void Reject(const char *why, const QtiHandle *q)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static struct { const char *why; int format; } seen[32];
    static unsigned nseen, total;
    const int format = q ? q->format : -1;
    pthread_mutex_lock(&lock);
    ++total;
    bool known = false;
    for (unsigned i = 0; i < nseen; ++i) known |= seen[i].why == why && seen[i].format == format;
    if (!known && nseen < 32) seen[nseen++] = {why, format};
    const unsigned count = total;
    pthread_mutex_unlock(&lock);
    if (known) return;
    char fourcc[5] = "----";
    for (int i = 0; q && i < 4; ++i) { char c = char(format >> (8 * i)); fourcc[i] = c >= 32 && c < 127 ? c : '.'; }
    if (!q) { Ace5Log("convert_buffer_handle UNSUPPORTED: %s (refusal %u)", why, count); return; }
    Ace5Log("convert_buffer_handle UNSUPPORTED: %s: format 0x%x '%s' %dx%d (pitch %d, %d rows) size=%u offset=%u "
        "usage=0x%llx flags=0x%x layers=%u (refusal %u; one warning per format and reason)", why, format, fourcc,
        q->unaligned_width, q->unaligned_height, q->width, q->height, q->size, q->offset,
        (unsigned long long)q->usage, q->flags, q->layer_count, count);
    char path[96];
    snprintf(path, sizeof(path), "/data/asteroids/anco-video/unsupported-0x%x", unsigned(format));
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd >= 0) {
        dprintf(fd, "%s: format 0x%x '%s' %dx%d pitch %d size %u usage 0x%llx\n", why, unsigned(format), fourcc,
            q->unaligned_width, q->unaligned_height, q->width, q->size, (unsigned long long)q->usage);
        close(fd);
    }
}

int SyncBuf(int fd, uint64_t flags)
{
    dma_buf_sync s{flags};
    int rc;
    do { rc = ioctl(fd, DMA_BUF_IOCTL_SYNC, &s); } while (rc < 0 && errno == EINTR);
    return rc;
}

// The guest's colour description of the buffer, read from its QTI metadata (buffer_meta.h QtiColour).
CmColorSpaceInfo GuestColour(const QtiHandle *q)
{
    uint32_t c[4] = {0, 0, 0, 0};
    if (q->fd_metadata >= 0) {
        void *p = mmap(nullptr, 4096, PROT_READ, MAP_SHARED, q->fd_metadata, 0);
        if (p != MAP_FAILED) { memcpy(c, static_cast<const uint8_t *>(p) + QTI_META_COLOR, sizeof(c)); munmap(p, 4096); }
    }
    return QtiColour(c, q->unaligned_height);
}

// The host NV12 copies: one per guest buffer, reused each time the guest queues that buffer again. A guest buffer is
// queued again only after the host released it, so its copy is no longer read when it is overwritten.
struct Copy {
    AncoVideoSource layout;
    uint64_t id; int width, height, fd, sourceFd, metadataFd; uint32_t stride; uint64_t size; uint8_t *map; uint64_t used;
};
constexpr unsigned COPIES = 32;   // a decoder's queue holds 4-8 buffers; a few players (feed, Reels) at once
pthread_mutex_t copiesLock = PTHREAD_MUTEX_INITIALIZER;
Copy copies[COPIES];
uint64_t copyClock;

void Drop(Copy &c)
{
    if (!c.map) return;   // never allocated (fd 0 in a zeroed slot is not ours)
    reinterpret_cast<VideoStats *>(c.map + c.size - 4096 + ANCO_SOURCE_OFFSET)->magic = 0;
    munmap(c.map, c.size);
    close(c.fd);
    if (c.sourceFd >= 0) close(c.sourceFd);
    if (c.metadataFd >= 0) close(c.metadataFd);
    c = Copy{};
}

// A copy's guest buffer is gone when the broker's own dup is the last reference to its dma-buf (fdinfo count 1: the
// guest, its queue and libdelegator have let go; a playing buffer reads 6).
bool SourceGone(const Copy &c)
{
    if (c.sourceFd < 0) return true;
    char path[48], line[64];
    snprintf(path, sizeof(path), "/proc/self/fdinfo/%d", c.sourceFd);
    long count = -1;
    if (FILE *f = fopen(path, "re")) {
        while (fgets(line, sizeof(line), f))
            if (sscanf(line, "count: %ld", &count) == 1) break;
        fclose(f);
    }
    return count == 1;
}

// A buffer in our allocator's layout for format 24 (buffer_vdi.cpp Layout and AllocMem): pitch aligned to 128 bytes,
// Y then interleaved CbCr, the size rounded to a page, then the metadata page.
bool Allocate(Copy &c, uint64_t id, int width, int height)
{
    c.stride = (uint32_t(width) + HOST_STRIDE_ALIGNMENT - 1) & ~(HOST_STRIDE_ALIGNMENT - 1);
    const uint64_t pixels = uint64_t(c.stride) * height * 3 / 2;
    c.size = ((pixels + 4095) & ~4095ULL) + 4096;
    int heap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    if (heap < 0) heap = open("/dev/dma_heap/qcom,system", O_RDONLY | O_CLOEXEC);
    if (heap < 0) { Ace5Log("convert_buffer_handle: video copy: no dma heap (errno %d)", errno); return false; }
    dma_heap_allocation_data request{};
    request.len = c.size; request.fd_flags = O_RDWR | O_CLOEXEC;
    const int rc = ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &request);
    const int error = errno;
    close(heap);
    if (rc) { Ace5Log("convert_buffer_handle: video copy: allocation of %llu failed (errno %d)",
        (unsigned long long)c.size, error); return false; }
    c.fd = int(request.fd);
    c.sourceFd = -1; c.metadataFd = -1;
    void *p = mmap(nullptr, c.size, PROT_READ | PROT_WRITE, MAP_SHARED, c.fd, 0);
    if (p == MAP_FAILED) { close(c.fd); c.fd = -1; return false; }
    c.map = static_cast<uint8_t *>(p);
    auto *meta = reinterpret_cast<CropStore *>(c.map + c.size - 4096);
    memset(meta, 0, 4096);
    meta->magic = CROP_MAGIC; meta->version = CROP_VERSION;
    c.id = id; c.width = width; c.height = height;
    return true;
}

void SetColour(Copy &c, const CmColorSpaceInfo &info)
{
    StoreColour(reinterpret_cast<CropStore *>(c.map + c.size - 4096), info);
}

int ConvertVideo(const QtiHandle *q, AncoLayout layout, BufferHandle **out)
{
    const int w = q->unaligned_width, h = q->unaligned_height;
    AncoVideoSource rec;
    if (q->flags & QTI_UBWC) { Reject("compressed (UBWC) video", q); return -1; }
    if (q->offset || q->layer_count > 1 || !AncoPlanes(layout, w, h, q->width, q->height, q->size, rec)) {
        Reject("video planes not laid out as QTI's gralloc does", q);
        return -1;
    }
    struct stat st;
    if (fstat(q->fd, &st) || st.st_size < q->size) { Reject("bad buffer fd", q); return -1; }
    struct stat ms;
    if (q->fd_metadata >= 0 && (fstat(q->fd_metadata, &ms) || ms.st_size < 4096)) {
        Reject("bad metadata fd", q); return -1;
    }
    const CmColorSpaceInfo colour = GuestColour(q);

    pthread_mutex_lock(&copiesLock);
    // This guest buffer's copy, else a copy of the same size whose guest buffer is gone (its dma-buf is reused, so
    // render_service, which keeps every buffer it ever imported, sees no new memory: gaps L6), else a new one in the
    // least recently used slot.
    Copy *c = nullptr, *oldest = &copies[0];
    for (auto &k : copies) {
        struct stat src;
        if (k.map && k.id == q->id && k.width == w && k.height == h && !fstat(k.sourceFd, &src) &&
            src.st_dev == st.st_dev && src.st_ino == st.st_ino) { c = &k; break; }
        if (!k.map || k.used < oldest->used) oldest = &k;
    }
    for (unsigned i = 0; !c && i < COPIES; ++i) {
        Copy &k = copies[i];
        if (k.map && k.width == w && k.height == h && SourceGone(k)) {
            close(k.sourceFd);
            if (k.metadataFd >= 0) close(k.metadataFd);
            k.sourceFd = k.metadataFd = -1;
            k.layout = {};
            k.id = q->id;
            c = &k;
        }
    }
    if (!c) {
        if (oldest->map) Drop(*oldest);
        if (!Allocate(*oldest, q->id, w, h)) { pthread_mutex_unlock(&copiesLock); Reject("video copy allocation", q); return -1; }
        c = oldest;
    }
    c->used = ++copyClock;
    // The source record for the per-frame refresh (buffer_meta.h): this process, a dup of the guest buffer.
    auto *v = reinterpret_cast<VideoStats *>(c->map + c->size - 4096 + ANCO_SOURCE_OFFSET);
    if (c->sourceFd < 0) c->sourceFd = fcntl(q->fd, F_DUPFD_CLOEXEC, 0);
    if (c->metadataFd < 0 && q->fd_metadata >= 0) c->metadataFd = fcntl(q->fd_metadata, F_DUPFD_CLOEXEC, 0);
    rec.copyStride = c->stride;
    void *src = mmap(nullptr, q->size, PROT_READ, MAP_SHARED, q->fd, 0);
    if (src == MAP_FAILED || c->sourceFd < 0 || (q->fd_metadata >= 0 && c->metadataFd < 0)) {
        if (src != MAP_FAILED) munmap(src, q->size);
        pthread_mutex_unlock(&copiesLock); Reject("video source not mappable", q); return -1;
    }
    const bool reading = !SyncBuf(q->fd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
    if (!reading || SyncBuf(c->fd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE)) {
        if (reading) SyncBuf(q->fd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);
        munmap(src, q->size);
        pthread_mutex_unlock(&copiesLock); Reject("video sync start", q); return -1;
    }
    Repack(static_cast<const uint8_t *>(src), c->map, rec);
    c->layout = rec;
    *v = VideoStats{ANCO_SOURCE_MAGIC, 0};
    SetColour(*c, colour);
    const int writeEnd = SyncBuf(c->fd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
    const int readEnd = SyncBuf(q->fd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);
    munmap(src, q->size);
    if (writeEnd || readEnd) {
        pthread_mutex_unlock(&copiesLock); Reject("video sync end", q); return -1;
    }

    auto *r = static_cast<BufferHandle *>(calloc(1, OUT_SIZE));
    const int fd = r ? fcntl(c->fd, F_DUPFD_CLOEXEC, 0) : -1;
    const uint32_t stride = c->stride; const uint64_t size = c->size;
    pthread_mutex_unlock(&copiesLock);
    if (!r || fd < 0) { free(r); Reject("video copy fd", q); return -1; }
    r->fd = fd; r->width = w; r->height = h; r->stride = int32_t(stride); r->size = int32_t(size);
    r->format = PIXEL_FMT_YCBCR_420_SP;
    r->usage = Usage(q->usage);
    *out = r;
    static const char *const NAMES[] = {"YV12", "NV12 (hardware decoder)", "P010 (10-bit hardware decoder)"};
    static unsigned logged[3], cut;
    if (layout == AncoLayout::P010 && !__atomic_exchange_n(&cut, 1, __ATOMIC_RELAXED))
        Ace5Log("convert_buffer_handle WORKAROUND: 10-bit video cut to 8 bits: our display path has no P010 (gaps O10)");
    if (__atomic_fetch_add(&logged[int(layout)], 1, __ATOMIC_RELAXED) < 4)
        Ace5Log("convert_buffer_handle: %s %dx%d (pitch %d bytes) copied to NV12 pitch %u size %llu; colour primaries %u "
            "transfer %u matrix %u range %u", NAMES[int(layout)], w, h, rec.pitch, stride, (unsigned long long)size, colour.primaries,
            colour.transfunc, colour.matrix, colour.range);
    return 0;
}
}

extern "C" __attribute__((visibility("default"))) int convert_buffer_handle(void *native, void **out)
{
    if (!out) return -1;
    *out = nullptr;
    auto *n = static_cast<const NativeHandle *>(native);
    if (!n || n->version != sizeof(NativeHandle) || n->numFds < 1 || n->numInts < 0 || int64_t(n->numFds) + n->numInts < int(sizeof(QtiHandle) / 4)) {
        Reject("not a gralloc handle", nullptr);
        return -1;
    }
    auto *q = reinterpret_cast<const QtiHandle *>(n->data);
    if (q->magic != QTI_MAGIC) { Reject("not a QTI handle", q); return -1; }
    const bool nv12 = q->format == HAL_NV12_VENUS, p010 = q->format == HAL_P010 || q->format == HAL_P010_VENUS;
    if (q->format == HAL_YV12 || nv12 || p010) {
        if (n->numFds != 2) { Reject("missing QTI metadata fd", q); return -1; }
        BufferHandle *handle = nullptr;
        int rc = ConvertVideo(q, nv12 ? AncoLayout::NV12 : p010 ? AncoLayout::P010 : AncoLayout::YV12, &handle);
        *out = handle;
        return rc;
    }
    int32_t format; int bpp;
    if (!Format(q->format, format, bpp)) { Reject("format not converted", q); return -1; }
    if (q->offset || q->layer_count > 1 || q->unaligned_width <= 0 || q->unaligned_height <= 0 ||
        q->width < q->unaligned_width || q->height < q->unaligned_height ||
        uint64_t(q->width) * bpp * q->unaligned_height > q->size || q->size > INT32_MAX) {
        Reject("unexpected layout", q);
        return -1;
    }
    struct stat st;
    if (fstat(q->fd, &st) || (st.st_size && uint64_t(st.st_size) < q->size)) { Reject("bad buffer fd", q); return -1; }

    auto *h = static_cast<BufferHandle *>(calloc(1, OUT_SIZE));
    if (!h) return -1;
    h->fd = dup(q->fd);
    if (h->fd < 0) { free(h); Reject("dup failed", q); return -1; }
    h->width = q->unaligned_width;
    h->height = q->unaligned_height;
    h->stride = q->width * bpp;
    h->size = int32_t(q->size);
    h->format = format;
    h->usage = Usage(q->usage);
    *out = h;
    static int logged;
    if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 4)
        Ace5Log("convert_buffer_handle: %dx%d stride=%d size=%d format=%d usage=0x%llx (QTI format 0x%x usage 0x%llx)",
            h->width, h->height, h->stride, h->size, h->format, (unsigned long long)h->usage, q->format,
            (unsigned long long)q->usage);
    return 0;
}

// A registered fd can be a dup. Match the live dma-buf by device and inode under the same
// lock that guards eviction, and only ever map the converter's own descriptors.
extern "C" __attribute__((visibility("default"))) int anco_refresh_copy(const BufferHandle *h)
{
    struct stat incoming;
    if (fstat(h->fd, &incoming)) return 0;
    int refreshed = 0;
    pthread_mutex_lock(&copiesLock);
    for (auto &c : copies) {
        struct stat own;
        if (!c.map || c.sourceFd < 0 || !c.layout.sourceSize || c.width != h->width || c.height != h->height ||
            c.stride != uint32_t(h->stride) || c.size != uint64_t(h->size) || fstat(c.fd, &own) ||
            own.st_dev != incoming.st_dev || own.st_ino != incoming.st_ino) continue;
        const auto &v = c.layout;
        void *src = mmap(nullptr, v.sourceSize, PROT_READ, MAP_SHARED, c.sourceFd, 0);
        bool ok = false;
        if (src != MAP_FAILED) {
            if (!SyncBuf(c.sourceFd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ)) {
                if (!SyncBuf(c.fd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE)) {
                    Repack(static_cast<const uint8_t *>(src), c.map, v);
                    QtiHandle q{};
                    q.fd_metadata = c.metadataFd;
                    q.unaligned_height = c.height;
                    SetColour(c, GuestColour(&q));
                    ok = !SyncBuf(c.fd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
                }
                if (SyncBuf(c.sourceFd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ)) ok = false;
            }
            munmap(src, v.sourceSize);
        }
        if (ok) {
            auto *stats = reinterpret_cast<VideoStats *>(c.map + c.size - 4096 + ANCO_SOURCE_OFFSET);
            __atomic_fetch_add(&stats->frames, 1, __ATOMIC_RELAXED);
            c.used = ++copyClock;
            refreshed = 1;
        } else {
            static constexpr int HAL_FORMAT[] = {HAL_YV12, HAL_NV12_VENUS, HAL_P010};
            QtiHandle q{}; q.format = HAL_FORMAT[int(v.layout)]; q.width = v.pitch;
            q.unaligned_width = c.width; q.unaligned_height = c.height;
            Reject("video refresh failed", &q);
        }
        break;
    }
    pthread_mutex_unlock(&copiesLock);
    return refreshed;
}
