/* decodetest <file> <codec name> [crc]: decodes the video track through the NDK's MediaCodec without a surface: frames, speed,
 * and with crc a CRC-32 of every frame's visible Y, U and V, so a hardware and a software run of an 8-bit clip compare. */
#include <fcntl.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
static uint32_t tab[8][256], crc = ~0u;
static void init(void)
{
    for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? c >> 1 ^ 0xEDB88320 : c >> 1; tab[0][i] = c; }
    for (int i = 0; i < 256; i++) for (int k = 1; k < 8; k++) tab[k][i] = tab[k-1][i] >> 8 ^ tab[0][tab[k-1][i] & 255];
}
static void add(const uint8_t *p, size_t n)
{
    for (; n >= 8; n -= 8, p += 8) {
        uint32_t a, b; memcpy(&a, p, 4); memcpy(&b, p + 4, 4); a ^= crc;
        crc = tab[7][a & 255] ^ tab[6][a >> 8 & 255] ^ tab[5][a >> 16 & 255] ^ tab[4][a >> 24] ^ tab[3][b & 255] ^ tab[2][b >> 8 & 255] ^ tab[1][b >> 16 & 255] ^ tab[0][b >> 24];
    }
    while (n--) crc = crc >> 8 ^ tab[0][(crc ^ *p++) & 255];
}
/* MediaImage2 (media/hardware/VideoAPI.h), the "image-data" of an output format. */
static struct { uint32_t type, planes, w, h, bits, alloc; struct { uint32_t off; int32_t col, row; uint32_t hs, vs; } p[4]; } img;
static uint8_t line[8192];
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
int main(int argc, char **argv)
{
    setbuf(stdout, 0);
    if (argc < 3) return 2;
    const int want = argc > 3; init();
    int fd = open(argv[1], O_RDONLY); struct stat st;
    if (fd < 0 || fstat(fd, &st)) { perror(argv[1]); return 2; }
    AMediaExtractor *ex = AMediaExtractor_new();
    int rc = AMediaExtractor_setDataSourceFd(ex, fd, 0, st.st_size);
    if (rc) { printf("RESULT %s extractor %d\n", argv[2], rc); return 2; }
    AMediaFormat *f = 0; const char *mime = "";
    for (size_t i = 0; i < AMediaExtractor_getTrackCount(ex); i++) {
        AMediaFormat *t = AMediaExtractor_getTrackFormat(ex, i);
        if (AMediaFormat_getString(t, "mime", &mime) && !strncmp(mime, "video/", 6)) { f = t; AMediaExtractor_selectTrack(ex, i); break; }
    }
    AMediaCodec *c = AMediaCodec_createCodecByName(argv[2]);
    if (!f || !c) { printf("RESULT %s absent\n", argv[2]); return 3; }
    AMediaFormat_setInt32(f, "color-format", 0x7F420888);
    if ((rc = AMediaCodec_configure(c, f, 0, 0, 0)) || (rc = AMediaCodec_start(c))) { printf("RESULT %s FAILED to start: %d\n", argv[2], rc); return 1; }
    int frames = 0, in = 0, done = 0, w = 0, h = 0, stride = 0, rows = 0, col = 0, l = 0, t = 0;
    double t0 = now(), last = t0;
    while (!done) {
        ssize_t i = in ? -1 : AMediaCodec_dequeueInputBuffer(c, 2000);
        if (i >= 0) {
            size_t cap; uint8_t *b = AMediaCodec_getInputBuffer(c, i, &cap);
            ssize_t n = AMediaExtractor_readSampleData(ex, b, cap);
            if (n < 0) { AMediaCodec_queueInputBuffer(c, i, 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM); in = 1; }
            else { AMediaCodec_queueInputBuffer(c, i, 0, n, AMediaExtractor_getSampleTime(ex), 0); AMediaExtractor_advance(ex); }
        }
        AMediaCodecBufferInfo bi; ssize_t o = AMediaCodec_dequeueOutputBuffer(c, &bi, 2000);
        if (o == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat *g = AMediaCodec_getOutputFormat(c); int r = 0, bo = 0;
            AMediaFormat_getInt32(g, "width", &w); AMediaFormat_getInt32(g, "height", &h); l = t = 0;
            if (AMediaFormat_getRect(g, "crop", &l, &t, &r, &bo)) { w = r - l + 1; h = bo - t + 1; }
            stride = w; rows = h;
            AMediaFormat_getInt32(g, "stride", &stride); AMediaFormat_getInt32(g, "slice-height", &rows); AMediaFormat_getInt32(g, "color-format", &col);
            printf("format %dx%d stride %d rows %d colour %d after %d frames\n", w, h, stride, rows, col, frames);
            void *d; size_t n; memset(&img, 0, sizeof(img));
            if (AMediaFormat_getBuffer(g, "image-data", &d, &n) && n >= sizeof(img)) memcpy(&img, d, sizeof(img));
            printf("image type %u planes %u %ux%u bits %u/%u Y %u+%d*%d U %u+%d*%d V %u+%d*%d\n", img.type, img.planes, img.w, img.h, img.bits, img.alloc, img.p[0].off,
                img.p[0].row, img.p[0].col, img.p[1].off, img.p[1].row, img.p[1].col, img.p[2].off, img.p[2].row, img.p[2].col);
            AMediaFormat_delete(g);
        } else if (o >= 0) {
            size_t cap; uint8_t *b = AMediaCodec_getOutputBuffer(c, o, &cap);
            if (bi.size > 0) {
                frames++; last = now();
                if (want && img.type == 1 && img.planes == 3 && b) {
                    b += bi.offset;
                    for (int k = 0; k < 3; k++) {
                        const int sx = img.p[k].hs, sy = img.p[k].vs, cw = (w + sx - 1) / sx, ch = (h + sy - 1) / sy, by = img.alloc / 8;
                        for (int y = 0; y < ch; y++) {
                            const uint8_t *q = b + img.p[k].off + (int64_t)img.p[k].row * (y + t / sy) + (int64_t)img.p[k].col * (l / sx);
                            if ((size_t)(q - b) + (size_t)(cw - 1) * img.p[k].col + bi.offset >= cap) { puts("RESULT plane outside the buffer"); return 1; }
                            if (img.p[k].col == 1) { add(q, cw); continue; }
                            for (int x = 0; x < cw; x++) line[x] = q[(size_t)x * img.p[k].col + by - 1];
                            add(line, cw);
                        }
                    }
                } else if (want && frames == 1) printf("no checksum: image type %u planes %u\n", img.type, img.planes);
            }
            done = !!(bi.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
            AMediaCodec_releaseOutputBuffer(c, o, false);
        } else if (o != AMEDIACODEC_INFO_TRY_AGAIN_LATER && o != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) { printf("RESULT %s ERROR %zd after %d frames\n", argv[2], o, frames); return 1; }
        if (now() - last > 5000) { printf("RESULT %s STALLED after %d frames\n", argv[2], frames); return 1; }
    }
    const double ms = last - t0;
    printf("RESULT %s %s frames %d fps %.0f", argv[2], mime, frames, frames * 1000 / ms);
    if (want) printf(" crc %08x", ~crc);
    puts(""); AMediaCodec_stop(c); AMediaCodec_delete(c); return 0;
}
