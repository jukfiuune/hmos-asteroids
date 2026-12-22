/* usbguard: the only program that changes the USB gadget once M1 has set it up (docs/usb.md).
 *
 * M1 (common/m1/init) binds the gadget "m1" with the serial and network debug functions before anything else runs, and
 * remote recovery depends on them. This program adds the file transfer function (MTP or PTP, over FunctionFS) next to
 * them when HarmonyOS's USB HDI asks for it, and takes it away again. It runs in M1's world, outside HarmonyOS, and
 * needs nothing from it. The rules:
 *   - the debug functions are never unlinked; file transfer is always an addition to them;
 *   - file transfer exists only while the HDI holds its connection here (a lease). The HDI dying, the cable being out
 *     for 15 s, or the PC not configuring the new gadget within 10 s takes the gadget back to debug only;
 *   - so does this program dying: the parent process starts a new worker, which begins by restoring debug only. If the
 *     parent dies too, the boot script's loop starts both again. A reboot always comes up debug only (M1 does that);
 *   - "arm <s>" is for tests: unless "confirm" comes within <s> seconds the gadget is restored, and unless it comes
 *     within 60 s more the phone reboots. The parent does it, so a worker stuck in the kernel doesn't matter.
 *
 *   usbguard run                 the daemon
 *   usbguard status              one line: mode, controller state, debug link, dead-man timer
 *   usbguard set debug           back to debug only (rebinds only if file transfer is on)
 *   usbguard restore             the same, but always rebinds
 *   usbguard hold mtp|ptp <s>    adds the function without HarmonyOS, holds it <s> seconds, then lets go (tests)
 *   usbguard arm <s> | confirm   the dead-man timer
 *
 * Protocol: packets on the abstract socket @asteroids-usbguard, root and usb_host (3023) only. See handle().
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/usb/ch9.h>
#include <linux/usb/functionfs.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* <linux/netlink.h> clashes with this libc's <sys/socket.h>. */
#define NETLINK_KOBJECT_UEVENT 15
struct sockaddr_nl { sa_family_t nl_family; unsigned short nl_pad; uint32_t nl_pid, nl_groups; };

#define UID_USB_HOST 3023
#define CONFIGURE_MS 10000  /* the PC must configure a rebound gadget within this */
#define UNPLUG_MS 15000     /* file transfer ends this long after the cable goes */
#define DEBOUNCE_MS 1000    /* a disconnect shorter than this (a bus reset) isn't reported */
#define OP_STUCK_MS 30000
#define CONFIRM_MS 60000
#define NCLIENT 8

/* Paths; the environment overrides them for the tests (docs/usb.md). */
static const char *G = "/sys/kernel/config/usb_gadget/m1";
static const char *RUN = "/run/usbguard";
static const char *UDCS = "/sys/class/udc";
static const char *DWC_MODE = "/sys/bus/platform/devices/a600000.ssusb/mode";
static const char *CARRIER = "/sys/class/net/m1link/carrier";
static const char *TYPEC = "/sys/class/typec";
static const char *SOCK = "asteroids-usbguard";
static const char *BOOTLOG = "/data/local/tmp/asteroids-boot.log";

static struct shared { volatile int64_t op_since, arm_deadline; volatile int stage, serial; volatile pid_t serial_pid; } *sh;
static int wake_parent = -1;

static int64_t now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void logf_(const char *f, ...)
{
    char b[400], l[480];
    va_list ap;
    va_start(ap, f); vsnprintf(b, sizeof b, f, ap); va_end(ap);
    int n = snprintf(l, sizeof l, "hmos-usbguard: %s", b), fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) { (void)!write(fd, l, n); close(fd); }
    if ((fd = open(BOOTLOG, O_WRONLY | O_APPEND | O_CLOEXEC | O_NOFOLLOW)) >= 0) {
        n = snprintf(l, sizeof l, "%lld.%02lld usbguard: %s\n", (long long)now() / 1000, (long long)now() % 1000 / 10, b);
        (void)!write(fd, l, n); close(fd);
    }
    if (isatty(2) || getenv("USBGUARD_STDERR")) fprintf(stderr, "%s\n", b);
}

static int wr(const char *path, const char *s)
{
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return -errno;
    int rc = write(fd, s, strlen(s)) < 0 ? -errno : 0;
    close(fd);
    return rc;
}
static int rd(const char *path, char *b, size_t n)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    b[0] = 0;
    if (fd < 0) return -errno;
    ssize_t r = read(fd, b, n - 1);
    int e = errno;
    close(fd);
    if (r < 0) return -e;
    while (r && isspace((unsigned char)b[r - 1])) r--;
    b[r] = 0;
    return (int)r;
}
#define P(var, ...) char var[320]; snprintf(var, sizeof var, __VA_ARGS__)

static void op(int on)
{
    sh->op_since = on ? now() : 0;
    if (on) (void)!write(wake_parent, "o", 1);
}

/* ---- The function instances (FunctionFS) ---- */

enum mode { DEBUG, MTP, PTP };
static const char *const NAME[] = { "debug", "mtp", "ptp" };
static struct inst { int ready, ep0; pthread_t thread; } inst[3] = { [MTP] = { .ep0 = -1 }, [PTP] = { .ep0 = -1 } };
static enum mode mode = DEBUG;
static int evpipe[2];          /* the ep0 threads' events, one byte each */
static volatile int busy;      /* the HDI is still cleaning up after a cancel */
static volatile int64_t busy_since;

struct eps {
    struct usb_interface_descriptor i;
    struct usb_endpoint_descriptor_no_audio in, out, intr;
} __attribute__((packed));
struct ep_ss { struct usb_endpoint_descriptor_no_audio e; struct usb_ss_ep_comp_descriptor c; } __attribute__((packed));
struct descs {
    struct usb_functionfs_descs_head_v2 h;
    __le32 fs_n, hs_n, ss_n, os_n;
    struct eps fs, hs;
    struct { struct usb_interface_descriptor i; struct ep_ss in, out, intr; } __attribute__((packed)) ss;
    struct usb_os_desc_header osh;
    struct usb_ext_compat_desc os;
} __attribute__((packed));
static const struct descs DESCS = {
#define EP(a, t, m, iv) { .bLength = USB_DT_ENDPOINT_SIZE, .bDescriptorType = USB_DT_ENDPOINT, .bEndpointAddress = a, \
                          .bmAttributes = t, .wMaxPacketSize = m, .bInterval = iv }
#define IFACE { .bLength = USB_DT_INTERFACE_SIZE, .bDescriptorType = USB_DT_INTERFACE, .bNumEndpoints = 3, \
                .bInterfaceClass = USB_CLASS_STILL_IMAGE, .bInterfaceSubClass = 1, .bInterfaceProtocol = 1, .iInterface = 1 }
#define COMP(burst, bytes) { .bLength = USB_DT_SS_EP_COMP_SIZE, .bDescriptorType = USB_DT_SS_ENDPOINT_COMP, \
                             .bMaxBurst = burst, .wBytesPerInterval = bytes }
#define BULK USB_ENDPOINT_XFER_BULK
#define INTR USB_ENDPOINT_XFER_INT
    .h = { FUNCTIONFS_DESCRIPTORS_MAGIC_V2, sizeof DESCS,
           FUNCTIONFS_HAS_FS_DESC | FUNCTIONFS_HAS_HS_DESC | FUNCTIONFS_HAS_SS_DESC | FUNCTIONFS_HAS_MS_OS_DESC },
    .fs_n = 4, .hs_n = 4, .ss_n = 7, .os_n = 1,
    .fs = { IFACE, EP(0x81, BULK, 64, 0), EP(0x02, BULK, 64, 0), EP(0x83, INTR, 28, 6) },
    .hs = { IFACE, EP(0x81, BULK, 512, 0), EP(0x02, BULK, 512, 0), EP(0x83, INTR, 28, 6) },
    .ss = { IFACE, { EP(0x81, BULK, 1024, 0), COMP(6, 0) }, { EP(0x02, BULK, 1024, 0), COMP(6, 0) },
            { EP(0x83, INTR, 28, 6), COMP(0, 28) } },
    .osh = { .dwLength = sizeof(struct usb_os_desc_header) + sizeof(struct usb_ext_compat_desc), .bcdVersion = 0x0100,
             .wIndex = 4, .bCount = 1 },
    .os = { .bFirstInterfaceNumber = 0, .Reserved1 = 1 },
};

static void stall(int fd, const struct usb_ctrlrequest *s)
{
    /* The data stage in the wrong direction makes FunctionFS stall the request. */
    if (s->bRequestType & USB_DIR_IN) (void)!read(fd, NULL, 0);
    else (void)!write(fd, NULL, 0);
}

/* The MTP class requests (USB still image class 1.0, section 5). In a thread of their own: a PC that never finishes a
 * data stage must not hold up the worker. */
static void *ep0_thread(void *arg)
{
    struct inst *in = arg;
    for (;;) {
        /* Never a blocking read: FunctionFS waits for events with its mutex held, and unbinding the gadget then waits
         * for that mutex, for good (seen in the QEMU test: the worker stuck in a rebind). */
        struct pollfd p = { in->ep0, POLLIN, 0 };
        poll(&p, 1, -1);
        struct usb_functionfs_event ev[4];
        ssize_t n = read(in->ep0, ev, sizeof ev);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EIDRM) { usleep(1000); continue; }
            logf_("ep0: read failed (%s)", strerror(errno));
            usleep(500000);
            continue;
        }
        for (int i = 0; i < (int)(n / sizeof ev[0]); i++) {
            const struct usb_ctrlrequest *s = &ev[i].u.setup;
            uint8_t b[64];
            int len = le16toh(s->wLength);
            switch (ev[i].type) {
            case FUNCTIONFS_ENABLE: (void)!write(evpipe[1], "E", 1); break;
            case FUNCTIONFS_DISABLE: case FUNCTIONFS_UNBIND: (void)!write(evpipe[1], "D", 1); break;
            case FUNCTIONFS_SETUP:
                if (s->bRequestType == 0x21 && s->bRequest == 0x64 && len <= (int)sizeof b) {        /* cancel */
                    busy_since = now(); busy = 1;
                    (void)!read(in->ep0, b, len);
                    (void)!write(evpipe[1], "C", 1);
                } else if (s->bRequestType == 0x21 && s->bRequest == 0x66 && !len) {                 /* reset */
                    (void)!read(in->ep0, b, 0);
                    (void)!write(evpipe[1], "C", 1);
                } else if (s->bRequestType == 0xa1 && s->bRequest == 0x67) {                         /* status */
                    int still = busy && now() - busy_since < 3000;
                    const uint8_t r[4] = { 4, 0, still ? 0x19 : 0x01, 0x20 };    /* Device_Busy or OK */
                    (void)!write(in->ep0, r, len < 4 ? len : 4);
                } else {
                    stall(in->ep0, s);
                }
                break;
            default: break;
            }
        }
    }
    return NULL;
}

/* Makes the FunctionFS instance the first time it is needed, so an unused phone keeps exactly M1's gadget. */
static int inst_make(enum mode m)
{
    struct inst *in = &inst[m];
    if (in->ready) return 0;
    P(fn, "%s/functions/ffs.%s", G, NAME[m]);
    P(dir, "%s/%s", RUN, NAME[m]);
    P(ep0, "%s/ep0", dir);
    if ((mkdir(fn, 0755) && errno != EEXIST) || (mkdir(dir, 0700) && errno != EEXIST)) return -errno;
    /* no_disconnect: without it FunctionFS unbinds the whole gadget, debug link included, when its last file closes. */
    if (mount(NAME[m], dir, "functionfs", 0, "no_disconnect=1") && errno != EBUSY) return -errno;
    int fd = open(ep0, O_RDWR | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return -errno;
    struct descs d = DESCS;
    memcpy(d.os.CompatibleID, m == MTP ? "MTP" : "PTP", 3);
    struct { struct usb_functionfs_strings_head h; __le16 lang; char s[4]; } __attribute__((packed)) st = {
        { FUNCTIONFS_STRINGS_MAGIC, sizeof st, 1, 1 }, 0x0409, "" };
    memcpy(st.s, m == MTP ? "MTP" : "PTP", 4);
    if (write(fd, &d, sizeof d) < 0 || write(fd, &st, sizeof st) < 0) { int e = errno; close(fd); return -e; }
    in->ep0 = fd;
    if (pthread_create(&in->thread, NULL, ep0_thread, in)) { close(fd); return -EAGAIN; }
    in->ready = 1;
    return 0;
}

/* ---- The gadget ---- */

static int udc_name(char *b, size_t n)
{
    DIR *d = opendir(UDCS);
    struct dirent *e;
    b[0] = 0;
    while (d && (e = readdir(d))) if (e->d_name[0] != '.') { snprintf(b, n, "%s", e->d_name); break; }
    if (d) closedir(d);
    return b[0] != 0;       /* none while the port is a USB host */
}
static void udc_state(char *b, size_t n)
{
    char u[128];
    if (!udc_name(u, sizeof u)) { snprintf(b, n, "none"); return; }
    P(p, "%s/%s/state", UDCS, u);
    if (rd(p, b, n) <= 0) snprintf(b, n, "unknown");
}
static int wants_udc(void) { char b[128]; P(p, "%s/UDC", G); return rd(p, b, sizeof b) > 0; }
/* The gadget's UDC file keeps the name when the controller goes away (the port turns host) and when the kernel's own
 * bind fails as it returns, so the controller is asked too. */
static int bound(void)
{
    char u[128], b[128];
    if (!wants_udc()) return 0;
    if (!udc_name(u, sizeof u)) return 1;       /* the kernel binds it when the controller is back */
    P(p, "%s/%s/function", UDCS, u);
    return rd(p, b, sizeof b) > 0;
}
static int carrier(void) { char b[8]; return rd(CARRIER, b, sizeof b) > 0 && b[0] == '1'; }
/* 1: something is on the port, 0: nothing is, -1: no Type-C class to ask. */
static int partner(void)
{
    DIR *d = opendir(TYPEC);
    struct dirent *e;
    int port = 0, p = 0;
    if (!d) return -1;
    while ((e = readdir(d))) {
        if (!strncmp(e->d_name, "port", 4)) port = 1;
        if (strstr(e->d_name, "-partner") && !strchr(strstr(e->d_name, "-partner"), '.')) p = 1;
    }
    closedir(d);
    return port ? p : -1;
}
static int configured(void)
{
    char b[32];
    udc_state(b, sizeof b);
    return (!strcmp(b, "configured") || !strcmp(b, "suspended")) && partner() != 0;
}
static int wait_configured(int ms)
{
    for (int64_t end = now() + ms; ; usleep(50000)) {
        if (configured()) return 1;
        if (now() >= end) return 0;
    }
}

static int linked(enum mode m) { struct stat s; P(p, "%s/configs/c.1/ffs.%s", G, NAME[m]); return !lstat(p, &s); }

static int bind_gadget(void)
{
    char u[128];
    if (!udc_name(u, sizeof u)) return -ENODEV;
    P(p, "%s/UDC", G);
    int rc = 0;
    if (wants_udc() && !bound()) wr(p, "\n");
    for (int i = 0; i < 20; i++, usleep(100000))
        if (!(rc = wr(p, u)) || bound()) return 0;
    /* The debug network function can become impossible to bind: device_move() fails when a controller comes back as the
     * same device object. dwc3 makes a new one each time, so this isn't expected on the phone. The serial shell alone is
     * enough to repair or reboot it. */
    P(ncm, "%s/configs/c.1/ncm.usb0", G);
    if (udc_name(u, sizeof u) && !unlink(ncm)) {
        logf_("WORKAROUND (gaps I12): THE GADGET DOES NOT BIND (%s); DEBUG NETWORK DROPPED UNTIL THE NEXT REBOOT, serial shell only",
              strerror(-rc));
        wr(p, "\n");
        for (int i = 0; i < 5; i++, usleep(100000)) if (!(rc = wr(p, u)) || bound()) return 0;
    }
    return rc;
}

/* What the PC may cache per device release: Windows keeps the driver match (MS OS descriptors) by VID, PID and
 * bcdDevice, so each mode has its own. The IDs, serial number and MAC addresses never change: ./port finds the phone by
 * them. */
static void identity(enum mode m)
{
    static const char *const REL[] = { "0x0100", "0x0200", "0x0300" };
    char name[128] = "";
    P(rel, "%s/bcdDevice", G);
    P(prod, "%s/strings/0x409/product", G);
    P(use, "%s/os_desc/use", G);
    P(ven, "%s/os_desc/b_vendor_code", G);
    P(sign, "%s/os_desc/qw_sign", G);
    P(from, "%s/configs/c.1", G);
    P(to, "%s/os_desc/c.1", G);
    P(model, "%s/model", RUN);
    rd(model, name, sizeof name);
    wr(rel, REL[m]);
    wr(prod, m == DEBUG || !name[0] ? "asteroids M1 shell" : name);
    /* On with the first file transfer and never off again: ncm_unbind() (f_ncm.c) frees its OS descriptor table but
     * keeps the pointer, and a bind without OS descriptors doesn't replace it, so the unbind after that frees it a
     * second time and corrupts the kernel's memory. */
    if (m != DEBUG) {
        struct stat s;
        wr(ven, "0x01"); wr(sign, "MSFT100");
        if (lstat(to, &s) && symlink(from, to)) logf_("os_desc link: %s", strerror(errno));
        char on[8] = "";
        rd(use, on, sizeof on);
        if (on[0] != '1') logf_("workaround (gaps I11): OS descriptors stay on until the reboot (double free in f_ncm.c)");
        wr(use, "1");
    }
}

/* M1's serial shell: ttyGS0 is the controlling terminal of its loop, so the hangup of a rebind (or of a pulled cable)
 * kills the loop and the shell never comes back. This starts the same loop with the hangup ignored. Only where M1 had
 * one when this program started: the user flavor's init has no shells (build/flavor.py) and must not get one here. */
#define SHELL_SH "/boot/shell.sh"    /* the loop that takes over from M1's (common/boot/shell.sh) */
static int on_serial(void)
{
    DIR *d = opendir("/proc");
    struct dirent *e;
    int hit = 0;
    while (d && !hit && (e = readdir(d))) {
        char l[64];
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        P(fd0, "/proc/%s/fd/0", e->d_name);
        ssize_t n = readlink(fd0, l, sizeof l - 1);
        hit = n > 0 && !strncmp(l, "/dev/ttyGS0", 11);
        if (hit) break;
        /* The loop between two shells has nothing open; a second one would take half of what is typed. */
        P(cl, "/proc/%s/cmdline", e->d_name);
        char c[512];
        int fd = open(cl, O_RDONLY | O_CLOEXEC);
        n = fd < 0 ? 0 : read(fd, c, sizeof c);
        if (fd >= 0) close(fd);
        hit = n > 0 && (memmem(c, n, "</dev/ttyGS0", 12) || memmem(c, n, SHELL_SH, sizeof SHELL_SH - 1));
    }
    if (d) closedir(d);
    return hit;
}
/* M1's network shell loop is there exactly when it also started a serial one (build/flavor.py takes out both), and no
 * hangup reaches it. On 2026-12-22 a link lost while the PC enumerated killed the serial loop 2 s before this program started. */
static int m1_shells(void)
{
    DIR *d = opendir("/proc");
    struct dirent *e;
    int hit = 0;
    while (d && !hit && (e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        P(cl, "/proc/%s/cmdline", e->d_name);
        char c[512];
        int fd = open(cl, O_RDONLY | O_CLOEXEC);
        ssize_t n = fd < 0 ? 0 : read(fd, c, sizeof c);
        if (fd >= 0) close(fd);
        hit = n > 0 && memmem(c, n, "nc -lk -s fe80::a5:7eff:fe00:1%m1link -p 2323", 45);
    }
    if (d) closedir(d);
    return hit;
}
static void serial_shell(void)
{
    if (!sh->serial || (sh->serial_pid && !kill(sh->serial_pid, 0))) return;
    for (int i = 0; i < 6 && on_serial(); i++) usleep(50000);   /* the hangup is on its way */
    if (on_serial()) return;
    pid_t p = fork();
    if (p) {
        if (p > 0) { sh->serial_pid = p; logf_("workaround (gaps I13): serial shell loop killed by the hangup, started again"); }
        return;
    }
    prctl(PR_SET_PDEATHSIG, 0);
    setsid();
    signal(SIGHUP, SIG_IGN); signal(SIGPIPE, SIG_DFL);
    int n = open("/dev/null", O_RDWR);
    dup2(n, 0); dup2(n, 1); dup2(n, 2);
    execl("/bin/sh", "sh", "-c", "while true; do sh -l </dev/ttyGS0 >/dev/ttyGS0 2>&1; sleep 1; done", (char *)NULL);
    _exit(127);
}

static int64_t serial_at;      /* when to look after the serial shell again: a hangup can take a moment to kill the loop */

/* Unbinds, sets the functions for m and binds again. Always ends with the gadget bound, unless binding itself fails. */
static int rebind(enum mode m)
{
    int rc = 0;
    P(udc, "%s/UDC", G);
    op(1);
    if (wants_udc() && (rc = wr(udc, "\n"))) logf_("unbind: %s", strerror(-rc));
    for (int k = MTP; k <= PTP; k++) {
        P(l, "%s/configs/c.1/ffs.%s", G, NAME[k]);
        if (linked(k) && (int)m != k && unlink(l)) logf_("unlink ffs.%s: %s", NAME[k], strerror(errno));
    }
    rc = 0;
    if (m != DEBUG && !linked(m)) {
        P(f, "%s/functions/ffs.%s", G, NAME[m]);
        P(l, "%s/configs/c.1/ffs.%s", G, NAME[m]);
        if (symlink(f, l)) rc = -errno;
    }
    identity(rc ? DEBUG : m);
    int b = bind_gadget();
    op(0);
    serial_shell();
    serial_at = now() + 1500;
    if (rc) return rc;
    if (!b) mode = m;
    return b;
}

/* After a rebind on a link that worked before: did it come back? */
static int came_back(int was_configured, int was_carrier)
{
    if (!was_configured) return 1;
    if (!wait_configured(CONFIGURE_MS)) return 0;
    for (int i = 0; was_carrier && i < 100; i++, usleep(50000)) if (carrier()) return 1;
    return !was_carrier;
}

static int lease = -1;     /* the client file transfer belongs to */
static void say(int c, const char *f, ...);

static void restore(const char *why, int force, int was_conf, int was_car)
{
    if (mode == DEBUG && bound() && !linked(MTP) && !linked(PTP) && !force) return;
    logf_("back to debug only: %s", why);
    int rc = rebind(DEBUG);
    if (mode != DEBUG && lease >= 0) say(lease, "mode debug");
    mode = DEBUG;
    if (rc == -ENODEV) { logf_("no USB device controller (the port is a host?); the gadget binds when it is back"); return; }
    if (rc) logf_("DEBUG GADGET DID NOT BIND: %s; tried again every few seconds", strerror(-rc));
    if (!rc && came_back(was_conf, was_car)) { logf_("debug link back"); return; }
    /* The controller itself: off and on, as an unplugged cable would. Not while something else drives the port. */
    char m[32];
    for (int i = 1; i <= 3 && rd(DWC_MODE, m, sizeof m) > 0 && !strcmp(m, "peripheral") && partner() != 0; i++) {
        logf_("DEBUG LINK NOT BACK: controller reset %d of 3", i);
        op(1);
        wr(DWC_MODE, "none"); usleep(700000); wr(DWC_MODE, "peripheral"); usleep(300000);
        if (!bound()) bind_gadget();
        op(0);
        if (came_back(1, was_car)) { logf_("debug link back after a controller reset"); return; }
    }
    logf_("debug gadget bound, but no PC has configured it (PC asleep or gone?)");
}

static int switch_to(enum mode m)
{
    if (m == mode && (m == DEBUG || linked(m))) return 0;
    int conf = configured(), car = carrier(), rc;
    char u[128];
    if (m == DEBUG) { restore("asked to", 0, conf, car); return 0; }
    if (!udc_name(u, sizeof u)) return -ENODEV;
    if ((rc = inst_make(m))) { logf_("%s function: %s", NAME[m], strerror(-rc)); return rc; }
    logf_("adding %s to the debug functions (PC %s, debug network %s)", NAME[m], conf ? "connected" : "not connected",
          car ? "up" : "down");
    busy = 0;
    if ((rc = rebind(m))) { logf_("%s did not bind: %s", NAME[m], strerror(-rc)); restore("the bind failed", 1, conf, car); return rc; }
    if (!came_back(conf, car)) { restore("the PC did not take the gadget or the debug network stayed down", 1, conf, car); return -ETIMEDOUT; }
    logf_("%s on, debug link %s", NAME[m], conf ? "back" : "unchanged (no PC)");
    return 0;
}

/* ---- The worker ---- */

static int client[NCLIENT];

static void send_fds(int c, const char *msg, const int *fds, int n)
{
    union { char b[CMSG_SPACE(3 * sizeof(int))]; struct cmsghdr h; } u;
    struct iovec io = { (void *)msg, strlen(msg) };
    struct msghdr mh = { .msg_iov = &io, .msg_iovlen = 1 };
    memset(&u, 0, sizeof u);
    if (n) {
        mh.msg_control = u.b; mh.msg_controllen = CMSG_SPACE(n * sizeof(int));
        struct cmsghdr *h = CMSG_FIRSTHDR(&mh);
        h->cmsg_level = SOL_SOCKET; h->cmsg_type = SCM_RIGHTS; h->cmsg_len = CMSG_LEN(n * sizeof(int));
        memcpy(CMSG_DATA(h), fds, n * sizeof(int));
    }
    sendmsg(c, &mh, MSG_NOSIGNAL | MSG_DONTWAIT);
}
static void say(int c, const char *f, ...)
{
    char b[400];
    va_list ap;
    va_start(ap, f); vsnprintf(b, sizeof b, f, ap); va_end(ap);
    send_fds(c, b, NULL, 0);
}
static void drop(int i)
{
    int c = client[i];
    client[i] = -1;
    close(c);
    if (c == lease) {
        lease = -1;
        if (mode != DEBUG) restore("the USB HDI let go or died", 0, configured(), carrier());
    }
}
static void arm(int64_t deadline, int stage) { sh->arm_deadline = deadline; sh->stage = stage; (void)!write(wake_parent, "a", 1); }

/* One packet, one command:
 *   status                      -> "mode=... udc=... state=... link=... port=... armed=..."
 *   lease                       -> "ok"; this client then gets "usb 1|0" (a PC configured the gadget, or is gone) and,
 *                                  while file transfer is on, "enable", "disable", "cancel" and "mode debug" (usbguard
 *                                  took it away)
 *   set mtp|ptp  (lease only)   -> "ok <mode>" with the bulk-in, bulk-out and interrupt endpoints, or "err <why>"
 *   set debug                   -> "ok debug"
 *   idle         (lease only)   the cancelled transfer is cleaned up (Get_Device_Status answers OK again)
 *   restore, arm <s>, confirm   -> "ok" */
static int last_usb;
static void handle(int i)
{
    char b[128], st[32], u[128];
    int c = client[i];
    ssize_t n = recv(c, b, sizeof b - 1, MSG_DONTWAIT);
    if (n <= 0) { if (n == 0 || (errno != EAGAIN && errno != EINTR)) drop(i); return; }
    b[n] = 0;
    if (!strcmp(b, "status")) {
        udc_state(st, sizeof st); udc_name(u, sizeof u);
        int64_t left = sh->arm_deadline ? (sh->arm_deadline - now()) / 1000 : 0;
        say(c, "mode=%s bound=%d udc=%s state=%s link=%d port=%d lease=%d armed=%lld", NAME[mode], bound(), u[0] ? u : "none",
            st, carrier(), partner(), lease >= 0, (long long)left);
    } else if (!strcmp(b, "lease")) {
        struct pollfd h = { lease, POLLIN, 0 };     /* a holder that has just died is still on the list */
        if (lease >= 0 && poll(&h, 1, 0) == 1 && (h.revents & (POLLHUP | POLLERR)))
            for (int k = 0; k < NCLIENT; k++) if (client[k] == lease) { drop(k); break; }
        if (lease >= 0) { say(c, "err taken"); return; }
        lease = c;
        say(c, "ok");
        say(c, "usb %d", last_usb);
    } else if (!strcmp(b, "set mtp") || !strcmp(b, "set ptp")) {
        enum mode m = b[4] == 'm' ? MTP : PTP;
        if (c != lease) { say(c, "err no lease"); return; }
        int rc = switch_to(m), f[3], k = 0;
        for (; !rc && k < 3; k++) {
            P(p, "%s/%s/ep%d", RUN, NAME[m], k + 1);
            if ((f[k] = open(p, O_RDWR | O_NONBLOCK | O_CLOEXEC)) < 0) { rc = -errno; break; }
        }
        if (!rc) { P(ok, "ok %s", NAME[m]); send_fds(c, ok, f, 3); if (configured()) say(c, "enable"); }
        else { say(c, "err %s", strerror(-rc)); if (mode != DEBUG) restore("no endpoints", 1, configured(), carrier()); }
        while (k--) close(f[k]);
    } else if (!strcmp(b, "set debug")) {
        switch_to(DEBUG); say(c, "ok debug");
    } else if (!strcmp(b, "restore")) {
        restore("restore asked for", 1, configured(), carrier()); say(c, "ok");
    } else if (!strcmp(b, "idle")) {
        if (c == lease) busy = 0;
    } else if (!strncmp(b, "arm ", 4) && atoi(b + 4) > 0) {
        arm(now() + (int64_t)atoi(b + 4) * 1000, 1); logf_("dead-man timer: %d s", atoi(b + 4)); say(c, "ok");
    } else if (!strcmp(b, "confirm")) {
        if (sh->arm_deadline) logf_("dead-man timer: confirmed");
        arm(0, 0); say(c, "ok");
    } else {
        say(c, "err unknown command");
    }
}

static int bind_socket(void)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    int s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    memcpy(a.sun_path + 1, SOCK, strlen(SOCK));
    socklen_t l = offsetof(struct sockaddr_un, sun_path) + 1 + strlen(SOCK);
    if (s < 0 || bind(s, (struct sockaddr *)&a, l) || listen(s, 8)) { if (s >= 0) close(s); return -1; }
    return s;
}

static void worker(int parent_force)
{
    signal(SIGPIPE, SIG_IGN);
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    for (int i = 0; i < NCLIENT; i++) client[i] = -1;
    if (pipe2(evpipe, O_CLOEXEC)) exit(1);
    int ls = -1;
    for (int i = 0; (ls = bind_socket()) < 0; i++) { if (i == 50) { logf_("socket: %s", strerror(errno)); exit(1); } usleep(100000); }

    /* What an earlier worker left: a gadget with file transfer on it, and FunctionFS instances nobody serves. */
    if (linked(MTP) || linked(PTP) || !bound() || parent_force)
        restore(parent_force == 2 ? "dead-man timer" : "worker start", 1, configured() || parent_force == 2, 0);
    for (int m = MTP; m <= PTP; m++) {
        P(dir, "%s/%s", RUN, NAME[m]);
        P(fn, "%s/functions/ffs.%s", G, NAME[m]);
        umount2(dir, MNT_DETACH);
        rmdir(fn);
    }
    serial_shell();
    serial_at = now() + 1500;
    char st[32];
    udc_state(st, sizeof st);
    logf_("ready: %s, controller %s", bound() ? "debug gadget bound" : "GADGET NOT BOUND", st);

    struct sockaddr_nl na = { .nl_family = AF_NETLINK, .nl_groups = 1 };
    int nl = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
    if (nl >= 0 && bind(nl, (struct sockaddr *)&na, sizeof na)) { close(nl); nl = -1; }

    int64_t gone = 0, last_bind = 0;
    for (;;) {
        struct pollfd p[4 + NCLIENT];
        char u[128];
        int sfd = -1;
        if (udc_name(u, sizeof u)) { P(sp, "%s/%s/state", UDCS, u); sfd = open(sp, O_RDONLY | O_CLOEXEC); }
        char junk[64];
        if (sfd >= 0) (void)!read(sfd, junk, sizeof junk);  /* arms POLLPRI */

        /* The cable, debounced; then the gadget's own health. */
        int conf = configured(), timeout = mode == DEBUG ? 30000 : 2000;
        if (conf) {
            gone = 0;
            if (!last_usb) { serial_at = now() + 1500; last_usb = 1; if (lease >= 0) say(lease, "usb 1"); }
        } else {
            if (!gone) gone = now();
            int64_t t = now() - gone;
            if (last_usb && t >= DEBOUNCE_MS) { last_usb = 0; if (lease >= 0) say(lease, "usb 0"); }
            if (mode != DEBUG && t >= UNPLUG_MS) restore("cable out", 0, 0, 0);
            if (last_usb || mode != DEBUG) timeout = 500;
        }
        if (!bound() && sfd >= 0) {
            if (now() - last_bind > 5000) {
                last_bind = now();
                int rc = bind_gadget();
                logf_("the gadget was unbound: %s", rc ? strerror(-rc) : "bound again");
                serial_at = now() + 1500;
            }
            timeout = 2000;
        }

        /* The hangup of a pulled cable or an unbind takes the serial shell with it, a moment later. */
        if (serial_at && now() >= serial_at) { serial_at = 0; serial_shell(); }
        if (serial_at && timeout > 500) timeout = 500;

        p[0] = (struct pollfd){ ls, POLLIN, 0 };
        p[1] = (struct pollfd){ evpipe[0], POLLIN, 0 };
        p[2] = (struct pollfd){ nl, POLLIN, 0 };
        p[3] = (struct pollfd){ sfd, POLLPRI | POLLERR, 0 };
        for (int i = 0; i < NCLIENT; i++) p[4 + i] = (struct pollfd){ client[i], POLLIN, 0 };
        poll(p, 4 + NCLIENT, timeout);
        if (sfd >= 0) close(sfd);
        while (waitpid(-1, NULL, WNOHANG) > 0) ;
        if (p[2].revents) { char ev[4096]; while (recv(nl, ev, sizeof ev, 0) > 0) ; }
        if (p[1].revents) {
            char e[32];
            ssize_t n = read(evpipe[0], e, sizeof e);
            for (int i = 0; i < n && lease >= 0; i++)
                say(lease, e[i] == 'E' ? "enable" : e[i] == 'D' ? "disable" : "cancel");
        }
        for (int i = 0; i < NCLIENT; i++) if (client[i] >= 0 && p[4 + i].revents) handle(i);
        if (p[0].revents) {
            int c = accept4(ls, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK), i = 0;
            struct ucred cr = { 0, 1, 1 };
            socklen_t l = sizeof cr;
            if (c >= 0) {
                getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &l);
                while (i < NCLIENT && client[i] >= 0) i++;
                if (i == NCLIENT || (cr.uid != 0 && cr.uid != UID_USB_HOST)) {
                    logf_("client refused (uid %u)", cr.uid);
                    close(c);
                } else client[i] = c;
            }
        }
    }
}

static void daemon_(void)
{
    int w[2], force = 0;
    signal(SIGPIPE, SIG_IGN); signal(SIGHUP, SIG_IGN);
    mkdir(RUN, 0700);
    sh = mmap(NULL, sizeof *sh, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (sh == MAP_FAILED) exit(1);
    /* Kept in a file for the next instance: by then the loop may be dead. */
    P(mark, "%s/serial", RUN);
    if (on_serial() || m1_shells()) close(open(mark, O_WRONLY | O_CREAT | O_CLOEXEC, 0600));
    sh->serial = !access(mark, F_OK);
    for (;;) {
        if (pipe2(w, O_CLOEXEC | O_NONBLOCK)) exit(1);
        sh->op_since = 0;
        pid_t pid = fork();
        if (pid < 0) { sleep(1); close(w[0]); close(w[1]); continue; }
        if (!pid) { close(w[0]); wake_parent = w[1]; worker(force); exit(0); }
        close(w[1]);
        force = 0;
        for (;;) {
            struct pollfd p = { w[0], POLLIN, 0 };
            char b[64];
            int t = sh->op_since || sh->arm_deadline ? 1000 : -1, stuck = 0;
            poll(&p, 1, t);
            if (p.revents) {
                ssize_t n = read(w[0], b, sizeof b);
                if (n == 0) break;      /* the worker is gone */
            }
            int64_t op_t = sh->op_since;
            if (op_t && now() - op_t > OP_STUCK_MS) {
                logf_("WORKER STUCK in a gadget change for %d s", OP_STUCK_MS / 1000);
                sh->op_since = 0; stuck = 1;
            }
            int64_t d = sh->arm_deadline;
            if (d && now() >= d) {
                if (sh->stage >= 2) {
                    logf_("DEAD-MAN TIMER: nobody confirmed the debug link: rebooting");
                    sync(); reboot(RB_AUTOBOOT);
                    sleep(5); wr("/proc/sysrq-trigger", "b");
                }
                logf_("DEAD-MAN TIMER ran out: restoring the debug gadget; reboot in %d s unless confirmed", CONFIRM_MS / 1000);
                sh->stage = 2; sh->arm_deadline = now() + CONFIRM_MS;
                force = 2; stuck = 1;
            }
            if (stuck) {
                kill(pid, SIGKILL);
                if (!force) force = 1;
                /* In uninterruptible sleep it won't go: then only the reboot helps, which stage 2 still does. */
                for (int i = 0; i < 50 && waitpid(pid, NULL, WNOHANG) == 0; i++) usleep(100000);
                break;
            }
        }
        close(w[0]);
        int stat = 0;
        if (waitpid(pid, &stat, WNOHANG) == pid) logf_("worker ended (status 0x%x); starting a new one", stat);
        while (waitpid(-1, NULL, WNOHANG) > 0) ;
        usleep(300000);
    }
}

/* ---- The command line ---- */

static int ask(int s, const char *cmd, char *r, size_t n, int ms)
{
    if (cmd && send(s, cmd, strlen(cmd), MSG_NOSIGNAL) < 0) return -1;
    struct pollfd p = { s, POLLIN, 0 };
    if (poll(&p, 1, ms) <= 0) return -1;
    ssize_t k = recv(s, r, n - 1, 0);
    if (k <= 0) return -1;
    r[k] = 0;
    return 0;
}

int main(int argc, char **argv)
{
    char *e, cmd[64] = "", r[512];
#define ENV(v, k) if ((e = getenv(k))) v = e
    ENV(G, "USBGUARD_GADGET"); ENV(RUN, "USBGUARD_RUN"); ENV(DWC_MODE, "USBGUARD_MODE"); ENV(CARRIER, "USBGUARD_CARRIER");
    ENV(TYPEC, "USBGUARD_TYPEC"); ENV(BOOTLOG, "USBGUARD_LOG"); ENV(SOCK, "USBGUARD_SOCK"); ENV(UDCS, "USBGUARD_UDCS");
    if (argc == 2 && !strcmp(argv[1], "run")) daemon_();
    int hold = argc == 4 && !strcmp(argv[1], "hold");
    if (argc < 2) { fprintf(stderr, "usbguard run|status|set debug|restore|hold mtp|ptp <s>|arm <s>|confirm\n"); return 1; }
    snprintf(cmd, sizeof cmd, argc > 2 && !hold ? "%s %s" : "%s", hold ? "lease" : argv[1], argc > 2 ? argv[2] : "");

    struct sockaddr_un a = { .sun_family = AF_UNIX };
    int s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    memcpy(a.sun_path + 1, SOCK, strlen(SOCK));
    if (connect(s, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + 1 + strlen(SOCK))) {
        fprintf(stderr, "usbguard isn't running (%s)\n", strerror(errno)); return 2;
    }
    if (ask(s, cmd, r, sizeof r, 60000)) { fprintf(stderr, "no answer\n"); return 2; }
    puts(r);
    if (!hold || strcmp(r, "ok")) return !strncmp(r, "err", 3);
    snprintf(cmd, sizeof cmd, "set %s", argv[2]);
    send(s, cmd, strlen(cmd), MSG_NOSIGNAL);
    fflush(stdout);
    for (int64_t end = now() + atoi(argv[3]) * 1000LL; now() < end; ) {
        if (ask(s, NULL, r, sizeof r, (int)(end - now()))) break;
        puts(r); fflush(stdout);
        if (!strncmp(r, "err", 3)) return 1;
    }
    return 0;       /* the connection closes: the guard goes back to debug only */
}
