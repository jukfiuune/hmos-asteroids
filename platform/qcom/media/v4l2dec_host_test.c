/* SPDX-License-Identifier: MIT
 * asteroids: v4l2dec.c on the build PC against a small model of msm_vidc, for what a test clip rarely does: a new size
 * in mid-stream (VP9 and adaptive streams), with frames of the old size still at the driver and at the caller, with a
 * drain or a flush in the middle, and a 10-bit stream. build-media.sh runs it ("v4l2dec_host_test", exit 0).
 * The model follows the driver's own rules (msm_vdec.c, msm_vidc_driver.c): after a SOURCE_CHANGE it returns the frames
 * of the old size, the last with FLAG_LAST, decodes nothing until the capture queue was made anew, and counts a
 * STREAMOFF before that LAST as an error. An input's first byte is its size in units of 16x16, its second the depth. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
static int m_ioctl(int fd, unsigned long req, ...);
static int m_open(const char *path, int flags, ...);
#define ioctl m_ioctl
#define open m_open
#define poll(p, n, t) ((void)(p), (void)(t), 0)
#include "v4l2dec.c"
#undef ioctl
#undef open
#undef poll

#define HEAP 1000
#define VIDEO 1001
#define NB 64
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); failed = 1; } } while (0)
static int failed;

struct mbuf { int queued, done, fd; unsigned used, flags; struct timeval ts; };
static struct {
    struct mbuf in[NB], cap[NB];
    int inq[NB], nin, capdone[NB], ncapdone;
    unsigned size, depth;                       /* what the stream has now, 0 before its first frame */
    unsigned capsize;                           /* what the capture queue was made for */
    int streaming[2], waiting, last_owed, draining, events, early_off, mult;
} m;

static void reset(void) { memset(&m, 0, sizeof(m)); }
static int m_open(const char *path, int flags, ...) { (void)flags; return strstr(path, "heap") ? HEAP : VIDEO; }

static unsigned bytes(unsigned size) { return size * 16 * size * 16 * 3 / 2 * (m.depth == 10 ? 2 : 1); }

static int free_cap(void) { for (int i = 0; i < NB; i++) if (m.cap[i].queued && !m.cap[i].done) return i; return -1; }
static void give(int i, unsigned used, unsigned flags, struct timeval ts)
{
    m.cap[i].done = 1; m.cap[i].used = used; m.cap[i].flags = flags; m.cap[i].ts = ts;
    m.capdone[m.ncapdone++] = i;
}

static void run(void)
{
    struct timeval none = {0, 0};
    for (;;) {
        if (m.last_owed) {
            int i = free_cap();
            if (i < 0) return;
            m.last_owed = 0;
            give(i, 0, V4L2_BUF_FLAG_LAST, none);
        }
        if (m.waiting || !m.nin) break;
        struct mbuf *b = &m.in[m.inq[0]];
        uint8_t head[2];
        if (pread(b->fd, head, 2, 0) != 2) { failed = 1; return; }
        if (head[0] != m.size || head[1] != m.depth) {
            m.size = head[0]; m.depth = head[1];
            m.events++; m.waiting = 1;
            if (m.streaming[1]) m.last_owed = 1;
            continue;
        }
        int i = free_cap();
        if (i < 0) return;
        m.nin--; memmove(m.inq, m.inq + 1, m.nin * sizeof(*m.inq));
        b->done = 1;
        void *p = mmap(0, bytes(m.size), PROT_READ | PROT_WRITE, MAP_SHARED, m.cap[i].fd, 0);
        if (p == MAP_FAILED) { failed = 1; return; }
        memset(p, m.size, bytes(m.size));
        munmap(p, bytes(m.size));
        give(i, bytes(m.size), 0, b->ts);
    }
    if (m.draining && !m.nin && !m.waiting) {
        int i = free_cap();
        if (i < 0) return;
        m.draining = 0;
        give(i, 0, V4L2_BUF_FLAG_LAST, none);
    }
}

static int fail(int e) { errno = e; return -1; }

static int m_ioctl(int fd, unsigned long req, ...)
{
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (req == DMA_HEAP_IOCTL_ALLOC) {
        struct dma_heap_allocation_data *a = arg;
        a->fd = memfd_create("buf", 0);
        return ftruncate(a->fd, a->len);
    }
    if (fd != VIDEO) return 0;
    if (req == VIDIOC_G_FMT || req == VIDIOC_S_FMT) {
        struct v4l2_format *f = arg;
        if (f->type == OUT) { f->fmt.pix_mp.plane_fmt[0].sizeimage = 4096; return 0; }
        f->fmt.pix_mp.width = f->fmt.pix_mp.height = m.size * 16;
        f->fmt.pix_mp.plane_fmt[0].bytesperline = m.size * 16 * (m.depth == 10 ? 2 : 1);
        f->fmt.pix_mp.plane_fmt[0].sizeimage = bytes(m.size);
        if (req == VIDIOC_S_FMT) CHECK(f->fmt.pix_mp.pixelformat == (m.depth == 10 ? V4L2_PIX_FMT_P010 : V4L2_PIX_FMT_NV12));
        return 0;
    }
    if (req == VIDIOC_ENUM_FMT) {
        struct v4l2_fmtdesc *e = arg;
        if (e->index > 1) return fail(EINVAL);
        e->pixelformat = e->index ? (m.depth == 10 ? V4L2_PIX_FMT_P010 : V4L2_PIX_FMT_NV12) : v4l2_fourcc('Q', '0', '8', 'C');
        return 0;
    }
    if (req == VIDIOC_G_SELECTION) return fail(EINVAL);
    if (req == VIDIOC_G_CTRL) { ((struct v4l2_control *)arg)->value = 4; return 0; }
    if (req == VIDIOC_REQBUFS) {
        struct v4l2_requestbuffers *r = arg;
        memset(r->type == OUT ? m.in : m.cap, 0, sizeof(m.in));
        if (r->type == CAP) { m.ncapdone = 0; m.capsize = r->count ? m.size : 0; }
        return 0;
    }
    if (req == VIDIOC_QBUF) {
        struct v4l2_buffer *b = arg;
        struct mbuf *q = b->type == OUT ? &m.in[b->index] : &m.cap[b->index];
        CHECK(!q->queued);
        *q = (struct mbuf){.queued = 1, .fd = b->m.planes->m.fd, .ts = b->timestamp};
        if (b->type == OUT) m.inq[m.nin++] = b->index; else CHECK(b->m.planes->length >= bytes(m.capsize));
        run();
        return 0;
    }
    if (req == VIDIOC_DQBUF) {
        struct v4l2_buffer *b = arg;
        run();
        if (b->type == OUT) {
            for (int i = 0; i < NB; i++) if (m.in[i].queued && m.in[i].done) { m.in[i].queued = 0; b->index = i; return 0; }
            return fail(EAGAIN);
        }
        if (!m.ncapdone) return fail(EAGAIN);
        int i = m.capdone[0];
        memmove(m.capdone, m.capdone + 1, --m.ncapdone * sizeof(*m.capdone));
        m.cap[i].queued = 0;
        b->index = i; b->flags = m.cap[i].flags; b->timestamp = m.cap[i].ts;
        b->m.planes->bytesused = m.cap[i].used;
        return 0;
    }
    if (req == VIDIOC_DQEVENT) {
        if (!m.events) return fail(ENOENT);
        m.events--;
        ((struct v4l2_event *)arg)->type = V4L2_EVENT_SOURCE_CHANGE;
        return 0;
    }
    if (req == VIDIOC_STREAMON || req == VIDIOC_STREAMOFF) {
        int cap = *(int *)arg == (int)CAP, on = req == VIDIOC_STREAMON;
        m.streaming[cap] = on;
        if (cap && on) m.waiting = 0;
        if (cap && !on) {
            if (m.last_owed && m.streaming[0]) m.early_off = 1;
            m.last_owed = 0; m.ncapdone = 0;
            for (int i = 0; i < NB; i++) m.cap[i].queued = 0;
        }
        if (!cap && !on) { m.nin = 0; m.draining = 0; for (int i = 0; i < NB; i++) m.in[i].queued = 0; }
        run();
        return 0;
    }
    if (req == VIDIOC_DECODER_CMD) { m.draining = ((struct v4l2_decoder_cmd *)arg)->cmd == V4L2_DEC_CMD_STOP; run(); return 0; }
    return 0;
}

/* the caller, holding up to <hold> frames as HCodec's side does while its buffers are away */
static struct {
    struct v4l2dec *d;
    struct v4l2dec_frame held[32];
    unsigned nheld, frames, formats, w, p010;
    int64_t last;
    int eos, error;
} u;
static void f_format(void *x, unsigned w, unsigned h, unsigned stride, unsigned sl)
{
    (void)x; (void)h; (void)stride; (void)sl;
    CHECK(!u.nheld);                              /* nobody may still read a buffer of the old size */
    u.w = w; u.formats++;
}
static void f_frame(void *x, const struct v4l2dec_frame *f)
{
    (void)x;
    CHECK(f->width == u.w);
    CHECK(f->timestamp > u.last);
    u.last = f->timestamp;
    u.held[u.nheld++] = *f;
    u.frames++;
    u.p010 += f->p010;
}
static void f_eos(void *x) { (void)x; u.eos++; }
static void f_error(void *x, int e) { (void)x; u.error = e; }
static const struct v4l2dec_ops ops = {0, f_format, f_frame, f_eos, f_error};

static void release(unsigned keep)
{
    while (u.nheld > keep) {
        struct v4l2dec_frame f = u.held[0];
        memmove(u.held, u.held + 1, --u.nheld * sizeof(*u.held));
        CHECK(f.data[0] == f.width / 16 && f.data[f.stride * f.height * 3 / 2 - 1] == f.width / 16);
        v4l2dec_release_frame(u.d, f.index);
    }
}

static int64_t clock_;
static void play(const uint8_t *sizes, unsigned n, unsigned depth, unsigned hold)
{
    for (unsigned i = 0; i < n;) {
        uint8_t data[2] = {sizes[i], depth};
        int r = v4l2dec_queue(u.d, data, 2, ++clock_, 0);
        if (!r) i++;
        else CHECK(r == -EAGAIN);
        CHECK(v4l2dec_poll(u.d, 0) >= 0);
        release(i % 3 ? hold : 0);
    }
}
static void start(void)
{
    reset(); memset(&u, 0, sizeof(u)); clock_ = 0;
    u.d = v4l2dec_open(V4L2DEC_VP9, 640, 480, &ops, 0);
    CHECK(u.d);
}
static void finish(void)
{
    CHECK(!v4l2dec_drain(u.d));
    for (int i = 0; i < 100 && !u.eos; i++) { CHECK(v4l2dec_poll(u.d, 0) >= 0); release(0); }
    CHECK(u.eos == 1 && !u.error && !m.early_off);
    v4l2dec_close(u.d);
}

int main(void)
{
    const uint8_t steady[] = {8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8};
    const uint8_t change[] = {8, 8, 8, 8, 8, 12, 12, 12, 12, 6, 6, 6, 6, 6, 6, 6, 6, 12, 8, 8, 8, 8, 8};
    start(); play(steady, sizeof(steady), 8, 3); finish();
    CHECK(u.frames == sizeof(steady) && u.formats == 1);
    for (unsigned hold = 0; hold < 6; hold++) {
        start(); play(change, sizeof(change), 8, hold); finish();
        CHECK(u.frames == sizeof(change) && u.formats == 5);
    }
    start(); play(steady, sizeof(steady), 10, 2); finish();
    CHECK(u.frames == sizeof(steady) && u.p010 == u.frames);
    /* a drain, then more of the stream at another size */
    start(); play(steady, sizeof(steady), 8, 0);
    CHECK(!v4l2dec_drain(u.d));
    for (int i = 0; i < 100 && !u.eos; i++) { v4l2dec_poll(u.d, 0); release(0); }
    CHECK(u.eos == 1); u.eos = 0;
    play(change + 5, 4, 8, 1); finish();
    CHECK(u.frames == sizeof(steady) + 4);
    /* a flush while a size change waits for the caller's frames */
    start(); play(change, 5, 8, 5);
    for (int i = 5; i < 8; i++) { uint8_t data[2] = {change[i], 8}; v4l2dec_queue(u.d, data, 2, ++clock_, 0); }
    v4l2dec_poll(u.d, 0);
    release(0);
    CHECK(!v4l2dec_flush(u.d));
    play(change + 5, 4, 8, 1); finish();
    CHECK(!u.error && u.w == 12 * 16);
    puts(failed ? "v4l2dec_host_test: FAILED" : "v4l2dec_host_test: ok");
    return failed;
}
