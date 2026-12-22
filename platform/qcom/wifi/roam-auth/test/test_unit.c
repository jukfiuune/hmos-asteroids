/* roam_auth.c's own logic, natively: what the donor's supplicant can't easily be brought to (FT, an interface removed
 * between the two events, random input under the sanitizers). */
#define _GNU_SOURCE
#include <stddef.h>
#include <sys/socket.h>
#include "../roam_auth.c"
#include <assert.h>

static int events, authorized, has_ctr;
static void fake_event(void *ctx, int event, void *data)
{
    const struct assoc_info *ev = data;

    assert(ctx);
    if (event != EVENT_ASSOC || !ev) return;
    events++;
    authorized = ev->authorized;
    has_ctr = ev->key_replay_ctr != NULL;
    if (authorized) {
        static volatile uint8_t sum;  /* the sanitizer checks that the buffers are alive and as long as they say */
        for (size_t i = 0; i < ev->ptk_kck_len; i++) sum += ev->ptk_kck[i];
        for (size_t i = 0; i < ev->ptk_kek_len; i++) sum += ev->ptk_kek[i];
        for (size_t i = 0; i < ev->req_ies_len; i++) sum += ev->req_ies[i];
        for (size_t i = 0; i < ev->resp_ies_len; i++) sum += ev->resp_ies[i];
        assert(ev->ptk_kck_len >= KCK_MIN && ev->ptk_kck_len <= KCK_MAX);
        assert(ev->ptk_kek_len >= KEK_MIN && ev->ptk_kek_len <= KEK_MAX);
    }
}
static int fake_remove(void *g, void *w, int t) { (void)g; (void)w; return t; }
static struct sockaddr_nl kernel = {.nl_family = AF_NETLINK};
static struct nlmsghdr *fake_hdr(void *m) { return m; }
static struct sockaddr_nl *fake_src(void *m) { (void)m; return &kernel; }

static size_t put(uint8_t *p, unsigned int type, const void *d, size_t n)
{
    struct nlattr h = {.nla_len = (uint16_t)(NLA_HDRLEN + n), .nla_type = (uint16_t)type};

    memset(p, 0, NLA_ALIGN(NLA_HDRLEN + n));
    memcpy(p, &h, sizeof(h));
    memcpy(p + NLA_HDRLEN, d, n);
    return NLA_ALIGN(NLA_HDRLEN + n);
}

static uint8_t rsn[22] = {48, 20, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 8, 0, 0};
static const uint8_t bssid[6] = {2, 0, 0, 0, 0, 0xa2}, resp[4] = {1, 2, 0x8c, 0x12};

static size_t vendor(uint8_t *p, int ctr)
{
    uint8_t k[16], one = 1, *s = p;

    memset(k, 7, sizeof(k));
    p += put(p, RA_BSSID, bssid, 6);
    p += put(p, RA_REQ_IE, rsn, sizeof(rsn));
    p += put(p, RA_RESP_IE, resp, sizeof(resp));
    p += put(p, RA_AUTHORIZED, &one, 1);
    p += put(p, RA_PTK_KCK, k, 16);
    p += put(p, RA_PTK_KEK, k, 16);
    if (ctr) p += put(p, RA_KEY_REPLAY_CTR, k, 8);
    return (size_t)(p - s);
}

static void roam_event(void *ctx)
{
    union { struct assoc_info ev; uint8_t room[EVENT_DATA_SIZE]; } u;

    memset(&u, 0, sizeof(u));
    u.ev.req_ies = rsn, u.ev.req_ies_len = sizeof(rsn), u.ev.resp_ies = resp, u.ev.resp_ies_len = sizeof(resp);
    roam.active = 1, roam.ifindex = 7;
    memcpy(roam.bssid, bssid, 6);
    hook_event(ctx, EVENT_ASSOC, &u);
}

int main(void)
{
    static const uint8_t ft[] = {3, 4, 9, 13, 16, 17, 19, 25}, other[] = {1, 2, 5, 6, 8, 11, 12, 18, 24};
    static uint8_t buf[4096];
    int ctx, r;
    size_t n;

    real_event = fake_event, real_remove_iface = fake_remove, get_nlmsg_hdr = fake_hdr, get_nlmsg_src = fake_src;

    /* the replay counter may only be missing for FT */
    for (size_t i = 0; i < sizeof(ft); i++) {
        rsn[19] = ft[i];
        n = vendor(buf, 0), on_vendor_event(buf, n, 7), events = authorized = 0, roam_event(&ctx);
        assert(events == 1 && authorized == 1 && !has_ctr);
    }
    for (size_t i = 0; i < sizeof(other); i++) {
        rsn[19] = other[i];
        n = vendor(buf, 0), on_vendor_event(buf, n, 7), events = authorized = 0, roam_event(&ctx);
        assert(events == 1 && !authorized);
        n = vendor(buf, 1), on_vendor_event(buf, n, 7), events = 0;     /* comes second */
        n = vendor(buf, 1), on_vendor_event(buf, n, 7), roam_event(&ctx);
        assert(events == 1 && authorized == 1 && has_ctr);
    }
    /* a vendor event is used once */
    events = authorized = 0, roam_event(&ctx);
    assert(events == 1 && !authorized && !pending.data);
    /* second: completes the roam that was given without it, once */
    n = vendor(buf, 1), on_vendor_event(buf, n, 7);
    assert(events == 2 && authorized == 1 && !late.ctx);
    on_vendor_event(buf, n, 7);
    assert(events == 2 && pending.data);
    /* the interface goes away, or its connection does, between the two */
    roam_event(&ctx), roam_event(&ctx), events = 0;
    assert(late.ctx == &ctx);
    hook_remove_iface(NULL, &ctx, 0), on_vendor_event(buf, n, 7);
    assert(!events);
    hook_remove_iface(NULL, &ctx, 0), roam_event(&ctx), events = 0;
    hook_event(&ctx, EVENT_DEAUTH, NULL), on_vendor_event(buf, n, 7);
    assert(!events);
    /* an event that says authorized already, or isn't a roam's, is left alone */
    {
        union { struct assoc_info ev; uint8_t room[EVENT_DATA_SIZE]; } u;
        memset(&u, 0, sizeof(u));
        roam.active = 0, authorized = 1;
        hook_event(&ctx, EVENT_ASSOC, &u);
        assert(!authorized && pending.data);
    }
    drop_auth(&pending);

    /* random and mutated input */
    srand(1);
    for (int i = 0; i < 300000; i++) {
        static uint8_t m[4096];
        struct nlmsghdr h = {.nlmsg_type = 28};
        struct genlmsghdr g = {.cmd = rand() % 3 ? NL80211_CMD_VENDOR : NL80211_CMD_ROAM};
        uint32_t v[3] = {7, OUI_QCA, SUBCMD_KEY_MGMT_ROAM_AUTH};
        size_t l = NLMSG_HDRLEN + GENL_HDRLEN;
        uint8_t *exact;

        rsn[19] = (uint8_t)(rand() % 26);
        n = vendor(buf, rand() % 2);
        for (r = rand() % 4; r > 0; r--) buf[(size_t)rand() % n] = (uint8_t)rand();
        if (rand() % 4 == 0) n = (size_t)rand() % n;
        memcpy(m + NLMSG_HDRLEN, &g, sizeof(g));
        l += put(m + l, NL80211_ATTR_IFINDEX, &v[0], 4);
        if (g.cmd == NL80211_CMD_ROAM) l += put(m + l, NL80211_ATTR_MAC, bssid, 6);
        l += put(m + l, NL80211_ATTR_VENDOR_ID, &v[1], 4);
        l += put(m + l, NL80211_ATTR_VENDOR_SUBCMD, &v[2], 4);
        l += put(m + l, NL80211_ATTR_VENDOR_DATA, buf, n);
        if (rand() % 8 == 0) m[NLMSG_HDRLEN + GENL_HDRLEN + (size_t)rand() % (l - NLMSG_HDRLEN - GENL_HDRLEN)] = (uint8_t)rand();
        h.nlmsg_len = (uint32_t)l;
        memcpy(m, &h, sizeof(h));
        exact = malloc(l);      /* so that one byte too far is seen */
        memcpy(exact, m, l);
        on_message(exact, NULL);
        free(exact);
        if (roam.active) roam_event(&ctx);
    }
    hook_remove_iface(NULL, &ctx, 0);
    puts("unit: ok");
    return 0;
}
