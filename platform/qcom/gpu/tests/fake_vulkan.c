// libvulkan.so for zink_swapchain_test.c: HarmonyOS's loader and swapchain layer reduced to what zink uses, over the
// Turnip library named by $TURNIP. The swapchain functions follow OpenHarmony's swapchain_layer.cpp step by step where
// it matters here: a creation first retires oldSwapchain (its images are destroyed and the surface has no swapchain
// any more, also when the creation then fails), a creation that does not name the surface's current swapchain is
// refused with NATIVE_WINDOW_IN_USE, acquiring from a retired swapchain is OUT_OF_DATE, and vkCreateImage's error is
// what vkCreateSwapchainKHR returns.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_ohos.h>
#include "fake_window.h"

enum { IMAGES = 5 };
struct handle { int32_t fd, width, stride, height, size, format; uint64_t usage; void *vir; uint64_t phy; uint32_t fds, ints; };
struct surface { struct fake_window *window; struct swapchain *current; };
struct swapchain { struct surface *surface; VkImage image[IMAGES]; int requested[IMAGES]; int next, width, height; };
struct fake_layer fake_layer;

static PFN_vkGetInstanceProcAddr next_gipa;
static PFN_vkGetDeviceProcAddr next_gdpa;
static VkInstance instance;
static VkDevice device;
#define D(name) ((PFN_##name)next_gdpa(device, #name))

static void load(void) {
    if (next_gipa) return;
    void *lib = dlopen(getenv("TURNIP"), RTLD_NOW);
    if (!lib) { fprintf(stderr, "%s\n", dlerror()); _exit(99); }
    next_gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vk_icdGetInstanceProcAddr");
}

static VkResult append(VkResult r, uint32_t *n, uint32_t room, VkExtensionProperties *p, const char *const *names, int count) {
    if (r) return r;
    if (p)
        for (int i = 0; i < count; i++) {
            if (*n + i >= room) return VK_INCOMPLETE;
            memset(&p[*n + i], 0, sizeof *p);
            strcpy(p[*n + i].extensionName, names[i]);
            p[*n + i].specVersion = 1;
        }
    *n += count;
    return VK_SUCCESS;
}

static VkResult enumerate_instance(const char *layer, uint32_t *n, VkExtensionProperties *p) {
    static const char *const names[] = {"VK_KHR_surface", "VK_OHOS_surface", "VK_KHR_get_surface_capabilities2"};
    const uint32_t room = *n;
    load();
    return append(((PFN_vkEnumerateInstanceExtensionProperties)next_gipa(NULL, "vkEnumerateInstanceExtensionProperties"))(layer, n, p),
                  n, room, p, names, 3);
}

static VkResult enumerate_device(VkPhysicalDevice gpu, const char *layer, uint32_t *n, VkExtensionProperties *p) {
    static const char *const names[] = {"VK_KHR_swapchain"};
    const uint32_t room = *n;
    return append(((PFN_vkEnumerateDeviceExtensionProperties)next_gipa(instance, "vkEnumerateDeviceExtensionProperties"))(gpu, layer, n, p),
                  n, room, p, names, 1);
}

static uint32_t filter(const char **out, const char *const *in, uint32_t n) {
    uint32_t kept = 0;
    for (uint32_t i = 0; i < n; i++)
        if (!strstr(in[i], "surface") && strcmp(in[i], "VK_KHR_swapchain")) out[kept++] = in[i];
    return kept;
}

static VkResult create_instance(const VkInstanceCreateInfo *info, const VkAllocationCallbacks *a, VkInstance *out) {
    const char *names[64];
    VkInstanceCreateInfo i = *info;
    load();
    i.enabledExtensionCount = filter(names, info->ppEnabledExtensionNames, info->enabledExtensionCount);
    i.ppEnabledExtensionNames = names;
    i.enabledLayerCount = 0;
    const VkResult r = ((PFN_vkCreateInstance)next_gipa(NULL, "vkCreateInstance"))(&i, a, out);
    instance = *out;
    return r;
}

static VkResult create_device(VkPhysicalDevice gpu, const VkDeviceCreateInfo *info, const VkAllocationCallbacks *a, VkDevice *out) {
    const char *names[256];
    VkDeviceCreateInfo i = *info;
    i.enabledExtensionCount = filter(names, info->ppEnabledExtensionNames, info->enabledExtensionCount);
    names[i.enabledExtensionCount++] = "VK_OHOS_native_buffer";
    i.ppEnabledExtensionNames = names;
    const VkResult r = ((PFN_vkCreateDevice)next_gipa(instance, "vkCreateDevice"))(gpu, &i, a, out);
    device = *out;
    next_gdpa = (PFN_vkGetDeviceProcAddr)next_gipa(instance, "vkGetDeviceProcAddr");
    return r;
}

static VkResult create_surface(VkInstance i, const VkSurfaceCreateInfoOHOS *info, const VkAllocationCallbacks *a, VkSurfaceKHR *out) {
    (void)i, (void)a;
    struct surface *s = calloc(1, sizeof *s);
    s->window = (struct fake_window *)info->window;
    s->window->refs++;
    fake_layer.surfaces_alive++;
    *out = (VkSurfaceKHR)(uintptr_t)s;
    return VK_SUCCESS;
}

static void destroy_surface(VkInstance i, VkSurfaceKHR surface, const VkAllocationCallbacks *a) {
    (void)i, (void)a;
    struct surface *s = (struct surface *)(uintptr_t)surface;
    if (!s) return;
    s->window->refs--;
    fake_layer.surfaces_alive--;
    free(s);
}

static VkResult support(VkPhysicalDevice g, uint32_t q, VkSurfaceKHR s, VkBool32 *ok) { (void)g, (void)q, (void)s; *ok = 1; return 0; }

static VkResult capabilities(VkPhysicalDevice g, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR *c) {
    (void)g;
    const struct fake_window *w = ((struct surface *)(uintptr_t)surface)->window;
    *c = (VkSurfaceCapabilitiesKHR){
        .minImageCount = 3, .maxImageCount = 32, .currentExtent = {w->width, w->height}, .minImageExtent = {1, 1},
        .maxImageExtent = {4096, 4096}, .maxImageArrayLayers = 1, .supportedTransforms = 0x1ff, .currentTransform = 1,
        .supportedCompositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        .supportedUsageFlags = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT};
    return VK_SUCCESS;
}

static VkResult present_modes(VkPhysicalDevice g, VkSurfaceKHR s, uint32_t *n, VkPresentModeKHR *m) {
    (void)g, (void)s;
    if (m) { m[0] = VK_PRESENT_MODE_MAILBOX_KHR; m[1] = VK_PRESENT_MODE_FIFO_KHR; }
    *n = 2;
    return VK_SUCCESS;
}

static VkResult formats(VkPhysicalDevice g, VkSurfaceKHR s, uint32_t *n, VkSurfaceFormatKHR *f) {
    (void)g, (void)s;
    if (f) f[0] = (VkSurfaceFormatKHR){VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    *n = 1;
    return VK_SUCCESS;
}

static void drop_images(struct swapchain *s, int also_requested) {
    for (int i = 0; i < IMAGES; i++) {
        if (!s->image[i] || (s->requested[i] && !also_requested)) continue;
        D(vkDestroyImage)(device, s->image[i], NULL);
        s->image[i] = VK_NULL_HANDLE;
    }
}

static void destroy_swapchain(VkDevice d, VkSwapchainKHR swapchain, const VkAllocationCallbacks *a) {
    (void)d, (void)a;
    struct swapchain *s = (struct swapchain *)(uintptr_t)swapchain;
    if (!s) return;
    drop_images(s, 1);
    if (s->surface->current == s) s->surface->current = NULL;
    fake_layer.swapchains_alive--;
    free(s);
}

static VkResult create_swapchain(VkDevice d, const VkSwapchainCreateInfoKHR *info, const VkAllocationCallbacks *a, VkSwapchainKHR *out) {
    struct surface *surface = (struct surface *)(uintptr_t)info->surface;
    if (surface->current != (struct swapchain *)(uintptr_t)info->oldSwapchain) return VK_ERROR_NATIVE_WINDOW_IN_USE_KHR;
    if (surface->current) { drop_images(surface->current, 0); surface->current = NULL; }
    surface->window->width = info->imageExtent.width;
    surface->window->height = info->imageExtent.height;

    struct swapchain *s = calloc(1, sizeof *s);
    s->surface = surface;
    s->width = info->imageExtent.width;
    s->height = info->imageExtent.height;
    fake_layer.swapchains_alive++;
    VkResult r = VK_SUCCESS;
    for (int i = 0; i < IMAGES && !r; i++) {
        struct handle h = {.fd = memfd_create("window", MFD_CLOEXEC), .width = s->width, .stride = (s->width * 4 + 255) & ~255,
                           .height = s->height, .format = 12};
        h.size = ((h.stride * h.height + 4095) & ~4095) + 4096;
        if (h.fd < 0 || ftruncate(h.fd, h.size)) { perror("window buffer"); _exit(99); }
        const VkSwapchainImageCreateInfoOHOS usage = {VK_STRUCTURE_TYPE_SWAPCHAIN_IMAGE_CREATE_INFO_OHOS};
        const VkNativeBufferOHOS nb = {VK_STRUCTURE_TYPE_NATIVE_BUFFER_OHOS, &usage, (struct OHBufferHandle *)&h};
        const VkImageCreateInfo ci = {
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &nb, 0, VK_IMAGE_TYPE_2D, info->imageFormat, {s->width, s->height, 1}, 1, 1,
            VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, info->imageUsage, info->imageSharingMode, 0, NULL, 0};
        r = fake_layer.refuse == 3 ? VK_ERROR_SURFACE_LOST_KHR : fake_layer.refuse ? VK_ERROR_OUT_OF_DEVICE_MEMORY : D(vkCreateImage)(d, &ci, NULL, &s->image[i]);
        if (r) s->image[i] = VK_NULL_HANDLE;
        close(h.fd);
    }
    if (r) {
        fake_layer.refused_swapchains++;
        destroy_swapchain(d, (VkSwapchainKHR)(uintptr_t)s, a);
        return r;
    }
    fake_layer.swapchains++;
    surface->current = s;
    *out = (VkSwapchainKHR)(uintptr_t)s;
    return VK_SUCCESS;
}

static VkResult swapchain_images(VkDevice d, VkSwapchainKHR swapchain, uint32_t *n, VkImage *images) {
    (void)d;
    if (images) memcpy(images, ((struct swapchain *)(uintptr_t)swapchain)->image, sizeof(VkImage) * IMAGES);
    *n = IMAGES;
    return VK_SUCCESS;
}

static VkResult acquire(VkDevice d, VkSwapchainKHR swapchain, uint64_t t, VkSemaphore sem, VkFence fence, uint32_t *index) {
    (void)t;
    struct swapchain *s = (struct swapchain *)(uintptr_t)swapchain;
    if (s->surface->current != s) return VK_ERROR_OUT_OF_DATE_KHR;
    // The window was resized: its queue hands out a buffer the swapchain does not know.
    if (s->surface->window->width != s->width || s->surface->window->height != s->height) return VK_ERROR_OUT_OF_DATE_KHR;
    *index = s->next++ % IMAGES;
    s->requested[*index] = 1;
    return ((PFN_vkAcquireImageOHOS)next_gdpa(d, "vkAcquireImageOHOS"))(d, s->image[*index], -1, sem, fence);
}

static VkResult present(VkQueue q, const VkPresentInfoKHR *info) {
    struct swapchain *s = (struct swapchain *)(uintptr_t)info->pSwapchains[0];
    const uint32_t i = info->pImageIndices[0];
    int fence = -1;
    VkResult r = ((PFN_vkQueueSignalReleaseImageOHOS)next_gdpa(device, "vkQueueSignalReleaseImageOHOS"))(
        q, info->waitSemaphoreCount, info->pWaitSemaphores, s->image[i], &fence);
    if (fence >= 0) close(fence);
    s->requested[i] = 0;
    if (s->surface->current != s) { drop_images(s, 0); r = VK_ERROR_OUT_OF_DATE_KHR; }
    if (!r) { fake_layer.last_width = s->width; fake_layer.last_height = s->height; __sync_fetch_and_add(&fake_layer.presents, 1); }
    if (info->pResults) info->pResults[0] = r;
    return r;
}

static VkResult allocate(VkDevice d, const VkMemoryAllocateInfo *info, const VkAllocationCallbacks *a, VkDeviceMemory *out) {
    return fake_layer.refuse == 2 ? VK_ERROR_OUT_OF_DEVICE_MEMORY : D(vkAllocateMemory)(d, info, a, out);
}

static PFN_vkVoidFunction device_proc(VkDevice d, const char *name);
static PFN_vkVoidFunction ours(const char *name) {
    static const struct { const char *name; void *function; } table[] = {
        {"vkEnumerateInstanceExtensionProperties", enumerate_instance}, {"vkEnumerateDeviceExtensionProperties", enumerate_device},
        {"vkCreateInstance", create_instance}, {"vkCreateDevice", create_device}, {"vkCreateSurfaceOHOS", create_surface},
        {"vkDestroySurfaceKHR", destroy_surface}, {"vkGetPhysicalDeviceSurfaceSupportKHR", support},
        {"vkGetPhysicalDeviceSurfaceCapabilitiesKHR", capabilities}, {"vkGetPhysicalDeviceSurfacePresentModesKHR", present_modes},
        {"vkGetPhysicalDeviceSurfaceFormatsKHR", formats}, {"vkCreateSwapchainKHR", create_swapchain},
        {"vkDestroySwapchainKHR", destroy_swapchain}, {"vkGetSwapchainImagesKHR", swapchain_images},
        {"vkAcquireNextImageKHR", acquire}, {"vkQueuePresentKHR", present}, {"vkAllocateMemory", allocate},
        {"vkGetDeviceProcAddr", device_proc}, {"vkGetInstanceProcAddr", vkGetInstanceProcAddr}};
    for (unsigned i = 0; i < sizeof table / sizeof *table; i++)
        if (!strcmp(name, table[i].name)) return (PFN_vkVoidFunction)table[i].function;
    return NULL;
}
static PFN_vkVoidFunction device_proc(VkDevice d, const char *name) {
    const PFN_vkVoidFunction f = ours(name);
    return f ? f : next_gdpa(d, name);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance i, const char *name) {
    load();
    const PFN_vkVoidFunction f = ours(name);
    return f ? f : next_gipa(i, name);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char *name) { return device_proc(d, name); }
