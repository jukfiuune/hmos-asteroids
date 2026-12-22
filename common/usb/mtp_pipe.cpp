#include "mtp_pipe.h"
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <linux/usb/ch9.h>
#include <linux/usb/functionfs.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

namespace {
constexpr size_t HEAD = 12;
constexpr uint32_t UNKNOWN = 0xffffffff;    /* a container of 4 GiB or more: its end is a short packet */
enum : uint16_t { COMMAND = 1, DATA = 2, RESPONSE = 3 };
enum : uint16_t { GET_DEVICE_INFO = 0x1001, OPEN_SESSION = 0x1002, CLOSE_SESSION = 0x1003, SEND_OBJECT = 0x100d,
                  ACCESS_DENIED = 0x200f };
constexpr size_t MAX_DATASET = 200 * 1024;  /* datasets travel to the server in one Binder reply */

uint16_t U16(const uint8_t *p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
uint32_t U32(const uint8_t *p) { return U16(p) | static_cast<uint32_t>(U16(p + 2)) << 16; }
void Head(uint8_t *p, uint32_t len, uint16_t type, uint16_t code, uint32_t id)
{
    const uint32_t w[3] = { len, static_cast<uint32_t>(type | code << 16), id };    /* little-endian phone */
    memcpy(p, w, HEAD);
}
/* Operations with a data phase from the PC. */
bool FromPc(uint16_t code)
{
    switch (code) {
        case 0x100c: case 0x100d: case 0x1016: case 0x9804: case 0x9806: case 0x9808: case 0x9811: case 0x95c2: return true;
        default: return false;
    }
}
int64_t Now()
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<int64_t>(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}
}

struct MtpPipe::Lock {
    explicit Lock(pthread_mutex_t &m) : m_(m) { pthread_mutex_lock(&m_); }
    ~Lock() { pthread_mutex_unlock(&m_); }
    pthread_mutex_t &m_;
};

MtpPipe::MtpPipe(const Hooks &hooks) : hooks_(hooks), aio_(), evAio_()
{
    pthread_mutex_init(&bulk_, nullptr);
    pthread_mutex_init(&event_, nullptr);
    wake_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    for (Aio *a : { &aio_, &evAio_ }) {
        a->event = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
        if (syscall(SYS_io_setup, RING, &a->ctx)) Log("io_setup: %s", strerror(errno));
        for (Req &r : a->req) r.buf = static_cast<uint8_t *>(malloc(a == &aio_ ? CHUNK : 64));
    }
}

void MtpPipe::Log(const char *f, ...)
{
    char b[300];
    va_list ap;
    va_start(ap, f);
    vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    hooks_.log(b);
}

/* ---- State changes, from other threads ---- */

static void Kick(int fd) { const uint64_t one = 1; (void)!write(fd, &one, sizeof one); }

void MtpPipe::Open(int in, int out, int intr)
{
    Close();
    Lock a(bulk_), b(event_);
    in_ = in; out_ = out; intr_ = intr;
    rx_ = {}; pushed_.clear(); txLeft_ = 0; staged_ = 0; op_ = 0;
    cancel_ = false; closing_ = false; enabled_ = false; open_ = true;
}
void MtpPipe::Close()
{
    closing_ = true; open_ = false; enabled_ = false;
    Kick(wake_);
    Lock a(bulk_), b(event_);
    for (int *fd : { &in_, &out_, &intr_ }) { if (*fd >= 0) close(*fd); *fd = -1; }
}
void MtpPipe::Enable(bool on) { enabled_ = on; Kick(wake_); }
void MtpPipe::Cancel() { cancel_ = true; Kick(wake_); }
void MtpPipe::Start() { started_ = true; }
void MtpPipe::Stop() { started_ = false; Kick(wake_); }

int MtpPipe::Usable(bool wait)
{
    for (int64_t end = Now() + 1000; ; usleep(20000)) {
        if (!open_ || closing_ || !started_) return NO_DEVICE;
        if (enabled_) break;
        if (!wait || Now() > end) return NO_DEVICE;
    }
    struct usb_endpoint_descriptor d;
    if (ioctl(out_, FUNCTIONFS_ENDPOINT_DESC, &d) == 0 && d.wMaxPacketSize) packet_ = d.wMaxPacketSize & 0x7ff;
    return OK;
}

/* ---- Asynchronous endpoint I/O: only this way can a blocked transfer be ended from another thread ---- */

bool MtpPipe::Submit(Aio &a, int i, int fd, bool in, size_t n)
{
    Req &r = a.req[i];
    memset(&r.cb, 0, sizeof r.cb);
    r.cb.aio_data = static_cast<uint64_t>(i);
    r.cb.aio_lio_opcode = in ? IOCB_CMD_PWRITE : IOCB_CMD_PREAD;
    r.cb.aio_fildes = static_cast<uint32_t>(fd);
    r.cb.aio_buf = reinterpret_cast<uintptr_t>(r.buf);
    r.cb.aio_nbytes = n;
    r.cb.aio_flags = IOCB_FLAG_RESFD;
    r.cb.aio_resfd = static_cast<uint32_t>(a.event);
    struct iocb *p = &r.cb;
    r.done = false; r.busy = true;
    if (syscall(SYS_io_submit, a.ctx, 1L, &p) == 1) return true;
    r.busy = false; r.done = true; r.res = -errno;
    return false;
}
void MtpPipe::Reap(Aio &a, bool block)
{
    struct io_event ev[RING];
    struct timespec t = { block ? 2 : 0, 0 };
    uint64_t n;
    (void)!read(a.event, &n, sizeof n);
    long got = syscall(SYS_io_getevents, a.ctx, block ? 1L : 0L, static_cast<long>(RING), ev, &t);
    for (long i = 0; i < got; i++) {
        Req &r = a.req[ev[i].data];
        r.res = static_cast<long>(ev[i].res); r.busy = false; r.done = true;
    }
    if (block && got <= 0) usleep(1000);
}
void MtpPipe::Abort(Aio &a)
{
    struct io_event ev;
    /* Newest first, so the controller doesn't start the next one on the way. */
    for (int i = RING - 1; i >= 0; i--) if (a.req[i].busy) syscall(SYS_io_cancel, a.ctx, &a.req[i].cb, &ev);
    for (int tries = 0; tries < 5; tries++) {
        bool busy = false;
        for (Req &r : a.req) busy |= r.busy;
        if (!busy) return;
        Reap(a, true);
    }
    for (Req &r : a.req) {
        if (!r.busy) continue;
        /* The kernel still owns the buffer: leave it to it. */
        Log("a cancelled request never came back");
        r.buf = static_cast<uint8_t *>(malloc(&a == &aio_ ? CHUNK : 64));
        r.busy = false;
    }
}
/* The result of request i, or -ECANCELED when the call has to end (cancel, disconnect, close, stop), or -ETIMEDOUT. */
long MtpPipe::Wait(Aio &a, int i, int ms, bool any)
{
    const int64_t end = Now() + ms;
    while (!a.req[i].done) {
        if (!open_ || !enabled_ || !started_ || closing_ || (any && cancel_)) return -ECANCELED;
        int left = ms < 0 ? 1000 : static_cast<int>(end - Now());
        if (left <= 0) { if (ms >= 0) return -ETIMEDOUT; }
        struct pollfd p[2] = { { a.event, POLLIN, 0 }, { wake_, POLLIN, 0 } };
        poll(p, 2, left);
        if (p[1].revents) {
            /* Shared by both paths: the flags carry the news, so a wake-up eaten by the other one costs at most the
             * poll timeout above. */
            uint64_t n;
            (void)!read(wake_, &n, sizeof n);
            Kick(evAio_.event == a.event ? aio_.event : evAio_.event);
        }
        Reap(a, false);
    }
    return a.req[i].res;
}
int MtpPipe::Error(long res)
{
    if (res == -ECANCELED) return Clean();
    Abort(aio_);
    rx_ = {}; txLeft_ = 0; staged_ = 0;
    if (res == -ESHUTDOWN || res == -ECONNRESET || res == -EAGAIN || res == -ENODEV || res == -ENOENT) {
        if (cancel_) return Clean();
        enabled_ = false;       /* until usbguard says otherwise */
        return NO_DEVICE;
    }
    Log("bulk endpoint: %s", strerror(static_cast<int>(-res)));
    return IO;
}
int MtpPipe::Clean()
{
    Abort(aio_);
    rx_ = {}; pushed_.clear(); txLeft_ = 0; staged_ = 0;
    if (!open_ || !enabled_ || !started_ || closing_) return NO_DEVICE;
    ioctl(in_, FUNCTIONFS_FIFO_FLUSH);
    ioctl(out_, FUNCTIONFS_FIFO_FLUSH);
    cancel_ = false;
    Log("the PC cancelled operation 0x%04x", op_);
    hooks_.idle();
    return CANCELLED;
}

/* One read of at most CHUNK bytes. n is rounded up to whole packets (the controller needs that); a request ends when
 * full or on a short packet, so asking for more than the container has left would hang on one that ends on a packet
 * boundary. */
long MtpPipe::Get(uint8_t *to, size_t n)
{
    Submit(aio_, 0, out_, false, Round(static_cast<int64_t>(n)));
    long r = Wait(aio_, 0, -1, true);
    if (r > 0) memcpy(to, aio_.req[0].buf, static_cast<size_t>(r) < n ? static_cast<size_t>(r) : n);
    return r;
}
int MtpPipe::Put(size_t n)
{
    Submit(aio_, 0, in_, true, n);
    long r = Wait(aio_, 0, -1, true);
    if (r < 0) return Error(r);
    return static_cast<size_t>(r) == n ? OK : IO;
}

/* ---- Containers from the PC ---- */

/* The start of the next container: at least its header. */
int MtpPipe::Header(std::vector<uint8_t> &data)
{
    uint8_t b[1024];
    if (!pushed_.empty()) { data.swap(pushed_); pushed_.clear(); return OK; }
    for (;;) {
        long n = Get(b, packet_);
        if (n < 0) return Error(n);
        if (n == 0) continue;   /* the end of a container that was a multiple of the packet size */
        uint32_t len = n >= static_cast<long>(HEAD) ? U32(b) : 0;
        uint16_t type = len ? U16(b + 4) : 0;
        if (len < HEAD || (type != COMMAND && type != DATA) || (type == COMMAND && len > 32)) {
            Log("%ld bytes that aren't an MTP container, dropped", n);
            continue;
        }
        if (len != UNKNOWN && static_cast<uint32_t>(n) > len) n = len;
        data.assign(b, b + n);
        rx_.unknown = len == UNKNOWN;
        rx_.left = rx_.unknown ? 0 : static_cast<int64_t>(len) - n;
        rx_.open = rx_.unknown ? static_cast<size_t>(n) == packet_ || n == static_cast<long>(HEAD) : rx_.left > 0;
        return OK;
    }
}
/* Reads and drops the rest of the open container. */
int MtpPipe::Drain()
{
    while (rx_.open) {
        size_t n = rx_.unknown || rx_.left > static_cast<int64_t>(CHUNK) ? CHUNK : static_cast<size_t>(rx_.left);
        Submit(aio_, 0, out_, false, Round(static_cast<int64_t>(n)));
        long r = Wait(aio_, 0, -1, true);
        if (r < 0) return Error(r);
        if (rx_.unknown) rx_.open = r == static_cast<long>(CHUNK);
        else rx_.open = (rx_.left -= r) > 0;
    }
    return OK;
}
int MtpPipe::Respond(uint16_t code, uint32_t transaction)
{
    Head(aio_.req[0].buf, HEAD, RESPONSE, code, transaction);
    return Put(HEAD);
}
int MtpPipe::Deny(uint16_t code, uint32_t transaction)
{
    int rc;
    if (FromPc(code)) {
        std::vector<uint8_t> data;
        if ((rc = Header(data))) return rc;
        if (U16(data.data() + 4) != DATA) pushed_.swap(data);
        else if ((rc = Drain())) return rc;
    }
    return Respond(ACCESS_DENIED, transaction);
}

int MtpPipe::Read(std::vector<uint8_t> &data)
{
    Lock l(bulk_);
    static bool denied;
    for (;;) {
        int rc = Usable(true);
        if (rc) return rc;
        if (cancel_ && Clean() == NO_DEVICE) return NO_DEVICE;
        if (rx_.open) { if ((rc = Drain()) == CANCELLED) continue; if (rc) return rc; }
        rc = Header(data);
        if (rc == CANCELLED && !op_) continue;      /* nothing was running: the server needn't know */
        if (rc) { op_ = 0; return rc; }
        const uint16_t type = U16(data.data() + 4), code = U16(data.data() + 6);
        const uint32_t id = U32(data.data() + 8);
        if (type == COMMAND) {
            while (rx_.open) {                      /* a command split over packets: never seen, but allowed */
                uint8_t b[1024];
                long n = Get(b, static_cast<size_t>(rx_.left));
                if (n < 0) return Error(n);
                data.insert(data.end(), b, b + (n < rx_.left ? n : rx_.left));
                rx_.open = (rx_.left -= n) > 0;
            }
            if (code != GET_DEVICE_INFO && code != OPEN_SESSION && code != CLOSE_SESSION && hooks_.locked()) {
                if (!denied) Log("phone locked: operation 0x%04x and those after it denied", code);
                denied = true; op_ = 0;
                rc = Deny(code, id);
                if (rc && rc != CANCELLED) return rc;
                continue;
            }
            if (denied && code != GET_DEVICE_INFO && code != OPEN_SESSION && code != CLOSE_SESSION) {
                Log("phone unlocked: operations allowed again");
                denied = false;
            }
            op_ = code;
            return OK;
        }
        if (!op_) { Log("a data phase without an operation, dropped"); if ((rc = Drain()) && rc != CANCELLED) return rc; continue; }
        /* Windows sends the header alone first. SendObject's data goes to ReceiveFile, which wants the file offset it
         * starts at; the server takes everything else as one dataset. */
        size_t want = op_ == SEND_OBJECT ? HEAD + 1 : MAX_DATASET;
        while (rx_.open && data.size() < want) {
            size_t n = op_ == SEND_OBJECT ? packet_ : CHUNK, at = data.size();
            if (!rx_.unknown && rx_.left < static_cast<int64_t>(n)) n = static_cast<size_t>(rx_.left);
            data.resize(at + n);
            long r = Get(data.data() + at, n);
            if (r < 0) return Error(r);
            if (static_cast<size_t>(r) < n) data.resize(at + static_cast<size_t>(r));
            if (rx_.unknown) rx_.open = static_cast<size_t>(r) == n;
            else rx_.open = (rx_.left -= r) > 0;
        }
        if (rx_.open && op_ != SEND_OBJECT) { Log("a dataset over %zu bytes, refused", MAX_DATASET); Drain(); return FAIL; }
        return OK;
    }
}

int MtpPipe::ReceiveFile(int fd, int64_t offset, int64_t length)
{
    Lock l(bulk_);
    /* A PC that is gone counts as a failed transfer: only for that (and a cancel) does the server delete the piece. */
    auto end = [](int rc) { return rc == NO_DEVICE ? static_cast<int>(IO) : rc; };
    int rc = Usable(false);
    if (rc) return end(rc);
    if (cancel_) return end(Clean());
    if (!rx_.open) return length <= 0 || length >= static_cast<int64_t>(UNKNOWN) - 1 ? OK : FAIL;
    const bool unknown = rx_.unknown;
    if (!unknown && rx_.left != length) Log("SendObject: the PC sends %lld more bytes, announced %lld",
        static_cast<long long>(rx_.left), static_cast<long long>(length));
    /* Several requests at once keep the link busy while a chunk is written; an unknown length only allows one, since
     * the one after the end would swallow the next command. */
    const int depth = unknown ? 1 : RING;
    int head = 0, flying = 0;
    int64_t asked = 0, size[RING] = {};
    bool bad = false;
    while (rx_.open) {
        while (flying < depth && (unknown || asked < rx_.left)) {
            const int i = (head + flying) % RING;
            int64_t n = unknown || rx_.left - asked > static_cast<int64_t>(CHUNK) ? static_cast<int64_t>(CHUNK) : rx_.left - asked;
            if (!Submit(aio_, i, out_, false, Round(n))) return end(Error(aio_.req[i].res));
            size[i] = n; asked += n; flying++;
        }
        long r = Wait(aio_, head, -1, true);
        if (r < 0) return end(Error(r));
        if (!unknown && r > rx_.left) r = static_cast<long>(rx_.left);
        for (long at = 0; at < r && !bad; ) {
            ssize_t w = pwrite(fd, aio_.req[head].buf + at, static_cast<size_t>(r - at), offset + at);
            if (w > 0) { at += w; continue; }
            if (w < 0 && errno == EINTR) continue;
            Log("file write: %s; the rest is dropped", w ? strerror(errno) : "nothing written");
            bad = true;
        }
        offset += r; asked -= size[head];
        if (unknown) rx_.open = r == static_cast<long>(CHUNK);
        else rx_.open = (rx_.left -= r) > 0;
        head = (head + 1) % RING; flying--;
    }
    /* Only after a short packet in the middle (no known PC sends one here): requests too many. They are empty, the PC
     * now waits for the response. */
    if (flying) Abort(aio_);
    return bad ? IO : OK;
}

/* ---- Containers to the PC ---- */

/* Containers arrive whole or in pieces cut for Binder (the server's BATCH_SIZE); on the wire only the last packet of a
 * container may be short, so pieces are joined to whole chunks. */
int MtpPipe::Write(const uint8_t *data, size_t n)
{
    Lock l(bulk_);
    int rc = Usable(false);
    if (rc) return rc;
    if (!n) return OK;
    if (cancel_) return Clean();
    if (!txLeft_) {
        if (n < HEAD || U32(data) < HEAD) return FAIL;
        if (U16(data + 4) == RESPONSE) { if ((rc = Drain())) return rc; op_ = 0; }
        txTotal_ = txLeft_ = U32(data);
        staged_ = 0;
    }
    if (static_cast<int64_t>(n) > txLeft_) { Log("a container longer than its header says, cut"); n = static_cast<size_t>(txLeft_); }
    while (n) {
        size_t k = CHUNK - staged_ < n ? CHUNK - staged_ : n;
        memcpy(aio_.req[0].buf + staged_, data, k);
        staged_ += k; data += k; n -= k; txLeft_ -= static_cast<int64_t>(k);
        if (staged_ == CHUNK || !txLeft_) {
            size_t s = staged_;
            staged_ = 0;
            if ((rc = Put(s))) { txLeft_ = 0; return rc; }
        }
    }
    if (!txLeft_ && txTotal_ % static_cast<int64_t>(packet_) == 0) return Put(0);
    return OK;
}

int MtpPipe::SendFile(int fd, int64_t offset, int64_t length, uint16_t code, uint32_t transaction)
{
    Lock l(bulk_);
    int rc = Usable(false);
    if (rc) return rc;
    if (length < 0) return FAIL;
    if (cancel_) return Clean();
    const size_t head = code ? HEAD : 0;
    int64_t left = length + static_cast<int64_t>(head);
    const bool zlp = left % static_cast<int64_t>(packet_) == 0;
    int first = 0, flying = 0;
    size_t size[RING] = {};
    bool bad = false, start = true;
    while (left || flying) {
        while (left && flying < RING) {
            int i = (first + flying) % RING;
            uint8_t *b = aio_.req[i].buf;
            size_t n = left > static_cast<int64_t>(CHUNK) ? CHUNK : static_cast<size_t>(left), at = 0;
            if (start && head) {
                Head(b, left >= static_cast<int64_t>(UNKNOWN) ? UNKNOWN : static_cast<uint32_t>(left), DATA, code, transaction);
                at = HEAD;
            }
            start = false;
            while (at < n) {
                ssize_t r = bad ? 0 : pread(fd, b + at, n - at, offset);
                if (r < 0 && errno == EINTR) continue;
                if (r <= 0) {   /* the announced length has to be sent, whatever the file does */
                    if (!bad) Log("file read: %s; the rest is sent as zeros and reported as incomplete", r ? strerror(errno) : "it got shorter");
                    bad = true;
                    memset(b + at, 0, n - at);
                    break;
                }
                at += static_cast<size_t>(r); offset += r;
            }
            size[i] = n;
            if (!Submit(aio_, i, in_, true, n)) return Error(aio_.req[i].res);
            left -= static_cast<int64_t>(n); flying++;
        }
        long r = Wait(aio_, first, -1, true);
        if (r < 0) return Error(r);
        if (static_cast<size_t>(r) != size[first]) return Error(-EIO);
        first = (first + 1) % RING; flying--;
    }
    if (zlp && (rc = Put(0))) return rc;
    return bad ? FAIL : OK;
}

int MtpPipe::SendEvent(const uint8_t *data, size_t n)
{
    Lock l(event_);
    if (n < HEAD || n > 64) return FAIL;
    if (!open_ || !enabled_ || closing_) return NO_DEVICE;
    if (hooks_.locked()) return OK;     /* file names and handles are nobody's business while locked */
    memcpy(evAio_.req[0].buf, data, n);
    Submit(evAio_, 0, intr_, true, n);
    long r = Wait(evAio_, 0, 500, false);   /* PCs may never ask for events */
    if (r < 0) { Abort(evAio_); return r == -ETIMEDOUT ? TIMEOUT : r == -ECANCELED ? NO_DEVICE : IO; }
    return OK;
}
