// A fake KGSL for tu_heap_test.c: enough of /dev/kgsl-3d0 for Turnip to start and to allocate and import memory on a
// PC (nothing is ever drawn). Defined in the test program, so its open, ioctl and mmap are the ones the driver calls.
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
static struct { uint64_t size, iova; char live, import; } objects[1 << 20];
struct fake_kgsl_stats fake_kgsl;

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
    objects[id].live = 0;
    if (objects[id].import) { fake_kgsl.imports--; fake_kgsl.imported_bytes -= objects[id].size; }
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
    if (fd >= 0 && fd == kgsl_fd) { fd = -1; off = 0; flags = (flags & ~MAP_SHARED) | MAP_PRIVATE | MAP_ANONYMOUS; }
    const long r = syscall(SYS_mmap, addr, len, prot, flags, fd, off);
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
    case IOCTL_KGSL_GPU_COMMAND: ((struct kgsl_gpu_command *)arg)->timestamp = next_ts++; return 0;
    case IOCTL_KGSL_CMDSTREAM_READTIMESTAMP_CTXTID:
        ((struct kgsl_cmdstream_readtimestamp_ctxtid *)arg)->timestamp = next_ts; return 0;
    case IOCTL_KGSL_DEVICE_WAITTIMESTAMP_CTXTID: return 0;
    case IOCTL_KGSL_TIMESTAMP_EVENT:  // a fence that has signalled already
        *(int *)((struct kgsl_timestamp_event *)arg)->priv = eventfd(1, EFD_CLOEXEC); return 0;
    }
    errno = ENOTTY;  // sparse memory, timestamps, counters: Turnip runs without them
    return -1;
}
