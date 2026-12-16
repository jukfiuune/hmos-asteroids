/*
 * asteroids_qprobe: send QMI requests to one service over QRTR, print the responses' TLVs, then print indications for N
 * seconds. A diagnostic (docs/modem-qmi-plan.md), not installed: copy it to the phone. What it sends is exactly what is
 * on the command line, so only read-only requests and per-client indication registrations belong there. Service 0
 * lists every service the modem offers. TLV values can hold identifiers (WMS 0x46 carries the SMSC): use -n then.
 * Usage: asteroids_qprobe <service> <seconds> <msgid>[:TT=hex[:TT=hex...]] ...
 *   e.g. asteroids_qprobe 3 0 0x4f             (NAS Get Signal Info)
 *        asteroids_qprobe -n 3 30 0x03:19=01  (NAS Register Indications: signal info on; listen 30 s)
 * TLV values are printed in hex, the first 48 bytes; -n prints only TLV types and lengths (no values).
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "libqrtr.h"

static int sock, novalues;
static uint32_t node, port;

static double now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void dump(const char *what, const uint8_t *b, int n)
{
    uint16_t mid, len;
    memcpy(&mid, b + 3, 2);
    memcpy(&len, b + 5, 2);
    printf("%9.3f %s 0x%04x len %u:", now(), what, mid, len);
    for (int off = 7; off + 3 <= n && off + 3 <= 7 + len;) {
        uint16_t l;
        memcpy(&l, b + off + 1, 2);
        printf(" [%02x/%u]", b[off], l);
        if (!novalues)
            for (int i = 0; i < l && i < 48 && off + 3 + i < n; i++)
                printf("%02x", b[off + 3 + i]);
        off += 3 + l;
    }
    printf("\n");
    fflush(stdout);
}

static int hexval(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

int main(int argc, char **argv)
{
    int a = 1;
    if (argc > 1 && !strcmp(argv[1], "-n")) {
        novalues = 1;
        a++;
    }
    if (argc - a < 2) {
        fprintf(stderr, "usage: asteroids_qprobe [-n] <service> <seconds> <msgid>[:TT=hex...] ...\n");
        return 2;
    }
    unsigned svc = strtoul(argv[a], NULL, 0);
    double secs = atof(argv[a + 1]);
    sock = qrtr_open(0);
    if (sock < 0 || qrtr_new_lookup(sock, svc, 0, 0) < 0) {
        perror("qrtr");
        return 1;
    }
    uint8_t buf[8192];
    for (int i = 0; i < 50 && !port; i++) {
        struct sockaddr_qrtr sq;
        socklen_t sl = sizeof(sq);
        struct qrtr_packet pkt;
        if (qrtr_poll(sock, 100) <= 0)
            continue;
        ssize_t n = recvfrom(sock, buf, sizeof(buf), 0, (struct sockaddr *)&sq, &sl);
        if (n > 0 && qrtr_decode(&pkt, buf, n, &sq) == 0 && pkt.type == QRTR_TYPE_NEW_SERVER && svc == 0 && pkt.service)
            printf("service %u v%u i%u at %u:%u\n", pkt.service, pkt.version, pkt.instance, pkt.node, pkt.port);
        else if (n > 0 && qrtr_decode(&pkt, buf, n, &sq) == 0 && pkt.type == QRTR_TYPE_NEW_SERVER && pkt.service == svc) {
            node = pkt.node;
            port = pkt.port;
        }
    }
    if (!port) {
        printf("service %u not found\n", svc);
        return 1;
    }
    printf("service %u at %u:%u\n", svc, node, port);
    uint16_t txn = 1;
    for (int k = a + 2; k < argc; k++, txn++) {
        uint8_t req[1024];
        char *s = argv[k], *p;
        uint16_t mid = strtoul(s, &p, 0), len = 0;
        uint8_t *t = req + 7;
        while (*p == ':') {
            unsigned tt = strtoul(p + 1, &p, 16);
            uint8_t *lenp;
            uint16_t l = 0;
            if (*p++ != '=')
                return 2;
            *t = tt;
            lenp = t + 1;
            t += 3;
            while (hexval(p[0]) >= 0 && hexval(p[1]) >= 0) {
                *t++ = hexval(p[0]) << 4 | hexval(p[1]);
                p += 2;
                l++;
            }
            memcpy(lenp, &l, 2);
            len += 3 + l;
        }
        req[0] = QMI_REQUEST;
        memcpy(req + 1, &txn, 2);
        memcpy(req + 3, &mid, 2);
        memcpy(req + 5, &len, 2);
        qrtr_sendto(sock, node, port, req, 7 + len);
        double until = now() + 3;
        for (;;) {
            if (qrtr_poll(sock, 200) <= 0) {
                if (now() > until) {
                    printf("0x%04x: no response\n", mid);
                    break;
                }
                continue;
            }
            uint32_t nn, np;
            int n = qrtr_recvfrom(sock, buf, sizeof(buf), &nn, &np);
            if (n < 7 || nn != node || np != port)
                continue;
            uint16_t rt;
            memcpy(&rt, buf + 1, 2);
            if (buf[0] == QMI_RESPONSE && rt == txn) {
                dump("resp", buf, n);
                break;
            }
            dump(buf[0] == QMI_INDICATION ? "ind " : "other", buf, n);
        }
    }
    double end = now() + secs;
    while (now() < end) {
        if (qrtr_poll(sock, 200) <= 0)
            continue;
        uint32_t nn, np;
        int n = qrtr_recvfrom(sock, buf, sizeof(buf), &nn, &np);
        if (n >= 7 && nn == node && np == port)
            dump(buf[0] == QMI_INDICATION ? "ind " : "other", buf, n);
    }
    return 0;
}
