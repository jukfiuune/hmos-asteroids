/* Test (common/usb/test/run.sh): the phone's side without HarmonyOS. Takes usbguard's lease, turns MTP on and serves a
 * tiny MTP responder over MtpPipe, calling it the way the media library's server does (mtp_operation.cpp).
 *   mtpdev mtp|ptp <seconds>     /tmp/locked existing = the phone is locked */
#include "../mtp_pipe.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <stddef.h>
#include <unistd.h>

static int guard;
static bool Locked() { return access("/tmp/locked", F_OK) == 0; }
static void Idle() { send(guard, "idle", 4, 0); }
static void Say(const char *l) { fprintf(stderr, "dev: %s\n", l); }
static MtpPipe *pipe_;

static void Put(uint16_t type, uint16_t code, uint32_t id, size_t n)
{
    std::vector<uint8_t> b(12 + n);
    uint32_t w[3] = { static_cast<uint32_t>(12 + n), static_cast<uint32_t>(type | code << 16), id };
    memcpy(b.data(), w, 12);
    for (size_t i = 0; i < n; i++) b[12 + i] = static_cast<uint8_t>(i * 7 + (i >> 8));
    for (size_t at = 0; at < b.size(); at += 200000)     /* the server's BATCH_SIZE */
        pipe_->Write(b.data() + at, b.size() - at < 200000 ? b.size() - at : 200000);
}
static void *Serve(void *)
{
    uint32_t size = 0;
    for (;;) {
        std::vector<uint8_t> r;
        int rc = pipe_->Read(r);
        if (rc) { if (rc != MtpPipe::NO_DEVICE) fprintf(stderr, "dev: Read %d\n", rc); usleep(20000); continue; }
        uint32_t w[8] = {};
        memcpy(w, r.data(), r.size() < 32 ? r.size() : 32);
        uint16_t op = static_cast<uint16_t>(w[1] >> 16);
        uint32_t id = w[2], code = 0x2001;
        if (op == 0x1001) Put(2, op, id, w[3]);                      /* a dataset of the size asked for */
        else if (op == 0x100c) {
            std::vector<uint8_t> d;
            if (pipe_->Read(d) || d.size() < 16) code = 0x2002; else memcpy(&size, d.data() + 12, 4);
            fprintf(stderr, "dev: ObjectInfo %zu bytes, object %u\n", d.size(), size);
        } else if (op == 0x100d) {
            std::vector<uint8_t> d;
            if ((rc = pipe_->Read(d))) { fprintf(stderr, "dev: SendObject Read %d\n", rc); continue; }
            int fd = open("/tmp/received", O_RDWR | O_CREAT | O_TRUNC, 0600);
            size_t first = d.size() - 12;
            (void)!write(fd, d.data() + 12, first);
            rc = pipe_->ReceiveFile(fd, static_cast<int64_t>(first), size == 0xffffffff ? 0xffffffffLL : static_cast<int64_t>(size) - static_cast<int64_t>(first));
            off_t got = lseek(fd, 0, SEEK_END);
            bool good = true;
            std::vector<uint8_t> f(static_cast<size_t>(got));
            (void)!pread(fd, f.data(), f.size(), 0);
            for (size_t i = 0; i < f.size(); i++) good &= f[i] == static_cast<uint8_t>(i * 13 + (i >> 9));
            close(fd);
            fprintf(stderr, "dev: SendObject %d, %lld bytes, %s\n", rc, static_cast<long long>(got), good ? "intact" : "WRONG DATA");
            if (rc == MtpPipe::CANCELLED) continue;
            code = rc || !good || (size != 0xffffffff && got != static_cast<off_t>(size)) ? 0x2002 : 0x2001;
        } else if (op == 0x1009) {
            int fd = open("/tmp/sent", O_RDWR | O_CREAT | O_TRUNC, 0600);
            std::vector<uint8_t> f(w[3]);
            for (size_t i = 0; i < f.size(); i++) f[i] = static_cast<uint8_t>(i * 13 + (i >> 9));
            (void)!write(fd, f.data(), f.size());
            rc = pipe_->SendFile(fd, 0, w[3], op, id);
            close(fd);
            fprintf(stderr, "dev: GetObject %u: %d\n", w[3], rc);
            if (rc == MtpPipe::CANCELLED) continue;
            if (rc) code = 0x2007;
        } else if (op == 0x9801) {
            uint32_t e[4] = { 16, 4 | 0x4002 << 16, id, 0x77 };
            rc = pipe_->SendEvent(reinterpret_cast<uint8_t *>(e), 16);
            fprintf(stderr, "dev: event %d\n", rc);
        }
        Put(3, static_cast<uint16_t>(code), id, 0);
    }
    return nullptr;
}

int main(int argc, char **argv)
{
    struct sockaddr_un a = { AF_UNIX, "" };
    guard = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    memcpy(a.sun_path + 1, "asteroids-usbguard", 18);
    if (argc != 3 || connect(guard, reinterpret_cast<struct sockaddr *>(&a), offsetof(struct sockaddr_un, sun_path) + 19)) return 2;
    send(guard, "lease", 5, 0);
    char set[16];
    int n = snprintf(set, sizeof set, "set %s", argv[1]);
    send(guard, set, static_cast<size_t>(n), 0);
    static MtpPipe p({ Locked, Idle, Say });
    pipe_ = &p;
    p.Start();
    pthread_t t;
    pthread_create(&t, nullptr, Serve, nullptr);
    alarm(static_cast<unsigned>(atoi(argv[2])));
    for (;;) {
        char b[256];
        union { char c[CMSG_SPACE(12)]; struct cmsghdr h; } u;
        struct iovec io = { b, sizeof b - 1 };
        struct msghdr m = {};
        m.msg_iov = &io; m.msg_iovlen = 1; m.msg_control = u.c; m.msg_controllen = sizeof u.c;
        ssize_t k = recvmsg(guard, &m, 0);
        if (k <= 0) { fprintf(stderr, "dev: guard gone\n"); return 3; }
        b[k] = 0;
        fprintf(stderr, "dev: guard says %s\n", b);
        struct cmsghdr *h = CMSG_FIRSTHDR(&m);
        if (h) { int f[3]; memcpy(f, CMSG_DATA(h), sizeof f); p.Open(f[0], f[1], f[2]); }
        if (!strncmp(b, "err", 3) && strcmp(b, "err taken")) return 1;
        if (!strcmp(b, "enable")) p.Enable(true);
        if (!strcmp(b, "disable")) p.Enable(false);
        if (!strcmp(b, "cancel")) p.Cancel();
    }
}
