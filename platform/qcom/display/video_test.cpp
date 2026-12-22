// Host regression test: c++ -std=c++17 -fsanitize=address,undefined video_test.cpp -o /tmp/video-test && /tmp/video-test
#include "buffer_meta.h"
#include <cassert>
#include <utility>
#include <vector>

int main()
{
    // 720-wide QTI buffers pad each chroma row to 368 bytes. Check both row boundaries and NV12 byte order.
    constexpr AncoVideoSource v{720, 4, 720, 2880, 3616, 368, 4352, 768};
    std::vector<uint8_t> in(v.sourceSize, 0), out(768 * 6, 255);
    in[720 * 3 + 719] = 100;
    in[v.crOffset + 367] = 99;
    in[v.crOffset + 368] = 42;
    in[v.cbOffset + 368] = 21;
    in[v.cbOffset + 368 + 359] = 19;
    RepackYv12(in.data(), out.data(), v);
    assert(out[768 * 3 + 719] == 100 && out[768 * 3 + 720] == 255);
    assert(out[768 * 4 + 720] == 255 && out[768 * 5] == 21 && out[768 * 5 + 1] == 42);
    assert(out[768 * 5 + 718] == 19 && out.back() == 255);
    // The same buffer through the layout check, with gralloc's page rounding; then wrong pitches, sizes and odd widths.
    AncoVideoSource p;
    assert(AncoPlanes(AncoLayout::YV12, 720, 4, 720, 4, 8448, p) == false);  // more than a page left over
    assert(AncoPlanes(AncoLayout::YV12, 720, 4, 720, 4, 4352, p) && p.crOffset == 2880 && p.cbOffset == 3616 && p.cpitch == 368);
    assert(AncoPlanes(AncoLayout::YV12, 960, 720, 960, 720, 1040384, p));
    assert(!AncoPlanes(AncoLayout::YV12, 719, 4, 720, 4, 4352, p) && !AncoPlanes(AncoLayout::YV12, 720, 4, 720, 4, 4000, p));
    // The hardware decoder's NV12: 1080 rows in 1088, chroma after the 1088; 1080 wide in 1152 bytes. P010 likewise.
    for (AncoLayout l : {AncoLayout::NV12, AncoLayout::P010}) {
        const int bytes = l == AncoLayout::P010 ? 2 : 1;
        for (auto [w, h] : {std::pair{1920, 1080}, {1080, 1920}, {1280, 720}, {854, 480}}) {
            const int pitch = (w + 127) & ~127, rows = (h + 31) & ~31;
            // Exactly the bytes the planes need, so the sanitizer sees any read past them.
            const uint64_t need = uint64_t(pitch) * bytes * (rows + h / 2);
            assert(AncoPlanes(l, w, h, pitch, rows, need, p) && p.crOffset == uint64_t(pitch) * bytes * rows);
            assert(!AncoPlanes(l, w, h, pitch, rows, need - 1, p) && !AncoPlanes(l, w, h, pitch - 64, rows, need, p));
            assert(!AncoPlanes(l, w, h, pitch, rows + 32, need * 2, p) && !AncoPlanes(l, w, h, pitch, h - 2, need, p));
            assert(AncoPlanes(l, w, h, pitch, rows, need, p));
            p.copyStride = uint64_t(pitch);
            std::vector<uint8_t> src(need, 200), dst(uint64_t(pitch) * h * 3 / 2, 255);  // 200: padding that must not show
            auto value = [](int x, int y) { return uint8_t((x * 7 + y * 13) % 199); };
            for (int y = 0; y < h * 3 / 2; ++y)
                for (int x = 0; x < w; ++x)
                    src[uint64_t(p.pitch) * (y < h ? y : rows + y - h) + x * bytes + bytes - 1] = value(x, y);
            Repack(src.data(), dst.data(), p);
            for (int y = 0; y < h * 3 / 2; ++y)
                for (int x = 0; x < pitch; ++x) assert(dst[uint64_t(pitch) * y + x] == (x < w ? value(x, y) : 255));
        }
    }
    CropStore page{};
    uint32_t colour[] = {1, 1, 1, 0};
    StoreColour(&page, QtiColour(colour, 1280));
    colour[1] = 0;
    StoreColour(&page, QtiColour(colour, 1280));
    CmColorSpaceInfo info{};
    __builtin_memcpy(&info, page.Value(1), sizeof(info));
    assert(page.present == 3 && page.Length(1) == 16 && page.Length(2) == 4);
    assert(info.matrix == CM_MATRIX_BT709 && info.range == CM_RANGE_LIMITED);
    colour[3] = 6;
    assert(QtiColour(colour, 1280).matrix == CM_MATRIX_BT601_N);
}
