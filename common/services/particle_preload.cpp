// libasteroids_particles.so: the Drawing particle backend for render_service without DDGR (gaps.md L10).
//
// The donor's notification delete and clear-all play GEParticleAblationFilter (libgraphics_effect_ext): the card
// dissolves into particles. Its Drawing::ParticleBuilder / ParticleEffect only have a DDGR backend (Huawei's own 2D
// renderer, off here: gaps L3); on Skia the builder is empty, MakeParticleEffect returns null, and the filter falls back
// to drawing the raw card snapshot ~2x over the shade for ~0.6 s (the "dismiss glitch").
//
// render_service_launcher preloads this library. It interposes the exported Drawing particle wrappers (called through
// the PLT from libgraphics_effect_ext) and CoreCanvas::DrawParticle (a symbol-bound vtable slot), and runs the effect on
// the CPU:
//  - update: a C++ port of the filter's one SkSL compute program (recognised by an FNV-1a hash of its text, plus the
//    exact config-block declarations); any other program keeps today's behaviour and is logged.
//  - draw: what DDGR's ParticleEffect::DrawIndirect does (recovered from the donor's libddgr.z.so): one quad per
//    particle, corners +-0.5 * scale around position through the canvas matrix, skipped when activeTime or alpha is
//    below 1e-9; fragment: uv = 2 * corner, discard past 1, color * (1 - smoothstep(0.3, 1, |uv|)); blend mode PLUS.
//    We rasterise the particles into one premultiplied RGBA8 tile and draw it once with PLUS.
// The textures (the card snapshot, the ablation mask) are read back with Image::ReadPixels.
//
// A self-check pins the donor code this relies on (FNV-1a of the function bytes of the wrappers whose object layout we
// write, and of the filter's DrawParticleImage). On a mismatch everything forwards to the originals: today's behaviour,
// logged as ASTEROIDS_PARTICLES DISABLED. Logs go to render_service's stderr (/data/local/tmp/render-stderr.log).
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace OHOS {
namespace Rosen {
namespace Drawing {
class Image;
class SamplingOptions;
class Data;
class ParticleEffect {
public:
    void UpdateConfigData(const std::string& name, const void* data, unsigned int offset, unsigned int size);
    void UpdateConfigImage(const std::string& name, std::shared_ptr<Image> image);
    std::shared_ptr<Data> Serialize() const;
};
class ParticleBuilder {
public:
    ParticleBuilder();
    void AddConfigData(const std::string& name, const std::string& decl, unsigned int size);
    void AddConfigImage(const std::string& name, const Image& image, const SamplingOptions& sampling);
    void SetUpdateCode(const std::string& code);
    std::shared_ptr<ParticleEffect> MakeParticleEffect(unsigned int maxParticleSize);
};
class CoreCanvas {
public:
    void DrawParticle(std::shared_ptr<ParticleEffect> effect);
};
} // namespace Drawing
} // namespace Rosen
} // namespace OHOS

using namespace OHOS::Rosen::Drawing;

namespace {

#define LOGP(...) fprintf(stderr, "ASTEROIDS_PARTICLES " __VA_ARGS__)

// ---- donor pins (Pura 70 Pro+ 7.0.0.107) -----------------------------------------------------------------------------
const uint64_t kUpdateCodeHash = 0x036d7c9e10dfc6faULL;  // GEParticleAblationFilter's compute program, 7214 bytes
struct Pin { const char* sym; size_t size; uint64_t hash; };
const Pin kPins[] = {
    {"_ZN4OHOS5Rosen7Drawing15ParticleBuilderC1Ev", 0xc4, 0x46d191bd8ce21840ULL},
    {"_ZN4OHOS5Rosen7Drawing14ParticleEffectC1Ev", 0xc4, 0xdeee2b0aac490c85ULL},
    {"_ZN4OHOS5Rosen7Drawing10CoreCanvas12DrawParticleENSt3__h10shared_ptrINS1_14ParticleEffectEEE", 0x110,
     0x940ed3000c17ff5aULL},
    {"_ZN4OHOS5Rosen24GEParticleAblationFilter17DrawParticleImageENSt3__h10shared_ptrINS0_7Drawing7SurfaceEEENS3_"
     "INS4_5ImageEEES8_RKNS4_5RectFEff", 0xf94, 0x06fd929ff48be6f8ULL},
};
// The config blocks the program reads, exactly as the filter declares them.
const char* const kDecls[][2] = {
    {"ParticleSystemConfig",
     "\n        vec4 color;\n        vec2 position;\n        vec2 emitSize;\n        vec2 lifeTime;\n"
     "        uint maxParticleCount;\n        uint emitRate;\n        float radius;\n        float radiusRange;\n"
     "        float deltaT;\n\t    float u_aspect;\n        float u_sizeGrowTime;\n        float u_sizeShrinkTime;\n"
     "        float u_sizeMin;\n    "},
    {"WindConfig",
     "\n        vec2 u_wind;\n        float u_density;\n        float u_dragBase;\n        float u_dragRange;\n"
     "        float u_accel;\n    "},
    {"TurbConfig",
     "\n        float u_scale;\n        float u_evo;\n        float u_amp;\n        float u_evoMult;\n"
     "        float u_noiseOffsetX;\n        float u_noiseOffsetY;\n        float u_particlePhase;\n    "},
};

uint64_t Fnv(const void* p, size_t n)
{
    uint64_t h = 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t*)p)[i]) * 0x100000001b3ULL;
    return h;
}

double NowMs()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

// ---- Drawing calls (exported from lib2d_graphics.z.so; objects as opaque storage) -------------------------------------
struct alignas(16) Opaque { unsigned char b[1024]; };
struct ImageInfoRaw { int w, h, colorType, alphaType; void* cs; void* csCtrl; };  // ImageInfo, colour space null
struct SamplingRaw { bool useCubic; float b, c; int filter, mipmap; };              // SamplingOptions
enum { kRGBA8888 = 4, kPremul = 2, kBlendPlus = 12, kFilterLinear = 1 };

struct Api {
    // originals of what we interpose
    void (*builderCtor)(void*);
    void (*builderAddData)(void*, const std::string&, const std::string&, unsigned);
    void (*builderAddImage)(void*, const std::string&, const Image&, const SamplingOptions&);
    void (*builderSetCode)(void*, const std::string&);
    std::shared_ptr<ParticleEffect> (*builderMake)(void*, unsigned);
    void (*effectCtor)(void*);
    void (*effectUpdateData)(void*, const std::string&, const void*, unsigned, unsigned);
    void (*effectUpdateImage)(void*, const std::string&, std::shared_ptr<Image>);
    std::shared_ptr<Data> (*effectSerialize)(const void*);
    void (*canvasDrawParticle)(void*, std::shared_ptr<ParticleEffect>);
    // Drawing calls
    int (*imageWidth)(const void*);
    int (*imageHeight)(const void*);
    bool (*imageReadPixels)(void*, void* bitmap, int, int);
    void (*imageCtor)(void*);
    void (*imageDtor)(void*);
    bool (*imageFromBitmap)(void*, const void* bitmap, bool);
    void (*bitmapCtor)(void*);
    void (*bitmapDtor)(void*);
    bool (*bitmapBuild)(void*, const ImageInfoRaw&, int stride);
    void* (*bitmapPixels)(const void*);
    void (*brushCtor)(void*);
    void (*brushBlend)(void*, const int&);
    void (*canvasAttachBrush)(void*, const void*);
    void (*canvasDetachBrush)(void*);
    void (*canvasDrawImage)(void*, const void*, float, float, const SamplingRaw&);
    void (*canvasSave)(void*);
    void (*canvasRestore)(void*);
    void (*canvasResetMatrix)(void*);
    Opaque (*canvasTotalMatrix)(const void*);
    int (*canvasWidth)(const void*);
    int (*canvasHeight)(const void*);
    void (*matrixDtor)(void*);
    std::shared_ptr<void> (*canvasGpuContext)(void*);
    std::shared_ptr<void> (*surfaceMakeRenderTarget)(void*, bool, const ImageInfoRaw&);
    std::shared_ptr<void> (*surfaceCanvas)(void*);
    std::shared_ptr<void> (*surfaceSnapshot)(const void*);
    void (*canvasClear)(void*, uint32_t);
    void (*canvasDrawImageRect)(void*, const void*, const float (&)[4], const SamplingRaw&);
    float (*matrixGet)(const void*, int);
};
Api g;
std::once_flag gOnce;
void* gCaller = nullptr;  // return address of the first ParticleBuilder() call: the filter's library
bool gEnabled = false;
Opaque gPlusBrush;

template <class F> bool Sym(F& f, void* h, const char* name, std::string& missing)
{
    f = reinterpret_cast<F>(dlsym(h, name));
    if (!f) missing += std::string(" ") + name;
    return f != nullptr;
}

void Init()
{
    std::string miss;
    void* N = RTLD_NEXT;
    void* D = RTLD_DEFAULT;
    Sym(g.builderCtor, N, "_ZN4OHOS5Rosen7Drawing15ParticleBuilderC1Ev", miss);
    Sym(g.builderAddData, N, "_ZN4OHOS5Rosen7Drawing15ParticleBuilder13AddConfigDataERKNSt3__h12basic_stringIcNS3_11"
        "char_traitsIcEENS3_9allocatorIcEEEESB_j", miss);
    Sym(g.builderAddImage, N, "_ZN4OHOS5Rosen7Drawing15ParticleBuilder14AddConfigImageERKNSt3__h12basic_stringIcNS3_"
        "11char_traitsIcEENS3_9allocatorIcEEEERKNS1_5ImageERKNS1_15SamplingOptionsE", miss);
    Sym(g.builderSetCode, N, "_ZN4OHOS5Rosen7Drawing15ParticleBuilder13SetUpdateCodeERKNSt3__h12basic_stringIcNS3_11"
        "char_traitsIcEENS3_9allocatorIcEEEE", miss);
    Sym(g.builderMake, N, "_ZN4OHOS5Rosen7Drawing15ParticleBuilder18MakeParticleEffectEj", miss);
    Sym(g.effectCtor, N, "_ZN4OHOS5Rosen7Drawing14ParticleEffectC1Ev", miss);
    Sym(g.effectUpdateData, N, "_ZN4OHOS5Rosen7Drawing14ParticleEffect16UpdateConfigDataERKNSt3__h12basic_stringIcNS3_"
        "11char_traitsIcEENS3_9allocatorIcEEEEPKvjj", miss);
    Sym(g.effectUpdateImage, N, "_ZN4OHOS5Rosen7Drawing14ParticleEffect17UpdateConfigImageERKNSt3__h12basic_stringIcN"
        "S3_11char_traitsIcEENS3_9allocatorIcEEEENS3_10shared_ptrINS1_5ImageEEE", miss);
    Sym(g.effectSerialize, N, "_ZNK4OHOS5Rosen7Drawing14ParticleEffect9SerializeEv", miss);
    Sym(g.canvasDrawParticle, N, "_ZN4OHOS5Rosen7Drawing10CoreCanvas12DrawParticleENSt3__h10shared_ptrINS1_14Particle"
        "EffectEEE", miss);
    Sym(g.imageWidth, D, "_ZNK4OHOS5Rosen7Drawing5Image8GetWidthEv", miss);
    Sym(g.imageHeight, D, "_ZNK4OHOS5Rosen7Drawing5Image9GetHeightEv", miss);
    Sym(g.imageReadPixels, D, "_ZN4OHOS5Rosen7Drawing5Image10ReadPixelsERNS1_6BitmapEii", miss);
    Sym(g.imageCtor, D, "_ZN4OHOS5Rosen7Drawing5ImageC1Ev", miss);
    Sym(g.imageDtor, D, "_ZN4OHOS5Rosen7Drawing5ImageD1Ev", miss);
    Sym(g.imageFromBitmap, D, "_ZN4OHOS5Rosen7Drawing5Image15BuildFromBitmapERKNS1_6BitmapEb", miss);
    Sym(g.bitmapCtor, D, "_ZN4OHOS5Rosen7Drawing6BitmapC1Ev", miss);
    Sym(g.bitmapDtor, D, "_ZN4OHOS5Rosen7Drawing6BitmapD1Ev", miss);
    Sym(g.bitmapBuild, D, "_ZN4OHOS5Rosen7Drawing6Bitmap5BuildERKNS1_9ImageInfoEi", miss);
    Sym(g.bitmapPixels, D, "_ZNK4OHOS5Rosen7Drawing6Bitmap9GetPixelsEv", miss);
    Sym(g.brushCtor, D, "_ZN4OHOS5Rosen7Drawing5BrushC1Ev", miss);
    Sym(g.brushBlend, D, "_ZN4OHOS5Rosen7Drawing5Brush12SetBlendModeERKNS1_9BlendModeE", miss);
    Sym(g.canvasAttachBrush, D, "_ZN4OHOS5Rosen7Drawing10CoreCanvas11AttachBrushERKNS1_5BrushE", miss);
    Sym(g.canvasDetachBrush, D, "_ZN4OHOS5Rosen7Drawing10CoreCanvas11DetachBrushEv", miss);
    Sym(g.canvasDrawImage, D, "_ZN4OHOS5Rosen7Drawing10CoreCanvas9DrawImageERKNS1_5ImageEffRKNS1_15SamplingOptionsE",
        miss);
    Sym(g.canvasSave, D, "_ZN4OHOS5Rosen7Drawing10CoreCanvas4SaveEv", miss);
    Sym(g.canvasRestore, D, "_ZN4OHOS5Rosen7Drawing10CoreCanvas7RestoreEv", miss);
    Sym(g.canvasResetMatrix, D, "_ZN4OHOS5Rosen7Drawing10CoreCanvas11ResetMatrixEv", miss);
    Sym(g.canvasTotalMatrix, D, "_ZNK4OHOS5Rosen7Drawing10CoreCanvas14GetTotalMatrixEv", miss);
    Sym(g.canvasWidth, D, "_ZNK4OHOS5Rosen7Drawing10CoreCanvas8GetWidthEv", miss);
    Sym(g.canvasHeight, D, "_ZNK4OHOS5Rosen7Drawing10CoreCanvas9GetHeightEv", miss);
    Sym(g.canvasGpuContext, D, "_ZN4OHOS5Rosen7Drawing10CoreCanvas13GetGPUContextEv", miss);
    Sym(g.surfaceMakeRenderTarget, D, "_ZN4OHOS5Rosen7Drawing7Surface16MakeRenderTargetEPNS1_10GPUContextEbRKNS1_9Im"
        "ageInfoE", miss);
    Sym(g.surfaceCanvas, D, "_ZN4OHOS5Rosen7Drawing7Surface9GetCanvasEv", miss);
    Sym(g.surfaceSnapshot, D, "_ZNK4OHOS5Rosen7Drawing7Surface16GetImageSnapshotEv", miss);
    Sym(g.canvasClear, D, "_ZN4OHOS5Rosen7Drawing10CoreCanvas5ClearEj", miss);
    Sym(g.canvasDrawImageRect, D, "_ZN4OHOS5Rosen7Drawing10CoreCanvas13DrawImageRectERKNS1_5ImageERKNS1_5RectFERKNS1_"
        "15SamplingOptionsE", miss);
    Sym(g.matrixDtor, D, "_ZN4OHOS5Rosen7Drawing6MatrixD1Ev", miss);
    Sym(g.matrixGet, D, "_ZNK4OHOS5Rosen7Drawing6Matrix3GetEi", miss);
    if (!miss.empty()) {
        LOGP("DISABLED: missing symbols:%s\n", miss.c_str());
        return;
    }
    // libgraphics_effect_ext is dlopen'ed locally: look its pin up through the library that called the builder.
    void* caller = nullptr;
    Dl_info di;
    if (gCaller && dladdr(gCaller, &di) && di.dli_fname) caller = dlopen(di.dli_fname, RTLD_NOW | RTLD_NOLOAD);
    for (const Pin& p : kPins) {
        void* a = dlsym(RTLD_NEXT, p.sym);  // NEXT: two of them are interposed by this library
        if (!a && caller) a = dlsym(caller, p.sym);
        uint64_t h = a ? Fnv(a, p.size) : 0;
        if (h != p.hash) {
            LOGP("DISABLED: donor code differs from the pinned build (%s: %s, hash %016llx)\n", p.sym,
                 a ? "changed" : "not loaded", (unsigned long long)h);
            return;
        }
    }
    g.brushCtor(&gPlusBrush);
    int plus = kBlendPlus;
    g.brushBlend(&gPlusBrush, plus);
    gEnabled = true;
    LOGP("armed: ParticleBuilder/ParticleEffect/CoreCanvas::DrawParticle on the CPU (DDGR's draw, ablation program)\n");
}

bool Enabled()
{
    // First use, not load time: libgraphics_effect_ext (pinned above) is loaded after render_service starts.
    std::call_once(gOnce, Init);
    return gEnabled;
}

// ---- state behind impl_ ------------------------------------------------------------------------------------------------
const char kMagicBuilder = 0, kMagicEffect = 0;

struct Field { std::string name; uint32_t off; };
struct Block {
    std::string name;
    std::vector<Field> fields;
    std::vector<uint8_t> data;
    int Off(const char* n) const
    {
        for (auto& f : fields) if (f.name == n) return (int)f.off;
        return -1;
    }
};
// The declaration as a uniform block (std430 scalars and vectors: float/int/uint 4, vec2 8, vec3/vec4 16).
bool ParseDecl(const std::string& decl, Block& b)
{
    uint32_t off = 0;
    size_t i = 0;
    while (i < decl.size()) {
        size_t e = decl.find(';', i);
        if (e == std::string::npos) break;
        char type[32], name[64];
        if (sscanf(decl.substr(i, e - i).c_str(), " %31s %63s", type, name) != 2) return false;
        uint32_t sz = 0, al = 0;
        if (!strcmp(type, "float") || !strcmp(type, "uint") || !strcmp(type, "int")) sz = al = 4;
        else if (!strcmp(type, "vec2")) sz = al = 8;
        else if (!strcmp(type, "vec3")) { sz = 12; al = 16; }
        else if (!strcmp(type, "vec4")) sz = al = 16;
        else return false;
        off = (off + al - 1) / al * al;
        b.fields.push_back({name, off});
        off += sz;
        i = e + 1;
    }
    b.data.assign(std::max<uint32_t>(off, 4), 0);
    return true;
}

struct Tex {
    int w = 0, h = 0;
    bool linear = true;
    std::vector<uint8_t> px;  // RGBA8 premultiplied
    std::shared_ptr<Image> pending;  // UpdateConfigImage: read on the next draw that needs it
};

bool ReadImage(const Image* img, Tex& t)
{
    int w = g.imageWidth(img), h = g.imageHeight(img);
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
    Opaque bm;
    g.bitmapCtor(&bm);
    ImageInfoRaw info{w, h, kRGBA8888, kPremul, nullptr, nullptr};
    bool ok = g.bitmapBuild(&bm, info, w * 4) && g.imageReadPixels((void*)img, &bm, 0, 0);
    const uint8_t* p = ok ? (const uint8_t*)g.bitmapPixels(&bm) : nullptr;
    if (p) {
        t.w = w;
        t.h = h;
        t.px.assign(p, p + (size_t)w * h * 4);
    }
    g.bitmapDtor(&bm);
    return p != nullptr;
}

// GLSL sampleLod(tex, uv, 0): clamp to edge, bilinear (or nearest) at texel centres.
void Sample(const Tex& t, float u, float v, float out[4])
{
    if (t.w == 0) { out[0] = out[1] = out[2] = out[3] = 0; return; }
    auto at = [&](int x, int y, int c) {
        x = std::min(std::max(x, 0), t.w - 1);
        y = std::min(std::max(y, 0), t.h - 1);
        return t.px[((size_t)y * t.w + x) * 4 + c] / 255.0f;
    };
    float x = u * t.w - 0.5f, y = v * t.h - 0.5f;
    if (!t.linear) {
        int xi = (int)floorf(u * t.w), yi = (int)floorf(v * t.h);
        for (int c = 0; c < 4; c++) out[c] = at(xi, yi, c);
        return;
    }
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    for (int c = 0; c < 4; c++) {
        float a = at(x0, y0, c) * (1 - fx) + at(x0 + 1, y0, c) * fx;
        float b = at(x0, y0 + 1, c) * (1 - fx) + at(x0 + 1, y0 + 1, c) * fx;
        out[c] = a * (1 - fy) + b * fy;
    }
}

struct Particle {  // DDGR's struct Particle (64 bytes)
    float color[4];
    float initPosition[2];
    float position[2];
    float velocity[2];
    float radius, scale, lifeTime, activeTime;
    float rsvd[2];
};
static_assert(sizeof(Particle) == 64, "DDGR particle layout");

struct BuilderState {
    const char* magic = &kMagicBuilder;
    std::vector<Block> blocks;
    Tex inTexture, mask;
    bool haveIn = false, haveMask = false;
    std::string code;
};

struct EffectState {
    const char* magic = &kMagicEffect;
    std::mutex mu;
    Block sys, wind, turb;
    Tex inTexture, mask;
    std::vector<Particle> ps;
    // ParticleSystemConfig offsets
    int oPos, oEmit, oLife, oMax, oRate, oRadius, oRange, oDt;
    int oWind, oDragBase, oDragRange, oAccel;
    int oScale, oEvo, oAmp, oEvoMult, oNoiseX, oNoiseY, oPhase;
    // stats
    unsigned frames = 0, spawned = 0, maskReads = 0;
    double msRead = 0, msSim = 0, msDraw = 0;
    std::shared_ptr<void> maskSurface;  // Drawing::Surface, a quarter of the mask's size, on render_service's GPU
    int maskSrcW = 0, maskSrcH = 0, maskW = 0, maskH = 0;
    bool maskPrimed = false;
    ~EffectState()
    {
        LOGP("effect done: %u particles, %u spawned, %u frames, %u mask reads (%dx%d read as %dx%d); ms per frame: "
             "read %.2f sim %.2f draw %.2f\n", (unsigned)ps.size(), spawned, frames, maskReads, maskSrcW, maskSrcH,
             mask.w, mask.h, frames ? msRead / frames : 0,
             frames ? msSim / frames : 0, frames ? msDraw / frames : 0);
    }
};

template <class T> T* ImplOf(const void* obj, const char* magic)
{
    void* impl = *(void* const*)((const char*)obj + 8);
    return impl && *(const char* const*)impl == magic ? (T*)impl : nullptr;
}

void RateLimitedLog(const char* what, const std::string& detail)
{
    static std::atomic<int> n{0};
    if (n++ < 20) LOGP("%s%s\n", what, detail.c_str());
}

// ---- the ablation program ----------------------------------------------------------------------------------------------
inline uint32_t Hash(uint32_t x)
{
    x ^= x >> 15; x *= 0x85ebca6bu; x ^= x >> 13; x *= 0xc2b2ae35u; x ^= x >> 16;
    return x;
}
inline float Rand(float mn, float mx, uint32_t seed)
{
    float r = (float)Hash(seed) / (float)0xFFFFFFFFu;
    return mn + r * (mx - mn);
}
struct V3 { float x, y, z; };
struct V4 { float x, y, z, w; };
inline float Mod289(float x) { return x - floorf(x * (1.0f / 289.0f)) * 289.0f; }
inline float Permute(float x) { return Mod289(((x * 34.0f) + 1.0f) * x); }
inline float Step(float edge, float x) { return x < edge ? 0.0f : 1.0f; }
inline float Dot3(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

float Snoise(V3 v)
{
    const float Cx = 1.0f / 6.0f, Cy = 1.0f / 3.0f;
    float s = (v.x + v.y + v.z) * Cy;
    V3 i{floorf(v.x + s), floorf(v.y + s), floorf(v.z + s)};
    float t = (i.x + i.y + i.z) * Cx;
    V3 x0{v.x - i.x + t, v.y - i.y + t, v.z - i.z + t};
    V3 gg{Step(x0.y, x0.x), Step(x0.z, x0.y), Step(x0.x, x0.z)};
    V3 l{1 - gg.x, 1 - gg.y, 1 - gg.z};
    V3 i1{std::min(gg.x, l.z), std::min(gg.y, l.x), std::min(gg.z, l.y)};
    V3 i2{std::max(gg.x, l.z), std::max(gg.y, l.x), std::max(gg.z, l.y)};
    V3 x1{x0.x - i1.x + Cx, x0.y - i1.y + Cx, x0.z - i1.z + Cx};
    V3 x2{x0.x - i2.x + Cy, x0.y - i2.y + Cy, x0.z - i2.z + Cy};
    V3 x3{x0.x - 0.5f, x0.y - 0.5f, x0.z - 0.5f};
    i = {Mod289(i.x), Mod289(i.y), Mod289(i.z)};
    float pz[4] = {i.z + 0, i.z + i1.z, i.z + i2.z, i.z + 1};
    float py[4] = {0, i1.y, i2.y, 1};
    float px[4] = {0, i1.x, i2.x, 1};
    float p[4];
    for (int k = 0; k < 4; k++) p[k] = Permute(Permute(Permute(pz[k]) + i.y + py[k]) + i.x + px[k]);
    const float n_ = 0.142857142857f;
    const float nsx = n_ * 2.0f, nsy = n_ * 0.5f - 1.0f, nsz = n_ * 1.0f;
    float x[4], y[4], h[4];
    for (int k = 0; k < 4; k++) {
        float j = p[k] - 49.0f * floorf(p[k] * nsz * nsz);
        float xf = floorf(j * nsz);
        float yf = floorf(j - 7.0f * xf);
        x[k] = xf * nsx + nsy;
        y[k] = yf * nsx + nsy;
        h[k] = 1.0f - fabsf(x[k]) - fabsf(y[k]);
    }
    V4 b0{x[0], x[1], y[0], y[1]}, b1{x[2], x[3], y[2], y[3]};
    V4 s0{floorf(b0.x) * 2 + 1, floorf(b0.y) * 2 + 1, floorf(b0.z) * 2 + 1, floorf(b0.w) * 2 + 1};
    V4 s1{floorf(b1.x) * 2 + 1, floorf(b1.y) * 2 + 1, floorf(b1.z) * 2 + 1, floorf(b1.w) * 2 + 1};
    float sh[4];
    for (int k = 0; k < 4; k++) sh[k] = -Step(h[k], 0.0f);
    // a0 = b0.xzyw + s0.xzyw * sh.xxyy; a1 = b1.xzyw + s1.xzyw * sh.zzww
    V4 a0{b0.x + s0.x * sh[0], b0.z + s0.z * sh[0], b0.y + s0.y * sh[1], b0.w + s0.w * sh[1]};
    V4 a1{b1.x + s1.x * sh[2], b1.z + s1.z * sh[2], b1.y + s1.y * sh[3], b1.w + s1.w * sh[3]};
    V3 p0{a0.x, a0.y, h[0]}, p1{a0.z, a0.w, h[1]}, p2{a1.x, a1.y, h[2]}, p3{a1.z, a1.w, h[3]};
    auto inv = [](float r) { return 1.79284291400159f - 0.85373472095314f * r; };
    float n0 = inv(Dot3(p0, p0)), n1 = inv(Dot3(p1, p1)), n2 = inv(Dot3(p2, p2)), n3 = inv(Dot3(p3, p3));
    p0 = {p0.x * n0, p0.y * n0, p0.z * n0};
    p1 = {p1.x * n1, p1.y * n1, p1.z * n1};
    p2 = {p2.x * n2, p2.y * n2, p2.z * n2};
    p3 = {p3.x * n3, p3.y * n3, p3.z * n3};
    float m[4] = {std::max(0.6f - Dot3(x0, x0), 0.0f), std::max(0.6f - Dot3(x1, x1), 0.0f),
                  std::max(0.6f - Dot3(x2, x2), 0.0f), std::max(0.6f - Dot3(x3, x3), 0.0f)};
    for (float& e : m) e = e * e;
    float d[4] = {Dot3(p0, x0), Dot3(p1, x1), Dot3(p2, x2), Dot3(p3, x3)};
    float r = 0;
    for (int k = 0; k < 4; k++) r += m[k] * m[k] * d[k];
    return 42.0f * r;
}
inline float Fbm(V3 p) { return Snoise(p) * 1.118f; }

template <class T> T Get(const Block& b, int off) { T v; memcpy(&v, b.data.data() + off, sizeof v); return v; }

void CreateNewParticle(EffectState& s, uint32_t index)
{
    const Block& c = s.sys;
    float posX = Get<float>(c, s.oPos), posY = Get<float>(c, s.oPos + 4);
    float emX = Get<float>(c, s.oEmit), emY = Get<float>(c, s.oEmit + 4);
    float px = Rand(posX, posX + emX, index + 1);
    float py = Rand(posY, posY + emY, index + 3);
    float u = (px - posX) / emX, v = (py - posY) / emY;
    float mask[4], src[4];
    Sample(s.mask, u, v, mask);
    Sample(s.inTexture, u, v, src);
    Particle& p = s.ps[index];
    if (src[3] < 1.0f / 255.0f) {
        p.activeTime = -1.0f;
        p.position[0] = p.position[1] = -1.0f;
        return;
    }
    if (mask[3] > 0.9f * src[3]) return;
    p.position[0] = p.initPosition[0] = px;
    p.position[1] = p.initPosition[1] = py;
    p.lifeTime = std::max(Rand(Get<float>(c, s.oLife), Get<float>(c, s.oLife + 4), index + 8), 0.001f);
    float a = std::max(src[3], 1.0f / 255.0f);
    p.color[0] = src[0] / a;
    p.color[1] = src[1] / a;
    p.color[2] = src[2] / a;
    p.color[3] = Rand(0.6f, 1.0f, index + 13);
    if (p.color[0] < 0.1961f && p.color[1] < 0.1961f && p.color[2] < 0.1961f)
        p.color[0] = p.color[1] = p.color[2] = 0.1961f;
    float radius = Get<float>(c, s.oRadius), range = Get<float>(c, s.oRange);
    p.radius = Rand(radius - range, radius + range, index);
    p.scale = 0.0f;
    p.activeTime += Get<float>(c, s.oDt);
    s.spawned++;
}

void UpdateParticle(EffectState& s, int index, float deltaT)
{
    Particle& p = s.ps[index];
    if (p.activeTime < 0.0f) return;
    p.activeTime += deltaT;
    if (p.activeTime >= p.lifeTime) {
        p.activeTime = -1;
        p.position[0] = p.position[1] = -1.0f;
        return;
    }
    float posX = p.initPosition[0], posY = p.initPosition[1];
    float dt = p.activeTime;
    const Block &w = s.wind, &t = s.turb;
    float windX = Get<float>(w, s.oWind), windY = -Get<float>(w, s.oWind + 4);
    float accel = Get<float>(w, s.oAccel);
    float aRand = Rand(0.0f, 1.0f, index + 11);
    float randFactor = Get<float>(w, s.oDragBase) + aRand * Get<float>(w, s.oDragRange);
    float k = accel * dt * dt * 0.5f * randFactor;
    float turbFreq = 500.0f / (Get<float>(t, s.oScale) + 50.0f);
    float turbEvoTime = dt * Get<float>(t, s.oEvo) * Get<float>(t, s.oEvoMult);
    float r12 = Rand(0.0f, 1.0f, index + 12) * 10000.0f;
    float timeOffset = (r12 - 100.0f * floorf(r12 / 100.0f)) / 1000.0f;
    float particlePhase = aRand * Get<float>(t, s.oPhase);
    V3 sp{p.initPosition[0] * turbFreq, p.initPosition[1] * turbFreq, turbEvoTime + timeOffset + particlePhase};
    float noiseX = Fbm(sp);
    float noiseY = Fbm({sp.x + Get<float>(t, s.oNoiseX), sp.y + Get<float>(t, s.oNoiseY), sp.z});
    float amp = Get<float>(t, s.oAmp);
    posX += noiseX * amp * dt + windX * k;
    posY += noiseY * amp * dt + windY * k;
    p.position[0] = posX;
    p.position[1] = posY;
    float lifeRatio = p.activeTime / p.lifeTime;
    float grow = std::min(std::max(lifeRatio / 0.2f, 0.0f), 1.0f);
    float fade = std::min(std::max((1.0f - lifeRatio) / 0.4f, 0.0f), 1.0f);
    p.scale = p.radius * grow * fade;
}

void Simulate(EffectState& s)
{
    uint32_t maxCount = Get<uint32_t>(s.sys, s.oMax);
    uint32_t emitRate = Get<uint32_t>(s.sys, s.oRate);
    float deltaT = Get<float>(s.sys, s.oDt);
    uint32_t n = std::min<uint32_t>(maxCount, (uint32_t)s.ps.size());
    for (uint32_t i = 0; i < n; i++) {
        Particle& p = s.ps[i];
        if (p.activeTime == 0.0f && p.position[0] == 0.0f && p.position[1] == 0.0f) {
            if (emitRate > 0) CreateNewParticle(s, i);
        } else {
            UpdateParticle(s, (int)i, deltaT);
        }
    }
}

bool NeedsMask(const EffectState& s)
{
    if (Get<uint32_t>(s.sys, s.oRate) == 0) return false;
    uint32_t n = std::min<uint32_t>(Get<uint32_t>(s.sys, s.oMax), (uint32_t)s.ps.size());
    for (uint32_t i = 0; i < n; i++)
        if (s.ps[i].activeTime == 0.0f && s.ps[i].position[0] == 0.0f && s.ps[i].position[1] == 0.0f) return true;
    return false;
}

inline float Smoothstep(float e0, float e1, float x)
{
    float t = std::min(std::max((x - e0) / (e1 - e0), 0.0f), 1.0f);
    return t * t * (3 - 2 * t);
}

// DDGR's particle quad, rasterised into one tile in device space and drawn with PLUS.
void Draw(void* canvas, EffectState& s)
{
    Opaque mx = g.canvasTotalMatrix(canvas);
    float M[9];
    for (int i = 0; i < 9; i++) M[i] = g.matrixGet(&mx, i);
    g.matrixDtor(&mx);
    if (M[6] != 0 || M[7] != 0 || M[8] != 1) RateLimitedLog("perspective canvas matrix: drawn affine", "");
    float det = M[0] * M[4] - M[1] * M[3];
    if (fabsf(det) < 1e-12f) return;
    float i00 = M[4] / det, i01 = -M[1] / det, i10 = -M[3] / det, i11 = M[0] / det;
    int W = g.canvasWidth(canvas), H = g.canvasHeight(canvas);
    if (W <= 0 || H <= 0) return;
    struct Q { float cx, cy, s, ex, ey; const Particle* p; };
    std::vector<Q> qs;
    qs.reserve(s.ps.size());
    float bx0 = 1e30f, by0 = 1e30f, bx1 = -1e30f, by1 = -1e30f;
    const float eps = 0.000000001f;
    for (const Particle& p : s.ps) {
        if (p.activeTime < eps || p.color[3] < eps || p.scale <= 0) continue;
        float cx = M[0] * p.position[0] + M[1] * p.position[1] + M[2];
        float cy = M[3] * p.position[0] + M[4] * p.position[1] + M[5];
        float ex = 0.5f * p.scale * (fabsf(M[0]) + fabsf(M[1]));
        float ey = 0.5f * p.scale * (fabsf(M[3]) + fabsf(M[4]));
        qs.push_back({cx, cy, p.scale, ex, ey, &p});
        bx0 = std::min(bx0, cx - ex); by0 = std::min(by0, cy - ey);
        bx1 = std::max(bx1, cx + ex); by1 = std::max(by1, cy + ey);
    }
    int x0 = std::max(0, (int)floorf(bx0)), y0 = std::max(0, (int)floorf(by0));
    int x1 = std::min(W, (int)ceilf(bx1) + 1), y1 = std::min(H, (int)ceilf(by1) + 1);
    if (qs.empty() || x1 <= x0 || y1 <= y0) return;
    int tw = x1 - x0, th = y1 - y0;
    std::vector<float> acc((size_t)tw * th * 4, 0.0f);
    for (const Q& q : qs) {
        int qx0 = std::max(x0, (int)floorf(q.cx - q.ex)), qx1 = std::min(x1 - 1, (int)ceilf(q.cx + q.ex));
        int qy0 = std::max(y0, (int)floorf(q.cy - q.ey)), qy1 = std::min(y1 - 1, (int)ceilf(q.cy + q.ey));
        for (int y = qy0; y <= qy1; y++) {
            for (int x = qx0; x <= qx1; x++) {
                float dx = x + 0.5f - q.cx, dy = y + 0.5f - q.cy;
                // local offset / scale = inLocalPos in [-0.5, 0.5]; uv = 2 * inLocalPos
                float lx = (i00 * dx + i01 * dy) / q.s * 2.0f, ly = (i10 * dx + i11 * dy) / q.s * 2.0f;
                if (fabsf(lx) > 1.0f || fabsf(ly) > 1.0f) continue;
                float dist = sqrtf(lx * lx + ly * ly);
                if (dist > 1.0f) continue;
                float a = 1.0f - Smoothstep(0.3f, 1.0f, dist);
                float* o = &acc[((size_t)(y - y0) * tw + (x - x0)) * 4];
                for (int c = 0; c < 4; c++) o[c] += q.p->color[c] * a;
            }
        }
    }
    Opaque bm, img;
    g.bitmapCtor(&bm);
    ImageInfoRaw info{tw, th, kRGBA8888, kPremul, nullptr, nullptr};
    uint8_t* dst = g.bitmapBuild(&bm, info, tw * 4) ? (uint8_t*)g.bitmapPixels(&bm) : nullptr;
    if (dst) {
        for (size_t i = 0; i < acc.size(); i++)
            dst[i] = (uint8_t)(std::min(std::max(acc[i], 0.0f), 1.0f) * 255.0f + 0.5f);
        g.imageCtor(&img);
        if (g.imageFromBitmap(&img, &bm, false)) {
            SamplingRaw nearest{false, 0, 0, 0, 0};
            g.canvasSave(canvas);
            g.canvasResetMatrix(canvas);
            g.canvasAttachBrush(canvas, &gPlusBrush);
            g.canvasDrawImage(canvas, &img, (float)x0, (float)y0, nearest);
            g.canvasDetachBrush(canvas);
            g.canvasRestore(canvas);
        } else {
            RateLimitedLog("Image::BuildFromBitmap failed", "");
        }
        g.imageDtor(&img);
    } else {
        RateLimitedLog("Bitmap::Build failed", "");
    }
    g.bitmapDtor(&bm);
}

// The ablation mask, drawn into a quarter-size render target on the GPU and read back from there one frame later.
// A synchronous full-size read cost ~5 ms per frame on render_service's thread, mostly waiting for the GPU; reading
// last frame's copy finds it already rendered. The cost: spawning sees the mask one frame late (the first frame reads
// synchronously), and the program samples it bilinearly at normalised uv from a 1/4-size copy, so the spawn front
// moves by at most ~2 source pixels.
bool MaskSurface(void* canvas, EffectState& s, const Image* img)
{
    int w0 = g.imageWidth(img), h0 = g.imageHeight(img);
    if (w0 <= 0 || h0 <= 0) return false;
    if (s.maskSurface && s.maskSrcW == w0 && s.maskSrcH == h0) return true;
    int w = std::max(1, (w0 + 3) / 4), h = std::max(1, (h0 + 3) / 4);
    std::shared_ptr<void> ctx = g.canvasGpuContext(canvas);
    ImageInfoRaw info{w, h, kRGBA8888, kPremul, nullptr, nullptr};
    s.maskSurface = ctx ? g.surfaceMakeRenderTarget(ctx.get(), true, info) : nullptr;
    s.maskSrcW = w0;
    s.maskSrcH = h0;
    s.maskPrimed = false;
    s.maskW = w;
    s.maskH = h;
    return s.maskSurface != nullptr;
}

bool DrawMask(EffectState& s, const Image* img)
{
    std::shared_ptr<void> c = g.surfaceCanvas(s.maskSurface.get());
    if (!c) return false;
    SamplingRaw linear{false, 0, 0, kFilterLinear, 0};
    float dst[4] = {0, 0, (float)s.maskW, (float)s.maskH};
    g.canvasClear(c.get(), 0);
    g.canvasDrawImageRect(c.get(), img, dst, linear);
    return true;
}

bool ReadMaskSurface(EffectState& s)
{
    std::shared_ptr<void> snap = g.surfaceSnapshot(s.maskSurface.get());
    return snap && ReadImage((const Image*)snap.get(), s.mask);
}

bool ReadMask(void* canvas, EffectState& s, const Image* img)
{
    if (!MaskSurface(canvas, s, img)) {
        RateLimitedLog("mask render target failed: mask read at full size, synchronously", "");
        return ReadImage(img, s.mask);
    }
    bool ok = true;
    if (s.maskPrimed) {
        ok = ReadMaskSurface(s);  // last frame's mask, rendered by now
        if (!DrawMask(s, img)) s.maskPrimed = false;
    } else {
        ok = DrawMask(s, img) && ReadMaskSurface(s);  // first frame: wait for it
        s.maskPrimed = ok;
    }
    return ok;
}

} // namespace

// ---- interposed wrappers ----------------------------------------------------------------------------------------------
ParticleBuilder::ParticleBuilder()
{
    if (!gCaller) gCaller = __builtin_return_address(0);
    std::call_once(gOnce, Init);
    if (!g.builderCtor) abort();  // nothing to forward to: lib2d_graphics without particles is not this donor
    g.builderCtor(this);  // vtable; impl_ null on Skia (logs "does not support particle builder")
    if (!gEnabled) return;
    auto st = std::make_shared<BuilderState>();
    new ((char*)this + 8) std::shared_ptr<BuilderState>(std::move(st));  // released by ~ParticleBuilder
}

void ParticleBuilder::AddConfigData(const std::string& name, const std::string& decl, unsigned int size)
{
    BuilderState* st = Enabled() ? ImplOf<BuilderState>(this, &kMagicBuilder) : nullptr;
    if (!st) return g.builderAddData(this, name, decl, size);
    Block b;
    b.name = name;
    if (!ParseDecl(decl, b) || b.data.size() > size + 16) {
        RateLimitedLog("config block not understood: ", name);
        b.fields.clear();
    }
    b.data.assign(std::max<size_t>(b.data.size(), size), 0);
    for (auto& d : kDecls)
        if (name == d[0] && decl != d[1]) { RateLimitedLog("config block differs from the pinned program: ", name); b.fields.clear(); }
    st->blocks.push_back(std::move(b));
}

void ParticleBuilder::AddConfigImage(const std::string& name, const Image& image, const SamplingOptions& sampling)
{
    BuilderState* st = Enabled() ? ImplOf<BuilderState>(this, &kMagicBuilder) : nullptr;
    if (!st) return g.builderAddImage(this, name, image, sampling);
    Tex* t = name == "inTexture" ? &st->inTexture : name == "ablationMaskTexture" ? &st->mask : nullptr;
    if (!t) { RateLimitedLog("unknown config image: ", name); return; }
    SamplingRaw sr;
    memcpy(&sr, &sampling, sizeof sr);
    t->linear = sr.useCubic || sr.filter == kFilterLinear;
    bool ok = ReadImage(&image, *t);
    if (!ok) RateLimitedLog("ReadPixels failed for ", name);
    (t == &st->inTexture ? st->haveIn : st->haveMask) = ok;
}

void ParticleBuilder::SetUpdateCode(const std::string& code)
{
    BuilderState* st = Enabled() ? ImplOf<BuilderState>(this, &kMagicBuilder) : nullptr;
    if (!st) return g.builderSetCode(this, code);
    st->code = code;
}

std::shared_ptr<ParticleEffect> ParticleBuilder::MakeParticleEffect(unsigned int maxParticleSize)
{
    BuilderState* st = Enabled() ? ImplOf<BuilderState>(this, &kMagicBuilder) : nullptr;
    if (!st) return g.builderMake(this, maxParticleSize);
    uint64_t h = Fnv(st->code.data(), st->code.size());
    if (h != kUpdateCodeHash) {
        char d[96];
        snprintf(d, sizeof d, "hash %016llx, %zu bytes: no CPU port, effect not built (DDGR-only)",
                 (unsigned long long)h, st->code.size());
        RateLimitedLog("unknown particle update program ", d);
        return {};
    }
    auto es = std::make_shared<EffectState>();
    for (auto& b : st->blocks) {
        if (b.name == "ParticleSystemConfig") es->sys = b;
        else if (b.name == "WindConfig") es->wind = b;
        else if (b.name == "TurbConfig") es->turb = b;
    }
    EffectState& s = *es;
    int* offs[] = {&s.oPos, &s.oEmit, &s.oLife, &s.oMax, &s.oRate, &s.oRadius, &s.oRange, &s.oDt,
                   &s.oWind, &s.oDragBase, &s.oDragRange, &s.oAccel,
                   &s.oScale, &s.oEvo, &s.oAmp, &s.oEvoMult, &s.oNoiseX, &s.oNoiseY, &s.oPhase};
    const char* names[] = {"position", "emitSize", "lifeTime", "maxParticleCount", "emitRate", "radius",
                           "radiusRange", "deltaT", "u_wind", "u_dragBase", "u_dragRange", "u_accel",
                           "u_scale", "u_evo", "u_amp", "u_evoMult", "u_noiseOffsetX", "u_noiseOffsetY",
                           "u_particlePhase"};
    for (int i = 0; i < 19; i++) {
        const Block& b = i < 8 ? s.sys : i < 12 ? s.wind : s.turb;
        *offs[i] = b.Off(names[i]);
        if (*offs[i] < 0) { RateLimitedLog("config field missing: ", names[i]); return {}; }
    }
    if (!st->haveIn || maxParticleSize == 0 || maxParticleSize > (1u << 20)) {
        RateLimitedLog("effect not built: ", st->haveIn ? "particle count out of range" : "no inTexture pixels");
        return {};
    }
    s.inTexture = st->inTexture;
    s.mask = st->mask;
    s.ps.assign(maxParticleSize, Particle{});
    // A genuine Drawing::ParticleEffect (its vtable, as the donor's code expects) with our state as impl_.
    struct alignas(16) Obj { unsigned char b[24]; };
    Obj* o = new Obj;
    g.effectCtor(o);  // impl_ null on Skia
    new (o->b + 8) std::shared_ptr<EffectState>(std::move(es));
    return std::shared_ptr<ParticleEffect>((ParticleEffect*)o, [](ParticleEffect* e) {
        ((std::shared_ptr<EffectState>*)((char*)e + 8))->~shared_ptr();
        delete (Obj*)e;
    });
}

void ParticleEffect::UpdateConfigData(const std::string& name, const void* data, unsigned int offset, unsigned int size)
{
    EffectState* st = Enabled() ? ImplOf<EffectState>(this, &kMagicEffect) : nullptr;
    if (!st) return g.effectUpdateData(this, name, data, offset, size);
    std::lock_guard<std::mutex> l(st->mu);
    Block* b = name == "ParticleSystemConfig" ? &st->sys : name == "WindConfig" ? &st->wind
             : name == "TurbConfig" ? &st->turb : nullptr;
    if (!b || !data || (size_t)offset + size > b->data.size()) {
        RateLimitedLog("UpdateConfigData rejected: ", name);
        return;
    }
    memcpy(b->data.data() + offset, data, size);
}

void ParticleEffect::UpdateConfigImage(const std::string& name, std::shared_ptr<Image> image)
{
    EffectState* st = Enabled() ? ImplOf<EffectState>(this, &kMagicEffect) : nullptr;
    if (!st) return g.effectUpdateImage(this, name, std::move(image));
    std::lock_guard<std::mutex> l(st->mu);
    if (name == "ablationMaskTexture") st->mask.pending = std::move(image);
    else if (name == "inTexture") st->inTexture.pending = std::move(image);
    else RateLimitedLog("unknown config image: ", name);
}

std::shared_ptr<Data> ParticleEffect::Serialize() const
{
    if (Enabled() && ImplOf<EffectState>(this, &kMagicEffect)) {
        RateLimitedLog("Serialize of a CPU particle effect: not supported, recorded draw dropped", "");
        return {};
    }
    return g.effectSerialize(this);
}

void CoreCanvas::DrawParticle(std::shared_ptr<ParticleEffect> effect)
{
    EffectState* st = effect && Enabled() ? ImplOf<EffectState>(effect.get(), &kMagicEffect) : nullptr;
    if (!st) return g.canvasDrawParticle(this, std::move(effect));
    std::lock_guard<std::mutex> l(st->mu);
    double t0 = NowMs();
    if (st->inTexture.pending) {
        ReadImage(st->inTexture.pending.get(), st->inTexture);
        st->inTexture.pending.reset();
    }
    if (st->mask.pending) {
        // Only while particles wait to spawn: after that the program never samples the mask again.
        if (NeedsMask(*st)) {
            if (ReadMask(this, *st, st->mask.pending.get())) st->maskReads++;
            else RateLimitedLog("ReadPixels failed for ablationMaskTexture", "");
        }
        st->mask.pending.reset();
    }
    double t1 = NowMs();
    Simulate(*st);
    double t2 = NowMs();
    Draw(this, *st);
    double t3 = NowMs();
    st->frames++;
    st->msRead += t1 - t0;
    st->msSim += t2 - t1;
    st->msDraw += t3 - t2;
}
