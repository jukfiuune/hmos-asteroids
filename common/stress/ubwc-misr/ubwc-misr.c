// ubwc-misr <picture.ppm> [wait seconds]: is SDE's UBWC decode the same as Turnip's UBWC encode, bit for bit?
// (docs/baseline/2026-12-16-graphics.md, "UBWC screen buffers"). Root, inside the HarmonyOS root (Turnip through
// /system/lib64/libvulkan.so).
//   1. Two dma-heap buffers of the panel's size, imported into Vulkan: one with DRM_FORMAT_MOD_LINEAR, one with
//      DRM_FORMAT_MOD_QCOM_COMPRESSED (Turnip picks each layout; their pitches are read back). The picture (a
//      capture_scanout PPM, alpha 255) is copied into both by the GPU, so the UBWC one is Turnip's encoding.
//   2. Round trip on the GPU: the UBWC image copied back out is compared with the picture (Turnip against itself).
//   3. The panel CRTC's MISR is enabled; the tool serves both dma-bufs on the abstract socket "asteroids-misr". The
//      composer (platform/qcom/display/composer_vdi.cpp, MaybeMisrCheck) connects within 60 frames, scans each out
//      full-screen in turn and says so; after each the tool reads the MISR. Equal values: SDE shows the UBWC buffer
//      exactly as the linear one. The composer then puts render_service's last frame back; MISR is disabled again.
#define VK_NO_PROTOTYPES
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <linux/dma-heap.h>
#include <vulkan/vulkan.h>
#define MOD_LINEAR 0ULL
#define MOD_UBWC ((5ULL << 56) | 1)
#define MISR "/sys/kernel/debug/dri/0/crtc146/misr_data"
#define FUNCS(X) X(vkCreateInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceMemoryProperties) \
 X(vkCreateDevice) X(vkGetDeviceQueue) X(vkCreateImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) \
 X(vkBindImageMemory) X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory) \
 X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) \
 X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) X(vkCmdCopyImageToBuffer) X(vkQueueSubmit) X(vkQueueWaitIdle) \
 X(vkGetImageSubresourceLayout) X(vkGetImageDrmFormatModifierPropertiesEXT) X(vkGetMemoryFdPropertiesKHR)
#define DECL(n) static PFN_##n n;
FUNCS(DECL)
#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s failed: %d (line %d)\n", #x, r_, __LINE__); exit(1); } } while (0)

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties mp;
static uint32_t mt(uint32_t bits, VkMemoryPropertyFlags want)
{
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    fprintf(stderr, "no memory type\n"); exit(1);
}
struct target { uint64_t modifier; VkImage image; int fd; uint64_t size; uint32_t pitch; };

static void make(struct target *t, uint32_t w, uint32_t h, uint64_t modifier)
{
    t->modifier = modifier;
    VkImageDrmFormatModifierListCreateInfoEXT ml = { .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT,
        .drmFormatModifierCount = 1, .pDrmFormatModifiers = &t->modifier };
    VkExternalMemoryImageCreateInfo ext = { .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, .pNext = &ml,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &ext, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    CHECK(vkCreateImage(dev, &ci, NULL, &t->image));
    VkImageDrmFormatModifierPropertiesEXT mprops = { .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_PROPERTIES_EXT };
    CHECK(vkGetImageDrmFormatModifierPropertiesEXT(dev, t->image, &mprops));
    if (mprops.drmFormatModifier != modifier) { fprintf(stderr, "Turnip chose modifier 0x%llx\n", (unsigned long long)mprops.drmFormatModifier); exit(1); }
    VkMemoryRequirements req; vkGetImageMemoryRequirements(dev, t->image, &req);
    VkImageSubresource sr = { VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT, 0, 0 }; VkSubresourceLayout sl;
    vkGetImageSubresourceLayout(dev, t->image, &sr, &sl);
    t->pitch = (uint32_t)sl.rowPitch;
    t->size = (req.size + 4095) & ~4095ULL;
    int heap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    struct dma_heap_allocation_data a = { .len = t->size, .fd_flags = O_RDWR | O_CLOEXEC };
    if (heap < 0 || ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &a)) { perror("dma heap"); exit(1); }
    close(heap);
    t->fd = a.fd;
    VkMemoryFdPropertiesKHR fp = { .sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR };
    CHECK(vkGetMemoryFdPropertiesKHR(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, t->fd, &fp));
    VkMemoryDedicatedAllocateInfo ded = { .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = t->image };
    VkImportMemoryFdInfoKHR imp = { .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, .pNext = &ded,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, .fd = dup(t->fd) };
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &imp, .allocationSize = t->size,
        .memoryTypeIndex = mt(fp.memoryTypeBits & req.memoryTypeBits, 0) };
    VkDeviceMemory mem; CHECK(vkAllocateMemory(dev, &ai, NULL, &mem)); CHECK(vkBindImageMemory(dev, t->image, mem, 0));
    printf("%s: Turnip size %llu, plane offset %llu rowPitch %u; dma-buf %llu bytes\n",
           modifier == MOD_UBWC ? "UBWC  " : "linear", (unsigned long long)req.size, (unsigned long long)sl.offset,
           t->pitch, (unsigned long long)t->size);
}

static void barrier(VkCommandBuffer cb, VkImage im, VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_MEMORY_READ_BIT,
        .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT, .image = im,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    if (to != VK_IMAGE_LAYOUT_GENERAL) b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    else b.srcQueueFamilyIndex = 0;  // released by our (only) queue family to the display
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 0, NULL, 0, NULL, 1, &b);
}

static void misr(const char *label)
{
    char buf[256] = { 0 };
    for (int k = 0; k < 3; k++) {
        usleep(150000);
        int f = open(MISR, O_RDONLY);
        ssize_t n = f >= 0 ? read(f, buf, sizeof(buf) - 1) : -1;
        if (f >= 0) close(f);
        if (n > 0) { buf[n] = 0; for (char *p = buf; *p; p++) if (*p == '\n') *p = ' '; }
        printf("MISR %s read %d: %s\n", label, k, n > 0 ? buf : "(unreadable)");
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: ubwc-misr <picture.ppm> [wait seconds]\n"); return 2; }
    int waitSeconds = argc > 2 ? atoi(argv[2]) : 60;
    FILE *ppm = fopen(argv[1], "rb");
    unsigned W = 0, H = 0;
    if (!ppm || fscanf(ppm, "P6 %u %u 255", &W, &H) != 2 || fgetc(ppm) == EOF || !W || !H || W > 8192 || H > 8192) {
        fprintf(stderr, "%s: want a P6 PPM\n", argv[1]); return 2;
    }
    void *lib = dlopen("libvulkan.so", RTLD_NOW);
    if (!lib) { fprintf(stderr, "%s\n", dlerror()); return 1; }
    PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
    vkCreateInstance = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkInstance inst; CHECK(vkCreateInstance(&ici, NULL, &inst));
#define LOAD(n) { PFN_##n f_ = (PFN_##n)gipa(inst, #n); if (f_) n = f_; else if (!n) { fprintf(stderr, "no %s\n", #n); return 1; } }
    FUNCS(LOAD)
    uint32_t n = 1; VkPhysicalDevice pd; vkEnumeratePhysicalDevices(inst, &n, &pd);
    vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    float prio = 1;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio };
    const char *ext[] = { "VK_EXT_image_drm_format_modifier", "VK_KHR_image_format_list", "VK_KHR_external_memory_fd",
                          "VK_EXT_external_memory_dma_buf", "VK_EXT_queue_family_foreign" };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qci, .enabledExtensionCount = 5, .ppEnabledExtensionNames = ext };
    CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
    VkQueue q; vkGetDeviceQueue(dev, 0, 0, &q);

    struct target t[2];
    make(&t[0], W, H, MOD_LINEAR);
    make(&t[1], W, H, MOD_UBWC);

    // The picture into a staging buffer, then into both images; the UBWC one back out into a second buffer.
    VkDeviceSize px = (VkDeviceSize)W * H * 4;
    VkBuffer bufs[2]; VkDeviceMemory bmem[2]; uint8_t *bp[2];
    for (int i = 0; i < 2; i++) {
        VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = px,
            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT };
        CHECK(vkCreateBuffer(dev, &bci, NULL, &bufs[i]));
        VkMemoryRequirements br; vkGetBufferMemoryRequirements(dev, bufs[i], &br);
        VkMemoryAllocateInfo bai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = br.size,
            .memoryTypeIndex = mt(br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
        CHECK(vkAllocateMemory(dev, &bai, NULL, &bmem[i])); CHECK(vkBindBufferMemory(dev, bufs[i], bmem[i], 0));
        CHECK(vkMapMemory(dev, bmem[i], 0, VK_WHOLE_SIZE, 0, (void **)&bp[i]));
    }
    for (size_t i = 0; i < (size_t)W * H; i++) {
        if (fread(bp[0] + 4 * i, 1, 3, ppm) != 3) { fprintf(stderr, "short PPM\n"); return 1; }
        bp[0][4 * i + 3] = 255;
    }
    fclose(ppm);
    memset(bp[1], 0, px);
    VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    VkCommandPool cp; CHECK(vkCreateCommandPool(dev, &cpci, NULL, &cp));
    VkCommandBufferAllocateInfo cbai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cp,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; CHECK(vkAllocateCommandBuffers(dev, &cbai, &cb));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    CHECK(vkBeginCommandBuffer(cb, &bi));
    VkBufferImageCopy c = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
    for (int i = 0; i < 2; i++) {
        barrier(cb, t[i].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdCopyBufferToImage(cb, bufs[0], t[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        barrier(cb, t[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    }
    vkCmdCopyImageToBuffer(cb, t[1].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, bufs[1], 1, &c);
    // Release both to the foreign queue (the display) in GENERAL, written out to memory.
    for (int i = 0; i < 2; i++) barrier(cb, t[i].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    CHECK(vkEndCommandBuffer(cb));
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    CHECK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE)); CHECK(vkQueueWaitIdle(q));
    size_t diff = 0;
    for (size_t i = 0; i < px; i++) diff += bp[0][i] != bp[1][i];
    printf("Turnip round trip through UBWC: %zu differing bytes of %llu\n", diff, (unsigned long long)px);
    if (diff) return 3;

    // MISR on, then wait for the composer.
    int m = open(MISR, O_WRONLY);
    if (m < 0 || write(m, "1 1", 3) != 3) { perror(MISR); return 1; }
    close(m);
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    const char name[] = "asteroids-misr";
    memcpy(addr.sun_path + 1, name, sizeof(name) - 1);
    socklen_t alen = offsetof(struct sockaddr_un, sun_path) + 1 + sizeof(name) - 1;
    if (s < 0 || bind(s, (struct sockaddr *)&addr, alen) || listen(s, 1)) { perror("socket"); return 1; }
    struct timeval tv = { waitSeconds, 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    printf("waiting for the composer (%d s; it looks every 60 frames, so the screen must be changing)\n", waitSeconds);
    fflush(stdout);
    misr("before (render_service's frame)");
    int c2 = accept(s, NULL, NULL);
    int rc = 1;
    if (c2 < 0) { printf("no composer connected\n"); goto out; }
    struct { uint64_t modifier[2]; uint32_t pitch[2]; } layout = { { t[0].modifier, t[1].modifier }, { t[0].pitch, t[1].pitch } };
    char control[CMSG_SPACE(2 * sizeof(int))] = { 0 };
    struct iovec io = { &layout, sizeof(layout) };
    struct msghdr msg = { .msg_iov = &io, .msg_iovlen = 1, .msg_control = control, .msg_controllen = sizeof(control) };
    struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
    cm->cmsg_level = SOL_SOCKET; cm->cmsg_type = SCM_RIGHTS; cm->cmsg_len = CMSG_LEN(2 * sizeof(int));
    int fds[2] = { t[0].fd, t[1].fd }; memcpy(CMSG_DATA(cm), fds, sizeof(fds));
    if (sendmsg(c2, &msg, 0) != (ssize_t)sizeof(layout)) { perror("sendmsg"); goto out; }
    struct timeval tv2 = { 10, 0 };
    setsockopt(c2, SOL_SOCKET, SO_RCVTIMEO, &tv2, sizeof(tv2));
    char line[256];
    for (int i = 0; i < 3; i++) {
        ssize_t k = read(c2, line, sizeof(line) - 1);
        if (k <= 0) { printf("composer went quiet\n"); goto out; }
        line[k] = 0;
        printf("composer: %s", line);
        if (!strncmp(line, "restored", 8)) { rc = 0; break; }
        misr(i == 0 ? "linear" : "UBWC");
        if (write(c2, "k", 1) != 1) goto out;
    }
    if (rc) {
        ssize_t k = read(c2, line, sizeof(line) - 1);
        if (k > 0) { line[k] = 0; printf("composer: %s", line); rc = 0; }
    }
    misr("after (render_service's frame)");
out:
    m = open(MISR, O_WRONLY);
    if (m >= 0) { if (write(m, "0 0", 3) != 3) perror("misr off"); close(m); }
    return rc;
}
