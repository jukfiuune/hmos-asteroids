// Host regression test: c++ -std=c++17 -fsanitize=address,undefined video_test.cpp -o /tmp/video-test && /tmp/video-test
#include "buffer_meta.h"
#include <cassert>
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
