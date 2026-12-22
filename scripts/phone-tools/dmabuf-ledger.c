/* dmabuf-ledger <label>: who holds each dma-buf the display path uses, by dma-buf inode (never reused within a boot).
 * Read only; run in M1's root shell. scripts/anco-mem-compare.py reads the output (gaps L6, L22).
 *   H <key> <value>                     label, uptime, render_service and broker pid, RssKb, MemAvailableKb, faults
 *   B <ino> <size> <refs> <kgsl> <rs> <broker> <copy> <frames> <others>
 *     refs    file references (debugfs dma_buf/bufinfo; -1 when that is not readable)
 *     kgsl    KGSL entries of this buffer in render_service (its GPU imports)
 *     rs, broker   descriptors plus mappings in that process
 *     copy    1: a video copy of our converter (ANCO_SOURCE_MAGIC in its metadata page and mapped by the broker, which
 *             the converter's table does for as long as the slot lives), frames = its refresh counter; -1: unreadable
 *     others  descriptors, mappings and KGSL entries in every other process (the guest's are included)
 * A reference held only inside the kernel (a DRM framebuffer, a queued binder message) has no owner here: it shows as
 * refs above what the owners explain. The scan is not atomic: take it with the screen settled. */
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <linux/dma-buf.h>

#define MAGIC 0x32315659u   /* buffer_meta.h: ANCO_SOURCE_MAGIC, ANCO_SOURCE_OFFSET */
#define STATS_OFFSET (4096 - 128)
struct buf { unsigned long ino; long long size; long refs; int kgsl, rs, broker, brokermap, copy, others; unsigned frames; };
static struct buf *bufs; static int nbufs, cap, errors;

static struct buf *get(unsigned long ino)
{
    for (int i = 0; i < nbufs; i++) if (bufs[i].ino == ino) return &bufs[i];
    if (nbufs == cap) { cap = cap ? 2 * cap : 1024; bufs = realloc(bufs, cap * sizeof *bufs); if (!bufs) exit(3); }
    bufs[nbufs] = (struct buf){ .ino = ino, .refs = -1 };
    return &bufs[nbufs++];
}
static int comm_is(int pid, const char *want)
{
    char p[64], s[256] = ""; snprintf(p, sizeof p, "/proc/%d/cmdline", pid);
    FILE *f = fopen(p, "re"); if (!f) return 0;
    size_t n = fread(s, 1, sizeof s - 1, f); fclose(f); s[n] = 0;
    char *b = strrchr(s, '/'); return !strcmp(b ? b + 1 : s, want);
}
static void video_stats(int pidfd, int fd, struct buf *b)
{
    if (b->copy) return;
    int mine = syscall(SYS_pidfd_getfd, pidfd, fd, 0);
    if (mine < 0) { b->copy = -1; return; }
    uint8_t *p = b->size >= 8192 && !(b->size % 4096) ? mmap(0, 4096, PROT_READ, MAP_SHARED, mine, b->size - 4096) : MAP_FAILED;
    if (p != MAP_FAILED) {
        struct dma_buf_sync s = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ }; ioctl(mine, DMA_BUF_IOCTL_SYNC, &s);
        uint32_t v[2]; memcpy(v, p + STATS_OFFSET, sizeof v);
        s.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ; ioctl(mine, DMA_BUF_IOCTL_SYNC, &s);
        if (v[0] == MAGIC) { b->copy = 1; b->frames = v[1]; }
        munmap(p, 4096);
    }
    close(mine);
}
static void scan_proc(int pid, int rs, int broker)
{
    char path[96], tgt[256], line[640];
    snprintf(path, sizeof path, "/proc/%d/fd", pid);
    DIR *d = opendir(path); if (!d) return;   /* the process ended */
    int pidfd = pid == broker ? (int)syscall(SYS_pidfd_open, pid, 0) : -1;
    for (struct dirent *e; (e = readdir(d));) {
        if (!isdigit(e->d_name[0])) continue;
        ssize_t l = readlinkat(dirfd(d), e->d_name, tgt, sizeof tgt - 1); if (l < 0) continue;
        tgt[l] = 0; if (strncmp(tgt, "/dmabuf:", 8)) continue;
        snprintf(path, sizeof path, "/proc/%d/fdinfo/%s", pid, e->d_name);
        FILE *f = fopen(path, "re"); if (!f) continue;
        unsigned long ino = 0; long long size = 0;
        while (fgets(line, sizeof line, f)) { sscanf(line, "ino: %lu", &ino); sscanf(line, "size: %lld", &size); }
        fclose(f); if (!ino) { errors++; continue; }
        struct buf *b = get(ino); if (size) b->size = size;
        if (pid == rs) b->rs++;
        else if (pid == broker) { b->broker++; if (pidfd >= 0) video_stats(pidfd, atoi(e->d_name), b); else b->copy = -1; }
        else b->others++;
    }
    if (pidfd >= 0) close(pidfd);
    closedir(d);
    snprintf(path, sizeof path, "/proc/%d/maps", pid);
    FILE *f = fopen(path, "re"); if (!f) return;
    while (fgets(line, sizeof line, f)) {
        unsigned long ino; if (!strstr(line, "/dmabuf:") || sscanf(line, "%*s %*s %*s %*s %lu", &ino) != 1) continue;
        struct buf *b = get(ino);
        if (pid == rs) b->rs++; else if (pid == broker) { b->broker++; b->brokermap++; } else b->others++;
    }
    fclose(f);
}
static int scan_kgsl(int pid, int rs)
{
    char path[96], line[640], type[32]; snprintf(path, sizeof path, "/sys/kernel/debug/kgsl/proc/%d/mem", pid);
    FILE *f = fopen(path, "re"); if (!f) return -1;
    while (fgets(line, sizeof line, f)) {
        unsigned long long size; unsigned long ino;
        int at = 0;
        if (sscanf(line, "%*s %*s %llu %*s %*s %31s %n", &size, type, &at) != 2 || !at || strcmp(type, "ion")) continue;
        /* The usage column can hold spaces: "VK/others(  5)". */
        char *u = line + at, *end = strpbrk(u, "( "); if (end && *end == '(') end = strchr(end, ')');
        if (!end || sscanf(end + 1, "%*d %*d %*d %*d %lu", &ino) != 1) { errors++; continue; }
        if (!ino) { errors++; continue; }
        struct buf *b = get(ino); if (!b->size) b->size = size;
        if (pid == rs) b->kgsl++; else b->others++;
    }
    fclose(f); return 0;
}
static long value(const char *path, const char *key)
{
    char line[256]; long v = -1; FILE *f = fopen(path, "re"); if (!f) return -1;
    while (fgets(line, sizeof line, f)) if (!strncmp(line, key, strlen(key))) { v = atol(line + strlen(key)); break; }
    fclose(f); return v;
}
int main(int argc, char **argv)
{
    int rs = 0, broker = 0, pids[8192], n = 0; char path[96], line[640];
    DIR *d = opendir("/proc"); if (!d) return 1;
    for (struct dirent *e; (e = readdir(d)) && n < 8192;) {
        if (!isdigit(e->d_name[0])) continue;
        int p = pids[n++] = atoi(e->d_name);
        if (comm_is(p, "render_service")) rs = p; else if (comm_is(p, "anco_service_broker")) broker = p;
    }
    closedir(d);
    if (!rs || !broker) { fprintf(stderr, "render_service %d, anco_service_broker %d\n", rs, broker); return 1; }
    if (scan_kgsl(rs, rs)) { perror("render_service's kgsl mem"); return 1; }
    for (int i = 0; i < n; i++) { if (pids[i] == (int)getpid()) continue; scan_proc(pids[i], rs, broker); if (pids[i] != rs) scan_kgsl(pids[i], rs); }
    FILE *f = fopen("/sys/kernel/debug/dma_buf/bufinfo", "re");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            long long size; long refs; unsigned long ino;
            if (sscanf(line, "%lld %*x %*x %ld %*s %lu", &size, &refs, &ino) != 3) continue;
            for (int i = 0; i < nbufs; i++) if (bufs[i].ino == ino) bufs[i].refs = refs;
        }
        fclose(f);
    } else fprintf(stderr, "no dma_buf/bufinfo: refs unknown\n");
    double up = 0; if ((f = fopen("/proc/uptime", "re"))) { if (fscanf(f, "%lf", &up) != 1) up = 0; fclose(f); }
    snprintf(path, sizeof path, "/proc/%d/status", rs);
    printf("H label %s\nH uptime %.1f\nH rs %d\nH broker %d\nH rssKb %ld\nH memAvailableKb %ld\nH unreadable %d\n",
        argc > 1 ? argv[1] : "-", up, rs, broker, value(path, "VmRSS:"), value("/proc/meminfo", "MemAvailable:"), errors);
    for (int i = 0; i < nbufs; i++) {
        struct buf *b = &bufs[i]; if (!b->kgsl && !b->broker) continue;
        int copy = b->copy == 1 && !b->brokermap ? 0 : b->copy;   /* a guest's or a stale handle: not a live slot */
        printf("B %lu %lld %ld %d %d %d %d %u %d\n", b->ino, b->size, b->refs, b->kgsl, b->rs, b->broker, copy, b->frames, b->others);
    }
    puts("E");
    return 0;
}
