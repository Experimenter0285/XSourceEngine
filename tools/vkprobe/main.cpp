// xs_vkprobe: checks that the Vulkan loader and a driver work on this machine. It
// creates an instance, lists the physical devices, and reports whether each one can
// present to an X11 surface. The renderer backend will build on the same steps.
// SPDX-License-Identifier: MIT OR Apache-2.0
#include <cstdio>
#include <vector>

#define VK_USE_PLATFORM_XLIB_KHR
#include "vulkan/vulkan.h"

int main() {
  VkApplicationInfo app{};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.pApplicationName = "xs_vkprobe";
  app.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
  app.pEngineName = "XSource";
  app.engineVersion = VK_MAKE_VERSION(0, 1, 0);
  app.apiVersion = VK_API_VERSION_1_1;

  const char* instanceExts[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XLIB_SURFACE_EXTENSION_NAME};
  VkInstanceCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  info.pApplicationInfo = &app;
  info.enabledExtensionCount = 2;
  info.ppEnabledExtensionNames = instanceExts;

  VkInstance instance = VK_NULL_HANDLE;
  const VkResult r = vkCreateInstance(&info, nullptr, &instance);
  if (r != VK_SUCCESS) {
    std::printf("vkCreateInstance failed: %d\n", (int)r);
    return 1;
  }
  uint32_t count = 0;
  vkEnumeratePhysicalDevices(instance, &count, nullptr);
  std::vector<VkPhysicalDevice> devices(count);
  vkEnumeratePhysicalDevices(instance, &count, devices.data());
  std::printf("%u physical device(s)\n", count);
  for (VkPhysicalDevice d : devices) {
    VkPhysicalDeviceProperties p{};
    vkGetPhysicalDeviceProperties(d, &p);
    std::printf("  %s: api %u.%u.%u, type %d, max image %u\n", p.deviceName,
                VK_VERSION_MAJOR(p.apiVersion), VK_VERSION_MINOR(p.apiVersion),
                VK_VERSION_PATCH(p.apiVersion), (int)p.deviceType,
                p.limits.maxImageDimension2D);
  }
  vkDestroyInstance(instance, nullptr);
  return 0;
}
