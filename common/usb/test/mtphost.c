/* Test (common/usb/test/run.sh): the PC's side, over usbfs: finds the MTP interface and runs one scenario.
 *   mtphost <scenario>     prints PASS or FAIL lines */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/usb/ch9.h>
#include <linux/usbdevice_fs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static int fd = -1, ifnum, ep_in, ep_out, ep_intr, mps, fails;
static uint32_t tid;

static int ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
static void ok(int c, const char *what) { printf("%s: %s\n", c ? "PASS" : "FAIL", what); if (!c) fails++; }

static int find(int tries)
{
    for (int i = 0; i < tries; i++, usleep(50000)) {
        DIR *d = opendir("/sys/bus/usb/devices");
        struct dirent *e;
        while (d && (e = readdir(d))) {
            char p[300];
            uint8_t b[2048];
            int bus, dev, f;
            FILE *t;
            if (e->d_name[0] == '.' || strchr(e->d_name, ':') || !strncmp(e->d_name, "usb", 3)) continue;
            snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/busnum", e->d_name);
            if (!(t = fopen(p, "r")) || fscanf(t, "%d", &bus) != 1) continue;
            fclose(t);
            snprintf(p, sizeof p, "/sys/bus/usb/devices/%s/devnum", e->d_name);
            if (!(t = fopen(p, "r")) || fscanf(t, "%d", &dev) != 1) continue;
            fclose(t);
            snprintf(p, sizeof p, "/dev/bus/usb/%03d/%03d", bus, dev);
            if ((f = open(p, O_RDWR)) < 0) continue;
            int n = (int)read(f, b, sizeof b), in = 0;
            for (int o = 0; o + 2 <= n && b[o]; o += b[o]) {
                if (b[o + 1] == USB_DT_INTERFACE) { in = b[o + 5] == 6 && b[o + 6] == 1; if (in) ifnum = b[o + 2]; }
                if (in && b[o + 1] == USB_DT_ENDPOINT) {
                    if (b[o + 3] == 3) ep_intr = b[o + 2];
                    else if (b[o + 2] & 0x80) ep_in = b[o + 2];
                    else { ep_out = b[o + 2]; mps = b[o + 4] | b[o + 5] << 8; }
                }
            }
            if (ep_in) { closedir(d); return fd = f; }
            close(f);
        }
        if (d) closedir(d);
    }
    return -1;
}
static int bulk(int ep, void *b, int n, int to)
{
    struct usbdevfs_bulktransfer t = { (unsigned)ep, (unsigned)n, (unsigned)to, b };
    int r = ioctl(fd, USBDEVFS_BULK, &t);
    return r < 0 ? -errno : r;
}
static int ctl(int type, int req, int len, void *b)
{
    struct usbdevfs_ctrltransfer t = { (uint8_t)type, (uint8_t)req, 0, (uint16_t)ifnum, (uint16_t)len, 2000, b };
    int r = ioctl(fd, USBDEVFS_CONTROL, &t);
    return r < 0 ? -errno : r;
}
static void cmd(uint16_t code, uint32_t arg)
{
    uint32_t w[4] = { 16, 1u | (uint32_t)code << 16, ++tid, arg };
    int r = bulk(ep_out, w, 16, 3000);
    if (r != 16) { printf("FAIL: command 0x%04x not taken (%d)\n", code, r); fails++; }
}
/* split: the header in a packet of its own, as Windows does. zlp: end a multiple of the packet size as the standard
 * says; without it, as sloppy hosts do. cancel_at: stop after so many bytes. */
static int data_out(uint16_t code, uint32_t n, int split, int zlp, uint32_t cancel_at, int unknown)
{
    uint8_t *b = malloc(n + 12);
    uint32_t w[3] = { unknown ? 0xffffffffu : n + 12, 2u | (uint32_t)code << 16, tid };
    memcpy(b, w, 12);
    for (uint32_t i = 0; i < n; i++) b[12 + i] = (uint8_t)(i * 13 + (i >> 9));
    uint32_t at = 0, all = n + 12;
    if (split) { bulk(ep_out, b, 12, 3000); at = 12; }
    while (at < all) {
        uint32_t k = all - at > 16384 ? 16384 : all - at;
        if (cancel_at && at >= cancel_at) { free(b); return 1; }
        int r = bulk(ep_out, b + at, (int)k, 5000);
        if (r != (int)k) { printf("FAIL: data at %u: %d\n", at, r); fails++; free(b); return -1; }
        at += k;
    }
    if (zlp && (split ? n : all) % (uint32_t)mps == 0) bulk(ep_out, b, 0, 3000);
    free(b);
    return 0;
}
/* Reads one container; checks its length and pattern. Returns the code. */
static int in(int type, uint32_t *len, int pattern, uint32_t stop_at)
{
    static uint8_t b[16384];
    uint32_t got = 0, all = 0;
    int code = -1, bad = 0;
    do {
        int r = bulk(ep_in, b, sizeof b, 5000);
        if (r < 0) return r;
        uint32_t i = 0;
        if (!got) {
            uint32_t w[3];
            if (r < 12) return -1000 - r;
            memcpy(w, b, 12);
            all = w[0]; code = (int)(w[1] >> 16); i = 12;
            if ((int)(w[1] & 0xffff) != type || w[2] != tid) return -2000;
        }
        for (; i < (uint32_t)r; i++) {
            uint32_t o = got + i - 12;
            uint8_t want = pattern == 2 ? (uint8_t)(o * 13 + (o >> 9)) : (uint8_t)(o * 7 + (o >> 8));
            if (pattern && b[i] != want) bad = 1;
        }
        got += (uint32_t)r;
        if (stop_at && got >= stop_at) return 1;
        if (r < (int)sizeof b) break;       /* a short packet, or the zero-length one after a full one */
    } while (got <= all);
    if (len) *len = got - 12;
    return bad || got != all ? -4000 : code;
}
static int resp(void) { return in(3, NULL, 0, 0); }
static void info(uint32_t size) { cmd(0x100c, 0); uint8_t b[64] = { 0 }; (void)b; uint32_t w[20] = { 80, 2u | 0x100cu << 16, tid, size };
    bulk(ep_out, w, 80, 3000); int r = resp(); if (r != 0x2001) { printf("FAIL: SendObjectInfo 0x%x\n", r); fails++; } }

static void put(uint32_t n, int split, int zlp, int unknown)
{
    char t[120];
    info(unknown ? 0xffffffffu : n);
    cmd(0x100d, 0);
    data_out(0x100d, n, split, zlp, 0, unknown);
    int r = resp();
    snprintf(t, sizeof t, "to phone %u bytes%s%s%s (0x%x)", n, split ? ", split header" : "", zlp ? "" : ", no ZLP", unknown ? ", unknown length" : "", r);
    ok(r == 0x2001, t);
}
static void get(uint32_t n)
{
    char t[120];
    uint32_t len = 0;
    cmd(0x1009, n);
    int d = in(2, &len, 2, 0), r = resp();
    snprintf(t, sizeof t, "from phone %u bytes (0x%x, %u, 0x%x)", n, d, len, r);
    ok(d == 0x1009 && len == n && r == 0x2001, t);
}
static int status(void) { uint8_t b[4] = { 0 }; int r = ctl(0xa1, 0x67, 4, b); return r == 4 ? b[2] | b[3] << 8 : r; }
static void cancel(void)
{
    uint8_t b[6] = { 0x01, 0x40, (uint8_t)tid, (uint8_t)(tid >> 8), 0, 0 };
    int r = ctl(0x21, 0x64, 6, b), s = 0, t0 = ms();
    ok(r == 6, "cancel request taken");
    while (ms() - t0 < 4000 && (s = status()) != 0x2001) usleep(20000);
    ok(s == 0x2001, "device status back to OK after the cancel");
    static uint8_t j[16384];
    while (bulk(ep_in, j, sizeof j, 200) > 0) ;     /* what was already on its way */
}

int main(int argc, char **argv)
{
    const char *s = argc > 1 ? argv[1] : "";
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (find(strcmp(s, "absent") ? 100 : 10) < 0) { printf("%s: no MTP interface on the bus\n", !strcmp(s, "absent") ? "PASS" : "FAIL"); return strcmp(s, "absent") != 0; }
    if (!strcmp(s, "absent")) { printf("FAIL: an MTP interface is on the bus\n"); return 1; }
    if (ioctl(fd, USBDEVFS_CLAIMINTERFACE, &ifnum)) { printf("FAIL: claim %s\n", strerror(errno)); return 1; }
    printf("interface %d, in 0x%02x, out 0x%02x, intr 0x%02x, packet %d\n", ifnum, ep_in, ep_out, ep_intr, mps);
    if (!strcmp(s, "strings")) {
        uint8_t b[64] = { 0 };
        struct usbdevfs_ctrltransfer o = { 0xc0, 1, 0, 4, sizeof b, 2000, b };     /* extended compat ID descriptor */
        int r = ioctl(fd, USBDEVFS_CONTROL, &o), hit = 0;
        for (int i = 16; i + 24 <= r; i += 24) hit |= b[i] == ifnum && !strcmp((char *)b + i + 2, argc > 2 ? argv[2] : "MTP");
        ok(hit, "Microsoft compatible ID on the MTP interface");
        ok(status() == 0x2001, "GetDeviceStatus");
        ok(ctl(0xa1, 0x65, 8, b) == -EPIPE, "unsupported class request stalls");
        return fails;
    }
    cmd(0x1002, 1); ok(resp() == 0x2001, "OpenSession");
    if (!strcmp(s, "sizes")) {
        uint32_t len, v[] = { 0, 1, 487, 500, 501, 1012, 5000, 65524, 65536, 199988, 200000, 200001, 460000 };
        for (unsigned i = 0; i < sizeof v / sizeof *v; i++) {
            char t[80];
            cmd(0x1001, v[i]);
            int d = in(2, &len, 1, 0), r = resp();
            snprintf(t, sizeof t, "dataset of %u bytes (0x%x, 0x%x)", v[i], d, r);
            ok(d == 0x1001 && len == v[i] && r == 0x2001, t);
        }
        uint32_t f[] = { 0, 1, 499, 500, 501, 512, 1012, 4096, 65012, 65524, 65536, 262144 - 12, 1000003 };
        for (unsigned i = 0; i < sizeof f / sizeof *f; i++) get(f[i]);
    } else if (!strcmp(s, "put")) {
        uint32_t f[] = { 0, 1, 488, 499, 500, 501, 512, 1012, 1024, 4096, 65012, 65524, 65536, 262144 - 12, 1000003 };
        for (unsigned i = 0; i < sizeof f / sizeof *f; i++)
            for (int k = 0; k < 4; k++) put(f[i], k & 1, !(k & 2), 0);
        put(1000003, 0, 1, 1); put(65012, 0, 1, 1); put(300000, 1, 1, 1);
    } else if (!strcmp(s, "locked")) {
        cmd(0x1001, 100); int d = in(2, NULL, 1, 0); ok(d == 0x1001 && resp() == 0x2001, "GetDeviceInfo while locked");
        cmd(0x1007, 0); ok(resp() == 0x200f, "GetObjectHandles denied while locked");
        cmd(0x1009, 1000); ok(resp() == 0x200f, "GetObject denied while locked");
        cmd(0x100c, 0); data_out(0x100c, 80, 1, 1, 0, 0); ok(resp() == 0x200f, "SendObjectInfo denied while locked, its data swallowed");
        cmd(0x100d, 0); data_out(0x100d, 200000, 0, 1, 0, 0); ok(resp() == 0x200f, "SendObject denied while locked, its data swallowed");
        cmd(0x9801, 0); ok(resp() == 0x200f, "vendor operation denied while locked");
        cmd(0x1003, 0); ok(resp() == 0x2001, "CloseSession while locked");
    } else if (!strcmp(s, "cancel")) {
        info(1000000); cmd(0x100d, 0);
        data_out(0x100d, 1000000, 0, 1, 200000, 0); cancel();
        put(70000, 0, 1, 0);
        cmd(0x1009, 3000000); ok(in(2, NULL, 2, 200000) == 1, "reading a file to cancel"); cancel();
        get(70000);
        cancel(); get(500);
        uint8_t e[64]; uint32_t w[4];
        cmd(0x9801, 0);
        int r = bulk(ep_intr, e, sizeof e, 2000); memcpy(w, e, 16);
        ok(r == 16 && w[1] == (4u | 0x4002u << 16), "event"); ok(resp() == 0x2001, "after the event");
        cmd(0x9801, 0); ok(resp() == 0x2001, "an event nobody reads doesn't block the phone for long");
        get(1000);
    } else if (!strcmp(s, "speed")) {
        int t0 = ms(); get(20000000); int a = ms() - t0; t0 = ms(); put(20000000, 0, 1, 0); int b = ms() - t0;
        printf("20 MB: from phone %d ms, to phone %d ms\n", a, b);
    }
    return fails;
}
