/* Runs the donor's real wpa_supplicant (libwpa.z.so: nl80211 driver, core, RSN state machine) under qemu-aarch64 with
 * no network: its netlink and packet sockets become Unix sockets to simkernel.py, which plays the kernel, the driver
 * and the access point. The supplicant's import slots are pointed here the way roam_auth.c does it (a preload's symbols
 * don't reach a library opened with dlopen). Control commands come over one more socket and go to the supplicant's
 * control interface. Test only. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
/* The NDK's linux/socket.h redefines musl's sockaddr_storage. */
#define _UAPI_LINUX_SOCKET_H
typedef unsigned short __kernel_sa_family_t;
#include <linux/netlink.h>
#include <linux/if_packet.h>

#define IFNAME "wlan0"
#define IFINDEX 7
#define SOCK "/data/local/tmp/sim.sock"
static const uint8_t own_mac[6] = {0x02, 0, 0, 0, 0, 0x01};
static struct {
    int kind;  /* 0 not ours, 'N' generic netlink, 'R' rtnetlink, 'P' packet */
    uint32_t pid;
    int proto;
} fds[1024];
static uint32_t next_pid = 1000;

static int sim(const char *hello)
{
    struct sockaddr_un a = {.sun_family = AF_UNIX, .sun_path = SOCK};
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);

    if (fd < 0 || connect(fd, (void *)&a, sizeof(a)) || send(fd, hello, strlen(hello), 0) < 0) {
        perror("sim");
        _exit(3);
    }
    return fd;
}

static int t_socket(int family, int type, int proto)
{
    char hello[64];
    int kind = family == AF_NETLINK ? (proto == NETLINK_GENERIC ? 'N' : 'R') : family == AF_PACKET ? 'P' : 0, fd;

    if (!kind) return socket(family, type, proto);
    snprintf(hello, sizeof(hello), "%c %u %d", kind, ++next_pid, ntohs((uint16_t)proto));
    fd = sim(hello);
    if (type & SOCK_NONBLOCK) fcntl(fd, F_SETFL, O_NONBLOCK);
    fds[fd].kind = kind;
    fds[fd].pid = next_pid;
    fds[fd].proto = proto;
    return fd;
}
static int ours(int fd) { return fd >= 0 && fd < 1024 && fds[fd].kind; }
static int t_close(int fd)
{
    if (ours(fd)) fds[fd].kind = 0;
    return close(fd);
}
static int t_bind(int fd, const struct sockaddr *a, socklen_t n) { return ours(fd) ? 0 : bind(fd, a, n); }
static int t_setsockopt(int fd, int level, int opt, const void *v, socklen_t n)
{
    return ours(fd) ? 0 : setsockopt(fd, level, opt, v, n);
}
static int t_getsockname(int fd, struct sockaddr *a, socklen_t *n)
{
    struct sockaddr_nl nl = {.nl_family = AF_NETLINK};

    if (!ours(fd)) return getsockname(fd, a, n);
    if (fds[fd].kind == 'P') {
        struct sockaddr_ll ll = {.sll_family = AF_PACKET, .sll_ifindex = IFINDEX, .sll_halen = 6};
        memcpy(ll.sll_addr, own_mac, 6);
        memcpy(a, &ll, sizeof(ll));
        *n = sizeof(ll);
        return 0;
    }
    nl.nl_pid = fds[fd].pid;
    memcpy(a, &nl, sizeof(nl));
    *n = sizeof(nl);
    return 0;
}
static ssize_t t_sendmsg(int fd, const struct msghdr *m, int flags)
{
    struct msghdr c = *m;

    if (ours(fd)) c.msg_name = NULL, c.msg_namelen = 0, c.msg_control = NULL, c.msg_controllen = 0;
    return sendmsg(fd, &c, flags | MSG_NOSIGNAL);
}
static ssize_t t_sendto(int fd, const void *b, size_t n, int flags, const struct sockaddr *a, socklen_t l)
{
    if (ours(fd) && fds[fd].kind == 'P' && a) {  /* a cooked packet socket: the address goes first */
        uint8_t buf[2400];
        memcpy(buf, ((const struct sockaddr_ll *)a)->sll_addr, 6);
        memcpy(buf + 6, b, n);
        return send(fd, buf, n + 6, MSG_NOSIGNAL) < 0 ? -1 : (ssize_t)n;
    }
    return ours(fd) ? send(fd, b, n, flags | MSG_NOSIGNAL) : sendto(fd, b, n, flags, a, l);
}
static ssize_t t_send(int fd, const void *b, size_t n, int flags) { return send(fd, b, n, flags | MSG_NOSIGNAL); }
static ssize_t t_recvmsg(int fd, struct msghdr *m, int flags)
{
    struct sockaddr_nl nl = {.nl_family = AF_NETLINK};
    void *name = m->msg_name;
    ssize_t r;

    if (!ours(fd)) return recvmsg(fd, m, flags);
    m->msg_name = NULL;
    r = recvmsg(fd, m, flags);
    m->msg_name = name;
    if (r >= (ssize_t)sizeof(struct nlmsghdr) && fds[fd].kind == 'N') {
        struct nlmsghdr h;  /* an event's sender: the simulator puts it in the header (0: the kernel) */
        memcpy(&h, m->msg_iov[0].iov_base, sizeof(h));
        if (!h.nlmsg_seq) nl.nl_pid = h.nlmsg_pid;
    }
    if (name) memcpy(name, &nl, sizeof(nl)), m->msg_namelen = sizeof(nl);
    return r;
}
static ssize_t t_recvfrom(int fd, void *b, size_t n, int flags, struct sockaddr *a, socklen_t *l)
{
    uint8_t buf[2400];
    ssize_t r;

    if (!ours(fd)) return recvfrom(fd, b, n, flags, a, l);
    if (fds[fd].kind != 'P') return recv(fd, b, n, flags);
    r = recv(fd, buf, sizeof(buf), flags);
    if (r < 6) return r;
    if (a) {
        struct sockaddr_ll ll = {.sll_family = AF_PACKET, .sll_ifindex = IFINDEX, .sll_halen = 6};
        memcpy(ll.sll_addr, buf, 6);
        memcpy(a, &ll, sizeof(ll));
        *l = sizeof(ll);
    }
    memcpy(b, buf + 6, (size_t)r - 6);
    return r - 6;
}
static int t_ioctl(int fd, int req, ...)
{
    va_list ap;
    struct ifreq *r;

    va_start(ap, req);
    r = va_arg(ap, void *);
    va_end(ap);
    switch ((unsigned int)req) {
    case SIOCGIFINDEX: r->ifr_ifindex = IFINDEX; return 0;
    case SIOCGIFFLAGS: r->ifr_flags = IFF_UP | IFF_RUNNING | IFF_BROADCAST; return 0;
    case SIOCSIFFLAGS: return 0;
    case SIOCGIFHWADDR:
        r->ifr_hwaddr.sa_family = 1;
        memcpy(r->ifr_hwaddr.sa_data, own_mac, 6);
        return 0;
    case SIOCGIFADDR: errno = EADDRNOTAVAIL; return -1;
    }
    return (req & 0xff00) == 0x8900 ? 0 : ioctl(fd, req, r);
}
static unsigned int t_if_nametoindex(const char *n) { return strcmp(n, IFNAME) ? 0 : IFINDEX; }
static char *t_if_indextoname(unsigned int i, char *n) { return i == IFINDEX ? strcpy(n, IFNAME) : NULL; }
static int t_hilog(int type, int level, unsigned int domain, const char *tag, void *a, void *b, const char *fmt,
                   const char *text)
{
    (void)type; (void)level; (void)domain; (void)tag; (void)a; (void)b;
    printf("%s\n", fmt && strstr(fmt, "%{public}s") && text ? text : fmt ? fmt : "");
    return 0;
}
static int t_param(const char *key, const char *def, char *v, uint32_t n)
{
    const char *r = strstr(key, "wpa_debug_on") ? "1" : def ? def : "";
    snprintf(v, n, "%s", r);
    return (int)strlen(v);
}
static int t_zero(void) { return 0; }

static void rebind(const char *lib, const char *symbol, const char *name, void *func)
{
    void *h = dlopen(lib, RTLD_NOW);
    Dl_info i;
    const uint8_t *b;
    const ElfW(Phdr) *ph;
    const ElfW(Sym) *sym = NULL;
    const ElfW(Rela) *rel[2] = {NULL, NULL};
    const char *str = NULL;
    size_t n[2] = {0, 0};

    if (!h || !dladdr(dlsym(h, symbol), &i)) printf("%s: %s\n", lib, dlerror()), _exit(3);
    b = i.dli_fbase;
    ph = (const void *)(b + ((const ElfW(Ehdr) *)b)->e_phoff);
    while (ph->p_type != PT_DYNAMIC) ph++;
    for (const ElfW(Dyn) *d = (const void *)(b + ph->p_vaddr); d->d_tag; d++) {
        if (d->d_tag == DT_JMPREL) rel[0] = (const void *)(b + d->d_un.d_ptr);
        if (d->d_tag == DT_PLTRELSZ) n[0] = d->d_un.d_val / sizeof(ElfW(Rela));
        if (d->d_tag == DT_RELA) rel[1] = (const void *)(b + d->d_un.d_ptr);
        if (d->d_tag == DT_RELASZ) n[1] = d->d_un.d_val / sizeof(ElfW(Rela));
        if (d->d_tag == DT_SYMTAB) sym = (const void *)(b + d->d_un.d_ptr);
        if (d->d_tag == DT_STRTAB) str = (const char *)(b + d->d_un.d_ptr);
    }
    for (int t = 0; t < 2; t++)
        for (size_t k = 0; k < n[t]; k++) {
            void **slot = (void **)(b + rel[t][k].r_offset);
            if (!ELF64_R_SYM(rel[t][k].r_info) || strcmp(str + sym[ELF64_R_SYM(rel[t][k].r_info)].st_name, name)) continue;
            mprotect((void *)((uintptr_t)slot & ~4095ul), 4096, PROT_READ | PROT_WRITE);
            *slot = func;
        }
}

/* Commands from the simulator to the supplicant's control interface. */
static void *control(void *arg)
{
    int in = sim("C"), fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    struct sockaddr_un me = {.sun_family = AF_UNIX, .sun_path = "/data/local/tmp/ctrl.me"},
                       a = {.sun_family = AF_UNIX, .sun_path = "/data/local/tmp/ctrl/" IFNAME};
    struct timeval tv = {5, 0};
    char b[8192];
    ssize_t n;

    (void)arg;
    unlink(me.sun_path);
    if (bind(fd, (void *)&me, sizeof(me))) perror("control: bind");
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    for (int i = 0; connect(fd, (void *)&a, sizeof(a)) && i < 300; i++) usleep(100000);
    while ((n = recv(in, b, sizeof(b) - 1, 0)) > 0) {
        if (send(fd, b, (size_t)n, 0) < 0 || (n = recv(fd, b, sizeof(b), 0)) < 0) n = snprintf(b, sizeof(b), "NO ANSWER");
        send(in, b, (size_t)n ? (size_t)n : 1, MSG_NOSIGNAL);
    }
    _exit(0);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; void *f; } net[] = {
        {"socket", t_socket}, {"close", t_close}, {"bind", t_bind}, {"setsockopt", t_setsockopt},
        {"getsockname", t_getsockname}, {"sendmsg", t_sendmsg}, {"sendto", t_sendto}, {"send", t_send},
        {"recvmsg", t_recvmsg}, {"recvfrom", t_recvfrom}, {"ioctl", t_ioctl}, {"if_nametoindex", t_if_nametoindex},
        {"if_indextoname", t_if_indextoname}};
    static const char wpa[] = "/vendor/lib64/libwpa.z.so", nl[] = "libnl_share.z.so";
    int (*wpa_main)(int, char **);
    pthread_t t;

    setvbuf(stdout, NULL, _IOLBF, 0);
    for (size_t i = 0; i < sizeof(net) / sizeof(net[0]); i++) {
        rebind(wpa, "wpa_supplicant_event", net[i].name, net[i].f);
        rebind(nl, "nl_cb_set", net[i].name, net[i].f);
    }
    rebind(wpa, "wpa_supplicant_event", "HiLogPrintComm", t_hilog);
    rebind(wpa, "wpa_supplicant_event", "HiLogPrintDictNew", t_hilog);
    rebind(wpa, "wpa_supplicant_event", "GetParameter", t_param);
    rebind(wpa, "wpa_supplicant_event", "HiSysEvent_Write", t_zero);
    rebind(wpa, "wpa_supplicant_event", "WpaEventReport", t_zero);
    rebind(wpa, "wpa_supplicant_event", "HostapdEventReport", t_zero);
    wpa_main = (int (*)(int, char **))dlsym(dlopen(wpa, RTLD_NOW), "wpa_main");
    pthread_create(&t, NULL, control, NULL);
    printf("wpa_main: %d\n", wpa_main(argc, argv));
    return 0;
}
