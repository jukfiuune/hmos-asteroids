/* Firmware roams for the donor's wpa_supplicant (libwpa.z.so, wpa_supplicant 2.11), preloaded into wpa_host.
 *
 * qcacld lets the firmware roam by itself, 4-way handshake included. It then sends two events: the standard
 * NL80211_CMD_ROAM, and Qualcomm's vendor event KEY_MGMT_ROAM_AUTH, which says whether the firmware authenticated and
 * carries what the supplicant needs to go on: the new PTK's KCK and KEK and the EAPOL-Key replay counter.
 * wpa_supplicant handles the vendor event when it is built with CONFIG_DRIVER_NL80211_QCA. Huawei's build is not: it
 * sees a plain roam, waits for a handshake that already happened, and disconnects after its 10 s timeout.
 *
 * The donor's core still has the other half (EVENT_ASSOC with assoc_info.authorized: end of the timeout, replay
 * counter, KCK/KEK, PMK from the PMKSA cache). This adds the missing driver half and nothing else: it reads the vendor
 * event and puts its contents in the EVENT_ASSOC of the same roam, as upstream's qca_nl80211_key_mgmt_auth() does.
 * No timer is touched. A roam is only reported as authorized when the vendor event says so, belongs to that very roam
 * (interface, BSSID, request and response IEs) and has valid keys and a replay counter; in every other case the
 * supplicant gets what it got before.
 *
 * How: the constructor loads libwpa (before HDF does, and before any supplicant thread exists) and points three of its
 * import slots here: nl_cb_set (to see incoming messages, through libnl's own NL_CB_MSG_IN), wpa_supplicant_event and
 * wpa_supplicant_remove_iface. Defining those symbols in a preload is not enough: HarmonyOS's loader doesn't offer a
 * preload's symbols to a library opened later with dlopen. The slots are data, found by name in libwpa's relocations;
 * no code is changed. The offsets of assoc_info are the donor build's (they differ from upstream's), so libwpa's build
 * ID is checked first; with another libwpa this does nothing and says so in the log.
 * Log: /data/local/tmp/wpa-roam-auth.txt (no addresses, names or keys). */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <linux/genetlink.h>
#include <linux/netlink.h>
#include <linux/nl80211.h>

#define LIBWPA "/vendor/lib64/libwpa.z.so"
#define LOG "/data/local/tmp/wpa-roam-auth.txt"
#define LOG_MAX (256 * 1024)
static const uint8_t build_id[16] = {0xeb, 0x72, 0x2f, 0xe5, 0x75, 0x83, 0xd7, 0x5b,
                                     0x10, 0x7d, 0x35, 0x19, 0x54, 0x57, 0xbe, 0xb5};

/* The donor's union wpa_event_data as assoc_info, from its driver (do_process_drv_event, the stores before
 * 0x20ff98) and its core (wpa_supplicant_event, 0x1569e8-0x156a50). */
struct assoc_info {
    int32_t reassoc;
    const uint8_t *req_ies;
    size_t req_ies_len;
    const uint8_t *resp_ies;
    size_t resp_ies_len;
    uint8_t other[0x20];
    uint32_t freq;
    uint32_t wmm;
    const uint8_t *addr;
    int32_t authorized;
    const uint8_t *key_replay_ctr;
    size_t key_replay_ctr_len;
    const uint8_t *ptk_kck;
    size_t ptk_kck_len;
    const uint8_t *ptk_kek;
    size_t ptk_kek_len;
    uint8_t subnet_status;
};
#define AT(field, offset) _Static_assert(offsetof(struct assoc_info, field) == (offset), #field)
AT(req_ies, 0x08); AT(resp_ies, 0x18); AT(freq, 0x48); AT(addr, 0x50); AT(authorized, 0x58);
AT(key_replay_ctr, 0x60); AT(ptk_kck, 0x70); AT(ptk_kek, 0x80); AT(subnet_status, 0x90);
#define EVENT_DATA_SIZE 0x400  /* the donor's driver clears 0x170 */

/* enum wpa_event_type (the donor's agree with upstream's: its driver sends DEAUTH as 11) */
enum { EVENT_ASSOC = 0, EVENT_DISASSOC = 1, EVENT_INTERFACE_STATUS = 5, EVENT_AUTH = 10, EVENT_DEAUTH = 11,
       EVENT_ASSOC_REJECT = 12 };

/* libnl */
enum { NL_CB_VALID = 0, NL_CB_MSG_IN = 5 };
enum { NL_CB_CUSTOM = 3 };
enum { NL_OK = 0 };

/* Qualcomm's vendor event (qcacld: os_if/linux/qca_vendor.h) */
#define OUI_QCA 0x001374
#define SUBCMD_KEY_MGMT_ROAM_AUTH 51
enum { RA_BSSID = 1, RA_REQ_IE, RA_RESP_IE, RA_AUTHORIZED, RA_KEY_REPLAY_CTR, RA_PTK_KCK, RA_PTK_KEK,
       RA_SUBNET_STATUS, RA_MLO_LINKS = 15, RA_MAX = RA_MLO_LINKS };
#define REPLAY_CTR_LEN 8
#define KCK_MIN 16
#define KCK_MAX 32
#define KEK_MIN 16
#define KEK_MAX 64
#define VENDOR_DATA_MAX 16384
/* The two events of a roam come from one driver function; anything further apart is not a pair. */
#define PAIR_MS 2000

typedef int (*msg_cb)(void *msg, void *arg);
static int (*real_nl_cb_set)(void *cb, int type, int kind, msg_cb func, void *arg);
static void (*real_event)(void *ctx, int event, void *data);
static int (*real_remove_iface)(void *global, void *wpa_s, int terminate);
static struct nlmsghdr *(*get_nlmsg_hdr)(void *msg);
static struct sockaddr_nl *(*get_nlmsg_src)(void *msg);

struct attr {
    const uint8_t *data;
    size_t len;
};

/* A vendor event that says "authenticated" and passed every check; the attributes point into data. */
struct auth {
    uint8_t *data;
    size_t data_len;
    uint32_t ifindex;
    int64_t ms;
    struct attr a[RA_MAX + 1];
};

/* A roam given to the core without authorization, in case its vendor event comes after it. */
struct late {
    void *ctx;
    uint32_t ifindex;
    int64_t ms;
    uint8_t bssid[6];
    uint32_t freq;
    uint8_t *ies;
    size_t req_len, resp_len;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct auth pending;
static struct late late;
/* The NL80211_CMD_ROAM this thread is processing: set when the message comes in, used by the EVENT_ASSOC the driver
 * makes of it, before the next event message. */
static __thread struct {
    int active;
    uint32_t ifindex;
    uint8_t bssid[6];
} roam;

static int64_t now_ms(void)
{
    struct timespec t;

    clock_gettime(CLOCK_BOOTTIME, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

__attribute__((format(printf, 1, 2))) static void note(const char *fmt, ...)
{
    char line[200];
    int64_t ms = now_ms();
    int n = snprintf(line, sizeof(line), "%lld.%03d ", (long long)(ms / 1000), (int)(ms % 1000)), fd;
    struct stat st;
    va_list ap;

    va_start(ap, fmt);
    n += vsnprintf(line + n, sizeof(line) - (size_t)n - 1, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof(line) - 2) n = sizeof(line) - 2;
    line[n++] = '\n';
    fd = open(LOG, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (fd < 0) return;
    if (!fstat(fd, &st) && st.st_size > LOG_MAX && ftruncate(fd, 0)) { /* keeps growing; not worth failing for */ }
    if (write(fd, line, (size_t)n) < 0) { /* the log is only a log */ }
    close(fd);
}

static void wipe(void *p, size_t len)
{
    volatile uint8_t *b = p;

    while (len--) *b++ = 0;
}

static void drop_auth(struct auth *a)
{
    if (a->data) {
        wipe(a->data, a->data_len);  /* it holds the KCK and KEK */
        free(a->data);
    }
    memset(a, 0, sizeof(*a));
}

static void drop_late(void)
{
    free(late.ies);
    memset(&late, 0, sizeof(late));
}

/* Attributes 1..max of a netlink attribute stream; the last of a kind wins, unknown ones are skipped. 0 if well
 * formed. */
static int parse(const uint8_t *p, size_t len, struct attr *a, unsigned int max)
{
    memset(a, 0, (max + 1) * sizeof(*a));
    while (len >= NLA_HDRLEN) {
        struct nlattr h;
        size_t step;

        memcpy(&h, p, sizeof(h));
        if (h.nla_len < NLA_HDRLEN || h.nla_len > len) return -1;
        if ((h.nla_type & NLA_TYPE_MASK) <= max) {
            a[h.nla_type & NLA_TYPE_MASK].data = p + NLA_HDRLEN;
            a[h.nla_type & NLA_TYPE_MASK].len = h.nla_len - NLA_HDRLEN;
        }
        step = NLA_ALIGN(h.nla_len);
        if (step >= len) return 0;
        p += step;
        len -= step;
    }
    return len ? -1 : 0;
}

static int get_u32(const struct attr *a, uint32_t *v)
{
    if (!a->data || a->len != sizeof(*v)) return -1;
    memcpy(v, a->data, sizeof(*v));
    return 0;
}

static int same(const struct attr *a, const uint8_t *p, size_t len)
{
    return a->data && p && a->len == len && !memcmp(a->data, p, len);
}

/* The one AKM of an association request's RSN IE: 1 if it is an FT one, 0 if another, -1 if there is no RSN (or WPA)
 * IE. Only FT may come without a replay counter: its handshake is in the authentication frames, so no EAPOL-Key frame
 * has been seen under the new PTK (the driver leaves it out for the same AKMs). */
static int akm_is_ft(const uint8_t *ie, size_t len)
{
    static const uint8_t wpa1[4] = {0x00, 0x50, 0xf2, 0x01}, rsn[3] = {0x00, 0x0f, 0xac};
    static const uint8_t ft[] = {3, 4, 9, 13, 16, 17, 19, 25};
    int found = -1;

    while (len >= 2 && (size_t)ie[1] + 2 <= len) {
        const uint8_t *e = ie + 2;
        size_t n = ie[1], pairwise;

        if (ie[0] == 221 && n >= 6 && !memcmp(e, wpa1, 4) && found < 0) found = 0;
        if (ie[0] == 48) {  /* version 2, group suite 4, pairwise count 2, suites, AKM count 2, suites */
            if (n < 8) return -1;
            pairwise = (size_t)(e[6] | e[7] << 8) * 4;
            if (n < 8 + pairwise + 6 || (e[8 + pairwise] | e[9 + pairwise] << 8) != 1) return -1;
            e += 10 + pairwise;
            return !memcmp(e, rsn, 3) && memchr(ft, e[3], sizeof(ft)) != NULL;
        }
        len -= n + 2;
        ie += n + 2;
    }
    return found;
}

static int all_zero(const struct attr *a)
{
    for (size_t i = 0; i < a->len; i++)
        if (a->data[i]) return 0;
    return 1;
}

/* Reads the vendor event's payload into *out: 1 authenticated and complete, 0 the firmware did not authenticate (the
 * supplicant does the handshake), -1 not usable (logged). */
static int read_auth(const uint8_t *data, size_t len, uint32_t ifindex, struct auth *out)
{
    const struct attr *a = out->a;
    const char *bad = NULL;
    int ft;

    memset(out, 0, sizeof(*out));
    if (!data || len > VENDOR_DATA_MAX || !(out->data = malloc(len ? len : 1))) {
        note("roam: vendor event too long, ignored");
        return -1;
    }
    memcpy(out->data, data, len);
    out->data_len = len;
    out->ifindex = ifindex;
    out->ms = now_ms();
    if (parse(out->data, len, out->a, RA_MAX)) bad = "malformed";
    else if (a[RA_BSSID].len != 6 || !a[RA_REQ_IE].data || !a[RA_RESP_IE].data) bad = "incomplete";
    else if (a[RA_AUTHORIZED].len != 1 || a[RA_AUTHORIZED].data[0] > 1) bad = "no authorization status";
    else if (a[RA_AUTHORIZED].data[0] == 0) return 0;
    else if (a[RA_MLO_LINKS].data) bad = "multi-link";  /* not this chip; needs the per-link state */
    else if ((ft = akm_is_ft(a[RA_REQ_IE].data, a[RA_REQ_IE].len)) < 0) bad = "no key management";
    else if (a[RA_PTK_KCK].len < KCK_MIN || a[RA_PTK_KCK].len > KCK_MAX || all_zero(&a[RA_PTK_KCK])) bad = "bad KCK";
    else if (a[RA_PTK_KEK].len < KEK_MIN || a[RA_PTK_KEK].len > KEK_MAX || all_zero(&a[RA_PTK_KEK])) bad = "bad KEK";
    else if (a[RA_KEY_REPLAY_CTR].data ? a[RA_KEY_REPLAY_CTR].len != REPLAY_CTR_LEN : !ft) bad = "no replay counter";
    if (!bad) return 1;
    note("roam: vendor event not used: %s", bad);
    return -1;
}

static void authorize(struct assoc_info *ev, const struct auth *a)
{
    ev->authorized = 1;
    ev->key_replay_ctr = a->a[RA_KEY_REPLAY_CTR].data;
    ev->key_replay_ctr_len = a->a[RA_KEY_REPLAY_CTR].len;
    ev->ptk_kck = a->a[RA_PTK_KCK].data;
    ev->ptk_kck_len = a->a[RA_PTK_KCK].len;
    ev->ptk_kek = a->a[RA_PTK_KEK].data;
    ev->ptk_kek_len = a->a[RA_PTK_KEK].len;
    if (a->a[RA_SUBNET_STATUS].len == 1) ev->subnet_status = a->a[RA_SUBNET_STATUS].data[0];
}

static void on_vendor_event(const uint8_t *data, size_t len, uint32_t ifindex)
{
    union {
        struct assoc_info ev;
        uint8_t room[EVENT_DATA_SIZE];
    } u;
    struct auth a;
    void *ctx = NULL;
    int r = read_auth(data, len, ifindex, &a);

    pthread_mutex_lock(&lock);
    drop_auth(&pending);
    if (r != 1) {
        drop_late();
        pthread_mutex_unlock(&lock);
        drop_auth(&a);
        if (r == 0) note("roam: not authenticated by the firmware, handshake left to the supplicant");
        return;
    }
    if (late.ctx && late.ifindex == ifindex && a.ms - late.ms <= PAIR_MS && same(&a.a[RA_BSSID], late.bssid, 6) &&
        same(&a.a[RA_REQ_IE], late.ies, late.req_len) &&
        same(&a.a[RA_RESP_IE], late.ies + late.req_len, late.resp_len)) {
        ctx = late.ctx;
        memset(&u, 0, sizeof(u));
        u.ev.freq = late.freq;
        drop_late();
    } else {
        /* The usual order: the kernel queues CMD_ROAM to a worker, the vendor event goes out at once. */
        drop_late();
        pending = a;
    }
    pthread_mutex_unlock(&lock);
    if (!ctx) return;
    u.ev.req_ies = a.a[RA_REQ_IE].data;
    u.ev.req_ies_len = a.a[RA_REQ_IE].len;
    u.ev.resp_ies = a.a[RA_RESP_IE].data;
    u.ev.resp_ies_len = a.a[RA_RESP_IE].len;
    authorize(&u.ev, &a);
    note("roam: authenticated by the firmware (vendor event second)");
    real_event(ctx, EVENT_ASSOC, &u);
    drop_auth(&a);
}

/* NL_CB_MSG_IN: every message, before libnl gives it to the supplicant's own handler. */
static int on_message(void *msg, void *arg)
{
    struct nlmsghdr *h = get_nlmsg_hdr(msg);
    struct sockaddr_nl *src = get_nlmsg_src(msg);
    struct attr a[NL80211_ATTR_VENDOR_DATA + 1];
    struct genlmsghdr g;
    uint32_t ifindex, vendor, subcmd;

    (void)arg;
    /* Events only: answers to the supplicant's own commands (among them the ones it sends while it processes a roam)
     * have a sequence number. And only from the kernel. */
    if (h->nlmsg_seq || h->nlmsg_type < NLMSG_MIN_TYPE || h->nlmsg_len < NLMSG_HDRLEN + GENL_HDRLEN || src->nl_pid)
        return NL_OK;
    roam.active = 0;
    memcpy(&g, NLMSG_DATA(h), sizeof(g));
    if (g.cmd != NL80211_CMD_ROAM && g.cmd != NL80211_CMD_VENDOR && g.cmd != NL80211_CMD_CONNECT &&
        g.cmd != NL80211_CMD_DISCONNECT)
        return NL_OK;
    if (parse((uint8_t *)NLMSG_DATA(h) + GENL_HDRLEN, h->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN, a,
              NL80211_ATTR_VENDOR_DATA) || get_u32(&a[NL80211_ATTR_IFINDEX], &ifindex))
        return NL_OK;
    if (g.cmd == NL80211_CMD_VENDOR) {
        if (!get_u32(&a[NL80211_ATTR_VENDOR_ID], &vendor) && vendor == OUI_QCA &&
            !get_u32(&a[NL80211_ATTR_VENDOR_SUBCMD], &subcmd) && subcmd == SUBCMD_KEY_MGMT_ROAM_AUTH)
            on_vendor_event(a[NL80211_ATTR_VENDOR_DATA].data, a[NL80211_ATTR_VENDOR_DATA].len, ifindex);
    } else if (g.cmd == NL80211_CMD_ROAM) {
        if (a[NL80211_ATTR_MAC].len == 6) {
            roam.active = 1;
            roam.ifindex = ifindex;
            memcpy(roam.bssid, a[NL80211_ATTR_MAC].data, 6);
        }
    } else {  /* a new connection or its end: whatever was waiting belongs to the old one */
        pthread_mutex_lock(&lock);
        if (pending.data && pending.ifindex == ifindex) drop_auth(&pending);
        if (late.ctx && late.ifindex == ifindex) drop_late();
        pthread_mutex_unlock(&lock);
    }
    return NL_OK;
}

static int hook_nl_cb_set(void *cb, int type, int kind, msg_cb func, void *arg)
{
    if (type == NL_CB_VALID && kind == NL_CB_CUSTOM && real_nl_cb_set(cb, NL_CB_MSG_IN, NL_CB_CUSTOM, on_message, NULL))
        note("roam: nl_cb_set(MSG_IN) failed");
    return real_nl_cb_set(cb, type, kind, func, arg);
}

/* The driver's EVENT_ASSOC for a roam: with the matching vendor event's contents if it has come, remembered if not. */
static void roamed(void *ctx, struct assoc_info *ev)
{
    struct auth a = {0};

    pthread_mutex_lock(&lock);
    drop_late();
    if (pending.data && pending.ifindex == roam.ifindex && now_ms() - pending.ms <= PAIR_MS &&
        same(&pending.a[RA_BSSID], roam.bssid, 6) && same(&pending.a[RA_REQ_IE], ev->req_ies, ev->req_ies_len) &&
        same(&pending.a[RA_RESP_IE], ev->resp_ies, ev->resp_ies_len)) {
        a = pending;
        memset(&pending, 0, sizeof(pending));
    } else {
        if (pending.data) note("roam: the vendor event is another roam's, not used");
        drop_auth(&pending);
        if (ev->req_ies && ev->resp_ies && (late.ies = malloc(ev->req_ies_len + ev->resp_ies_len + 1))) {
            memcpy(late.ies, ev->req_ies, ev->req_ies_len);
            memcpy(late.ies + ev->req_ies_len, ev->resp_ies, ev->resp_ies_len);
            late.req_len = ev->req_ies_len;
            late.resp_len = ev->resp_ies_len;
            late.ctx = ctx;
            late.ifindex = roam.ifindex;
            late.freq = ev->freq;
            late.ms = now_ms();
            memcpy(late.bssid, roam.bssid, 6);
        }
    }
    pthread_mutex_unlock(&lock);
    if (a.data) {
        authorize(ev, &a);
        note("roam: authenticated by the firmware");
    }
    real_event(ctx, EVENT_ASSOC, ev);
    drop_auth(&a);  /* ev is the driver's local, dead after this call */
}

static void hook_event(void *ctx, int event, void *data)
{
    struct assoc_info *ev = data;

    if (event == EVENT_ASSOC && ctx && ev && roam.active) {
        roam.active = 0;
        if (!ev->authorized && !ev->key_replay_ctr && !ev->ptk_kck && !ev->ptk_kek) {
            roamed(ctx, ev);
            return;
        }
    }
    if (event == EVENT_ASSOC || event == EVENT_DISASSOC || event == EVENT_INTERFACE_STATUS || event == EVENT_AUTH ||
        event == EVENT_DEAUTH || event == EVENT_ASSOC_REJECT) {
        pthread_mutex_lock(&lock);
        if (late.ctx == ctx) drop_late();
        pthread_mutex_unlock(&lock);
    }
    real_event(ctx, event, data);
}

static int hook_remove_iface(void *global, void *wpa_s, int terminate)
{
    pthread_mutex_lock(&lock);
    drop_late();  /* its ctx may be this one */
    drop_auth(&pending);
    pthread_mutex_unlock(&lock);
    return real_remove_iface(global, wpa_s, terminate);
}

static int right_build(const uint8_t *base, const ElfW(Phdr) *ph, int n)
{
    for (int i = 0; i < n; i++) {
        const uint8_t *p = base + ph[i].p_vaddr, *end = p + ph[i].p_memsz;

        if (ph[i].p_type != PT_NOTE) continue;
        while (p + sizeof(ElfW(Nhdr)) <= end) {
            const ElfW(Nhdr) *h = (const void *)p;
            const uint8_t *name = p + sizeof(*h), *desc = name + ((h->n_namesz + 3u) & ~3u);

            if (h->n_namesz > 64 || h->n_descsz > 4096 || desc + h->n_descsz > end) break;
            if (h->n_type == NT_GNU_BUILD_ID && h->n_namesz == 4 && !memcmp(name, "GNU", 4))
                return h->n_descsz == sizeof(build_id) && !memcmp(desc, build_id, sizeof(build_id));
            p = desc + ((h->n_descsz + 3u) & ~3u);
        }
    }
    return 0;
}

static int set_slot(void **slot, void *value)
{
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    void *p = (void *)((uintptr_t)slot & ~(page - 1));

    if (mprotect(p, page, PROT_READ | PROT_WRITE)) return -1;
    __atomic_store_n(slot, value, __ATOMIC_RELEASE);
    return mprotect(p, page, PROT_READ);  /* relro, as the loader left it */
}

__attribute__((constructor)) static void start(void)
{
    struct {
        const char *name;
        void *hook, **real, **slot;
    } hooks[] = {
        {"nl_cb_set", (void *)hook_nl_cb_set, (void **)&real_nl_cb_set, NULL},
        {"wpa_supplicant_event", (void *)hook_event, (void **)&real_event, NULL},
        {"wpa_supplicant_remove_iface", (void *)hook_remove_iface, (void **)&real_remove_iface, NULL},
    };
    enum { HOOKS = sizeof(hooks) / sizeof(hooks[0]) };
    void *lib = dlopen(LIBWPA, RTLD_NOW), *sym = lib ? dlsym(lib, "wpa_supplicant_event") : NULL;
    const ElfW(Sym) *symtab = NULL;
    const ElfW(Rela) *rela = NULL;
    const char *strtab = NULL;
    size_t count = 0;
    Dl_info info;

    if (!sym || !dladdr(sym, &info)) {
        note("roam: no libwpa, off");
        return;
    }
    const uint8_t *base = info.dli_fbase;
    const ElfW(Ehdr) *eh = info.dli_fbase;
    const ElfW(Phdr) *ph = (const void *)(base + eh->e_phoff);
    if (!right_build(base, ph, eh->e_phnum)) {
        note("roam: libwpa is another build, off");
        return;
    }
    get_nlmsg_hdr = (struct nlmsghdr *(*)(void *))dlsym(lib, "nlmsg_hdr");
    get_nlmsg_src = (struct sockaddr_nl *(*)(void *))dlsym(lib, "nlmsg_get_src");
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_DYNAMIC) continue;
        for (const ElfW(Dyn) *d = (const void *)(base + ph[i].p_vaddr); d->d_tag != DT_NULL; d++) {
            /* musl leaves the dynamic section as linked: addresses are relative */
            if (d->d_tag == DT_JMPREL) rela = (const void *)(base + d->d_un.d_ptr);
            if (d->d_tag == DT_PLTRELSZ) count = d->d_un.d_val / sizeof(*rela);
            if (d->d_tag == DT_SYMTAB) symtab = (const void *)(base + d->d_un.d_ptr);
            if (d->d_tag == DT_STRTAB) strtab = (const char *)(base + d->d_un.d_ptr);
        }
    }
    if (!rela || !symtab || !strtab || !get_nlmsg_hdr || !get_nlmsg_src) {
        note("roam: libwpa's imports not found, off");
        return;
    }
    for (size_t i = 0; i < count; i++) {
        const char *name = strtab + symtab[ELF64_R_SYM(rela[i].r_info)].st_name;

        if (ELF64_R_TYPE(rela[i].r_info) != R_AARCH64_JUMP_SLOT) continue;
        for (int k = 0; k < HOOKS; k++)
            if (!strcmp(name, hooks[k].name)) hooks[k].slot = (void **)(base + rela[i].r_offset);
    }
    for (int k = 0; k < HOOKS; k++) {
        if (!hooks[k].slot || !*hooks[k].slot) {
            note("roam: libwpa does not import %s, off", hooks[k].name);
            return;
        }
        *hooks[k].real = *hooks[k].slot;
    }
    for (int k = 0; k < HOOKS; k++) {
        if (set_slot(hooks[k].slot, hooks[k].hook)) {
            for (; k >= 0; k--) set_slot(hooks[k].slot, *hooks[k].real);
            note("roam: slot not writable, off");
            return;
        }
    }
    note("roam: on");
}
