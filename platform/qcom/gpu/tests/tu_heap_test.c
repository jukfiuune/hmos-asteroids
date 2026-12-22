// Turnip's heap budget and OpenHarmony window buffers (gaps L25), on the PC: loads the built driver itself under
// qemu-aarch64 with a fake KGSL. See run.sh.
//
// Every swapchain image was charged to the heap budget and never refunded, so a process that had created some 860
// full-screen ones (172 swapchains: rotations, resizes, page switches) could allocate nothing more, and the next
// NULL texture crashed the browser in zink. This makes and destroys 400 swapchains' images as HarmonyOS's swapchain
// layer does (vkCreateImage with VkNativeBufferOHOS) and then allocates ordinary memory.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_ohos.h>
#include "fake_kgsl.h"

// What the driver takes from libsurface: a native buffer is just its handle here.
struct handle { int32_t fd, width, stride, height, size, format; uint64_t usage; void *vir; uint64_t phy; uint32_t fds, ints; };
struct OH_NativeBuffer { struct handle h; int refs; };
static int refuse_reference;
const struct handle *OH_NativeBuffer_GetBufferHandle(const struct OH_NativeBuffer *b) { return &b->h; }
int32_t OH_NativeBuffer_Reference(struct OH_NativeBuffer *b) { return refuse_reference ? 1 : (b->refs++, 0); }
int32_t OH_NativeBuffer_Unreference(struct OH_NativeBuffer *b) { b->refs--; return 0; }

enum { W = 1080, H = 2392, STRIDE = 4352, SIZE = 10416128 };  // the browser's full-screen window buffer
static struct handle window_buffer(void) {
    struct handle h = {.fd = memfd_create("buffer", MFD_CLOEXEC), .width = W, .stride = STRIDE, .height = H,
                       .size = SIZE, .format = 12};
    if (h.fd < 0 || ftruncate(h.fd, SIZE)) { perror("memfd"); exit(99); }
    return h;
}

static VkInstance instance;
static VkPhysicalDevice gpu;
static VkDevice dev;
static PFN_vkGetInstanceProcAddr gipa;
#define F(name) ((PFN_##name)gipa(instance, #name))
static int failures;
static void check(int ok, const char *what) { printf("%s  %s\n", ok ? "PASS" : "FAIL", what); failures += !ok; }

static int64_t heap_used(void) {
    VkPhysicalDeviceMemoryBudgetPropertiesEXT b = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 p = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, &b};
    F(vkGetPhysicalDeviceMemoryProperties2)(gpu, &p);
    return b.heapUsage[0];
}

static VkResult allocate(const void *next, uint64_t size, VkDeviceMemory *mem) {
    const VkMemoryAllocateInfo i = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, next, size, 0};
    return F(vkAllocateMemory)(dev, &i, NULL, mem);
}

int main(int argc, char **argv) {
    (void)argc;
    setvbuf(stdout, NULL, _IONBF, 0);
    void *lib = dlopen(argv[1], RTLD_NOW);
    if (!lib) { fprintf(stderr, "%s\n", dlerror()); return 99; }
    gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vk_icdGetInstanceProcAddr");
    const VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
    const VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkResult r = F(vkCreateInstance)(&ici, NULL, &instance);
    uint32_t n = 1;
    if (r || (r = F(vkEnumeratePhysicalDevices)(instance, &n, &gpu)) || !n) { printf("no device: %d\n", r); return 99; }
    const float prio = 1;
    const VkDeviceQueueCreateInfo q = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio};
    const char *ext[] = {"VK_OHOS_native_buffer", "VK_OHOS_external_memory", "VK_KHR_external_memory_fd",
                         "VK_EXT_external_memory_dma_buf", "VK_EXT_queue_family_foreign"};
    const VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &q,
                                    .enabledExtensionCount = 5, .ppEnabledExtensionNames = ext};
    if ((r = F(vkCreateDevice)(gpu, &dci, NULL, &dev))) { printf("vkCreateDevice: %d\n", r); return 99; }
    VkPhysicalDeviceProperties props;
    F(vkGetPhysicalDeviceProperties)(gpu, &props);
    VkPhysicalDeviceMemoryProperties mp;
    F(vkGetPhysicalDeviceMemoryProperties)(gpu, &mp);
    printf("%s, heap %llu bytes\n", props.deviceName, (unsigned long long)mp.memoryHeaps[0].size);

    const int64_t start = heap_used();
    const VkImageCreateInfo plain = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = {W, H, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT};

    // 1. Swapchains: five images alive at a time.
    int made = 0;
    for (int swapchain = 0; swapchain < 400 && !r; swapchain++) {
        VkImage image[5] = {0};
        for (int i = 0; i < 5; i++) {
            struct handle h = window_buffer();
            const VkSwapchainImageCreateInfoOHOS s = {VK_STRUCTURE_TYPE_SWAPCHAIN_IMAGE_CREATE_INFO_OHOS};
            const VkNativeBufferOHOS nb = {VK_STRUCTURE_TYPE_NATIVE_BUFFER_OHOS, &s, (struct OHBufferHandle *)&h};
            VkImageCreateInfo ci = plain;
            ci.pNext = &nb;
            const VkResult one = F(vkCreateImage)(dev, &ci, NULL, &image[i]);
            close(h.fd);
            if (one) { r = one; image[i] = VK_NULL_HANDLE; break; }
            made++;
        }
        if (swapchain == 0)
            printf("one swapchain: budget +%lld, %ld buffers mapped\n", (long long)(heap_used() - start), fake_kgsl.imports);
        for (int i = 0; i < 5; i++) F(vkDestroyImage)(dev, image[i], NULL);
    }
    printf("%d swapchain images made (last result %d); after freeing all: %ld buffers mapped, budget %+lld bytes\n",
           made, r, fake_kgsl.imports, (long long)(heap_used() - start));
    check(made == 2000, "400 swapchains can be created one after the other");
    check(fake_kgsl.imports == 0, "every window buffer is unmapped again");
    check(heap_used() == start, "the heap budget is back where it started");

    // 2. What zink does next: an ordinary image's memory.
    VkDeviceMemory mem = VK_NULL_HANDLE;
    r = allocate(NULL, SIZE, &mem);
    check(r == VK_SUCCESS, "ordinary memory can still be allocated");
    check(r || heap_used() == start + SIZE, "ordinary memory is charged to the budget");
    F(vkFreeMemory)(dev, mem, NULL);
    check(heap_used() == start, "and refunded");
    if (failures) goto done;  // the budget is spent: the rest would only repeat that

    // 3. A plain dma-buf import (video frames through EGL): charged and refunded.
    struct handle h = window_buffer();
    const VkImportMemoryFdInfoKHR fd = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, NULL,
                                        VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, h.fd};
    r = allocate(&fd, SIZE, &mem);
    check(!r && heap_used() == start + SIZE, "a plain dma-buf import is charged");
    F(vkFreeMemory)(dev, mem, NULL);
    check(heap_used() == start, "and refunded");

    // 4. render_service's native-buffer import: never charged, also when libsurface refuses the reference.
    struct OH_NativeBuffer nb = {window_buffer(), 0};
    const VkImportNativeBufferInfoOHOS in = {VK_STRUCTURE_TYPE_IMPORT_NATIVE_BUFFER_INFO_OHOS, NULL, &nb};
    r = allocate(&in, SIZE, &mem);
    check(!r && heap_used() == start, "a native-buffer import is not charged");
    F(vkFreeMemory)(dev, mem, NULL);
    check(heap_used() == start, "nor refunded");
    refuse_reference = 1;
    r = allocate(&in, SIZE, &mem);
    check(r == VK_ERROR_INVALID_EXTERNAL_HANDLE && heap_used() == start, "nor refunded when the import is refused");
    check(fake_kgsl.imports == 0, "nothing stays mapped");
done:
    printf("%s\n", failures ? "FAILED" : "OK");
    fflush(NULL);
    _exit(failures ? 1 : 0);
}
