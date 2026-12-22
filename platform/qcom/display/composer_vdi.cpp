// Sheng 显示后端：保留客户端合成，按原生同步协议直扫不透明单层
#include "buffer_meta.h"
#include "composer_exports.h"
#include "log.h"
#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <vector>
#include <string>
#include <mutex>
#include <poll.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

// asteroids: direct scanout of a single full-screen layer by default (/dev/sheng-display-route-mode still overrides).
// With client composition render_service redraws its one uni-render layer into the framebuffer every frame: a second
// full-screen GPU pass, and a fresh import of the layer's buffer each time (RSVkImageManager misses), which it never
// frees, so frames got slower with use (15-28 fps opening apps after a few minutes, ~100 with direct scanout).
#ifndef SHENG_DEFAULT_DISPLAY_ROUTE
#define SHENG_DEFAULT_DISPLAY_ROUTE 2
#endif
static_assert(SHENG_DEFAULT_DISPLAY_ROUTE == 0 || SHENG_DEFAULT_DISPLAY_ROUTE == 2,
    "Default display route must be 0 or 2");

namespace OHOS::HDI::Display::Composer {
namespace {
constexpr int OK = 0, FAIL = -1, INVALID = -3, UNSUPPORTED = -5;
namespace V = V1_0;
// The donor's non-community command responser calls fdParcel.Move() before
// returning from both buffer setters. The VDI owns this incoming fence.
struct OwnedFence {
    int fd;
    explicit OwnedFence(int value) : fd(value) {}
    ~OwnedFence() { if (fd >= 0) close(fd); }
    int Take() { int value = fd; fd = -1; return value; }
};
// The DRM format modifier our allocator puts in a handle's two reserve ints (buffer_vdi.cpp: UBWC screen buffers);
// LINEAR for a handle without reserve ints, INVALID for anything else.
uint64_t HandleModifier(const BufferHandle &b)
{
    if (b.reserveFds) return DRM_FORMAT_MOD_INVALID;
    if (!b.reserveInts) return DRM_FORMAT_MOD_LINEAR;
    const uint64_t modifier = uint64_t(uint32_t(b.reserve[0])) | (uint64_t(uint32_t(b.reserve[1])) << 32);
    return b.reserveInts == 2 && modifier == DRM_FORMAT_MOD_QCOM_COMPRESSED &&
        (b.format == V::PIXEL_FMT_RGBA_8888 || b.format == V::PIXEL_FMT_RGBX_8888) ? modifier : DRM_FORMAT_MOD_INVALID;
}
struct Buffer {
    BufferHandle value{};  // a copy of the handle's fixed fields: reserveInts cleared, the modifier kept below
    uint64_t modifier = DRM_FORMAT_MOD_LINEAR;
    int fence = -1;
    Buffer() { value.fd = -1; }
    void Clear() {
        if (value.fd >= 0) close(value.fd);
        if (fence >= 0) close(fence);
        value.fd = -1; fence = -1;
    }
    ~Buffer() { Clear(); }
    int Set(const BufferHandle &b, OwnedFence &acquire) {
        int fd = fcntl(b.fd, F_DUPFD_CLOEXEC, 0);
        if (fd < 0) return FAIL;
        Clear(); value = b; value.fd = fd; value.virAddr = nullptr; fence = acquire.Take();
        modifier = HandleModifier(b); value.reserveInts = 0;
        return OK;
    }
};
struct Layer {
    LayerInfo info{};
    LayerAlpha alpha{};
    IRect region{}, crop{};
    uint32_t zorder = 0;
    bool premulti = false;
    TransformType transform = V::ROTATE_NONE;
    V::CompositionType composition = V::COMPOSITION_CLIENT;
    BlendType blend = V::BLEND_NONE;
    MaskInfo mask{};
    LayerColor color{};
    std::vector<IRect> dirty, visible;
    Buffer buffer;
};
#include "direct_scanout_state.h"
DirectReleaseCache directRelease;
std::vector<uint32_t> stackReleaseLayers;  // OVERLAY_STAGE2: more layers sharing directRelease's fence
uint32_t preparedDirectLayer = 0;
int scanoutPolicy = 0;
uint64_t policyReadTime = 0, directFrames = 0, directFailures = 0, frameAtomicTotal = 0, frameAtomicEnd = 0;
bool requireClientFrame = false, directAppliedError = false, planeRulesApplied = false;
bool directReleaseUnavailable = false;
struct PlaneBlendRules {
    uint32_t id = 0;
    bool queried = false, valid = false;
    uint64_t oldBlend = 0, oldAlpha = 0, opaqueAlpha = 0;
};
PlaneBlendRules planeBlend[2];
#ifdef ACE5_DIRECT_TEST
int scanoutPolicyOverride = -1;
#endif
std::mutex mutex;
int drm = -1;
// SHENG_SPLIT_SCANOUT_V1: each DSI half needs its own SSPP plane.
uint32_t connector = 0, crtc = 0, plane = 0, secondPlane = 0, modeBlob = 0, currentFb = 0;
// OVERLAY_STAGE1: the top plane's framebuffer of the last two-layer commit (secondPlane), removed by the next commit
// of any route; the two layers prepared for this frame (bottom, top), or 0 when the frame is not a two-layer one.
// OVERLAY_STAGE2: up to four planes (VIG0 and the three DMA pipes' first rects) for the layers of one frame; with
// mixed composition the client target takes one of them, under the DEVICE layers.
std::vector<uint32_t> overlayFbs;
std::vector<uint32_t> preparedStack;  // DEVICE layer ids, bottom to top; empty when the frame is not a stack frame
bool preparedStackClient = false;      // the stack sits on the client target (CLIENT layers under it)
uint32_t extraPlanes[2] = {0, 0};      // two more DMA planes besides plane (VIG) and secondPlane
bool extraPlanesQueried = false;
uint64_t pairFrames = 0, pairFailures = 0, pairRejects = 0, mixedFrames = 0;
void DropOverlayFb()
{
    for (uint32_t fb : overlayFbs) if (fb && drm >= 0) drmModeRmFB(drm, fb);
    overlayFbs.clear();
}
uint32_t mmWidth = 0, mmHeight = 0, nextLayer = 1;
drmModeModeInfo mode{};
std::vector<drmModeModeInfo> displayModes;
uint32_t selectedMode = 0, hardwareCrtcIndex = 0;
std::map<std::pair<uint32_t, std::string>, uint32_t> propertyIds;
std::map<uint32_t, Layer> layers;
Buffer client;
// Protected by mutex, together with the native power request and every commit.
// Late RS frames must never turn a successfully powered-off panel back on.
bool requestedPowerOn = true;
bool loggedOffSubmission = false;
IRect clientCrop{};
std::vector<IRect> clientDamage;
std::mutex vsyncMutex;
bool vsyncEnabled = false, quit = false, threadStarted = false;
uint64_t vsyncPeriod = 16666667ULL;
// Frames whose non-blocking commit found the previous one still pending (Submit).
uint64_t pipelineBusy = 0;
pthread_t vsyncThread;
VBlankCallback vsyncCallback = nullptr;
void *vsyncData = nullptr;
uint64_t modeGeneration = 0;
void Metric(const char *format, ...);
uint64_t Period() { return mode.vrefresh ? 1000000000ULL / mode.vrefresh : 16666667ULL; }
bool Device(uint32_t id) { return id == 0 && drm >= 0 && connector; }
void Log(const char *message) { Ace5Log("%s errno=%d", message, errno); }
int Active(bool &active)
{
    auto *props = drmModeObjectGetProperties(drm, crtc, DRM_MODE_OBJECT_CRTC);
    if (!props) return FAIL;
    bool found = false;
    for (uint32_t i = 0; i < props->count_props; ++i) {
        auto *p = drmModeGetProperty(drm, props->props[i]);
        if (p) {
            if (!strcmp(p->name, "ACTIVE")) { active = props->prop_values[i] != 0; found = true; }
            drmModeFreeProperty(p);
        }
    }
    drmModeFreeObjectProperties(props); return found ? OK : FAIL;
}
int Property(drmModeAtomicReqPtr request, uint32_t id, uint32_t type,
    const char *name, uint64_t value)
{
    auto key = std::make_pair(id, std::string(name));
    auto known = propertyIds.find(key);
    if (known != propertyIds.end()) return drmModeAtomicAddProperty(request, id, known->second, value);
    auto *props = drmModeObjectGetProperties(drm, id, type);
    if (!props) return FAIL;
    int result = FAIL;
    for (uint32_t i = 0; i < props->count_props; ++i) {
        auto *p = drmModeGetProperty(drm, props->props[i]);
        if (!p) continue;
        if (!strcmp(name, p->name)) {
            propertyIds[key] = p->prop_id;
            result = drmModeAtomicAddProperty(request, id, p->prop_id, value);
        }
        drmModeFreeProperty(p);
        if (result >= 0) break;
    }
    drmModeFreeObjectProperties(props);
    return result;
}
void CleanupDrm()
{
    directRelease.Reset(); preparedDirectLayer = 0; requireClientFrame = false; directReleaseUnavailable = false;
    preparedStack.clear(); preparedStackClient = false;
    planeRulesApplied = false; planeBlend[0] = {}; planeBlend[1] = {};
    if (drm >= 0) {
        if (currentFb) drmModeRmFB(drm, currentFb);
        DropOverlayFb();
        if (modeBlob) drmModeDestroyPropertyBlob(drm, modeBlob);
        close(drm);
    }
    drm = -1; connector = crtc = plane = secondPlane = modeBlob = currentFb = 0;
    extraPlanes[0] = extraPlanes[1] = 0; extraPlanesQueried = false;
    propertyIds.clear(); displayModes.clear(); selectedMode = 0;
}
int Initialize()
{
    if (Device(0)) return OK;
    drm = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (drm < 0) { Log("open card0 failed"); return FAIL; }
    if (drmSetClientCap(drm, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) ||
        drmSetClientCap(drm, DRM_CLIENT_CAP_ATOMIC, 1) || drmSetMaster(drm)) {
        Log("atomic/master failed"); CleanupDrm(); return FAIL;
    }
    auto *resources = drmModeGetResources(drm);
    if (!resources) { Log("resources failed"); CleanupDrm(); return FAIL; }
    uint32_t crtcIndex = 0;
    for (int i = 0; i < resources->count_connectors && !connector; ++i) {
        auto *c = drmModeGetConnector(drm, resources->connectors[i]);
        if (!c) continue;
        if (c->connection == DRM_MODE_CONNECTED && c->connector_type == DRM_MODE_CONNECTOR_DSI && c->count_modes) {
            mode = c->modes[0];
            for (int m = 0; m < c->count_modes; ++m)
                if (c->modes[m].type & DRM_MODE_TYPE_PREFERRED) { mode = c->modes[m]; break; }
            for (int m = 0; m < c->count_modes; ++m) {
                const auto &candidate = c->modes[m];
                if (candidate.hdisplay != mode.hdisplay || candidate.vdisplay != mode.vdisplay || !candidate.vrefresh) continue;
                if (!memcmp(&candidate, &mode, sizeof(mode))) selectedMode = displayModes.size();
                displayModes.push_back(candidate);
            }
            connector = c->connector_id; mmWidth = c->mmWidth; mmHeight = c->mmHeight;
            for (int e = 0; e < c->count_encoders && !crtc; ++e) {
                auto *encoder = drmModeGetEncoder(drm, c->encoders[e]);
                if (!encoder) continue;
                for (int k = 0; k < resources->count_crtcs; ++k)
                    if (encoder->possible_crtcs & (1U << k)) { crtc = resources->crtcs[k]; crtcIndex = k; break; }
                drmModeFreeEncoder(encoder);
            }
        }
        drmModeFreeConnector(c);
    }
    drmModeFreeResources(resources);
    auto *planes = drmModeGetPlaneResources(drm);
    if (planes) {
        for (uint32_t i = 0; i < planes->count_planes; ++i) {
            auto *p = drmModeGetPlane(drm, planes->planes[i]);
            if (!p) continue;
            bool primary = false, overlay = false, rgba = false;
            for (uint32_t j = 0; j < p->count_formats; ++j)
                if (p->formats[j] == DRM_FORMAT_ABGR8888) rgba = true;
            auto *props = drmModeObjectGetProperties(drm, p->plane_id, DRM_MODE_OBJECT_PLANE);
            if (props) {
                for (uint32_t j = 0; j < props->count_props; ++j) {
                    auto *prop = drmModeGetProperty(drm, props->props[j]);
                    if (prop) {
                        if (!strcmp(prop->name, "type")) {
                            primary = props->prop_values[j] == DRM_PLANE_TYPE_PRIMARY;
                            overlay = props->prop_values[j] == DRM_PLANE_TYPE_OVERLAY;
                        }
                        drmModeFreeProperty(prop);
                    }
                }
                drmModeFreeObjectProperties(props);
            }
            if (rgba && (p->possible_crtcs & (1U << crtcIndex))) {
                if (primary && !plane) plane = p->plane_id;
                if (overlay && !secondPlane) secondPlane = p->plane_id;
            }
            drmModeFreePlane(p);
        }
        drmModeFreePlaneResources(planes);
    }
    // asteroids: any single DSI panel; the left/right split across the two planes works for any even width.
    if (!connector || !crtc || !plane || !secondPlane || (mode.hdisplay & 1) || drmModeCreatePropertyBlob(drm, &mode, sizeof(mode), &modeBlob)) {
        Log("no usable display"); CleanupDrm(); return FAIL;
    }
    for (auto item : {std::make_pair(crtc,uint32_t(DRM_MODE_OBJECT_CRTC)), std::make_pair(connector,uint32_t(DRM_MODE_OBJECT_CONNECTOR))}) {
        auto *props=drmModeObjectGetProperties(drm,item.first,item.second);
        if (!props) continue;
        for (uint32_t i=0;i<props->count_props;i++) {
            auto*p=drmModeGetProperty(drm,props->props[i]);
            if (!p) continue;
            if (strstr(p->name,"core_") || strstr(p->name,"fence") || strstr(p->name,"sync") || strstr(p->name,"trigger") || strstr(p->name,"idle") || !strcmp(p->name,"LP"))
                Ace5Log("initial_property object=%u name=%s value=%llu", item.first,p->name,(unsigned long long)props->prop_values[i]);
            drmModeFreeProperty(p);
        }
        drmModeFreeObjectProperties(props);
    }
    hardwareCrtcIndex = crtcIndex;
    uint64_t monotonic = 0;
    if (drmGetCap(drm, DRM_CAP_TIMESTAMP_MONOTONIC, &monotonic) || !monotonic) {
        Log("hardware vsync requires monotonic kernel timestamps"); CleanupDrm(); return FAIL;
    }
    clientCrop = {0, 0, mode.hdisplay, mode.vdisplay};
    Ace5Log("discovered DSI=%u CRTC=%u planes=%u,%u %ux%u@%u mm=%ux%u",
        connector, crtc, plane, secondPlane, mode.hdisplay, mode.vdisplay, mode.vrefresh, mmWidth, mmHeight);
    return OK;
}
uint64_t MonotonicNs()
{
    timespec now{}; clock_gettime(CLOCK_MONOTONIC, &now);
    return uint64_t(now.tv_sec) * 1000000000ULL + now.tv_nsec;
}
void *VsyncLoop(void *)
{
    unsigned sequence = 0, errors = 0;
    uint64_t generation = 0, previous = 0, intervals = 0, sum = 0, minimum = 0, maximum = 0;
    uint64_t dispatchCount = 0, callbackSum = 0, callbackMax = 0, callbackSlow = 0;
    uint64_t wakeSum = 0, wakeMax = 0, skipped = 0;
    unsigned previousHardwareSequence = 0;
    bool hardwareSequenceKnown = false;
    for (;;) {
        bool enabled;
        {
            std::lock_guard<std::mutex> state(vsyncMutex);
            if (quit) break;
            enabled = vsyncEnabled;
        }
        if (!enabled) { previous = 0; hardwareSequenceKnown = false; usleep(5000); continue; }
        // Only the vblank worker waits here: never hold the commit mutex.
        // Timestamp is the kernel's actual scanout timestamp, not wake time.
        drmVBlank wait{};
        wait.request.type = static_cast<drmVBlankSeqType>(DRM_VBLANK_RELATIVE |
            (hardwareCrtcIndex << DRM_VBLANK_HIGH_CRTC_SHIFT));
        wait.request.sequence = 1;
        int rc;
        do { rc = drmWaitVBlank(drm, &wait); } while (rc < 0 && errno == EINTR);
        if (rc) {
            if (++errors <= 4) Ace5Log("hardware vsync wait failed errno=%d", errno);
            usleep(20000); continue;
        }
        errors = 0;
        uint64_t timestamp = uint64_t(wait.reply.tval_sec) * 1000000000ULL +
            uint64_t(wait.reply.tval_usec) * 1000ULL;
        VBlankCallback callback; void *data; uint64_t period, currentGeneration;
        {
            std::lock_guard<std::mutex> state(vsyncMutex);
            if (quit) break;
            callback = vsyncEnabled ? vsyncCallback : nullptr; data = vsyncData;
            period = vsyncPeriod; currentGeneration = modeGeneration;
        }
        // 按内核时间戳统计周期，切换后的首个间隔不参与统计
        if (generation != currentGeneration) {
            previous = intervals = sum = minimum = maximum = 0;
            generation = currentGeneration;
            dispatchCount = callbackSum = callbackMax = callbackSlow = 0;
            wakeSum = wakeMax = skipped = 0; hardwareSequenceKnown = false;
        }
        if (previous && timestamp > previous && timestamp - previous < 100000000ULL) {
            uint64_t delta = timestamp - previous;
            sum += delta; ++intervals;
            if (!minimum || delta < minimum) minimum = delta;
            if (delta > maximum) maximum = delta;
            if (intervals >= 240) {
                Metric("HARDWARE_VSYNC expected_ns=%llu samples=%llu avg_ns=%llu min_ns=%llu max_ns=%llu",
                    (unsigned long long)period, (unsigned long long)intervals,
                    (unsigned long long)(sum / intervals), (unsigned long long)minimum,
                    (unsigned long long)maximum);
                intervals = sum = minimum = maximum = 0;
            }
        }
        previous = callback ? timestamp : 0;
        if (callback) {
            // 分别统计内核唤醒延迟与回调耗时，不改变提交时序
            uint64_t start = MonotonicNs();
            uint64_t wake = start > timestamp ? start - timestamp : 0;
            callback(++sequence, timestamp, data);
            uint64_t elapsed = MonotonicNs() - start;
            if (hardwareSequenceKnown) {
                unsigned delta = wait.reply.sequence - previousHardwareSequence;
                if (delta > 1 && delta < 1000) skipped += delta - 1;
            }
            previousHardwareSequence = wait.reply.sequence; hardwareSequenceKnown = true;
            ++dispatchCount; callbackSum += elapsed; wakeSum += wake;
            if (elapsed > callbackMax) callbackMax = elapsed;
            if (wake > wakeMax) wakeMax = wake;
            if (elapsed >= period) ++callbackSlow;
            if (dispatchCount >= 240) {
                Metric("VSYNC_DISPATCH period_ns=%llu callbacks=%llu callback_avg_us=%llu callback_max_us=%llu wake_avg_us=%llu wake_max_us=%llu skipped=%llu callback_over_period=%llu",
                    (unsigned long long)period, (unsigned long long)dispatchCount,
                    (unsigned long long)(callbackSum / dispatchCount / 1000),
                    (unsigned long long)(callbackMax / 1000),
                    (unsigned long long)(wakeSum / dispatchCount / 1000),
                    (unsigned long long)(wakeMax / 1000), (unsigned long long)skipped,
                    (unsigned long long)callbackSlow);
                dispatchCount = callbackSum = callbackMax = callbackSlow = 0;
                wakeSum = wakeMax = skipped = 0;
            }
        } else hardwareSequenceKnown = false;
    }
    return nullptr;
}
uint32_t Format(int format)
{
    switch (format) {
        case V::PIXEL_FMT_RGBA_8888: return DRM_FORMAT_ABGR8888;
        case V::PIXEL_FMT_RGBX_8888: return DRM_FORMAT_XBGR8888;
        case V::PIXEL_FMT_BGRA_8888: return DRM_FORMAT_ARGB8888;
        case V::PIXEL_FMT_BGRX_8888: return DRM_FORMAT_XRGB8888;
        case V::PIXEL_FMT_RGB_565: return DRM_FORMAT_RGB565;
        default: return 0;
    }
}
bool Linear(const BufferHandle &b)
{
    int bpp = b.format == V::PIXEL_FMT_RGB_565 ? 2 : 4;
    return Format(b.format) && b.fd >= 0 && !b.reserveFds && !b.reserveInts &&
        !(b.usage & (1ULL << 11)) && b.width > 0 && b.height > 0 &&
        b.width <= 16384 && b.height <= 16384 && int64_t(b.stride) >= int64_t(b.width) * bpp &&
        b.size > 0 && int64_t(b.stride) * b.height <= b.size;
}
// Linear 8-bit NV12 as our allocator and the container's converter lay it out (buffer_vdi.cpp, gralloc_priv.cpp): Y,
// then interleaved CbCr from stride * height, one pitch for both.
bool Nv12(const BufferHandle &b)
{
    return b.format == V::PIXEL_FMT_YCBCR_420_SP && b.fd >= 0 && !b.reserveFds && !b.reserveInts &&
        !(b.usage & (1ULL << 11)) && b.width > 0 && b.height > 0 && !((b.width | b.height) & 1) &&
        b.width <= 4096 && b.height <= 4096 && b.stride >= b.width && b.size > 0 &&
        int64_t(b.stride) * b.height * 3 / 2 <= b.size;
}
// A handle as it arrives (reserve ints readable): linear, or our allocator's UBWC (same fixed fields, its pitch).
bool Scannable(const BufferHandle &b)
{
    const uint64_t modifier = HandleModifier(b);
    if (modifier == DRM_FORMAT_MOD_INVALID) return false;
    BufferHandle fixed = b; fixed.reserveInts = 0;
    return Linear(fixed);
}
// UBWC refused by the display: log it, and leave a marker the allocator reads (/data/asteroids/ubwc, prep makes it
// writable by composer_host and render_service): it then hands out linear screen buffers (gaps L15).
void UbwcFailed(const char *what)
{
    static bool marked = false;
    Ace5Log("UBWC_FALLBACK composer: %s errno=%d: new screen buffers will be linear", what, errno);
    if (marked) return;
    marked = true;
    int f = open("/data/asteroids/ubwc/failed-composer", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (f >= 0) { dprintf(f, "%s errno=%d\n", what, errno); close(f); }
}
// The framebuffer for a buffer as the allocator laid it out (linear, or UBWC with its modifier).
int AddFb(const Buffer &buffer, uint32_t handle, uint32_t *fb)
{
    const auto &b = buffer.value;
    if (buffer.modifier == DRM_FORMAT_MOD_INVALID) { errno = EINVAL; return -1; }  // reserve ints that aren't ours
    uint32_t handles[4]{handle}, pitches[4]{uint32_t(b.stride)}, offsets[4]{};
    if (Nv12(b)) {
        handles[1] = handle; pitches[1] = pitches[0]; offsets[1] = uint32_t(b.stride) * uint32_t(b.height);
        return drmModeAddFB2(drm, b.width, b.height, DRM_FORMAT_NV12, handles, pitches, offsets, fb, 0);
    }
    if (buffer.modifier == DRM_FORMAT_MOD_LINEAR)
        return drmModeAddFB2(drm, b.width, b.height, Format(b.format), handles, pitches, offsets, fb, 0);
    uint64_t modifiers[4]{buffer.modifier};
    int rc = drmModeAddFB2WithModifiers(drm, b.width, b.height, Format(b.format), handles, pitches, offsets, modifiers,
        fb, DRM_MODE_FB_MODIFIERS);
    if (rc) UbwcFailed("AddFB2 with DRM_FORMAT_MOD_QCOM_COMPRESSED refused");
    return rc;
}
void Metric(const char *format, ...)
{
    int saved = errno;
    FILE *file = fopen("/data/local/tmp/sheng-composer-metrics.txt", "ae");
    if (file) {
        fprintf(file, "t_ns=%llu ", (unsigned long long)MonotonicNs());
        va_list args; va_start(args, format); vfprintf(file, format, args); va_end(args);
        fputc('\n', file); fclose(file);
    }
    errno = saved;
}
// 保存原有混合属性，直扫与客户端回退分别使用不透明和原值
bool PlaneBlendProperties(drmModeAtomicReqPtr request, unsigned half, bool opaque)
{
    uint32_t target = half ? secondPlane : plane;
    auto &rules = planeBlend[half];
    if (rules.id != target) { rules = {}; rules.id = target; }
    if (!rules.queried) {
        auto *props = drmModeObjectGetProperties(drm, target, DRM_MODE_OBJECT_PLANE);
        if (!props) return false;
        bool blend = false, alpha = false;
        for (uint32_t i = 0; i < props->count_props; ++i) {
            auto *p = drmModeGetProperty(drm, props->props[i]);
            if (!p) continue;
            if (!strcmp(p->name, "blend_op")) {
                for (int e = 0; e < p->count_enums; ++e)
                    if (!strcmp(p->enums[e].name, "opaque") && p->enums[e].value == 1) blend = true;
                rules.oldBlend = props->prop_values[i];
            } else if (!strcmp(p->name, "alpha") && (p->flags & DRM_MODE_PROP_RANGE) &&
                p->count_values >= 2 && !p->values[0] && p->values[1] > 0 && p->values[1] <= 65535) {
                rules.oldAlpha = props->prop_values[i]; rules.opaqueAlpha = p->values[1]; alpha = true;
            }
            drmModeFreeProperty(p);
        }
        drmModeFreeObjectProperties(props);
        rules.queried = true; rules.valid = blend && alpha;
    }
    if (!rules.valid) return false;
    bool blend = Property(request, target, DRM_MODE_OBJECT_PLANE, "blend_op",
        opaque ? 1 : rules.oldBlend) >= 0;
    bool alpha = Property(request, target, DRM_MODE_OBJECT_PLANE, "alpha",
        opaque ? rules.opaqueAlpha : rules.oldAlpha) >= 0;
    return blend && alpha;
}
// 为当前模式构造双半屏属性，测试请求不申请呈现 fence
bool ScanoutProperties(drmModeAtomicReqPtr request, uint32_t fb,
    const IRect &crop, uint64_t *retireFence, uint64_t *releaseFence = nullptr, bool opaque = false)
{
    bool valid = true;
#define PROP(object, type, name, value) valid &= Property(request, object, type, name, value) >= 0
    PROP(connector, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", crtc);
    PROP(crtc, DRM_MODE_OBJECT_CRTC, "MODE_ID", modeBlob);
    PROP(crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE", 1);
    if (retireFence) PROP(connector, DRM_MODE_OBJECT_CONNECTOR, "RETIRE_FENCE",
        reinterpret_cast<uintptr_t>(retireFence));
    // 层释放使用 CRTC 原生 fence，不复用连接器呈现 fence
    if (releaseFence) PROP(crtc, DRM_MODE_OBJECT_CRTC, "output_fence",
        reinterpret_cast<uintptr_t>(releaseFence));
    // asteroids: a single-DSI panel (1080 wide) is scanned out by one plane; the left/right split is only for panels
    // wider than one plane can drive (sheng's dual-DSI 3048). Splitting on a single DSI squeezes the image.
    const bool split = mode.hdisplay > 2048;
    if (!split) {
        PROP(secondPlane, DRM_MODE_OBJECT_PLANE, "FB_ID", 0);
        PROP(secondPlane, DRM_MODE_OBJECT_PLANE, "CRTC_ID", 0);
    }
    // OVERLAY_STAGE2: the stack's extra planes off whenever a single plane scans out.
    for (uint32_t extra : extraPlanes)
        if (extra) { PROP(extra, DRM_MODE_OBJECT_PLANE, "FB_ID", 0); PROP(extra, DRM_MODE_OBJECT_PLANE, "CRTC_ID", 0); }
    // Partition the source exactly; no gap or duplicated column at the seam.
    const int leftSourceWidth = split ? crop.w / 2 : crop.w;
    for (unsigned half = 0; half < (split ? 2u : 1u); ++half) {
        const uint32_t target = half ? secondPlane : plane;
        const int sourceX = crop.x + (half ? leftSourceWidth : 0);
        const int sourceWidth = half ? crop.w - leftSourceWidth : leftSourceWidth;
        const uint32_t outputWidth = split ? mode.hdisplay / 2 : mode.hdisplay;
        PROP(target, DRM_MODE_OBJECT_PLANE, "FB_ID", fb);
        PROP(target, DRM_MODE_OBJECT_PLANE, "CRTC_ID", crtc);
        PROP(target, DRM_MODE_OBJECT_PLANE, "SRC_X", uint64_t(sourceX) << 16);
        PROP(target, DRM_MODE_OBJECT_PLANE, "SRC_Y", uint64_t(crop.y) << 16);
        PROP(target, DRM_MODE_OBJECT_PLANE, "SRC_W", uint64_t(sourceWidth) << 16);
        PROP(target, DRM_MODE_OBJECT_PLANE, "SRC_H", uint64_t(crop.h) << 16);
        PROP(target, DRM_MODE_OBJECT_PLANE, "CRTC_X", half * outputWidth);
        PROP(target, DRM_MODE_OBJECT_PLANE, "CRTC_Y", 0);
        PROP(target, DRM_MODE_OBJECT_PLANE, "CRTC_W", outputWidth);
        PROP(target, DRM_MODE_OBJECT_PLANE, "CRTC_H", mode.vdisplay);
        PROP(target, DRM_MODE_OBJECT_PLANE, "color_fill", 0);
        if (opaque || planeRulesApplied) valid &= PlaneBlendProperties(request, half, opaque);
    }
#undef PROP
    return valid;
}
struct LayerTestResult {
    int result = UNSUPPORTED, error = 0, cleanup = 0;
    const char *stage = "candidate";
};
int singleLayerCleanupError = 0;
bool FullScreen(const IRect &rect)
{
    return !rect.x && !rect.y && rect.w == mode.hdisplay && rect.h == mode.vdisplay;
}
// 仅检查不透明单层及当前保存的旋转状态
const char *SingleLayerReason(const Layer &layer)
{
    const auto &b = layer.buffer.value;
    if (!requestedPowerOn) return "power_off";
    if (layer.composition != V::COMPOSITION_DEVICE) return "composition";
    if (!plane || !secondPlane || plane == secondPlane || (mode.hdisplay & 1)) return "planes";
    if (!Linear(b) || layer.buffer.modifier == DRM_FORMAT_MOD_INVALID) return "layout";
    if (b.width != mode.hdisplay || b.height != mode.vdisplay) return "buffer_size";
    if (!FullScreen(layer.region) || !FullScreen(layer.crop)) return "rect";
    if (layer.visible.size() != 1 || !FullScreen(layer.visible[0])) return "visible";
    if (layer.transform != V::ROTATE_NONE) return "transform";
    if (layer.mask != V::LAYER_NORAML) return "mask";
    if (layer.alpha.enPixelAlpha || (layer.alpha.enGlobalAlpha && layer.alpha.gAlpha != 255))
        return "alpha";
    if (layer.blend != V::BLEND_NONE && layer.blend != V::BLEND_SRC &&
        layer.blend != V::BLEND_SRCOVER) return "blend";
    return nullptr;
}
// 临时导入候选缓冲区，仅验证双半屏原子请求
LayerTestResult TestSingleLayer(const Layer &layer)
{
    const auto &b = layer.buffer.value;
    uint32_t handle = 0, fb = 0;
    if (drmPrimeFDToHandle(drm, b.fd, &handle)) return {FAIL, errno, 0, "import"};
    int rc = AddFb(layer.buffer, handle, &fb);
    int error = errno;
    drm_gem_close closeHandle{handle, 0};
    int cleanup = ioctl(drm, DRM_IOCTL_GEM_CLOSE, &closeHandle) ? errno : 0;
    if (rc) return {FAIL, error, cleanup, "framebuffer"};
    if (cleanup) {
        error = cleanup;
        drmModeRmFB(drm, fb);
        return {FAIL, error, cleanup, "gem_close"};
    }
    auto *request = drmModeAtomicAlloc();
    if (!request) {
        error = errno;
        if (drmModeRmFB(drm, fb) && !cleanup) cleanup = errno;
        return {FAIL, error, cleanup, "request"};
    }
    bool valid = ScanoutProperties(request, fb, layer.crop, nullptr, nullptr, true);
    rc = valid ? drmModeAtomicCommit(drm, request,
        DRM_MODE_ATOMIC_ALLOW_MODESET | DRM_MODE_ATOMIC_TEST_ONLY, nullptr) : FAIL;
    error = errno;
    drmModeAtomicFree(request);
    if (drmModeRmFB(drm, fb) && !cleanup) cleanup = errno;
    return {rc || cleanup ? FAIL : OK, rc ? error : 0, cleanup, valid ? "test_only" : "properties"};
}
// 零为原路径，一为影子测试，二为受限单层直扫
int ReadScanoutPolicy()
{
#ifdef ACE5_DIRECT_TEST
    if (scanoutPolicyOverride >= 0) return scanoutPolicyOverride;
#endif
    int fd = open("/dev/sheng-display-route-mode",
        O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    // 控制文件缺失时使用构建默认，其他打开失败保持原路径
    if (fd < 0) {
#if SHENG_DEFAULT_DISPLAY_ROUTE == 2
        return errno == ENOENT ? 2 : 0;
#else
        return 0;
#endif
    }
    char enabled = 0;
    // 固定控制文件仅取首字符，允许常规换行及原有文件权限
    int result = read(fd, &enabled, 1) == 1 && enabled >= '0' && enabled <= '2' ? enabled - '0' : 0;
    close(fd); return result;
}
// 在持锁的准备与提交入口刷新策略，不丢弃已提交的释放 fence
void RefreshScanoutPolicy(uint64_t now)
{
    if (policyReadTime && (now < policyReadTime || now - policyReadTime < 2000000000ULL)) return;
    policyReadTime = now;
    int saved = errno;
    int policy = ReadScanoutPolicy();
    if (policy != scanoutPolicy) {
        Metric("SCANOUT_POLICY previous=%d requested=%d", scanoutPolicy, policy);
        scanoutPolicy = policy;
    }
    errno = saved;
}
// 仅显式影子模式执行周期性诊断，不干扰正式直扫
void RecordSingleLayerDiagnostic(uint64_t now)
{
    static uint64_t last = 0;
    if (last && (now < last || now - last < 2000000000ULL)) return;
    last = now;
    int saved = errno;
    RefreshScanoutPolicy(now);
    if (scanoutPolicy != 1) { errno = saved; return; }
    if (layers.size() != 1) {
        Metric("LAYER_TEST count=%zu stage=layer_count result=%d", layers.size(), UNSUPPORTED);
        errno = saved; return;
    }
    const auto &entry = *layers.begin();
    const auto &layer = entry.second;
    const auto &b = layer.buffer.value;
    const char *reason = SingleLayerReason(layer);
    LayerTestResult result;
    if (reason) result.stage = reason;
    else if (singleLayerCleanupError) result = {FAIL, singleLayerCleanupError, 0, "cleanup_latched"};
    else {
        result = TestSingleLayer(layer);
        // 清理失败后停止分配测试资源，保留元数据诊断
        if (result.cleanup) singleLayerCleanupError = result.cleanup;
    }
    Metric("LAYER_TEST count=1 id=%u stage=%s result=%d error=%d cleanup_error=%d latched_error=%d "
        "transform=%d format=%d width=%d height=%d stride=%d size=%lld usage=%llu "
        "reserve_fds=%u reserve_ints=%u region=%d,%d,%d,%d crop=%d,%d,%d,%d "
        "visible=%zu global_alpha=%d pixel_alpha=%d alpha=%u premulti=%d blend=%d mask=%d "
        "composition=%d acquire_fence=%d client_fb=%u mode_id=%u policy=%d prepared_layer=%u "
        "direct_frames=%llu direct_failures=%llu applied_error=%d",
        entry.first, result.stage, result.result, result.error, result.cleanup, singleLayerCleanupError,
        int(layer.transform), b.format, b.width, b.height, b.stride, (long long)b.size,
        (unsigned long long)b.usage, b.reserveFds, b.reserveInts,
        layer.region.x, layer.region.y, layer.region.w, layer.region.h,
        layer.crop.x, layer.crop.y, layer.crop.w, layer.crop.h, layer.visible.size(),
        int(layer.alpha.enGlobalAlpha), int(layer.alpha.enPixelAlpha), unsigned(layer.alpha.gAlpha),
        int(layer.premulti), int(layer.blend), int(layer.mask), int(layer.composition),
        layer.buffer.fence >= 0, currentFb, selectedMode, scanoutPolicy, preparedDirectLayer,
        (unsigned long long)directFrames, (unsigned long long)directFailures, int(directAppliedError));
    errno = saved;
}
struct FenceObservation {
    enum State { MISSING, READY, PENDING, ERROR, COUNT } state = MISSING;
    uint64_t duration = 0;
};
// 零超时查询只观察 fence，不等待或转移所有权
FenceObservation ObserveFence(int fd)
{
    if (fd < 0) return {};
    int saved = errno;
    uint64_t begin = MonotonicNs();
    pollfd descriptor{fd, POLLIN, 0};
    int result = poll(&descriptor, 1, 0);
    uint64_t end = MonotonicNs();
    errno = saved;
    FenceObservation observation;
    if (end >= begin) observation.duration = end - begin;
    if (result < 0 || (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)))
        observation.state = FenceObservation::ERROR;
    else if (result > 0 && (descriptor.revents & POLLIN))
        observation.state = FenceObservation::READY;
    else if (!result)
        observation.state = FenceObservation::PENDING;
    else observation.state = FenceObservation::ERROR;
    return observation;
}
// Aggregate only: avoid per-frame logging changing the pacing being measured.
struct SubmitMetrics {
    uint64_t begin = 0, frames = 0, sum[5]{}, maximum = 0, slow = 0;
    uint64_t last = 0, gaps[8]{};
    uint64_t lastEntry = 0, lastReturn = 0;
    bool continuous = false, routeKnown = false, directRoute = false;
    // 路径切换先记录未满统计桶，再断开跨路径间隔
    void StartRoute(bool direct)
    {
        if (routeKnown && directRoute != direct) {
            Metric("SUBMIT_ROUTE previous=%s next=%s partial_frames=%llu begin_ns=%llu last_ns=%llu atomic_total=%llu atomic_end_ns=%llu",
                directRoute ? "DIRECT" : "CLIENT", direct ? "DIRECT" : "CLIENT",
                (unsigned long long)frames, (unsigned long long)begin, (unsigned long long)last,
                (unsigned long long)frameAtomicTotal, (unsigned long long)frameAtomicEnd);
            *this = {};
        }
        routeKnown = true; directRoute = direct;
    }
    uint64_t pairs = 0, entrySum = 0, entryMin = 0, entryMax = 0;
    uint64_t outsideSum = 0, outsideMax = 0, breaks = 0;
    uint64_t serviceSum = 0, serviceMax = 0, clockErrors = 0;
    uint64_t fenceStates[FenceObservation::COUNT]{}, probeSum = 0, probeMax = 0;
    // 分别记录入口节奏、提交耗时与两次调用之间的空隙
    void Record(const uint64_t (&t)[6], bool previous,
        const FenceObservation &fence) {
        if (previous && lastEntry && lastReturn >= lastEntry && t[0] >= lastReturn) {
            uint64_t interval = t[0] - lastEntry, outside = t[0] - lastReturn;
            uint64_t service = lastReturn - lastEntry;
            ++pairs; entrySum += interval; outsideSum += outside;
            serviceSum += service;
            if (!entryMin || interval < entryMin) entryMin = interval;
            if (interval > entryMax) entryMax = interval;
            if (outside > outsideMax) outsideMax = outside;
            if (service > serviceMax) serviceMax = service;
        } else {
            ++breaks;
            if (previous) ++clockErrors;
        }
        lastEntry = t[0];
        ++fenceStates[fence.state]; probeSum += fence.duration;
        if (fence.duration > probeMax) probeMax = fence.duration;
        if (last) {
            uint64_t gap = t[5] - last;
            const uint64_t limits[] = {8000000,12000000,17000000,25000000,34000000,50000000,100000000};
            unsigned bin = 0; while (bin < 7 && gap > limits[bin]) ++bin;
            ++gaps[bin];
        }
        last = t[5];
        if (!begin) begin = t[0];
        ++frames;
        for (int i=0;i<5;++i) sum[i] += t[i+1]-t[i];
        uint64_t total=t[5]-t[0];
        if (total>maximum) maximum=total;
        if (total>25000000ULL) ++slow;
        if (t[5]-begin < 2000000000ULL) return;
        // asteroids: route, EBUSY retries (a commit queued behind the previous one, then blocking) and direct-scanout
        // failures (each falls back to client composition: a GPU redraw per frame) since start; scripts/health.sh.
        Ace5Log("submit frames=%llu span_ms=%llu avg_us fence=%llu import=%llu props=%llu commit=%llu cleanup=%llu max_us=%llu over25ms=%llu "
            "route=%s busy_total=%llu direct_failures=%llu",
            (unsigned long long)frames, (unsigned long long)((t[5]-begin)/1000000),
            (unsigned long long)(sum[0]/frames/1000), (unsigned long long)(sum[1]/frames/1000),
            (unsigned long long)(sum[2]/frames/1000), (unsigned long long)(sum[3]/frames/1000),
            (unsigned long long)(sum[4]/frames/1000), (unsigned long long)(maximum/1000),
            (unsigned long long)slow, directRoute ? "DIRECT" : "CLIENT", (unsigned long long)pipelineBusy,
            (unsigned long long)directFailures);
        Metric("submit frames=%llu span_ms=%llu avg_us fence=%llu import=%llu props=%llu commit=%llu cleanup=%llu max_us=%llu over25ms=%llu busy_total=%llu",
            (unsigned long long)frames, (unsigned long long)((t[5]-begin)/1000000),
            (unsigned long long)(sum[0]/frames/1000), (unsigned long long)(sum[1]/frames/1000),
            (unsigned long long)(sum[2]/frames/1000), (unsigned long long)(sum[3]/frames/1000),
            (unsigned long long)(sum[4]/frames/1000), (unsigned long long)(maximum/1000),
            (unsigned long long)slow, (unsigned long long)pipelineBusy);
        Metric("FRAME_GAPS bins_ms=le8,le12,le17,le25,le34,le50,le100,gt100 counts=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu",
            (unsigned long long)gaps[0],(unsigned long long)gaps[1],(unsigned long long)gaps[2],(unsigned long long)gaps[3],
            (unsigned long long)gaps[4],(unsigned long long)gaps[5],(unsigned long long)gaps[6],(unsigned long long)gaps[7]);
        uint64_t probes = frames - fenceStates[FenceObservation::MISSING];
        Metric("SUBMIT_PACING frames=%llu pairs=%llu entry_avg_us=%llu entry_min_us=%llu entry_max_us=%llu "
            "previous_service_avg_us=%llu previous_service_max_us=%llu outside_avg_us=%llu outside_max_us=%llu "
            "chain_breaks=%llu clock_errors=%llu fence_missing=%llu fence_ready=%llu fence_pending=%llu fence_error=%llu "
            "probe_samples=%llu probe_avg_ns=%llu probe_max_ns=%llu route=%s atomic_total=%llu atomic_end_ns=%llu",
            (unsigned long long)frames, (unsigned long long)pairs,
            (unsigned long long)(pairs ? entrySum / pairs / 1000 : 0),
            (unsigned long long)(entryMin / 1000), (unsigned long long)(entryMax / 1000),
            (unsigned long long)(pairs ? serviceSum / pairs / 1000 : 0),
            (unsigned long long)(serviceMax / 1000),
            (unsigned long long)(pairs ? outsideSum / pairs / 1000 : 0),
            (unsigned long long)(outsideMax / 1000),
            (unsigned long long)breaks, (unsigned long long)clockErrors,
            (unsigned long long)fenceStates[FenceObservation::MISSING],
            (unsigned long long)fenceStates[FenceObservation::READY],
            (unsigned long long)fenceStates[FenceObservation::PENDING],
            (unsigned long long)fenceStates[FenceObservation::ERROR],
            (unsigned long long)probes,
            (unsigned long long)(probes ? probeSum / probes : 0), (unsigned long long)probeMax,
            directRoute ? "DIRECT" : "CLIENT", (unsigned long long)frameAtomicTotal,
            (unsigned long long)frameAtomicEnd);
        RecordSingleLayerDiagnostic(t[5]);
        uint64_t previousLast = last, previousEntry = lastEntry, previousReturn = lastReturn;
        bool previousRoute = directRoute;
        *this = {};
        last = previousLast; lastEntry = previousEntry; lastReturn = previousReturn;
        routeKnown = true; directRoute = previousRoute;
    }
} submitMetrics;
int Submit(bool testOnly, int32_t *presentFence = nullptr)
{
    if (presentFence) *presentFence = -1;
    if (!testOnly && !requestedPowerOn) {
        if (!loggedOffSubmission) {
            Ace5Log("POWER_OFF_LATCH suppressed late frame without DRM commit");
            loggedOffSubmission = true;
        }
        submitMetrics.continuous = false;
        return OK;
    }
    // 只统计实际提交路径，关屏空返回不建立新统计桶
    if (!testOnly) submitMetrics.StartRoute(false);
    bool previous = submitMetrics.continuous;
    submitMetrics.continuous = false;
    uint64_t timing[6]{MonotonicNs()};
    const auto &b = client.value;
    if (!Linear(b)) return INVALID;
    if (clientCrop.w < 2 || int64_t(clientCrop.x) + clientCrop.w > b.width ||
        int64_t(clientCrop.y) + clientCrop.h > b.height) return INVALID;
    // asteroids: a frame (one that returns a present fence) is committed without blocking, and the kernel waits for
    // its rendering (the plane's input fence). Blocking for the GPU and then for the next vblank here held
    // render_service's frame for 6-10 ms, so the 120 Hz panel got about 60 frames. render_service releases the
    // previous client buffer on this frame's present fence, so it is not drawn into while still scanned out.
    // Power-on and test commits still block.
    const bool pipelined = !testOnly && presentFence;
    if (client.fence >= 0 && !pipelined) {
        pollfd p{client.fence, POLLIN, 0}; int rc;
        do { rc = poll(&p, 1, 1000); } while (rc < 0 && errno == EINTR);
        if (rc <= 0 || !(p.revents & POLLIN)) return FAIL;
    }
    timing[1] = MonotonicNs();
    uint32_t handle = 0, fb = 0;
    if (drmPrimeFDToHandle(drm, b.fd, &handle)) { Log("prime import failed"); return FAIL; }
    int rc = AddFb(client, handle, &fb);
    drm_gem_close closeHandle{handle, 0}; ioctl(drm, DRM_IOCTL_GEM_CLOSE, &closeHandle);
    if (rc) { Log("AddFB2 failed"); return FAIL; }
    auto *request = drmModeAtomicAlloc();
    if (!request) { drmModeRmFB(drm, fb); return FAIL; }
    timing[2] = MonotonicNs();
    uint64_t retireFence = UINT64_MAX;
    bool valid = ScanoutProperties(request, fb, clientCrop, testOnly ? nullptr : &retireFence);
    // SDE waits on its own "input_fence" plane property; IN_FENCE_FD is the generic one.
    if (pipelined && client.fence >= 0 &&
        Property(request, plane, DRM_MODE_OBJECT_PLANE, "input_fence", client.fence) < 0 &&
        Property(request, plane, DRM_MODE_OBJECT_PLANE, "IN_FENCE_FD", client.fence) < 0) valid = false;
    timing[3] = MonotonicNs();
    rc = valid ? drmModeAtomicCommit(drm, request, DRM_MODE_ATOMIC_ALLOW_MODESET |
        (testOnly ? DRM_MODE_ATOMIC_TEST_ONLY : 0) | (pipelined ? DRM_MODE_ATOMIC_NONBLOCK : 0), nullptr) : -1;
    // The previous frame's commit still pending: queue behind it.
    if (rc && pipelined && errno == EBUSY) {
        ++pipelineBusy;
        if (retireFence <= INT_MAX) close(int(retireFence));
        retireFence = UINT64_MAX;
        rc = drmModeAtomicCommit(drm, request, DRM_MODE_ATOMIC_ALLOW_MODESET, nullptr);
    }
    timing[4] = MonotonicNs();
    if (!rc && !testOnly) { ++frameAtomicTotal; frameAtomicEnd = timing[4]; }
    drmModeAtomicFree(request);
    // 失败提交也可能已创建 fence，未移交的描述符由作用域释放
    OwnedFence present(retireFence <= INT_MAX ? int(retireFence) : -1);
    if (present.fd >= 0) fcntl(present.fd, F_SETFD, FD_CLOEXEC);
    if (rc || testOnly) drmModeRmFB(drm, fb);
    else { if (currentFb) drmModeRmFB(drm, currentFb); currentFb = fb; DropOverlayFb(); }
    timing[5] = MonotonicNs();
    FenceObservation observation;
    if (!rc && !testOnly) observation = ObserveFence(present.fd);
    if (!rc && !testOnly && presentFence) {
        *presentFence = present.Take();
        static bool reported = false;
        if (!reported) {
            Metric("PRESENT_FENCE first_fd=%d blocking_commit=0", *presentFence);
            reported = true;
        }
    }
    if (!rc && !testOnly) {
        planeRulesApplied = false; directReleaseUnavailable = false;
        submitMetrics.Record(timing, previous, observation);
        // 返回时间在聚合日志之后采样，避免将日志开销计入外部空隙
        int savedErrno = errno;
        submitMetrics.lastReturn = MonotonicNs();
        errno = savedErrno;
        submitMetrics.continuous = true;
    }
    if (rc) Log("atomic commit failed");
    return rc == 0 ? OK : FAIL;
}
// 直扫复用原层缓冲区，分别保留原生呈现与层释放 fence
int SubmitDirect(uint32_t layerId, const Layer &layer, int32_t &presentFence)
{
    submitMetrics.StartRoute(true);
    bool previous = submitMetrics.continuous;
    submitMetrics.continuous = false;
    presentFence = -1;
    uint64_t timing[6]{MonotonicNs()};
    const auto &b = layer.buffer.value;
    // asteroids: like the client path, the commit doesn't block: the kernel waits for the layer's rendering (its
    // acquire fence as the plane's input fence) and for the vblank. Polling the fence here and then committing
    // blocking held render_service's composer thread for the GPU and the flip, 8.3 ms per frame at the median and
    // 16 ms at p90 (two IPC calls of ~4 ms each), which is the whole 120 Hz frame budget.
    timing[1] = MonotonicNs();
    uint32_t handle = 0, fb = 0;
    if (drmPrimeFDToHandle(drm, b.fd, &handle)) return FAIL;
    int rc = AddFb(layer.buffer, handle, &fb);
    int error = errno;
    drm_gem_close closeHandle{handle, 0};
    int cleanup = ioctl(drm, DRM_IOCTL_GEM_CLOSE, &closeHandle) ? errno : 0;
    if (rc || cleanup) {
        if (!rc && drmModeRmFB(drm, fb) && !cleanup) cleanup = errno;
        if (cleanup) singleLayerCleanupError = cleanup;
        errno = rc ? error : cleanup; return FAIL;
    }
    auto *request = drmModeAtomicAlloc();
    if (!request) {
        error = errno;
        if (drmModeRmFB(drm, fb)) singleLayerCleanupError = errno;
        errno = error; return FAIL;
    }
    timing[2] = MonotonicNs();
    uint64_t presentSlot = UINT64_MAX, releaseSlot = UINT64_MAX;
    bool valid = ScanoutProperties(request, fb, layer.crop, &presentSlot, &releaseSlot, true);
    // SDE waits on its own "input_fence" plane property; IN_FENCE_FD is the generic one.
    if (layer.buffer.fence >= 0 &&
        Property(request, plane, DRM_MODE_OBJECT_PLANE, "input_fence", layer.buffer.fence) < 0 &&
        Property(request, plane, DRM_MODE_OBJECT_PLANE, "IN_FENCE_FD", layer.buffer.fence) < 0) valid = false;
    timing[3] = MonotonicNs();
    rc = valid ? drmModeAtomicCommit(drm, request, DRM_MODE_ATOMIC_ALLOW_MODESET | DRM_MODE_ATOMIC_NONBLOCK, nullptr) : FAIL;
    // The previous frame's commit still pending: queue behind it (counted, in the submit log as busy_total).
    if (rc && valid && errno == EBUSY) {
        ++pipelineBusy;
        for (uint64_t *slot : {&presentSlot, &releaseSlot})
            if (*slot <= INT_MAX) { close(int(*slot)); *slot = UINT64_MAX; }
        rc = drmModeAtomicCommit(drm, request, DRM_MODE_ATOMIC_ALLOW_MODESET, nullptr);
    }
    error = errno;
    timing[4] = MonotonicNs();
    if (!rc) { ++frameAtomicTotal; frameAtomicEnd = timing[4]; }
    drmModeAtomicFree(request);
    OwnedFence present(presentSlot <= INT_MAX ? int(presentSlot) : -1);
    OwnedFence release(releaseSlot <= INT_MAX ? int(releaseSlot) : -1);
    if (present.fd >= 0) fcntl(present.fd, F_SETFD, FD_CLOEXEC);
    if (release.fd >= 0) fcntl(release.fd, F_SETFD, FD_CLOEXEC);
    if (rc) {
        if (drmModeRmFB(drm, fb)) singleLayerCleanupError = errno;
        errno = error; return FAIL;
    }
    // 已应用的提交必须保留新 framebuffer，不能按提交失败回收
    if (currentFb && drmModeRmFB(drm, currentFb)) singleLayerCleanupError = errno;
    currentFb = fb; planeRulesApplied = true; DropOverlayFb();
    timing[5] = MonotonicNs();
    if (release.fd < 0) {
        directAppliedError = true; directReleaseUnavailable = true; directRelease.Reset();
        Metric("DIRECT_APPLIED_ERROR layer=%u framebuffer=%u release_slot=%llu present_slot=%llu atomic_total=%llu atomic_end_ns=%llu",
            layerId, fb, (unsigned long long)releaseSlot, (unsigned long long)presentSlot,
            (unsigned long long)frameAtomicTotal, (unsigned long long)frameAtomicEnd);
        return FAIL;
    }
    // asteroids (gaps L19): the layer's release fence is this commit's retire (present) fence, which signals when
    // this frame is on screen, i.e. when the previous frame's buffer stops being scanned out. The CRTC output fence
    // (requested above, kept only as the commit's applied check) signals when the *next* commit completes; handed
    // back as the release fence it let render_service's GPU work for the next frame wait on it while that frame's
    // commit waited for the work: kgsl "possible gpu syncpoint deadlock" on sde_fence crtc146:N, SDE "plane86 9999ms
    // timeout" on the input fence, then render_service aborted (Skia checkVkResult) and restarted.
    int releaseFd = present.fd >= 0 ? fcntl(present.fd, F_DUPFD_CLOEXEC, 0) : -1;
    if (releaseFd < 0) {
        directAppliedError = true; directReleaseUnavailable = true; directRelease.Reset();
        Metric("DIRECT_APPLIED_ERROR no retire fence layer=%u", layerId);
        return FAIL;
    }
    directRelease.Adopt(layerId, releaseFd); stackReleaseLayers.clear();
    presentFence = present.Take();
    ++directFrames;
    FenceObservation observation = ObserveFence(presentFence);
    submitMetrics.Record(timing, previous, observation);
    int saved = errno;
    submitMetrics.lastReturn = MonotonicNs();
    errno = saved;
    submitMetrics.continuous = true;
    return OK;
}
// OVERLAY_STAGE1 (graphics session, 2026-12-21; notes composer-overlay-proposal.md): two full-screen layers as two
// planes, the bottom one on `plane` (zpos 0) and the top one on `secondPlane` (zpos 1), both blended premultiplied
// over the mixer's black (what render_service's GPU redraw does). This is the frame render_service sends while an
// Android container app shows (the app's buffer under its own UI layer); composing it on the GPU instead keeps the
// app's buffers in the composer thread's image cache for good (gaps L6). Anything else stays CLIENT. On by default
// (stage 2, mixed composition included). Kill switch: /data/asteroids/ubwc/ov-off (all CLIENT composition again within
// a second, no restart). Test values in /data/asteroids/ubwc/ov-pair: 1 or 3 another top-plane blend, 7 bottom layer
// ineligible, 8 DEVICE/CLIENT flips, 9 TEST_ONLY reject, 0 off; /data/asteroids/ubwc/ov-nomixed: no mixed composition.
uint64_t pairBlend = 2;  // blend_op for the top plane: 2 premultiplied (default); the switch file may hold another
bool pairForceReject = false;  // switch file holds 9: an out-of-range zpos, so TEST_ONLY refuses (fallback test)
bool pairBottomClient = false;  // switch file holds 7: the bottom layer counts as ineligible (mixed composition test)
bool pairFlip = false;  // switch file holds 8: every other two-layer frame stays CLIENT (DEVICE/CLIENT flip test)
uint64_t pairFlipCount = 0;
bool mixedEnabled = true;  // CLIENT layers under DEVICE ones (client target on a plane); off with ov-nomixed
bool videoEnabled = true;  // NV12 layers on the VIG plane; off with ov-novideo
bool PairEnabled()
{
    static uint64_t checked = 0; static bool enabled = true;
    uint64_t now = MonotonicNs();
    if (now - checked > 1000000000ULL) {
        checked = now; struct stat st;
        enabled = stat("/data/asteroids/ubwc/ov-off", &st) != 0;
        mixedEnabled = stat("/data/asteroids/ubwc/ov-nomixed", &st) != 0;
        videoEnabled = stat("/data/asteroids/ubwc/ov-novideo", &st) != 0;
        pairBlend = 2; pairForceReject = pairFlip = pairBottomClient = false;
        if (FILE *f = fopen("/data/asteroids/ubwc/ov-pair", "re")) {
            unsigned v = 0;
            bool read = fscanf(f, "%u", &v) == 1;
            if (read && v == 0) enabled = false;
            pairBlend = read && (v == 1 || v == 2 || v == 3) ? v : 2;
            pairForceReject = read && v == 9;
            pairFlip = read && v == 8;
            pairBottomClient = read && v == 7;
            fclose(f);
        }
    }
    return enabled;
}
bool Inside(const IRect &r)
{
    return r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0 && int64_t(r.x) + r.w <= mode.hdisplay &&
        int64_t(r.y) + r.h <= mode.vdisplay;
}
bool SameRect(const IRect &a, const IRect &b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }
// OVERLAY_STAGE3 (gaps L6, L22): video. An NV12 layer goes on the VIG pipe, which converts and scales it. Left to the
// GPU, it made render_service open a client-composition session per app opening, and render_service never frees the
// three client targets it allocates for each session, nor the app buffer it draws in it (40 MiB an opening).
// struct sde_drm_csc_v1 (display-drivers include/uapi/display/drm/sde_drm.h), the VIG pipe's "csc_v1" property.
struct SdeCsc { int64_t matrix[9]; uint32_t preBias[3], postBias[3], preClamp[6], postClamp[6]; };
static_assert(sizeof(SdeCsc) == 144);
constexpr int64_t Csc(double v) { return int64_t(v * 4294967296.0); }  // S31.32
// 10-bit biases and clamps (the pipe's converter is 10 bit), as the kernel's own BT.601 default. Rows R, G, B; columns
// Y, Cb, Cr.
constexpr SdeCsc CSC_709L{{Csc(1.16438), 0, Csc(1.79274), Csc(1.16438), Csc(-0.21325), Csc(-0.53291), Csc(1.16438), Csc(2.11240), 0},
    {0xffc0, 0xfe00, 0xfe00}, {}, {0x40, 0x3ac, 0x40, 0x3c0, 0x40, 0x3c0}, {0, 0x3ff, 0, 0x3ff, 0, 0x3ff}};
constexpr SdeCsc CSC_601L{{Csc(1.16438), 0, Csc(1.59603), Csc(1.16438), Csc(-0.39176), Csc(-0.81297), Csc(1.16438), Csc(2.01723), 0},
    {0xffc0, 0xfe00, 0xfe00}, {}, {0x40, 0x3ac, 0x40, 0x3c0, 0x40, 0x3c0}, {0, 0x3ff, 0, 0x3ff, 0, 0x3ff}};
constexpr SdeCsc CSC_709F{{Csc(1.0), 0, Csc(1.57480), Csc(1.0), Csc(-0.18732), Csc(-0.46812), Csc(1.0), Csc(1.85560), 0},
    {0, 0xfe00, 0xfe00}, {}, {0, 0x3ff, 0, 0x3ff, 0, 0x3ff}, {0, 0x3ff, 0, 0x3ff, 0, 0x3ff}};
constexpr SdeCsc CSC_601F{{Csc(1.0), 0, Csc(1.40200), Csc(1.0), Csc(-0.34414), Csc(-0.71414), Csc(1.0), Csc(1.77200), 0},
    {0, 0xfe00, 0xfe00}, {}, {0, 0x3ff, 0, 0x3ff, 0, 0x3ff}, {0, 0x3ff, 0, 0x3ff, 0, 0x3ff}};
// The matrix for a video buffer, from the colour description in its metadata page (buffer_meta.h); null when there is
// none or the plane cannot show it (HDR transfer, BT.2020): the GPU converts those.
const SdeCsc *VideoCsc(const BufferHandle &b)
{
    if (b.size < 8192 || b.size % 4096 || int64_t(b.stride) * b.height * 3 / 2 > b.size - 4096) return nullptr;
    void *p = mmap(nullptr, 4096, PROT_READ, MAP_SHARED, b.fd, b.size - 4096);
    if (p == MAP_FAILED) return nullptr;
    auto *meta = static_cast<CropStore *>(p);
    CmColorSpaceInfo c{};
    bool known = meta->magic == CROP_MAGIC && meta->version == CROP_VERSION && (meta->present & 1) &&
        meta->Length(ATTRKEY_COLORSPACE_INFO) == sizeof(c);
    if (known) memcpy(&c, meta->Value(ATTRKEY_COLORSPACE_INFO), sizeof(c));
    munmap(p, 4096);
    if (!known || (c.transfunc != CM_TRANSFUNC_BT709 && c.transfunc != CM_TRANSFUNC_SRGB) ||
        c.primaries < CM_PRIMARIES_BT709 || c.primaries > CM_PRIMARIES_BT601_N ||
        (c.range != CM_RANGE_FULL && c.range != CM_RANGE_LIMITED)) return nullptr;
    const bool full = c.range == CM_RANGE_FULL;
    if (c.matrix == CM_MATRIX_BT709) return full ? &CSC_709F : &CSC_709L;
    if (c.matrix == CM_MATRIX_BT601_P || c.matrix == CM_MATRIX_BT601_N) return full ? &CSC_601F : &CSC_601L;
    return nullptr;
}
// Whether a layer may go on a plane, and whether it needs the VIG pipe (`vig`): its scaler (crop size ≠ destination
// size) or its colour converter (NV12).
const char *StackLayerReason(const Layer &layer, bool &vig)
{
    const auto &b = layer.buffer.value;
    const bool video = Nv12(b);
    vig = false;
    if (layer.buffer.value.fd < 0) return "buffer";
    if (layer.composition != V::COMPOSITION_DEVICE) return "composition";
    if ((!Linear(b) && !video) || layer.buffer.modifier == DRM_FORMAT_MOD_INVALID) return "layout";
    if (layer.crop.w <= 0 || layer.crop.h <= 0 || layer.crop.x < 0 || layer.crop.y < 0 ||
        b.width < layer.crop.x + layer.crop.w || b.height < layer.crop.y + layer.crop.h) return "crop";
    if (video && !videoEnabled) return "video_off";
    if (video && ((layer.crop.x | layer.crop.y | layer.crop.w | layer.crop.h) & 1)) return "video_crop";
    if (!Inside(layer.region)) return "rect";
    vig = video || layer.crop.w != layer.region.w || layer.crop.h != layer.region.h;
    if (layer.region.w > layer.crop.w * 20 || layer.region.h > layer.crop.h * 20 ||
        layer.region.w * 4 < layer.crop.w || layer.region.h * 4 < layer.crop.h) return "scale";
    if (layer.visible.size() != 1 || !SameRect(layer.visible[0], layer.region)) return "visible";
    if (layer.transform != V::ROTATE_NONE) return "transform";
    if (layer.mask != V::LAYER_NORAML) return "mask";
    if (layer.alpha.enPixelAlpha) return "pixel_alpha";
    if (layer.blend != V::BLEND_NONE && layer.blend != V::BLEND_SRC && layer.blend != V::BLEND_SRCOVER) return "blend";
    if (video && !VideoCsc(b)) return "video_colour";
    return nullptr;
}
// The layer's global alpha as the plane's (0..255 on SDE): premultiplied blending with a plane alpha scales the whole
// premultiplied pixel, as render_service's GPU redraw does with the layer alpha.
uint64_t PairAlpha(const Layer &layer) { return layer.alpha.enGlobalAlpha ? layer.alpha.gAlpha : 255; }
// Two more full planes for the panel's CRTC: DMA pipes' first rects (not a smart-DMA second rect, which shares its
// pipe), not bound to another CRTC. Measured: 117 and 121 (DMA0, DMA1) on this phone.
void FindExtraPlanes()
{
    if (extraPlanesQueried) return;
    extraPlanesQueried = true;
    auto *res = drmModeGetPlaneResources(drm);
    if (!res) return;
    unsigned n = 0;
    for (uint32_t i = 0; i < res->count_planes && n < 2; ++i) {
        uint32_t id = res->planes[i];
        if (id == plane || id == secondPlane) continue;
        auto *pl = drmModeGetPlane(drm, id);
        if (!pl) continue;
        bool ok = (pl->possible_crtcs & (1u << hardwareCrtcIndex)) && (!pl->crtc_id || pl->crtc_id == crtc);
        drmModeFreePlane(pl);
        if (!ok) continue;
        bool rect1 = false, scaler = false;
        if (auto *props = drmModeObjectGetProperties(drm, id, DRM_MODE_OBJECT_PLANE)) {
            for (uint32_t j = 0; j < props->count_props; ++j)
                if (auto *pp = drmModeGetProperty(drm, props->props[j])) {
                    if (!strcmp(pp->name, "multirect_mode")) rect1 = true;
                    if (!strcmp(pp->name, "scaler_v2")) scaler = true;
                    drmModeFreeProperty(pp);
                }
            drmModeFreeObjectProperties(props);
        }
        if (!rect1 && !scaler) extraPlanes[n++] = id;
    }
    drmModeFreePlaneResources(res);
    Ace5Log("OVERLAY_STAGE2 extra planes %u %u", extraPlanes[0], extraPlanes[1]);
}
// One frame's plan: entries bottom to top; `layer` null for the client target. Each entry's plane is chosen so the
// one scaled or video layer (if any) gets VIG (`plane`).
struct StackEntry { uint32_t id = 0; const Layer *layer = nullptr; uint32_t planeId = 0; uint32_t fb = 0; };
bool AssignPlanes(std::vector<StackEntry> &stack)
{
    uint32_t dma[3] = {secondPlane, extraPlanes[0], extraPlanes[1]};
    unsigned nextDma = 0; bool vigUsed = false;
    for (auto &e : stack) {
        bool vig = false;
        if (e.layer) StackLayerReason(*e.layer, vig);
        if (vig) { if (vigUsed) return false; e.planeId = plane; vigUsed = true; }
    }
    for (auto &e : stack) {
        if (e.planeId) continue;
        if (nextDma < 3 && dma[nextDma]) e.planeId = dma[nextDma++];
        else if (!vigUsed) { e.planeId = plane; vigUsed = true; }
        else return false;
    }
    return true;
}
bool StackFramebuffers(std::vector<StackEntry> &stack, const Buffer &target)
{
    bool ok = true;
    for (auto &e : stack) {
        const Buffer &buffer = e.layer ? e.layer->buffer : target;
        uint32_t handle = 0;
        if (buffer.value.fd < 0 || drmPrimeFDToHandle(drm, buffer.value.fd, &handle)) { ok = false; break; }
        int rc = AddFb(buffer, handle, &e.fb);
        drm_gem_close closeHandle{handle, 0};
        int cleanup = ioctl(drm, DRM_IOCTL_GEM_CLOSE, &closeHandle);
        if (rc || cleanup) { if (!rc) drmModeRmFB(drm, e.fb); e.fb = 0; ok = false; break; }
    }
    if (!ok) for (auto &e : stack) if (e.fb) { drmModeRmFB(drm, e.fb); e.fb = 0; }
    return ok;
}
void StackDropFramebuffers(std::vector<StackEntry> &stack) { for (auto &e : stack) if (e.fb) drmModeRmFB(drm, e.fb); }
bool StackProperties(drmModeAtomicReqPtr request, const std::vector<StackEntry> &stack, uint64_t *retireFence,
    uint64_t *releaseFence, bool fences)
{
    bool valid = true;
#define PROP(object, type, name, value) valid &= Property(request, object, type, name, value) >= 0
    PROP(connector, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", crtc);
    PROP(crtc, DRM_MODE_OBJECT_CRTC, "MODE_ID", modeBlob);
    PROP(crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE", 1);
    if (retireFence) PROP(connector, DRM_MODE_OBJECT_CONNECTOR, "RETIRE_FENCE", reinterpret_cast<uintptr_t>(retireFence));
    if (releaseFence) PROP(crtc, DRM_MODE_OBJECT_CRTC, "output_fence", reinterpret_cast<uintptr_t>(releaseFence));
    for (uint32_t id : {plane, secondPlane, extraPlanes[0], extraPlanes[1]}) {
        if (!id) continue;
        bool used = false;
        for (auto &e : stack) used |= e.planeId == id;
        if (!used) { PROP(id, DRM_MODE_OBJECT_PLANE, "FB_ID", 0); PROP(id, DRM_MODE_OBJECT_PLANE, "CRTC_ID", 0); }
    }
    for (unsigned i = 0; i < stack.size(); ++i) {
        const auto &e = stack[i];
        const IRect c = e.layer ? e.layer->crop : clientCrop;
        const IRect r = e.layer ? e.layer->region : IRect{0, 0, mode.hdisplay, mode.vdisplay};
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "FB_ID", e.fb);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "CRTC_ID", crtc);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "SRC_X", uint64_t(c.x) << 16);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "SRC_Y", uint64_t(c.y) << 16);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "SRC_W", uint64_t(c.w) << 16);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "SRC_H", uint64_t(c.h) << 16);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "CRTC_X", r.x);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "CRTC_Y", r.y);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "CRTC_W", r.w);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "CRTC_H", r.h);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "color_fill", 0);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "zpos", pairForceReject && i ? 7 : i);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "blend_op", i ? pairBlend : 2);
        PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "alpha", e.layer ? PairAlpha(*e.layer) : 255);
        // Read by the kernel inside the commit's ioctl; it applies to YUV framebuffers only, so RGB frames leave it.
        if (e.layer && Nv12(e.layer->buffer.value)) {
            const SdeCsc *csc = VideoCsc(e.layer->buffer.value);
            if (csc) PROP(e.planeId, DRM_MODE_OBJECT_PLANE, "csc_v1", reinterpret_cast<uintptr_t>(csc));
            else valid = false;
        }
        if (fences) {
            int fence = e.layer ? e.layer->buffer.fence : client.fence;
            if (fence >= 0 && Property(request, e.planeId, DRM_MODE_OBJECT_PLANE, "input_fence", fence) < 0 &&
                Property(request, e.planeId, DRM_MODE_OBJECT_PLANE, "IN_FENCE_FD", fence) < 0) valid = false;
        }
    }
#undef PROP
    return valid;
}
// The frame's stack: all layers as planes when every one can go (at most 4, one scaled), else with ov-mixed the
// longest run of top layers that can, above the client target. Ids of the DEVICE layers in `ids`.
bool StackCandidate(std::vector<StackEntry> &stack, bool &withClient, const char **why)
{
    stack.clear(); withClient = false; *why = "count";
    if (layers.size() < 2 || layers.size() > 8 || mode.hdisplay > 2048 || !plane || !secondPlane) return false;
    FindExtraPlanes();
    std::vector<std::pair<uint32_t, const Layer *>> order;
    for (const auto &entry : layers) order.push_back({entry.first, &entry.second});
    std::sort(order.begin(), order.end(), [](auto &x, auto &y) { return x.second->zorder < y.second->zorder; });
    for (size_t i = 1; i < order.size(); ++i)
        if (order[i].second->zorder == order[i - 1].second->zorder) { *why = "zorder"; return false; }
    size_t firstDevice = order.size();
    const char *reason = nullptr;
    bool vigTaken = false;  // one VIG pipe: of two videos (a swipe between two of them) the upper one gets it
    for (size_t i = order.size(); i-- > 0;) {
        bool vig; const char *r = StackLayerReason(*order[i].second, vig);
        if (!r && vig && vigTaken) r = "scalers";
        vigTaken |= vig;
        if (!r && pairBottomClient && i == 0) r = "test_bottom_client";
        if (r) { reason = r; break; }
        firstDevice = i;
    }
    if (firstDevice == order.size()) { *why = reason; return false; }
    if (firstDevice > 0) {
        if (!mixedEnabled) { *why = reason; return false; }
        withClient = true;
        stack.push_back({});  // the client target
    }
    unsigned planes = 2 + (extraPlanes[0] ? 1 : 0) + (extraPlanes[1] ? 1 : 0);
    if (order.size() - firstDevice + (withClient ? 1 : 0) > planes) {
        // Too many: with mixed composition the bottom DEVICE candidates go to the client target too.
        if (!mixedEnabled) { *why = "planes"; return false; }
        if (!withClient) { withClient = true; stack.push_back({}); }
        firstDevice = order.size() - (planes - 1);
    }
    for (size_t i = firstDevice; i < order.size(); ++i) stack.push_back({order[i].first, order[i].second});
    if (!AssignPlanes(stack)) { *why = "scalers"; return false; }
    return true;
}
// A buffer the client target can be tested with before render_service has drawn one: the previous client target, else
// a full-screen render_service buffer of this frame (the allocator gives both the same size, format and layout).
const Buffer *ClientStandIn(const std::vector<StackEntry> &stack)
{
    if (client.value.fd >= 0) return &client;
    for (const auto &e : stack)
        if (e.layer && e.layer->buffer.modifier == DRM_FORMAT_MOD_QCOM_COMPRESSED &&
            e.layer->buffer.value.width == mode.hdisplay && e.layer->buffer.value.height == mode.vdisplay)
            return &e.layer->buffer;
    return nullptr;
}
int TestStack(std::vector<StackEntry> stack, const Buffer &target)
{
    if (!StackFramebuffers(stack, target)) return FAIL;
    auto *request = drmModeAtomicAlloc();
    int rc = FAIL;
    if (request) {
        bool valid = StackProperties(request, stack, nullptr, nullptr, false);
        rc = valid ? drmModeAtomicCommit(drm, request, DRM_MODE_ATOMIC_ALLOW_MODESET | DRM_MODE_ATOMIC_TEST_ONLY,
            nullptr) : FAIL;
        drmModeAtomicFree(request);
    }
    StackDropFramebuffers(stack);
    return rc ? FAIL : OK;
}
int SubmitStack(std::vector<StackEntry> stack, int32_t &presentFence)
{
    presentFence = -1;
    if (!StackFramebuffers(stack, client)) return FAIL;
    auto *request = drmModeAtomicAlloc();
    if (!request) { StackDropFramebuffers(stack); return FAIL; }
    uint64_t presentSlot = UINT64_MAX, releaseSlot = UINT64_MAX;
    bool valid = StackProperties(request, stack, &presentSlot, &releaseSlot, true);
    int rc = valid ? drmModeAtomicCommit(drm, request, DRM_MODE_ATOMIC_ALLOW_MODESET | DRM_MODE_ATOMIC_NONBLOCK,
        nullptr) : FAIL;
    if (rc && valid && errno == EBUSY) {
        ++pipelineBusy;
        for (uint64_t *slot : {&presentSlot, &releaseSlot})
            if (*slot <= INT_MAX) { close(int(*slot)); *slot = UINT64_MAX; }
        rc = drmModeAtomicCommit(drm, request, DRM_MODE_ATOMIC_ALLOW_MODESET, nullptr);
    }
    int error = errno;
    if (!rc) { ++frameAtomicTotal; frameAtomicEnd = MonotonicNs(); }
    drmModeAtomicFree(request);
    OwnedFence present(presentSlot <= INT_MAX ? int(presentSlot) : -1);
    OwnedFence release(releaseSlot <= INT_MAX ? int(releaseSlot) : -1);
    if (present.fd >= 0) fcntl(present.fd, F_SETFD, FD_CLOEXEC);
    if (release.fd >= 0) fcntl(release.fd, F_SETFD, FD_CLOEXEC);
    if (rc) { StackDropFramebuffers(stack); errno = error; return FAIL; }
    // The framebuffers of the previous commit (any route) go now that this one is applied.
    if (currentFb) drmModeRmFB(drm, currentFb);
    currentFb = 0; DropOverlayFb();
    for (auto &e : stack) overlayFbs.push_back(e.fb);
    planeRulesApplied = true;
    std::vector<uint32_t> ids;
    for (auto &e : stack) if (e.layer) ids.push_back(e.id);
    if (release.fd < 0) {
        directAppliedError = true; directReleaseUnavailable = true; directRelease.Reset(); stackReleaseLayers.clear();
        Metric("STACK_APPLIED_ERROR layers=%zu", ids.size());
        return FAIL;
    }
    // OVERLAY_DEADLOCK_FIX (2026-12-21): the layers' release fence is this commit's retire (present) fence, which
    // signals when this frame is on screen, i.e. when the previous frame's buffers stop being scanned out. The CRTC
    // output fence signals only when the *next* commit completes; handed back as a release fence it closed a cycle
    // on DEVICE→CLIENT flips: render_service's GPU work for the next (client) frame waited on it, and that frame's
    // commit waited on that work (kgsl "syncpoint deadlock" on sde_fence crtc146:N while the commit N waited on its
    // plane input fence; notes kgsl-fault-mechanism.md).
    int releaseFd = present.fd >= 0 ? fcntl(present.fd, F_DUPFD_CLOEXEC, 0) : -1;
    if (releaseFd < 0) {
        directAppliedError = true; directReleaseUnavailable = true; directRelease.Reset(); stackReleaseLayers.clear();
        Metric("STACK_APPLIED_ERROR no retire fence layers=%zu", ids.size());
        return FAIL;
    }
    directRelease.Adopt(ids[0], releaseFd);
    stackReleaseLayers.assign(ids.begin() + 1, ids.end());
    presentFence = present.Take();
    ++pairFrames;
    return OK;
}
// OVERLAY_MISR_TEST (graphics session, 2026-12-21): when /data/asteroids/ubwc/ov-misr-test appears, a thread shows
// known test images on the panel for 2 s each, naming each phase in /data/asteroids/ubwc/ov-misr-phase, while
// render_service's frames are dropped. The shell reads the layer mixer's MISR during each phase: the two-plane blend
// is compared with CPU composites made with several rounding rules, and the VIG pipe with a DMA pipe. Test only.
bool misrTest = false;
struct DumbImage { uint32_t handle = 0, fb = 0, pitch = 0; uint64_t size = 0; uint8_t *map = nullptr; };
bool DumbCreate(DumbImage &d, uint32_t format = DRM_FORMAT_ABGR8888)
{
    drm_mode_create_dumb c{}; c.width = mode.hdisplay; c.height = mode.vdisplay; c.bpp = 32;
    if (ioctl(drm, DRM_IOCTL_MODE_CREATE_DUMB, &c)) return false;
    d.handle = c.handle; d.pitch = c.pitch; d.size = c.size;
    drm_mode_map_dumb m{}; m.handle = d.handle;
    if (ioctl(drm, DRM_IOCTL_MODE_MAP_DUMB, &m)) return false;
    void *v = mmap(nullptr, d.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm, m.offset);
    if (v == MAP_FAILED) return false;
    d.map = static_cast<uint8_t *>(v);
    uint32_t handles[4]{d.handle}, pitches[4]{d.pitch}, offsets[4]{};
    return !drmModeAddFB2(drm, mode.hdisplay, mode.vdisplay, format, handles, pitches, offsets, &d.fb, 0);
}
void DumbFree(DumbImage &d)
{
    if (d.fb) drmModeRmFB(drm, d.fb);
    if (d.map) munmap(d.map, d.size);
    if (d.handle) { drm_mode_destroy_dumb x{d.handle}; ioctl(drm, DRM_IOCTL_MODE_DESTROY_DUMB, &x); }
    d = {};
}
// Bottom: opaque, every byte value on every channel. Top: premultiplied, alpha stepping through 0..255 down the
// screen, colours ≤ alpha.
void PatternBottom(int x, int y, uint8_t *px) { px[0] = x & 255; px[1] = y & 255; px[2] = (x + y) & 255; px[3] = 255; }
void PatternTop(int x, int y, uint8_t *px)
{
    unsigned a = (y / 4) & 255;
    unsigned c[3] = {(x * 7u) & 255, (x * 13u + y) & 255, 255u - (x & 255)};
    for (int i = 0; i < 3; ++i) px[i] = uint8_t((c[i] * a + 127) / 255);
    px[3] = uint8_t(a);
}
unsigned Blend(int rule, unsigned p, unsigned a, unsigned b)
{
    unsigned v = 0;
    switch (rule) {
        case 0: v = p + (b * (255 - a) + 127) / 255; break;   // round to nearest (what a GPU's float blend gives)
        case 1: v = p + (b * (255 - a)) / 255; break;          // truncate
        case 2: v = p + ((b * (255 - a)) >> 8); break;         // >>8 without correction
        case 3: v = p + ((b * (256 - a)) >> 8); break;         // >>8 with alpha+1
        case 4: v = p + ((b * (255 - a) + 128) >> 8); break;   // >>8 rounded
    }
    return v > 255 ? 255 : v;
}
// 10-bit candidates (ABGR2101010): 8-bit values widened by bit replication (e=0) or a plain shift (e=1); `rule`
// -1 = the bottom image alone, 0..7 = blends (see Blend10).
unsigned Widen(unsigned v, int e) { return e ? v << 2 : (v << 2) | (v >> 6); }
unsigned Blend10(int rule, int e, unsigned p8, unsigned a8, unsigned b8)
{
    unsigned P = Widen(p8, e), A = Widen(a8, e), B = Widen(b8, e), v = 0;
    switch (rule) {
        case 0: v = P + (B * (1023 - A) + 511) / 1023; break;
        case 1: v = P + (B * (1023 - A)) / 1023; break;
        case 2: v = P + ((B * (1023 - A)) >> 10); break;
        case 3: v = P + ((B * (1024 - A)) >> 10); break;
        case 4: v = P + (B * (255 - a8) + 127) / 255; break;
        case 5: v = P + (B * (255 - a8)) / 255; break;
        case 6: v = P + ((B * (255 - a8)) >> 8); break;
        case 7: v = P + ((B * (256 - a8)) >> 8); break;
    }
    return v > 1023 ? 1023 : v;
}
void Fill10(DumbImage &d, int rule, int e)
{
    for (int y = 0; y < mode.vdisplay; ++y) {
        uint32_t *row = reinterpret_cast<uint32_t *>(d.map + size_t(y) * d.pitch);
        for (int x = 0; x < mode.hdisplay; ++x) {
            uint8_t b[4], t[4]; PatternBottom(x, y, b); PatternTop(x, y, t);
            unsigned c[3];
            for (int i = 0; i < 3; ++i) c[i] = rule < 0 ? Widen(b[i], e) : Blend10(rule, e, t[i], t[3], b[i]);
            row[x] = (3u << 30) | (c[2] << 20) | (c[1] << 10) | c[0];
        }
    }
}
void Fill(DumbImage &d, int what)
{
    for (int y = 0; y < mode.vdisplay; ++y) {
        uint8_t *row = d.map + size_t(y) * d.pitch;
        for (int x = 0; x < mode.hdisplay; ++x) {
            uint8_t *px = row + x * 4;
            if (what == -1) { PatternBottom(x, y, px); continue; }
            if (what == -2) { PatternTop(x, y, px); continue; }
            uint8_t b[4], t[4]; PatternBottom(x, y, b); PatternTop(x, y, t);
            for (int i = 0; i < 3; ++i) px[i] = uint8_t(Blend(what, t[i], t[3], b[i]));
            px[3] = 255;
        }
    }
}
bool TestFrame(uint32_t fbBottom, uint32_t onPlane, uint32_t fbTop, const SdeCsc *csc = nullptr)
{
    auto *r = drmModeAtomicAlloc();
    if (!r) return false;
    bool valid = true;
#define PROP(object, type, name, value) valid &= Property(r, object, type, name, value) >= 0
    PROP(connector, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", crtc);
    PROP(crtc, DRM_MODE_OBJECT_CRTC, "MODE_ID", modeBlob);
    PROP(crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE", 1);
    for (uint32_t target : {plane, secondPlane}) {
        uint32_t fb = target == onPlane ? fbBottom : (target == secondPlane && fbTop ? fbTop : 0);
        PROP(target, DRM_MODE_OBJECT_PLANE, "FB_ID", fb);
        PROP(target, DRM_MODE_OBJECT_PLANE, "CRTC_ID", fb ? crtc : 0);
        if (!fb) continue;
        PROP(target, DRM_MODE_OBJECT_PLANE, "SRC_X", 0);
        PROP(target, DRM_MODE_OBJECT_PLANE, "SRC_Y", 0);
        PROP(target, DRM_MODE_OBJECT_PLANE, "SRC_W", uint64_t(mode.hdisplay) << 16);
        PROP(target, DRM_MODE_OBJECT_PLANE, "SRC_H", uint64_t(mode.vdisplay) << 16);
        PROP(target, DRM_MODE_OBJECT_PLANE, "CRTC_X", 0);
        PROP(target, DRM_MODE_OBJECT_PLANE, "CRTC_Y", 0);
        PROP(target, DRM_MODE_OBJECT_PLANE, "CRTC_W", mode.hdisplay);
        PROP(target, DRM_MODE_OBJECT_PLANE, "CRTC_H", mode.vdisplay);
        PROP(target, DRM_MODE_OBJECT_PLANE, "color_fill", 0);
        bool top = fbTop && target == secondPlane;
        PROP(target, DRM_MODE_OBJECT_PLANE, "zpos", top ? 1 : 0);
        PROP(target, DRM_MODE_OBJECT_PLANE, "blend_op", top ? 2 : 1);
        if (csc && target == onPlane) PROP(target, DRM_MODE_OBJECT_PLANE, "csc_v1", reinterpret_cast<uintptr_t>(csc));
        PROP(target, DRM_MODE_OBJECT_PLANE, "alpha", 255);
    }
#undef PROP
    int rc = valid ? drmModeAtomicCommit(drm, r, DRM_MODE_ATOMIC_ALLOW_MODESET, nullptr) : -1;
    drmModeAtomicFree(r);
    return !rc;
}
void Phase(const char *name)
{
    if (FILE *f = fopen("/data/asteroids/ubwc/ov-misr-phase", "we")) { fprintf(f, "%s\n", name); fclose(f); }
}
// Solid probes: for each line "a c b" in /data/asteroids/ubwc/ov-misr-probes (alpha, unpremultiplied colour, bottom,
// all 8-bit grey), the pair (bottom b opaque, top premultiplied round(c*a/255) with alpha a) is shown, then solid
// 10-bit greys around the ideal result; the matching MISR gives the mixer's output value.
void FillSolid8(DumbImage &d, unsigned v, unsigned a)
{
    uint32_t px = (a << 24) | (v << 16) | (v << 8) | v;
    for (int y = 0; y < mode.vdisplay; ++y) {
        uint32_t *row = reinterpret_cast<uint32_t *>(d.map + size_t(y) * d.pitch);
        for (int x = 0; x < mode.hdisplay; ++x) row[x] = px;
    }
}
void FillSolid10(DumbImage &d, unsigned v)
{
    uint32_t px = (3u << 30) | (v << 20) | (v << 10) | v;
    for (int y = 0; y < mode.vdisplay; ++y) {
        uint32_t *row = reinterpret_cast<uint32_t *>(d.map + size_t(y) * d.pitch);
        for (int x = 0; x < mode.hdisplay; ++x) row[x] = px;
    }
}
void RunProbes()
{
    FILE *f = fopen("/data/asteroids/ubwc/ov-misr-probes", "re");
    if (!f) return;
    DumbImage b8, t8, c10[2];
    bool ok;
    {
        std::lock_guard<std::mutex> lock(mutex);
        ok = DumbCreate(b8) && DumbCreate(t8) && DumbCreate(c10[0], DRM_FORMAT_ABGR2101010) &&
            DumbCreate(c10[1], DRM_FORMAT_ABGR2101010);
    }
    unsigned a, c, b; int n = 0, k = 0; char name[96];
    while (ok && fscanf(f, "%u %u %u", &a, &c, &b) == 3) {
        unsigned p = (c * a + 127) / 255;
        FillSolid8(b8, b, 255); FillSolid8(t8, p, a);
        { std::lock_guard<std::mutex> lock(mutex); TestFrame(b8.fb, plane, t8.fb); }
        snprintf(name, sizeof(name), "probe %d a=%u p=%u b=%u pair", n, a, p, b); Phase(name); usleep(400000);
        double ideal = (p + b * (255.0 - a) / 255.0) * 1023.0 / 255.0;
        int lo = int(ideal) - 6, hi = int(ideal) + 7;
        for (int v = lo < 0 ? 0 : lo; v <= (hi > 1023 ? 1023 : hi); ++v, ++k) {
            DumbImage &d = c10[k & 1];
            FillSolid10(d, unsigned(v));
            { std::lock_guard<std::mutex> lock(mutex); TestFrame(d.fb, secondPlane, 0); }
            snprintf(name, sizeof(name), "probe %d a=%u p=%u b=%u v=%d ideal=%.2f", n, a, p, b, v, ideal);
            Phase(name); usleep(250000);
        }
        ++n;
    }
    fclose(f);
    std::lock_guard<std::mutex> lock(mutex);
    DumbFree(b8); DumbFree(t8); DumbFree(c10[0]); DumbFree(c10[1]);
}
// NV12 probes (OVERLAY_STAGE3): for each line "matrix range Y Cb Cr" in /data/asteroids/ubwc/ov-misr-yuv (matrix 709 or
// 601, range 1 full or 2 limited) a solid NV12 image on the VIG pipe, then the 27 solid 10-bit RGB images around the
// H.273 result on a DMA pipe. The candidate with the NV12 image's MISR is what the converter gave.
void RunYuvProbes()
{
    FILE *f = fopen("/data/asteroids/ubwc/ov-misr-yuv", "re");
    if (!f) return;
    DumbImage yuv, rgb[2];
    bool ok;
    {
        std::lock_guard<std::mutex> lock(mutex);
        ok = DumbCreate(yuv) && DumbCreate(rgb[0], DRM_FORMAT_ABGR2101010) && DumbCreate(rgb[1], DRM_FORMAT_ABGR2101010);
        if (ok) {
            drmModeRmFB(drm, yuv.fb); yuv.fb = 0;
            uint32_t handles[4]{yuv.handle, yuv.handle}, pitches[4]{};
            uint32_t offsets[4]{};
            pitches[0] = pitches[1] = (mode.hdisplay + 127) & ~127U;  // a third of the 32 bpp image's bytes
            offsets[1] = pitches[0] * mode.vdisplay;
            ok = !drmModeAddFB2(drm, mode.hdisplay, mode.vdisplay, DRM_FORMAT_NV12, handles, pitches, offsets, &yuv.fb, 0);
        }
    }
    unsigned matrix, range, yy, cb, cr; int n = 0, k = 0; char name[96];
    while (ok && fscanf(f, "%u %u %u %u %u", &matrix, &range, &yy, &cb, &cr) == 5) {
        const bool full = range == 1, hd = matrix == 709;
        const size_t luma = size_t((mode.hdisplay + 127) & ~127U) * mode.vdisplay;
        memset(yuv.map, int(yy), luma);
        for (size_t i = 0; i < luma / 2; i += 2) { yuv.map[luma + i] = uint8_t(cb); yuv.map[luma + i + 1] = uint8_t(cr); }
        const SdeCsc *csc = hd ? (full ? &CSC_709F : &CSC_709L) : (full ? &CSC_601F : &CSC_601L);
        { std::lock_guard<std::mutex> lock(mutex); ok = TestFrame(yuv.fb, plane, 0, csc); }
        snprintf(name, sizeof(name), "yuv %d %u/%u %u,%u,%u nv12%s", n, matrix, range, yy, cb, cr, ok ? "" : " FAILED");
        Phase(name); usleep(400000);
        const double kr = hd ? 0.2126 : 0.299, kb = hd ? 0.0722 : 0.114, kg = 1 - kr - kb;
        const double y = full ? yy / 255.0 : (yy - 16.0) / 219, u = (cb - 128.0) / (full ? 255 : 224),
            v = (cr - 128.0) / (full ? 255 : 224);
        const double ideal[3] = {y + 2 * (1 - kr) * v, y - 2 * kb * (1 - kb) / kg * u - 2 * kr * (1 - kr) / kg * v,
            y + 2 * (1 - kb) * u};
        int c[3];
        for (int i = 0; i < 3; ++i) c[i] = std::max(1, std::min(1022, int(ideal[i] * 1023 + 0.5)));
        for (int i = 0; ok && i < 27; ++i, ++k) {
            // The mixer's signature moves in 8-bit steps: the middle of each neighbouring one.
            auto step = [](int v, int d) { return std::max(0, std::min(255, (v >> 2) + d)) * 4 + 2; };
            const int px[3] = {step(c[0], i % 3 - 1), step(c[1], i / 3 % 3 - 1), step(c[2], i / 9 - 1)};
            DumbImage &d = rgb[k & 1];
            for (int row = 0; row < mode.vdisplay; ++row) {
                auto *q = reinterpret_cast<uint32_t *>(d.map + size_t(row) * d.pitch);
                for (int x = 0; x < mode.hdisplay; ++x)
                    q[x] = (3u << 30) | (uint32_t(px[2]) << 20) | (uint32_t(px[1]) << 10) | uint32_t(px[0]);
            }
            { std::lock_guard<std::mutex> lock(mutex); TestFrame(d.fb, secondPlane, 0); }
            snprintf(name, sizeof(name), "yuv %d %d,%d,%d ideal=%.2f,%.2f,%.2f", n, px[0], px[1], px[2],
                ideal[0] * 1023, ideal[1] * 1023, ideal[2] * 1023);
            Phase(name); usleep(200000);
        }
        ++n;
    }
    fclose(f);
    std::lock_guard<std::mutex> lock(mutex);
    DumbFree(yuv); DumbFree(rgb[0]); DumbFree(rgb[1]);
}
void *MisrTestThread(void *)
{
    if (!access("/data/asteroids/ubwc/ov-misr-yuv", R_OK)) {
        RunYuvProbes();
        Phase("end yuv");
        { std::lock_guard<std::mutex> lock(mutex); misrTest = false; requireClientFrame = true; }
        return nullptr;
    }
    if (!access("/data/asteroids/ubwc/ov-misr-probes", R_OK)) {
        RunProbes();
        Phase("end probes");
        { std::lock_guard<std::mutex> lock(mutex); misrTest = false; requireClientFrame = true; }
        return nullptr;
    }
    DumbImage bottom, top, cand[5];
    bool ok;
    {
        std::lock_guard<std::mutex> lock(mutex);
        ok = DumbCreate(bottom) && DumbCreate(top);
        for (auto &c : cand) ok = ok && DumbCreate(c);
        if (ok) { Fill(bottom, -1); Fill(top, -2); for (int i = 0; i < 5; ++i) Fill(cand[i], i); }
    }
    char name[64];
    struct { const char *n; int kind; } phases[] = {
        {"vig_bottom", 0}, {"dma_bottom", 1}, {"pair", 2}, {"cpu_round", 10}, {"cpu_trunc", 11}, {"cpu_shift", 12},
        {"cpu_shift_a1", 13}, {"cpu_shift_round", 14}, {"pair_again", 2}};
    for (auto &ph : phases) {
        if (!ok) break;
        bool done;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (ph.kind == 0) done = TestFrame(bottom.fb, plane, 0);
            else if (ph.kind == 1) done = TestFrame(bottom.fb, secondPlane, 0);
            else if (ph.kind == 2) done = TestFrame(bottom.fb, plane, top.fb);
            else done = TestFrame(cand[ph.kind - 10].fb, secondPlane, 0);
        }
        snprintf(name, sizeof(name), "%s %s", ph.n, done ? "shown" : "refused");
        Phase(name);
        usleep(2000000);
    }
    // 10-bit: widening of an opaque 8-bit image (compare with vig_bottom), then 10-bit blend rules (compare with pair).
    DumbImage ten[2];
    {
        std::lock_guard<std::mutex> lock(mutex);
        ok = ok && DumbCreate(ten[0], DRM_FORMAT_ABGR2101010) && DumbCreate(ten[1], DRM_FORMAT_ABGR2101010);
    }
    static const char *rules[] = {"r1023", "t1023", "s1024", "s1024a1", "r255a8", "t255a8", "s256a8", "s256a8a1"};
    int k = 0;
    for (int e = 0; e < 2 && ok; ++e)
        for (int rule = -1; rule < 8 && ok; ++rule, ++k) {
            DumbImage &d = ten[k & 1];
            Fill10(d, rule, e);
            bool done;
            { std::lock_guard<std::mutex> lock(mutex); done = TestFrame(d.fb, secondPlane, 0); }
            snprintf(name, sizeof(name), "x10_%s_%s %s", e ? "shift" : "rep", rule < 0 ? "bottom" : rules[rule],
                done ? "shown" : "refused");
            Phase(name);
            usleep(2000000);
        }
    { std::lock_guard<std::mutex> lock(mutex); DumbFree(ten[0]); DumbFree(ten[1]); }
    Phase(ok ? "end" : "end setup_failed");
    {
        std::lock_guard<std::mutex> lock(mutex);
        misrTest = false; requireClientFrame = true;
    }
    usleep(1000000);
    std::lock_guard<std::mutex> lock(mutex);
    DumbFree(bottom); DumbFree(top); for (auto &c : cand) DumbFree(c);
    return nullptr;
}
void MisrTestCheck()
{
    static uint64_t checked = 0; static bool started = false;
    uint64_t now = MonotonicNs();
    if (started || now - checked < 1000000000ULL) return;
    checked = now;
    struct stat st;
    if (stat("/data/asteroids/ubwc/ov-misr-test", &st)) return;
    started = true; misrTest = true;
    pthread_t t;
    if (pthread_create(&t, nullptr, MisrTestThread, nullptr)) { misrTest = false; return; }
    pthread_detach(t);
}
void LogPair(const char *what, const char *why)
{
    struct stat st;
    if (!stat("/data/asteroids/ubwc/ov-log", &st))
        if (FILE *f = fopen("/data/asteroids/ubwc/ov-layers.txt", "ae")) {
            fprintf(f, "pair %s %s\n", what, why ? why : ""); fclose(f);
        }
    static uint64_t logged = 0;
    if (logged++ < 40 || logged % 500 == 0)
        Ace5Log("OVERLAY_STAGE1 %s (%s) frames=%llu failures=%llu rejects=%llu", what, why ? why : "",
            (unsigned long long)pairFrames, (unsigned long long)pairFailures, (unsigned long long)pairRejects);
}
// 在声明设备合成之前验证当前单层，不修改已提交结果
void PrepareSingleLayer(bool &needFlushFb)
{
    RefreshScanoutPolicy(MonotonicNs());
    preparedDirectLayer = 0; needFlushFb = true;
    preparedStack.clear(); preparedStackClient = false;
    if (scanoutPolicy == 2 && !requireClientFrame && !directAppliedError && !singleLayerCleanupError &&
        requestedPowerOn && layers.size() >= 2 && PairEnabled()) {
        std::vector<StackEntry> stack; bool withClient = false; const char *why = nullptr;
        if (!StackCandidate(stack, withClient, &why)) { ++pairRejects; LogPair("reject", why); return; }
        if (pairFlip && (pairFlipCount++ & 1)) return;
        // The client target is not drawn yet: test with a buffer like it. render_service clears it after all-plane frames.
        const Buffer *target = withClient ? ClientStandIn(stack) : &client;
        if (!target) { ++pairRejects; LogPair("reject", "no_client_target"); return; }
        if (TestStack(stack, *target)) { ++pairRejects; LogPair("test_only refused", nullptr); return; }
        for (auto &e : stack) if (e.layer) preparedStack.push_back(e.id);
        preparedStackClient = withClient; needFlushFb = withClient;
        if (withClient) ++mixedFrames;
        return;
    }
    if (scanoutPolicy != 2 || requireClientFrame || directAppliedError ||
        singleLayerCleanupError || layers.size() != 1) return;
    const auto &entry = *layers.begin();
    if (SingleLayerReason(entry.second)) return;
    LayerTestResult test = TestSingleLayer(entry.second);
    if (test.cleanup) singleLayerCleanupError = test.cleanup;
    if (test.result) return;
    preparedDirectLayer = entry.first; needFlushFb = false;
}
// 跳过重绘后的失败不使用旧客户端帧，保留旧扫描并重新协商
int CommitFrame(int32_t &fence)
{
    RefreshScanoutPolicy(MonotonicNs());
    if (!preparedStack.empty()) {
        fence = -1;
        int result = FAIL;
        if (!requestedPowerOn) { preparedStack.clear(); preparedStackClient = false; return OK; }
        // Rebuild the plan from the layers as they are now and require the same DEVICE set as prepared.
        std::vector<StackEntry> stack; bool withClient = false; const char *why = nullptr;
        if (scanoutPolicy == 2 && StackCandidate(stack, withClient, &why) && withClient == preparedStackClient) {
            std::vector<uint32_t> ids;
            for (auto &e : stack) if (e.layer) ids.push_back(e.id);
            if (ids == preparedStack) result = SubmitStack(stack, fence);
        }
        if (result) {
            ++pairFailures; preparedStack.clear(); preparedStackClient = false; requireClientFrame = true;
            LogPair("submit failed: client composition next frame", why);
        } else if (pairFrames == 1 || pairFrames % 600 == 0) {
            LogPair("submitted", nullptr);
        }
        return result;
    }
    if (!preparedDirectLayer) {
        int result = Submit(false, &fence);
        if (!result && requestedPowerOn) requireClientFrame = false;
        return result;
    }
    uint32_t selected = preparedDirectLayer;
    auto it = layers.find(selected);
    bool eligible = scanoutPolicy == 2 && !singleLayerCleanupError && !directAppliedError &&
        it != layers.end() && layers.size() == 1 && !SingleLayerReason(it->second);
    int result = FAIL;
    fence = -1;
    if (!requestedPowerOn) {
        preparedDirectLayer = 0; return OK;
    }
    if (eligible) {
        LayerTestResult test = TestSingleLayer(it->second);
        if (test.cleanup) singleLayerCleanupError = test.cleanup;
        if (!test.result) result = SubmitDirect(selected, it->second, fence);
    }
    if (result) {
        ++directFailures; preparedDirectLayer = 0; requireClientFrame = true;
        if (directFailures == 1 || directFailures % 100 == 0)
            Ace5Log("direct scanout failed (%llu so far, errno=%d): client composition for this frame",
                (unsigned long long)directFailures, errno);
        submitMetrics.continuous = false;
    }
    return result;
}
// asteroids: writeback check (docs/baseline/2026-12-16-graphics.md, "UBWC screen buffers"). When the file
// /data/asteroids/wb-check changes, the next frame's scan-out framebuffer is also written back by SDE's writeback
// connector, on a CRTC and plane the panel doesn't use, once into a linear buffer and once into a UBWC one
// (DRM_FORMAT_MOD_QCOM_COMPRESSED); the raw bytes go to the directory named in the file (wb-<n>-linear.raw,
// wb-<n>-ubwc.raw). The panel's CRTC is not touched. A laptop-side decode of the UBWC copy with Turnip, compared with
// the linear one, says whether SDE's and Mesa's UBWC layouts agree.
// HAZARD: on 2026-12-19 a run (linear writeback written, UBWC writeback commit refused with EINVAL) was followed by a
// storm of SMMU faults on the SDE context bank (iova 0x0-0x2c00) and a watchdog bite 30 s later. Don't create the
// trigger file until that is understood (docs/baseline/2026-12-16-graphics.md, UBWC stage 3).
uint64_t wbTriggerTime = 0, wbFrames = 0;
unsigned wbRuns = 0;
int wbLog = -1;  // <dir>/wb.log during a check: composer_host's own log doesn't reach hilog on every build
void WbLog(const char *format, ...)
{
    char message[400]; va_list args;
    va_start(args, format); vsnprintf(message, sizeof(message), format, args); va_end(args);
    Ace5Log("%s", message);
    if (wbLog >= 0) dprintf(wbLog, "%s\n", message);
}
uint64_t UbwcSize(uint32_t w, uint32_t h, uint32_t &pitch)
{
    // SDE's and Mesa's layout for RGBA8888 UBWC: the metadata plane (one byte per 16x4 tile, rows of 64, 16-row
    // aligned, 4 KiB aligned) and then the pixels (width aligned to 64 pixels, height to 16 rows, 4 KiB aligned).
    const uint64_t meta = ((uint64_t((((w + 15) / 16) + 63) & ~63U) * ((((h + 3) / 4) + 15) & ~15U)) + 4095) & ~4095ULL;
    pitch = ((w + 63) & ~63U) * 4;
    return meta + ((uint64_t(pitch) * ((h + 15) & ~15U) + 4095) & ~4095ULL);
}
int WritebackOnce(uint32_t srcFb, bool ubwc, const char *path)
{
    const uint32_t w = mode.hdisplay, h = mode.vdisplay;
    uint32_t wbConnector = 0, wbCrtc = 0, wbPlane = 0, wbIndex = 0;
    auto *res = drmModeGetResources(drm);
    if (!res) return FAIL;
    for (int i = 0; i < res->count_connectors && !wbConnector; ++i) {
        auto *c = drmModeGetConnector(drm, res->connectors[i]);
        if (c && c->connector_type == DRM_MODE_CONNECTOR_VIRTUAL) wbConnector = c->connector_id;
        if (c) drmModeFreeConnector(c);
    }
    for (int i = 0; i < res->count_crtcs && !wbCrtc; ++i)
        if (res->crtcs[i] != crtc) {
            auto *c = drmModeGetCrtc(drm, res->crtcs[i]);
            if (c && !c->mode_valid) { wbCrtc = c->crtc_id; wbIndex = i; }
            if (c) drmModeFreeCrtc(c);
        }
    drmModeFreeResources(res);
    auto *planes = drmModeGetPlaneResources(drm);
    if (planes) {
        for (uint32_t i = planes->count_planes; i-- > 0 && !wbPlane;) {
            auto *p = drmModeGetPlane(drm, planes->planes[i]);
            if (p && p->plane_id != plane && p->plane_id != secondPlane && !p->crtc_id &&
                (p->possible_crtcs & (1U << wbIndex))) wbPlane = p->plane_id;
            if (p) drmModeFreePlane(p);
        }
        drmModeFreePlaneResources(planes);
    }
    if (!wbConnector || !wbCrtc || !wbPlane) {
        WbLog("WB_CHECK no writeback path connector=%u crtc=%u plane=%u", wbConnector, wbCrtc, wbPlane);
        return FAIL;
    }
    uint32_t pitch = (w * 4 + 255) & ~255U;
    uint64_t size = ubwc ? UbwcSize(w, h, pitch) : ((uint64_t(pitch) * h + 4095) & ~4095ULL);
    int heap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    if (heap < 0) return FAIL;
    dma_heap_allocation_data alloc{};
    alloc.len = size; alloc.fd_flags = O_RDWR | O_CLOEXEC;
    int rc = ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &alloc); close(heap);
    if (rc) return FAIL;
    uint32_t handle = 0, outFb = 0, blob = 0;
    int result = FAIL;
    if (!drmPrimeFDToHandle(drm, alloc.fd, &handle)) {
        uint32_t handles[4]{handle}, pitches[4]{pitch}, offsets[4]{};
        uint64_t modifiers[4]{ubwc ? DRM_FORMAT_MOD_QCOM_COMPRESSED : DRM_FORMAT_MOD_LINEAR};
        rc = drmModeAddFB2WithModifiers(drm, w, h, DRM_FORMAT_ABGR8888, handles, pitches, offsets, modifiers, &outFb,
            DRM_MODE_FB_MODIFIERS);
        drm_gem_close closeHandle{handle, 0}; ioctl(drm, DRM_IOCTL_GEM_CLOSE, &closeHandle);
        if (rc) WbLog("WB_CHECK AddFB2 output ubwc=%d failed errno=%d", ubwc, errno);
    }
    drmModeModeInfo wbMode = mode;
    if (outFb && !drmModeCreatePropertyBlob(drm, &wbMode, sizeof(wbMode), &blob)) {
        int64_t retire = -1;
        auto *req = drmModeAtomicAlloc();
        bool ok = req &&
            Property(req, wbCrtc, DRM_MODE_OBJECT_CRTC, "MODE_ID", blob) >= 0 &&
            Property(req, wbCrtc, DRM_MODE_OBJECT_CRTC, "ACTIVE", 1) >= 0 &&
            Property(req, wbConnector, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", wbCrtc) >= 0 &&
            Property(req, wbConnector, DRM_MODE_OBJECT_CONNECTOR, "FB_ID", outFb) >= 0 &&
            Property(req, wbConnector, DRM_MODE_OBJECT_CONNECTOR, "DST_X", 0) >= 0 &&
            Property(req, wbConnector, DRM_MODE_OBJECT_CONNECTOR, "DST_Y", 0) >= 0 &&
            Property(req, wbConnector, DRM_MODE_OBJECT_CONNECTOR, "DST_W", w) >= 0 &&
            Property(req, wbConnector, DRM_MODE_OBJECT_CONNECTOR, "DST_H", h) >= 0 &&
            Property(req, wbConnector, DRM_MODE_OBJECT_CONNECTOR, "RETIRE_FENCE", uint64_t(uintptr_t(&retire))) >= 0 &&
            Property(req, wbPlane, DRM_MODE_OBJECT_PLANE, "FB_ID", srcFb) >= 0 &&
            Property(req, wbPlane, DRM_MODE_OBJECT_PLANE, "CRTC_ID", wbCrtc) >= 0 &&
            Property(req, wbPlane, DRM_MODE_OBJECT_PLANE, "SRC_X", 0) >= 0 &&
            Property(req, wbPlane, DRM_MODE_OBJECT_PLANE, "SRC_Y", 0) >= 0 &&
            Property(req, wbPlane, DRM_MODE_OBJECT_PLANE, "SRC_W", uint64_t(w) << 16) >= 0 &&
            Property(req, wbPlane, DRM_MODE_OBJECT_PLANE, "SRC_H", uint64_t(h) << 16) >= 0 &&
            Property(req, wbPlane, DRM_MODE_OBJECT_PLANE, "CRTC_X", 0) >= 0 &&
            Property(req, wbPlane, DRM_MODE_OBJECT_PLANE, "CRTC_Y", 0) >= 0 &&
            Property(req, wbPlane, DRM_MODE_OBJECT_PLANE, "CRTC_W", w) >= 0 &&
            Property(req, wbPlane, DRM_MODE_OBJECT_PLANE, "CRTC_H", h) >= 0;
        if (ok) {
            for (int attempt = 0; attempt < 20; ++attempt) {
                rc = drmModeAtomicCommit(drm, req, DRM_MODE_ATOMIC_ALLOW_MODESET, nullptr);
                if (!rc || errno != EBUSY) break;
                usleep(2000);
            }
            if (rc) WbLog("WB_CHECK commit ubwc=%d failed errno=%d", ubwc, errno);
            else {
                if (retire >= 0) {
                    pollfd p{int(retire), POLLIN, 0}; int prc;
                    do { prc = poll(&p, 1, 1000); } while (prc < 0 && errno == EINTR);
                    close(int(retire));
                } else usleep(50000);
                result = OK;
            }
        } else WbLog("WB_CHECK properties missing ubwc=%d", ubwc);
        if (req) drmModeAtomicFree(req);
        // Back off: the writeback CRTC, connector and plane released whatever happened above.
        auto *off = drmModeAtomicAlloc();
        if (off) {
            Property(off, wbPlane, DRM_MODE_OBJECT_PLANE, "FB_ID", 0);
            Property(off, wbPlane, DRM_MODE_OBJECT_PLANE, "CRTC_ID", 0);
            Property(off, wbConnector, DRM_MODE_OBJECT_CONNECTOR, "FB_ID", 0);
            Property(off, wbConnector, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", 0);
            Property(off, wbCrtc, DRM_MODE_OBJECT_CRTC, "ACTIVE", 0);
            Property(off, wbCrtc, DRM_MODE_OBJECT_CRTC, "MODE_ID", 0);
            for (int attempt = 0; attempt < 20; ++attempt) {
                rc = drmModeAtomicCommit(drm, off, DRM_MODE_ATOMIC_ALLOW_MODESET, nullptr);
                if (!rc || errno != EBUSY) break;
                usleep(2000);
            }
            if (rc) WbLog("WB_CHECK release failed errno=%d", errno);
            drmModeAtomicFree(off);
        }
        drmModeDestroyPropertyBlob(drm, blob);
    }
    if (outFb) drmModeRmFB(drm, outFb);
    if (result == OK) {
        void *map = mmap(nullptr, size, PROT_READ, MAP_SHARED, alloc.fd, 0);
        int out = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (map != MAP_FAILED && out >= 0) {
            dma_buf_sync sync{DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ};
            ioctl(alloc.fd, DMA_BUF_IOCTL_SYNC, &sync);
            const char *p = static_cast<const char *>(map);
            for (uint64_t done = 0; done < size;) {
                ssize_t n = write(out, p + done, size - done);
                if (n <= 0) { result = FAIL; break; }
                done += n;
            }
            sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
            ioctl(alloc.fd, DMA_BUF_IOCTL_SYNC, &sync);
        } else result = FAIL;
        if (map != MAP_FAILED) munmap(map, size);
        if (out >= 0) close(out);
    }
    close(alloc.fd);
    WbLog("WB_CHECK ubwc=%d crtc=%u connector=%u plane=%u src_fb=%u size=%llu pitch=%u result=%d path=%s",
        ubwc, wbCrtc, wbConnector, wbPlane, srcFb, (unsigned long long)size, pitch, result, path);
    return result;
}
void MaybeWritebackCheck()
{
    if (++wbFrames % 60 || !currentFb) return;
    struct stat st{};
    if (stat("/data/asteroids/wb-check", &st)) return;
    const uint64_t t = uint64_t(st.st_mtim.tv_sec) * 1000000000ULL + st.st_mtim.tv_nsec;
    if (t == wbTriggerTime) return;
    wbTriggerTime = t;
    char dir[200]{};
    int f = open("/data/asteroids/wb-check", O_RDONLY | O_CLOEXEC);
    if (f < 0) return;
    ssize_t n = read(f, dir, sizeof(dir) - 1); close(f);
    while (n > 0 && (dir[n - 1] == '\n' || dir[n - 1] == ' ')) dir[--n] = 0;
    if (n <= 0 || dir[0] != '/') return;
    ++wbRuns;
    char logPath[260];
    snprintf(logPath, sizeof(logPath), "%s/wb.log", dir);
    wbLog = open(logPath, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    for (bool ubwc : {false, true}) {
        char path[260];
        snprintf(path, sizeof(path), "%s/wb-%u-%s.raw", dir, wbRuns, ubwc ? "ubwc" : "linear");
        WritebackOnce(currentFb, ubwc, path);
    }
    if (wbLog >= 0) close(wbLog);
    wbLog = -1;
}
// asteroids: MISR layout check (docs/baseline/2026-12-16-graphics.md, "UBWC screen buffers"). A root test tool
// (common/stress/ubwc-misr) listens on the abstract unix socket "asteroids-misr" with two dma-bufs of one picture,
// linear and UBWC, rendered by Turnip. Every 60 frames the composer tries to connect; on success it scans out each
// buffer full-screen in turn (holding the device lock, so render_service's frames wait), tells the tool after each
// so it can read the panel CRTC's MISR from debugfs, then puts the last frame back. Equal MISRs: SDE decodes
// Turnip's UBWC bit for bit.
uint64_t misrFrames = 0;
bool MisrShow(uint32_t fb)
{
    auto *req = drmModeAtomicAlloc();
    if (!req) return false;
    bool ok = ScanoutProperties(req, fb, IRect{0, 0, mode.hdisplay, mode.vdisplay}, nullptr, nullptr, true);
    int rc = -1;
    for (int attempt = 0; ok && attempt < 50; ++attempt) {
        rc = drmModeAtomicCommit(drm, req, DRM_MODE_ATOMIC_ALLOW_MODESET, nullptr);
        if (!rc || errno != EBUSY) break;
        usleep(2000);
    }
    drmModeAtomicFree(req);
    return ok && !rc;
}
void MaybeMisrCheck()
{
    if (++misrFrames % 60 || !currentFb) return;
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0) return;
    sockaddr_un addr{}; addr.sun_family = AF_UNIX;
    const char name[] = "asteroids-misr";
    memcpy(addr.sun_path + 1, name, sizeof(name) - 1);
    if (connect(s, reinterpret_cast<sockaddr *>(&addr), offsetof(sockaddr_un, sun_path) + 1 + sizeof(name) - 1)) {
        close(s); return;
    }
    timeval tv{5, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct { uint64_t modifier[2]; uint32_t pitch[2]; } layout{};
    uint64_t *modifiers = layout.modifier;
    char control[CMSG_SPACE(2 * sizeof(int))]{};
    iovec io{&layout, sizeof(layout)};
    msghdr msg{}; msg.msg_iov = &io; msg.msg_iovlen = 1; msg.msg_control = control; msg.msg_controllen = sizeof(control);
    int fds[2]{-1, -1};
    if (recvmsg(s, &msg, MSG_CMSG_CLOEXEC) == ssize_t(sizeof(layout))) {
        cmsghdr *c = CMSG_FIRSTHDR(&msg);
        if (c && c->cmsg_type == SCM_RIGHTS && c->cmsg_len == CMSG_LEN(2 * sizeof(int))) memcpy(fds, CMSG_DATA(c), sizeof(fds));
    }
    uint32_t fbs[2]{};
    for (int i = 0; i < 2 && fds[i] >= 0; ++i) {
        uint32_t handle = 0;
        if (drmPrimeFDToHandle(drm, fds[i], &handle)) continue;
        uint32_t handles[4]{handle}, pitches[4]{layout.pitch[i]}, offsets[4]{};
        uint64_t mods[4]{modifiers[i]};
        if (drmModeAddFB2WithModifiers(drm, mode.hdisplay, mode.vdisplay, DRM_FORMAT_ABGR8888, handles, pitches, offsets,
                mods, &fbs[i], DRM_MODE_FB_MODIFIERS)) fbs[i] = 0;
        drm_gem_close closeHandle{handle, 0}; ioctl(drm, DRM_IOCTL_GEM_CLOSE, &closeHandle);
    }
    char report[160];
    for (int i = 0; i < 2; ++i) {
        bool shown = fbs[i] && MisrShow(fbs[i]);
        int n = snprintf(report, sizeof(report), "shown %d modifier 0x%llx fb %u result %d errno %d\n", i,
            (unsigned long long)modifiers[i], fbs[i], shown, shown ? 0 : errno);
        Ace5Log("MISR_CHECK %s", report);
        if (write(s, report, n) != n) break;
        char ack;
        if (read(s, &ack, 1) != 1) break;  // the tool read the MISR (or gave up)
    }
    // Back to render_service's last frame, then the test framebuffers go.
    bool restored = MisrShow(currentFb);
    Ace5Log("MISR_CHECK restored %d", restored);
    for (uint32_t fb : fbs) if (fb) drmModeRmFB(drm, fb);
    for (int fd : fds) if (fd >= 0) close(fd);
    dprintf(s, "restored %d\n", restored);
    close(s);
}
int BlackPowerOn()
{
    int heap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    if (heap < 0) return FAIL;
    uint32_t pitch = (uint32_t(mode.hdisplay) * 4 + 255) & ~255U;
    dma_heap_allocation_data alloc{};
    alloc.len = (uint64_t(pitch) * mode.vdisplay + 4095) & ~4095ULL;
    alloc.fd_flags = O_RDWR | O_CLOEXEC;
    int result = ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &alloc); close(heap);
    if (result) return FAIL;
    void *map = mmap(nullptr, alloc.len, PROT_WRITE, MAP_SHARED, alloc.fd, 0);
    if (map == MAP_FAILED) { close(alloc.fd); return FAIL; }
    dma_buf_sync sync{DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE};
    result = ioctl(alloc.fd, DMA_BUF_IOCTL_SYNC, &sync);
    if (!result) {
        memset(map, 0, alloc.len);
        sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE;
        result = ioctl(alloc.fd, DMA_BUF_IOCTL_SYNC, &sync);
    }
    munmap(map, alloc.len);
    BufferHandle b{};
    b.fd = alloc.fd; b.width = mode.hdisplay; b.height = mode.vdisplay;
    b.stride = pitch; b.size = alloc.len; b.format = V::PIXEL_FMT_RGBX_8888;
    OwnedFence noFence(-1);
    if (!result) result = client.Set(b, noFence);
    close(alloc.fd);
    if (result) return FAIL;
    clientCrop = {0, 0, mode.hdisplay, mode.vdisplay};
    return Submit(false);
}
// 采用先检验模式再提交的方法，失败时保留目前状态防止黑砖救不了
int ChangeMode(uint32_t modeId)
{
    if (modeId >= displayModes.size()) return INVALID;
    if (modeId == selectedMode) return OK;
    const auto &candidate = displayModes[modeId];
    uint32_t candidateBlob = 0;
    if (drmModeCreatePropertyBlob(drm, &candidate, sizeof(candidate), &candidateBlob)) return FAIL;
    auto *request = drmModeAtomicAlloc();
    if (!request) { drmModeDestroyPropertyBlob(drm, candidateBlob); return FAIL; }
    // 仅改变模式属性，保留双屏平面、帧缓冲及亮灭屏状态
    int result = Property(request, crtc, DRM_MODE_OBJECT_CRTC, "MODE_ID", candidateBlob) < 0 ? FAIL : OK;
    if (!result) result = drmModeAtomicCommit(drm, request,
        DRM_MODE_ATOMIC_ALLOW_MODESET | DRM_MODE_ATOMIC_TEST_ONLY, nullptr);
    if (!result) result = drmModeAtomicCommit(drm, request, DRM_MODE_ATOMIC_ALLOW_MODESET, nullptr);
    int saved = errno;
    drmModeAtomicFree(request);
    if (result) {
        drmModeDestroyPropertyBlob(drm, candidateBlob);
        Metric("MODE_REJECT id=%u hz=%u errno=%d", modeId, candidate.vrefresh, saved);
        return FAIL;
    }
    uint32_t previousBlob = modeBlob;
    mode = candidate; modeBlob = candidateBlob; selectedMode = modeId;
    {
        std::lock_guard<std::mutex> state(vsyncMutex);
        vsyncPeriod = Period(); ++modeGeneration;
    }
    if (previousBlob) drmModeDestroyPropertyBlob(drm, previousBlob);
    Metric("MODE_APPLIED id=%u hz=%u period_ns=%llu powered_on=%d",
        selectedMode, mode.vrefresh, (unsigned long long)Period(), requestedPowerOn);
    Ace5Log("mode applied id=%u %ux%u@%u", selectedMode, mode.hdisplay, mode.vdisplay, mode.vrefresh);
    return OK;
}
}

#define DEVICE_LOCK(id) std::lock_guard<std::mutex> lock(mutex); if (!Device(id)) return INVALID
#define LAYER_LOCK(id, lid) DEVICE_LOCK(id); auto it = layers.find(lid); if (it == layers.end()) return INVALID; auto &layer = it->second
extern "C" int32_t LoadVdiImpl() { std::lock_guard<std::mutex> lock(mutex); return Initialize(); }
extern "C" int32_t DestroyVdiImpl()
{
    { std::lock_guard<std::mutex> lock(vsyncMutex); quit = true; }
    if (threadStarted) pthread_join(vsyncThread, nullptr);
    std::lock_guard<std::mutex> lock(mutex);
    threadStarted = false;
    { std::lock_guard<std::mutex> state(vsyncMutex); vsyncEnabled = false; vsyncCallback = nullptr; }
    layers.clear(); client.Clear(); CleanupDrm(); return OK;
}
extern "C" int32_t RegHotPlugCallback(HotPlugCallback cb, void *data)
{
    if (!cb) return INVALID;
    { std::lock_guard<std::mutex> lock(mutex); if (Initialize()) return FAIL; }
    cb(0, true, data); return OK;
}
extern "C" int32_t GetDisplayCapability(uint32_t id, DisplayCapability &info)
{
    DEVICE_LOCK(id); info = {}; info.name = "Sheng DSI"; // The donor directly casts the HDI value to GraphicInterfaceType, which
    // includes UNKNOWN=0. Its live dump identified 9 as VGA; MIPI is 10.
    info.type = static_cast<decltype(info.type)>(10);
    info.phyWidth = mmWidth; info.phyHeight = mmHeight; info.supportLayers = 64;
    return OK;
}
extern "C" int32_t GetDisplaySupportedModes(uint32_t id, std::vector<DisplayModeInfo> &modes)
{
    DEVICE_LOCK(id); modes.clear();
    // 使用连接器枚举顺序作为稳定编号，保留内核提供的真实时序
    for (uint32_t i = 0; i < displayModes.size(); ++i) {
        const auto &item = displayModes[i];
        modes.push_back({item.hdisplay, item.vdisplay, item.vrefresh, int32_t(i)});
    }
    return OK;
}
extern "C" int32_t GetDisplaySupportedModesExt(uint32_t id, std::vector<DisplayModeInfoExt> &modes)
{
    DEVICE_LOCK(id); modes.clear();
    for (uint32_t i = 0; i < displayModes.size(); ++i) {
        const auto &item = displayModes[i];
        modes.push_back({{item.hdisplay, item.vdisplay, item.vrefresh, int32_t(i)}, i});
    }
    return OK;
}
extern "C" int32_t GetDisplayMode(uint32_t id, uint32_t &modeId)
{ DEVICE_LOCK(id); modeId = selectedMode; return OK; }
extern "C" int32_t SetDisplayMode(uint32_t id, uint32_t modeId)
{ DEVICE_LOCK(id); return ChangeMode(modeId); }
extern "C" int32_t SetDisplayModeAsync(uint32_t id, uint32_t modeId, ModeCallback cb, void *data)
{
    if (!cb) return INVALID;
    uint64_t period;
    {
        DEVICE_LOCK(id);
        int result = ChangeMode(modeId);
        if (result) return result;
        period = Period();
    }
    // 解锁后回报已生效的周期，允许回调再次查询显示状态
    cb(modeId, period, data);
    return OK;
}
extern "C" int32_t GetDisplayPowerStatus(uint32_t id, V::DispPowerStatus &status)
{
    DEVICE_LOCK(id); bool active;
    if (Active(active)) return FAIL;
    status = active ? V::POWER_STATUS_ON : V::POWER_STATUS_OFF;
    return OK;
}
extern "C" int32_t SetDisplayPowerStatus(uint32_t id, V::DispPowerStatus status)
{
    DEVICE_LOCK(id);
    if (status != V::POWER_STATUS_ON && status != V::POWER_STATUS_OFF) return UNSUPPORTED;
    bool active;
    if (Active(active)) return FAIL;
    bool wanted = status == V::POWER_STATUS_ON;
    if (active == wanted) {
        requestedPowerOn = wanted;
        loggedOffSubmission = false;
        if (!wanted) { directRelease.Reset(); preparedDirectLayer = 0; directReleaseUnavailable = false; }
        return OK;
    }
    const bool previousRequest = requestedPowerOn;
    // ON must be able to submit the retained client buffer. Restore the prior
    // request if the atomic power transition fails, instead of claiming success.
    if (wanted) requestedPowerOn = true;
    int result;
    if (wanted) result = client.value.fd >= 0 ? Submit(false) : BlackPowerOn();
    else {
        auto *request = drmModeAtomicAlloc();
        if (!request) return FAIL;
        // SHENG_FULL_POWER_OFF_V1: detach all objects, so reactivation
        // rebuilds the complete routing state instead of retaining a mode.
        bool valid = true;
        for (uint32_t target : {plane, secondPlane, extraPlanes[0], extraPlanes[1]}) {
            if (!target) continue;
            valid &= Property(request, target, DRM_MODE_OBJECT_PLANE, "FB_ID", 0) >= 0;
            valid &= Property(request, target, DRM_MODE_OBJECT_PLANE, "CRTC_ID", 0) >= 0;
        }
        valid &= Property(request, connector, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", 0) >= 0;
        valid &= Property(request, crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE", 0) >= 0;
        valid &= Property(request, crtc, DRM_MODE_OBJECT_CRTC, "MODE_ID", 0) >= 0;
        result = valid ? drmModeAtomicCommit(drm, request, DRM_MODE_ATOMIC_ALLOW_MODESET, nullptr) : FAIL;
        drmModeAtomicFree(request);
        if (!result && currentFb) { drmModeRmFB(drm, currentFb); currentFb = 0; }
        if (!result) DropOverlayFb();
    }
    if (!result) {
        requestedPowerOn = wanted;
        loggedOffSubmission = false;
        if (!wanted) {
            directRelease.Reset(); preparedDirectLayer = 0; directReleaseUnavailable = false;
            preparedStack.clear(); preparedStackClient = false;
        }
    } else {
        requestedPowerOn = previousRequest;
    }
    Ace5Log("power requested=%d result=%d latched_on=%d", int(status), result, requestedPowerOn);
    return result == 0 ? OK : FAIL;
}
// Donor UI is 0..255; its display pipeline sends a distinct 0..65535 HDI unit.
// Verified original LUT has 65535 entries and real UI requests exceed 255.
int ReadPanelValue(const char *name, uint32_t &value)
{
    char path[160]; snprintf(path,sizeof(path),"/sys/class/backlight/panel0-backlight/%s",name);
    FILE *file=fopen(path,"r"); if(!file)return FAIL;
    unsigned n=0; int result=fscanf(file,"%u",&n); fclose(file);
    if(result!=1)return FAIL; value=n; return OK;
}
extern "C" int32_t GetDisplayBacklight(uint32_t id, uint32_t &level)
{
    DEVICE_LOCK(id); uint32_t maximum=0,native=0;
    if(ReadPanelValue("max_brightness",maximum)||!maximum||ReadPanelValue("brightness",native)||native>maximum)return FAIL;
    level=(uint64_t(native)*65535+maximum/2)/maximum; return OK;
}
extern "C" int32_t SetDisplayBacklight(uint32_t id, uint32_t level)
{
    DEVICE_LOCK(id);
    Metric("BACKLIGHT_REQUEST raw=%u supported_max=65535", level);
    if(level>65535){Metric("BACKLIGHT_REJECT raw=%u",level);return INVALID;}
    uint32_t maximum=0;
    if(ReadPanelValue("max_brightness",maximum)||!maximum)return FAIL;
    uint32_t native=(uint64_t(level)*maximum+32767)/65535;
    // asteroids: the panel backlight comes up powered down (bl_power=4) after a modeset; power it with any
    // non-zero level (FB_BLANK_UNBLANK), as the Android display HAL does.
    if(native){int pfd=open("/sys/class/backlight/panel0-backlight/bl_power",O_WRONLY|O_CLOEXEC);
        if(pfd>=0){ssize_t ignored=write(pfd,"0\n",2);(void)ignored;close(pfd);}}
    int fd=open("/sys/class/backlight/panel0-backlight/brightness",O_WRONLY|O_CLOEXEC);
    if(fd<0)return FAIL; char text[32]; int length=snprintf(text,sizeof(text),"%u\n",native);
    ssize_t written; do{written=write(fd,text,length);}while(written<0&&errno==EINTR); int saved=errno;close(fd);errno=saved;
    if(written!=length)return FAIL; uint32_t observed=0;
    if(ReadPanelValue("brightness",observed)||observed!=native)return FAIL;
    Metric("BACKLIGHT_APPLIED raw=%u native=%u max=%u verified=%u",level,native,maximum,observed);Ace5Log("backlight level=%u native=%u max=%u verified=%u",level,native,maximum,observed);return OK;
}
extern "C" int32_t GetDisplayVBlankPeriod(uint32_t id, uint64_t &period)
{ DEVICE_LOCK(id); period = Period(); return OK; }
extern "C" int32_t RegDisplayVBlankCallback(uint32_t id, VBlankCallback cb, void *data)
{
    DEVICE_LOCK(id); std::lock_guard<std::mutex> state(vsyncMutex);
    vsyncCallback = cb; vsyncData = data; vsyncPeriod = Period();
    if (!threadStarted) { quit = false; if (pthread_create(&vsyncThread, nullptr, VsyncLoop, nullptr)) return FAIL; threadStarted = true; }
    return OK;
}
extern "C" int32_t SetDisplayVsyncEnabled(uint32_t id, bool enabled)
{ DEVICE_LOCK(id); std::lock_guard<std::mutex> state(vsyncMutex); vsyncEnabled = enabled; return OK; }
extern "C" int32_t SetDisplayClientBuffer(uint32_t id, const BufferHandle &buffer, int32_t fence)
{ OwnedFence acquire(fence); DEVICE_LOCK(id); return Scannable(buffer) ? client.Set(buffer, acquire) : UNSUPPORTED; }
extern "C" int32_t SetDisplayClientCrop(uint32_t id, const IRect &rect)
{
    DEVICE_LOCK(id);
    if (rect.x < 0 || rect.y < 0 || rect.w <= 0 || rect.h <= 0 ||
        int64_t(rect.x) + rect.w > 16384 || int64_t(rect.y) + rect.h > 16384) return INVALID;
    clientCrop = rect; return OK;
}
extern "C" int32_t SetDisplayClientDamage(uint32_t id, std::vector<IRect> &rects)
{ DEVICE_LOCK(id); clientDamage = rects; return OK; }
extern "C" int32_t Commit(uint32_t id, int32_t &fence)
{
    DEVICE_LOCK(id);
    if (misrTest) { fence = -1; return OK; }  // OVERLAY_MISR_TEST: the test images stay on the panel
    int result = CommitFrame(fence); if (!result) { MaybeWritebackCheck(); MaybeMisrCheck(); } return result;
}
// Explicit test-only entry point for the independent recovery contract test.
extern "C" int32_t Ace5TestClientBuffer(uint32_t id)
{ DEVICE_LOCK(id); return Submit(true); }
extern "C" int32_t CreateLayer(uint32_t id, const LayerInfo &info, uint32_t &layerId)
{
    DEVICE_LOCK(id); if (layers.size() >= 64 || !nextLayer || info.width <= 0 || info.height <= 0) return INVALID;
    layerId = nextLayer++; layers[layerId].info = info; return OK;
}
extern "C" int32_t DestroyLayer(uint32_t id, uint32_t layerId)
{
    DEVICE_LOCK(id);
    if (!layers.erase(layerId)) return INVALID;
    directRelease.ResetLayer(layerId);
    stackReleaseLayers.erase(std::remove(stackReleaseLayers.begin(), stackReleaseLayers.end(), layerId),
        stackReleaseLayers.end());
    return OK;
}
// OVERLAY_STUDY: logs each distinct layer set render_service sends (one line per layer) to
// /data/asteroids/ubwc/ov-layers.txt while /data/asteroids/ubwc/ov-log exists. Diagnostic only.
void LogLayerSet()
{
    static std::string last;
    static uint64_t checked = 0;
    uint64_t now = MonotonicNs();
    static bool enabled = false;
    if (now - checked > 1000000000ULL) { checked = now; struct stat st; enabled = !stat("/data/asteroids/ubwc/ov-log", &st); }
    if (!enabled) return;
    char line[256]; std::string sig;
    for (const auto &entry : layers) {
        const auto &l = entry.second; const auto &b = l.buffer.value;
        snprintf(line, sizeof(line), "L%u z=%u reg=%d,%d,%dx%d crop=%d,%d,%dx%d buf=%dx%d fmt=%d mod=0x%llx comp=%d "
            "blend=%d pre=%d alpha=%d/%d/%u tr=%d vis=%zu mask=%d\n", entry.first, l.zorder, l.region.x, l.region.y,
            l.region.w, l.region.h, l.crop.x, l.crop.y, l.crop.w, l.crop.h, b.width, b.height, b.format,
            (unsigned long long)l.buffer.modifier, int(l.composition), int(l.blend), int(l.premulti),
            int(l.alpha.enGlobalAlpha), int(l.alpha.enPixelAlpha), unsigned(l.alpha.gAlpha), int(l.transform),
            l.visible.size(), int(l.mask));
        sig += line;
    }
    if (sig == last) return;
    last = sig;
    FILE *f = fopen("/data/asteroids/ubwc/ov-layers.txt", "ae");
    if (f) { fprintf(f, "t=%llu n=%zu\n%s", (unsigned long long)now, layers.size(), sig.c_str()); fclose(f); }
}
extern "C" int32_t PrepareDisplayLayers(uint32_t id, bool &needFlushFb)
{
    DEVICE_LOCK(id); LogLayerSet(); MisrTestCheck();
    if (misrTest) { preparedDirectLayer = 0; preparedStack.clear(); preparedStackClient = false; needFlushFb = true; return OK; }
    PrepareSingleLayer(needFlushFb); return OK;
}
extern "C" int32_t GetDisplayCompChange(uint32_t id, std::vector<uint32_t> &ids, std::vector<int32_t> &types)
{
    DEVICE_LOCK(id); ids.clear(); types.clear();
    for (const auto &entry : layers) {
        bool device = entry.first == preparedDirectLayer ||
            std::find(preparedStack.begin(), preparedStack.end(), entry.first) != preparedStack.end();
        auto wanted = device ? V::COMPOSITION_DEVICE : V::COMPOSITION_CLIENT;
        if (entry.second.composition != wanted) {
            ids.push_back(entry.first); types.push_back(wanted);
        }
    }
    return OK;
}
extern "C" int32_t GetDisplayReleaseFence(uint32_t id, std::vector<uint32_t> &ids, std::vector<int32_t> &fences)
{
    DEVICE_LOCK(id); ids.clear(); fences.clear();
    if (directReleaseUnavailable) return FAIL;
    uint32_t layerId = 0;
    int fd = directRelease.Borrow(layerId);
    if (fd >= 0 && !stackReleaseLayers.empty()) {
        // OVERLAY_STAGE2: one CRTC release fence covers every plane of the last stack commit.
        for (const auto &entry : layers) {
            bool mine = entry.first == layerId || std::find(stackReleaseLayers.begin(), stackReleaseLayers.end(),
                entry.first) != stackReleaseLayers.end();
            ids.push_back(entry.first); fences.push_back(mine ? fd : -1);
        }
        return OK;
    }
    // 逐层返回释放项，避免直扫缓存使客户端合成层漏归还
    for (const auto &entry : layers) {
        ids.push_back(entry.first);
        fences.push_back(fd >= 0 && entry.first == layerId ? fd : -1);
    }
    return OK;
}
extern "C" int32_t SetLayerBuffer(uint32_t id, uint32_t layerId, const BufferHandle &buffer, int32_t fence)
{ OwnedFence acquire(fence); LAYER_LOCK(id, layerId); return buffer.fd >= 0 ? layer.buffer.Set(buffer, acquire) : INVALID; }
extern "C" int32_t ClearLayerBuffer(uint32_t id, uint32_t layerId)
{
    LAYER_LOCK(id, layerId); layer.buffer.Clear(); directRelease.ResetLayer(layerId);
    stackReleaseLayers.erase(std::remove(stackReleaseLayers.begin(), stackReleaseLayers.end(), layerId),
        stackReleaseLayers.end());
    return OK;
}
extern "C" int32_t ClearDisplayClientBuffer(uint32_t id)
{ DEVICE_LOCK(id); client.Clear(); return OK; }
#define SETTER(name, type, member) extern "C" int32_t name(uint32_t id, uint32_t layerId, type value) { LAYER_LOCK(id, layerId); layer.member = value; return OK; }
SETTER(SetLayerAlpha, const LayerAlpha &, alpha)
SETTER(SetLayerRegion, const IRect &, region)
SETTER(SetLayerCrop, const IRect &, crop)
SETTER(SetLayerZorder, uint32_t, zorder)
SETTER(SetLayerPreMulti, bool, premulti)
SETTER(SetLayerTransformMode, TransformType, transform)
SETTER(SetLayerDirtyRegion, const std::vector<IRect> &, dirty)
SETTER(SetLayerVisibleRegion, std::vector<IRect> &, visible)
SETTER(SetLayerCompositionType, V::CompositionType, composition)
SETTER(SetLayerBlendType, BlendType, blend)
SETTER(SetLayerMaskInfo, const MaskInfo, mask)
SETTER(SetLayerColor, const LayerColor &, color)
#undef SETTER
}

#ifdef ACE5_VSYNC_TEST
namespace OHOS::HDI::Display::Composer {
extern "C" void Ace5InitializeVsyncForTest() { std::lock_guard<std::mutex> lock(mutex); drm=open("/dev/null",O_RDWR); connector=1; mode.vrefresh=60; }

extern "C" void Ace5HoldComposerLockForTest(unsigned microseconds)
{ std::lock_guard<std::mutex> lock(mutex); usleep(microseconds); }
}
#endif

#ifdef ACE5_SUBMIT_TEST
namespace OHOS::HDI::Display::Composer {
extern "C" void Ace5InitializeModesForTest();
extern "C" void Ace5InitializeSubmitForTest()
{
    Ace5InitializeModesForTest();
    std::lock_guard<std::mutex> lock(mutex);
    plane = 90; secondPlane = 133;
    propertyIds[{connector, "CRTC_ID"}] = 102;
    propertyIds[{connector, "RETIRE_FENCE"}] = 999;
    propertyIds[{crtc, "ACTIVE"}] = 103;
    uint32_t property = 200;
    for (uint32_t target : {plane, secondPlane})
        for (const char *name : {"FB_ID", "CRTC_ID", "SRC_X", "SRC_Y", "SRC_W", "SRC_H",
            "CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H", "color_fill"})
            propertyIds[{target, name}] = property++;
    client.value.fd = open("/dev/null", O_RDWR);
    client.value.width = 3048; client.value.height = 2032;
    client.value.stride = 12288; client.value.size = 12288 * 2032;
    client.value.format = V::PIXEL_FMT_RGBA_8888;
    clientCrop = {0, 0, 3048, 2032};
}
extern "C" int32_t Ace5SubmitInternalForTest() { return Submit(false); }
}
#endif

#ifdef ACE5_MODE_TEST
namespace OHOS::HDI::Display::Composer {
extern "C" void Ace5InitializeModesForTest()
{
    std::lock_guard<std::mutex> lock(mutex);
    drm = open("/dev/null", O_RDWR); connector = 88; crtc = 176; modeBlob = 1;
    mode = {}; mode.hdisplay = 3048; mode.vdisplay = 2032; mode.vrefresh = 120;
    displayModes = {mode}; mode.vrefresh = 144; displayModes.push_back(mode);
    mode = displayModes[0]; selectedMode = 0;
    propertyIds[{crtc, "MODE_ID"}] = 101;
}
}
#endif

#ifdef ACE5_DIRECT_TEST
namespace OHOS::HDI::Display::Composer {
// 测试入口只重置模拟状态，不读取运行策略文件
extern "C" void Ace5ResetDirectForTest(unsigned policy)
{
    std::lock_guard<std::mutex> lock(mutex);
    directRelease.Reset(); layers.clear();
    preparedDirectLayer = 0; requireClientFrame = false;
    directAppliedError = directReleaseUnavailable = planeRulesApplied = false;
    singleLayerCleanupError = 0;
    directFrames = directFailures = frameAtomicTotal = frameAtomicEnd = 0; submitMetrics = {};
    scanoutPolicy = policy <= 2 ? int(policy) : 0;
    scanoutPolicyOverride = scanoutPolicy; policyReadTime = 0;
    propertyIds[{crtc, "output_fence"}] = 998;
    for (unsigned half = 0; half < 2; ++half) {
        uint32_t target = half ? secondPlane : plane;
        planeBlend[half] = {target, true, true, 0, 255, 255};
        propertyIds[{target, "blend_op"}] = 300 + half * 2;
        propertyIds[{target, "alpha"}] = 301 + half * 2;
    }
}
// 测试实际文件控制逻辑，不更改当前覆盖值
extern "C" int Ace5ReadDisplayPolicyForTest()
{
    std::lock_guard<std::mutex> lock(mutex);
    int previous = scanoutPolicyOverride;
    scanoutPolicyOverride = -1;
    int result = ReadScanoutPolicy();
    scanoutPolicyOverride = previous;
    return result;
}
extern "C" void Ace5SetDirectPolicyForTest(unsigned policy)
{
    std::lock_guard<std::mutex> lock(mutex);
    scanoutPolicyOverride = policy <= 2 ? int(policy) : 0;
    policyReadTime = 0;
}
extern "C" int Ace5BorrowDirectReleaseForTest(uint32_t &layerId)
{
    std::lock_guard<std::mutex> lock(mutex);
    return directRelease.Borrow(layerId);
}
extern "C" void Ace5DirectStateForTest(uint32_t &prepared, uint32_t &fb,
    bool &rulesApplied, bool &clientRequired, int &cleanupError, bool &appliedError)
{
    std::lock_guard<std::mutex> lock(mutex);
    prepared = preparedDirectLayer; fb = currentFb;
    rulesApplied = planeRulesApplied; clientRequired = requireClientFrame;
    cleanupError = singleLayerCleanupError; appliedError = directAppliedError;
}
}
#endif
