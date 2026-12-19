/* GPU readback of a UBWC (DRM_FORMAT_MOD_QCOM_COMPRESSED) RGBA8888 dma-buf for capture_scanout: the compressed bytes
 * aren't pixels, so Turnip decodes them. The dma-buf is imported as a VkImage with that modifier (Turnip picks the
 * same layout our allocator gives and SDE scans out; docs/baseline/2026-12-16-graphics.md, "UBWC screen buffers")
 * and copied into a host buffer, tightly packed (width * 4 bytes a row). Returns 0 on success. Loads libvulkan.so
 * at run time, so capture_scanout still runs for linear buffers where Vulkan is missing. */
#define VK_NO_PROTOTYPES
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#define UBWC_MODIFIER ((5ULL << 56) | 1)
#define FUNCS(X) X(vkCreateInstance) X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) \
 X(vkGetPhysicalDeviceMemoryProperties) X(vkCreateDevice) X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkCreateImage) \
 X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkBindImageMemory) X(vkCreateBuffer) \
 X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateCommandPool) \
 X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCmdPipelineBarrier) \
 X(vkCmdCopyImageToBuffer) X(vkQueueSubmit) X(vkQueueWaitIdle) X(vkGetImageDrmFormatModifierPropertiesEXT) \
 X(vkGetMemoryFdPropertiesKHR)
#define DECL(n) static PFN_##n n;
FUNCS(DECL)
#define TRY(x) do { if ((x) != VK_SUCCESS) { fprintf(stderr, "UBWC_READBACK %s failed\n", #x); goto out; } } while (0)

static uint32_t memtype(const VkPhysicalDeviceMemoryProperties *mp, uint32_t bits, VkMemoryPropertyFlags want)
{
    for (uint32_t i = 0; i < mp->memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp->memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

int ubwc_readback(int fd, uint32_t w, uint32_t h, unsigned char *out)
{
    int rc = 1;
    VkInstance inst = VK_NULL_HANDLE;
    VkDevice dev = VK_NULL_HANDLE;
    void *lib = dlopen("libvulkan.so", RTLD_NOW);
    if (!lib) { fprintf(stderr, "UBWC_READBACK %s\n", dlerror()); return 1; }
    PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
    vkCreateInstance = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    TRY(vkCreateInstance(&ici, NULL, &inst));
#define LOAD(n) { PFN_##n f_ = (PFN_##n)gipa(inst, #n); if (f_) n = f_; else if (!n) { fprintf(stderr, "UBWC_READBACK no %s\n", #n); goto out; } }
    FUNCS(LOAD)
    uint32_t count = 1; VkPhysicalDevice pd;
    if (vkEnumeratePhysicalDevices(inst, &count, &pd) < 0 || !count) goto out;
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(pd, &mp);
    float prio = 1;
    VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio };
    const char *ext[] = { "VK_EXT_image_drm_format_modifier", "VK_KHR_image_format_list", "VK_KHR_external_memory_fd",
                          "VK_EXT_external_memory_dma_buf", "VK_EXT_queue_family_foreign" };
    VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qci, .enabledExtensionCount = 5, .ppEnabledExtensionNames = ext };
    TRY(vkCreateDevice(pd, &dci, NULL, &dev));
    VkQueue q; vkGetDeviceQueue(dev, 0, 0, &q);

    uint64_t modifier = UBWC_MODIFIER;
    VkImageDrmFormatModifierListCreateInfoEXT ml = { .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT,
        .drmFormatModifierCount = 1, .pDrmFormatModifiers = &modifier };
    VkExternalMemoryImageCreateInfo emi = { .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, .pNext = &ml,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
    VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &emi, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
    VkImage img; TRY(vkCreateImage(dev, &ci, NULL, &img));
    VkImageDrmFormatModifierPropertiesEXT mprops = { .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_PROPERTIES_EXT };
    TRY(vkGetImageDrmFormatModifierPropertiesEXT(dev, img, &mprops));
    if (mprops.drmFormatModifier != UBWC_MODIFIER) { fprintf(stderr, "UBWC_READBACK Turnip refused UBWC\n"); goto out; }
    VkMemoryRequirements req; vkGetImageMemoryRequirements(dev, img, &req);
    VkMemoryFdPropertiesKHR fp = { .sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR };
    TRY(vkGetMemoryFdPropertiesKHR(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, fd, &fp));
    off_t size = lseek(fd, 0, SEEK_END);
    if (size < (off_t)req.size) { fprintf(stderr, "UBWC_READBACK dma-buf %lld < layout %llu\n", (long long)size, (unsigned long long)req.size); goto out; }
    int dupfd = dup(fd);
    VkMemoryDedicatedAllocateInfo ded = { .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = img };
    VkImportMemoryFdInfoKHR imp = { .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, .pNext = &ded,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, .fd = dupfd };
    VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &imp,
        .allocationSize = (VkDeviceSize)size, .memoryTypeIndex = memtype(&mp, fp.memoryTypeBits & req.memoryTypeBits, 0) };
    VkDeviceMemory im;
    if (vkAllocateMemory(dev, &ai, NULL, &im) != VK_SUCCESS) { close(dupfd); fprintf(stderr, "UBWC_READBACK import failed\n"); goto out; }
    TRY(vkBindImageMemory(dev, img, im, 0));
    VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)w * h * 4,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT };
    VkBuffer buf; TRY(vkCreateBuffer(dev, &bci, NULL, &buf));
    VkMemoryRequirements br; vkGetBufferMemoryRequirements(dev, buf, &br);
    VkMemoryAllocateInfo bai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = br.size,
        .memoryTypeIndex = memtype(&mp, br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VkDeviceMemory bm; TRY(vkAllocateMemory(dev, &bai, NULL, &bm)); TRY(vkBindBufferMemory(dev, buf, bm, 0));
    void *bp; TRY(vkMapMemory(dev, bm, 0, VK_WHOLE_SIZE, 0, &bp));
    VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    VkCommandPool cp; TRY(vkCreateCommandPool(dev, &cpci, NULL, &cp));
    VkCommandBufferAllocateInfo cbai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = cp,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer cb; TRY(vkAllocateCommandBuffers(dev, &cbai, &cb));
    VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    TRY(vkBeginCommandBuffer(cb, &bi));
    /* Acquire from the foreign queue (render_service's frame, scanned out): contents kept, not UNDEFINED. */
    VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
        .dstQueueFamilyIndex = 0, .image = img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    VkBufferImageCopy c = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { w, h, 1 } };
    vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &c);
    TRY(vkEndCommandBuffer(cb));
    VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
    TRY(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE)); TRY(vkQueueWaitIdle(q));
    memcpy(out, bp, (size_t)w * h * 4);
    rc = 0;
out:
    /* One short-lived process per capture: the device and instance go with it. */
    if (dev) vkDestroyDevice(dev, NULL);
    if (inst) vkDestroyInstance(inst, NULL);
    return rc;
}
