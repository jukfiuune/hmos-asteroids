// The test's window and what the stand-in swapchain layer saw of it (fake_vulkan.c).
#include <stdint.h>
struct fake_window { int width, height, format, refs; };
struct fake_layer {
    // Refuse with VK_ERROR_OUT_OF_DEVICE_MEMORY: 1 swapchain images, 2 all memory; 3: swapchains with SURFACE_LOST.
    int refuse;
    int swapchains, swapchains_alive, refused_swapchains, surfaces_alive;
    int presents, last_width, last_height;
};
extern struct fake_layer fake_layer;
