// A fake KGSL for tu_heap_test.c: enough of /dev/kgsl-3d0 for Turnip to start and to allocate and import memory on a
// PC (nothing is ever drawn, but it can keep submissions unfinished and tell when a buffer they use is unmapped). Defined in the test program, so its open, ioctl and mmap are the ones the driver calls.
#define _GNU_SOURCE
#include "msm_kgsl.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/sync_file.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "fake_kgsl.h"

static int kgsl_fd = -1;
static unsigned next_id = 1, next_ctx = 1, next_ts = 1;
static uint64_t next_iova = 0x100000000ull;
static struct { uint64_t size, iova; uint32_t *map; unsigned used_by, free_at; char live, import; } objects[1 << 20];
static unsigned retired;
struct fake_kgsl_stats fake_kgsl;
int fake_kgsl_hold, fake_kgsl_refuse_event_free;

static unsigned add(uint64_t size, int import) {
    const unsigned id = next_id++;
    size = (size + 4095) & ~4095ull;
    if (id >= sizeof objects / sizeof *objects) { fprintf(stderr, "fake kgsl: out of ids\n"); _exit(99); }
    objects[id].size = size;
    objects[id].iova = next_iova;
    objects[id].live = 1;
    objects[id].import = import;
    next_iova += (size + 0x1ffff) & ~0xffffull;
    if (import) { fake_kgsl.imports++; fake_kgsl.imported_bytes += size; }
    return id;
}

static void drop(unsigned id) {
    if (!objects[id].live) return;
    if (objects[id].import && objects[id].used_by > retired) fake_kgsl.freed_in_use++;
    objects[id].live = 0;
    if (objects[id].import) { fake_kgsl.imports--; fake_kgsl.imported_bytes -= objects[id].size; }
}

static void retire(unsigned ts) {
    if (ts <= retired) return;
    retired = ts;
    for (unsigned id = 1; id < next_id; id++)
        if (objects[id].free_at && objects[id].free_at <= retired) { objects[id].free_at = 0; drop(id); }
}
void fake_kgsl_retire(void) { retire(next_ts - 1); }

// Marks every import whose address appears (as a 64-bit pointer) in the commands of a submission.
static void submit(struct kgsl_gpu_command *c) {
    c->timestamp = next_ts++;
    fake_kgsl.submits++;
    for (unsigned n = 0; n < c->numcmds; n++) {
        const struct kgsl_command_object *o = (void *)(uintptr_t)(c->cmdlist + n * c->cmdsize);
        unsigned b = 1;
        while (b < next_id && !(objects[b].live && o->gpuaddr >= objects[b].iova && o->gpuaddr < objects[b].iova + objects[b].size)) b++;
        if (b == next_id || !objects[b].map) { fprintf(stderr, "fake kgsl: commands at an unknown address\n"); _exit(99); }
        const uint32_t *w = objects[b].map + (o->gpuaddr + o->offset - objects[b].iova) / 4;
        for (uint64_t i = 0; i + 1 < o->size / 4; i++) {
            const uint64_t a = w[i] | (uint64_t)(w[i + 1] & 0x1ffff) << 32;
            if (a < 0x100000000ull || a >= next_iova) continue;
            for (unsigned id = 1; id < next_id; id++)
                if (objects[id].live && objects[id].import && a >= objects[id].iova && a < objects[id].iova + objects[id].size &&
                    objects[id].used_by != c->timestamp) {
                    objects[id].used_by = c->timestamp;
                    fake_kgsl.import_uses++;
                }
        }
    }
    if (!fake_kgsl_hold) fake_kgsl_retire();
}

int open(const char *path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    const int mode = flags & (O_CREAT | O_TMPFILE) ? va_arg(ap, int) : 0;
    va_end(ap);
    if (!strcmp(path, "/dev/kgsl-3d0"))
        return kgsl_fd = syscall(SYS_memfd_create, "kgsl", MFD_CLOEXEC);
    return syscall(SYS_openat, AT_FDCWD, path, flags | O_LARGEFILE, mode);
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off) {
    const unsigned id = fd >= 0 && fd == kgsl_fd ? off >> 12 : 0;  // the driver maps object id at offset id << 12
    if (id) { fd = -1; off = 0; flags = (flags & ~MAP_SHARED) | MAP_PRIVATE | MAP_ANONYMOUS; }
    const long r = syscall(SYS_mmap, addr, len, prot, flags, fd, off);
    if (id && id < next_id && r != -1) objects[id].map = (uint32_t *)r;
    return r == -1 ? MAP_FAILED : (void *)r;
}

// Turnip's heap is three quarters of the RAM: the phone's RAM, whatever PC the test runs on.
long sysconf(int name) {
    static long (*next)(int);
    if (name == _SC_PHYS_PAGES) return FAKE_RAM_PAGES;
    if (!next) next = (long (*)(int))dlsym(RTLD_NEXT, "sysconf");
    return next(name);
}

static int property(struct kgsl_device_getproperty *p) {
    memset(p->value, 0, p->sizebytes);
    switch (p->type) {
    case KGSL_PROP_DEVICE_INFO: {
        struct kgsl_devinfo *i = p->value;
        i->chip_id = FAKE_CHIP_ID;
        i->gmem_sizebytes = 512 * 1024;
        return 0;
    }
    case KGSL_PROP_HIGHEST_BANK_BIT: *(uint32_t *)p->value = 15; return 0;
    case KGSL_PROP_UBWC_MODE: *(uint32_t *)p->value = KGSL_UBWC_4_0; return 0;
    case KGSL_PROP_UCHE_GMEM_VADDR: *(uint64_t *)p->value = 0; return 0;
    case KGSL_PROP_GPU_VA64_SIZE: *(uint64_t *)p->value = 1ull << 38; return 0;
    case KGSL_PROP_GPU_RESET_STAT: return 0;
    }
    errno = EINVAL;
    return -1;
}

int ioctl(int fd, int req, ...) {
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if ((unsigned)req == SYNC_IOC_MERGE) {
        ((struct sync_merge_data *)arg)->fence = eventfd(1, EFD_CLOEXEC);
        return 0;
    }
    if (fd != kgsl_fd) return syscall(SYS_ioctl, fd, (unsigned)req, arg);
    switch ((unsigned)req) {
    case IOCTL_KGSL_DEVICE_GETPROPERTY: return property(arg);
    case IOCTL_KGSL_DRAWCTXT_CREATE: ((struct kgsl_drawctxt_create *)arg)->drawctxt_id = next_ctx++; return 0;
    case IOCTL_KGSL_DRAWCTXT_DESTROY: return 0;
    case IOCTL_KGSL_GPUMEM_ALLOC_ID: {
        struct kgsl_gpumem_alloc_id *a = arg;
        a->id = add(a->size, 0);
        a->mmapsize = objects[a->id].size;
        a->gpuaddr = objects[a->id].iova;
        return 0;
    }
    case IOCTL_KGSL_GPUMEM_FREE_ID: drop(((struct kgsl_gpumem_free_id *)arg)->id); return 0;
    case IOCTL_KGSL_GPUOBJ_FREE: {
        struct kgsl_gpuobj_free *f = arg;
        if (fake_kgsl_refuse_event_free) break;
        // on a timestamp (kernel: only one that was queued) or a fence, here one for everything submitted so far
        unsigned ts = next_ts - 1;
        if (!(f->flags & KGSL_GPUOBJ_FREE_ON_EVENT)) ts = 0;
        else if (f->type == KGSL_GPU_EVENT_TIMESTAMP) ts = ((struct kgsl_gpu_event_timestamp *)(uintptr_t)f->priv)->timestamp;
        if (ts >= next_ts || !objects[f->id].live || objects[f->id].free_at) { errno = EINVAL; return -1; }
        if (ts <= retired) drop(f->id); else objects[f->id].free_at = ts;
        return 0;
    }
    case IOCTL_KGSL_GPUOBJ_IMPORT: {
        struct kgsl_gpuobj_import *i = arg;
        struct stat st;
        if (fstat(((struct kgsl_gpuobj_import_dma_buf *)(uintptr_t)i->priv)->fd, &st)) return -1;
        i->id = add(st.st_size, 1);
        return 0;
    }
    case IOCTL_KGSL_GPUOBJ_INFO: {
        struct kgsl_gpuobj_info *i = arg;
        i->size = objects[i->id].size;
        i->gpuaddr = objects[i->id].iova;
        return 0;
    }
    case IOCTL_KGSL_GPU_COMMAND: submit(arg); return 0;
    case IOCTL_KGSL_CMDSTREAM_READTIMESTAMP_CTXTID:
        ((struct kgsl_cmdstream_readtimestamp_ctxtid *)arg)->timestamp = retired; return 0;
    case IOCTL_KGSL_DEVICE_WAITTIMESTAMP_CTXTID: {
        const unsigned ts = ((struct kgsl_device_waittimestamp_ctxtid *)arg)->timestamp;
        if (ts > retired) { fake_kgsl.waits++; retire(ts); }
        return 0;
    }
    case IOCTL_KGSL_TIMESTAMP_EVENT:  // a fence that has signalled already
        *(int *)((struct kgsl_timestamp_event *)arg)->priv = eventfd(1, EFD_CLOEXEC); return 0;
    }
    errno = ENOTTY;  // sparse memory, timestamps, counters: Turnip runs without them
    return -1;
}
