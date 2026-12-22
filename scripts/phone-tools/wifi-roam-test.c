/* Firmware roams on request, for checking docs/wifi.md's "Roaming": asks qcacld (its FASTREASSOC command) to let the
 * firmware roam to another access point of the network the phone is on, handshake included. Changes no setting. Only
 * access points with the connected one's SSID and RSN IE are offered. Prints letters, not names or addresses.
 *   wifi-roam-test list | scan | roam [letter]
 *   wifi-roam-test watch <seconds>   listens for EAPOL-Key frames: time, direction, kind, replay counter (no keys) */
#include <errno.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#define _UAPI_LINUX_SOCKET_H  /* it defines sockaddr_storage again */
typedef unsigned short __kernel_sa_family_t;
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <linux/filter.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <linux/genetlink.h>
#include <linux/netlink.h>
#include <linux/nl80211.h>

struct bss { uint8_t mac[6]; uint32_t freq, age; int dbm, on; uint8_t ssid[32]; int nssid; uint8_t rsn[64]; int nrsn; };
static struct bss b[256];
static int n, sk, family;
static unsigned int ifindex;
static uint8_t buf[65536];

static double now(void) { struct timespec t; clock_gettime(CLOCK_BOOTTIME, &t); return t.tv_sec + t.tv_nsec / 1e9; }

static void put(struct nlmsghdr *h, int type, const void *d, int len)
{
    struct nlattr *a = (void *)((char *)h + NLMSG_ALIGN(h->nlmsg_len));
    a->nla_type = type, a->nla_len = NLA_HDRLEN + len;
    memcpy((char *)a + NLA_HDRLEN, d, len);
    h->nlmsg_len = NLMSG_ALIGN(h->nlmsg_len) + NLA_ALIGN(a->nla_len);
}

#define EACH(a, p, len) for (struct nlattr *a = (void *)(p); (char *)a + NLA_HDRLEN <= (char *)(p) + (len) && \
    a->nla_len >= NLA_HDRLEN; a = (void *)((char *)a + NLA_ALIGN(a->nla_len)))
#define DATA(a) ((uint8_t *)(a) + NLA_HDRLEN)
#define LEN(a) ((a)->nla_len - NLA_HDRLEN)
#define TYPE(a) ((a)->nla_type & NLA_TYPE_MASK)

static void add(uint8_t *p, int len)
{
    struct bss *x = &b[n];
    memset(x, 0, sizeof(*x));
    EACH(a, p, len) {
        if (TYPE(a) == NL80211_BSS_BSSID) memcpy(x->mac, DATA(a), 6);
        if (TYPE(a) == NL80211_BSS_FREQUENCY) memcpy(&x->freq, DATA(a), 4);
        if (TYPE(a) == NL80211_BSS_SEEN_MS_AGO) memcpy(&x->age, DATA(a), 4);
        if (TYPE(a) == NL80211_BSS_SIGNAL_MBM) { int v; memcpy(&v, DATA(a), 4); x->dbm = v / 100; }
        if (TYPE(a) == NL80211_BSS_STATUS) x->on = 1;
        if (TYPE(a) == NL80211_BSS_INFORMATION_ELEMENTS)
            for (uint8_t *e = DATA(a), *end = e + LEN(a); e + 2 <= end && e + 2 + e[1] <= end; e += 2 + e[1]) {
                if (e[0] == 0 && e[1] <= 32) x->nssid = e[1], memcpy(x->ssid, e + 2, e[1]);
                if (e[0] == 48 && e[1] <= 64) x->nrsn = e[1], memcpy(x->rsn, e + 2, e[1]);
            }
    }
    if (n < 255) n++;
}

static int ask(int type, int cmd, int flags)
{
    struct { struct nlmsghdr h; struct genlmsghdr g; char room[256]; } m = {
        .h = {NLMSG_LENGTH(GENL_HDRLEN), type, NLM_F_REQUEST | flags, 1, 0}, .g = {cmd, 1, 0}};
    if (type == GENL_ID_CTRL) put(&m.h, CTRL_ATTR_FAMILY_NAME, "nl80211", 8);
    else put(&m.h, NL80211_ATTR_IFINDEX, &ifindex, 4);
    if (cmd == NL80211_CMD_TRIGGER_SCAN && type != GENL_ID_CTRL) {
        uint32_t none = NLA_HDRLEN; /* one empty SSID: a wildcard scan */
        put(&m.h, NL80211_ATTR_SCAN_SSIDS | NLA_F_NESTED, &none, 4);
    }
    if (send(sk, &m, m.h.nlmsg_len, 0) < 0) return -errno;
    for (;;) {
        int r = recv(sk, buf, sizeof(buf), 0);
        if (r <= 0) return -errno;
        for (struct nlmsghdr *h = (void *)buf; NLMSG_OK(h, (unsigned)r); h = NLMSG_NEXT(h, r)) {
            if (h->nlmsg_type == NLMSG_DONE) return 0;
            if (h->nlmsg_type == NLMSG_ERROR) return *(int *)NLMSG_DATA(h);
            EACH(a, (char *)NLMSG_DATA(h) + GENL_HDRLEN, h->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN) {
                if (type == GENL_ID_CTRL && TYPE(a) == CTRL_ATTR_FAMILY_ID) { family = *(uint16_t *)DATA(a); return 0; }
                if (type != GENL_ID_CTRL && TYPE(a) == NL80211_ATTR_BSS) add(DATA(a), LEN(a));
            }
        }
    }
}

static int by_mac(const void *x, const void *y) { return memcmp(x, y, 6); }

/* The cached access points of this network, in address order; the connected one's index, or -1. */
static int load(void)
{
    struct bss me = {0};
    int k = 0;
    n = 0;
    if (ask(family, NL80211_CMD_GET_SCAN, NLM_F_DUMP)) return -1;
    for (int i = 0; i < n; i++) if (b[i].on) me = b[i];
    if (!me.on) return -1;
    for (int i = 0; i < n; i++)
        if (b[i].nssid == me.nssid && !memcmp(b[i].ssid, me.ssid, 32) && b[i].nrsn == me.nrsn && !memcmp(b[i].rsn, me.rsn, 64))
            b[k++] = b[i];
    n = k;
    qsort(b, n, sizeof(*b), by_mac);
    for (int i = 0; i < n; i++) if (b[i].on) return i;
    return -1;
}

static int watch(int seconds)
{
    struct sock_filter f[] = {{0x28, 0, 0, SKF_AD_OFF + SKF_AD_PROTOCOL}, {0x15, 0, 1, ETH_P_PAE}, {6, 0, 0, 512}, {6, 0, 0, 0}};
    struct sock_fprog p = {4, f};
    int s = socket(AF_PACKET, SOCK_DGRAM, 0);
    struct sockaddr_ll a = {.sll_family = AF_PACKET, .sll_protocol = htons(ETH_P_ALL), .sll_ifindex = if_nametoindex("wlan0")};
    struct timeval tv = {1, 0};
    double t = now();
    if (setsockopt(s, SOL_SOCKET, SO_ATTACH_FILTER, &p, sizeof(p)) || bind(s, (void *)&a, sizeof(a))) return 8;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setvbuf(stdout, NULL, _IOLBF, 0);
    printf("%.3f watching\n", t);
    while (now() - t < seconds) {
        uint8_t x[512];
        struct sockaddr_ll from;
        socklen_t l = sizeof(from);
        int r = recvfrom(s, x, sizeof(x), 0, (void *)&from, &l), info;
        unsigned long long ctr = 0;
        if (r < 17 || x[1] != 3) continue;
        info = x[5] << 8 | x[6];
        for (int i = 9; i < 17; i++) ctr = ctr << 8 | x[i];
        printf("%.3f %s %s info %04x replay counter %llu\n", now(), from.sll_pkttype == PACKET_OUTGOING ? "sent" : "received",
               info & 8 ? "pairwise" : "group", info, ctr);
    }
    printf("%.3f done\n", now());
    return 0;
}

int main(int c, char **v)
{
    struct sockaddr_nl sa = {.nl_family = AF_NETLINK};
    int me, to = -1;
    if (c < 2) return 2;
    if (!strcmp(v[1], "watch")) return watch(c > 2 ? atoi(v[2]) : 60);
    sk = socket(AF_NETLINK, SOCK_RAW, NETLINK_GENERIC);
    bind(sk, (void *)&sa, sizeof(sa));
    ifindex = if_nametoindex("wlan0");
    if (ask(GENL_ID_CTRL, CTRL_CMD_GETFAMILY, 0) || !ifindex) return 3;
    if (!strcmp(v[1], "scan")) {
        printf("scan: %d\n", ask(family, NL80211_CMD_TRIGGER_SCAN, NLM_F_ACK));
        sleep(6);
    }
    if ((me = load()) < 0) { puts("not connected"); return 4; }
    if (strcmp(v[1], "roam")) {
        for (int i = 0; i < n; i++)
            printf("%c %u MHz %d dBm, seen %u ms ago%s\n", 'A' + i, b[i].freq, b[i].dbm, b[i].age, i == me ? ", connected" : "");
        return 0;
    }
    for (int i = 0; i < n; i++)
        if (i != me && (c > 2 ? v[2][0] == 'A' + i : to < 0 || b[i].dbm > b[to].dbm)) to = i;
    if (to < 0) { puts("no other access point of this network in the scan cache"); return 5; }
    {
        struct { char *buf; int used, total; } p;
        struct ifreq r = {0};
        uint8_t *a = b[to].mac, want[6];
        char cmd[64];
        int f = socket(AF_INET, SOCK_DGRAM, 0), rc;
        double t = now();
        memcpy(want, a, 6);
        printf("%.3f %c %u MHz -> %c %u MHz (%d dBm): ", t, 'A' + me, b[me].freq, 'A' + to, b[to].freq, b[to].dbm);
        snprintf(cmd, sizeof(cmd), "FASTREASSOC %02x:%02x:%02x:%02x:%02x:%02x %u", a[0], a[1], a[2], a[3], a[4], a[5], b[to].freq);
        p.buf = cmd, p.used = 0, p.total = sizeof(cmd);
        strcpy(r.ifr_name, "wlan0");
        r.ifr_data = (void *)&p;
        rc = ioctl(f, SIOCDEVPRIVATE + 1, &r);
        if (rc < 0) { printf("refused, errno %d\n", errno); return 6; }
        while (now() - t < 6) {
            usleep(50000);
            if ((me = load()) >= 0 && !memcmp(b[me].mac, want, 6)) { printf("there after %.2f s\n", now() - t); return 0; }
        }
        puts("still on the old one after 6 s");
        return 7;
    }
}
