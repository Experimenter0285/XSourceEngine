// xsource: the system analyzer (see xsource/sysinfo.hpp).
//
// The Vulkan probe is deliberately independent from the renderer: it loads the
// loader dynamically (volk), asks for the loader version, creates a bare
// instance and looks for a 1.1-capable physical device. A machine without the
// loader or with only OpenGL is a normal result, not an error.
//
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/sysinfo.hpp"

#include "xsource/build_config.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <sys/utsname.h>
#include <unistd.h>

#include <fstream>
#endif

#if defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64))
#include <intrin.h>
#define XS_HAVE_CPUID 2
#elif (defined(__i386__) || defined(__x86_64__)) && (defined(__GNUC__) || defined(__clang__))
#include <cpuid.h>
#define XS_HAVE_CPUID 1
#else
#define XS_HAVE_CPUID 0
#endif

#if XS_HAS_VULKAN
#include "volk.h"
#endif

namespace xs::sys {
namespace {

std::string Trim(std::string s) {
  size_t first = s.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return std::string();
  size_t last = s.find_last_not_of(" \t\r\n");
  return s.substr(first, last - first + 1);
}

#if XS_HAVE_CPUID
void CpuId(unsigned leaf, unsigned out[4]) {
#if XS_HAVE_CPUID == 2
  int regs[4] = {};
  __cpuid(regs, (int)leaf);
  for (int i = 0; i < 4; i++) out[i] = (unsigned)regs[i];
#else
  __cpuid(leaf, out[0], out[1], out[2], out[3]);
#endif
}
#endif

std::string CpuBrand() {
#if XS_HAVE_CPUID
  unsigned regs[4] = {};
  CpuId(0x80000000, regs);
  if (regs[0] >= 0x80000004) {
    char brand[49] = {};
    for (unsigned i = 0; i < 3; i++) {
      CpuId(0x80000002u + i, regs);
      std::memcpy(brand + i * 16, regs, 16);
    }
    std::string out = Trim(brand);
    if (!out.empty()) return out;
  }
#endif
#if !defined(_WIN32)
  std::ifstream in("/proc/cpuinfo");
  for (std::string line; std::getline(in, line);) {
    if (line.compare(0, 10, "model name") != 0) continue;
    size_t colon = line.find(':');
    if (colon != std::string::npos) return Trim(line.substr(colon + 1));
  }
#endif
  return std::string();
}

std::string MemoryLine(uint64_t bytes) {
  if (!bytes) return "unknown";
  const double mib = (double)bytes / (1024.0 * 1024.0);
  char buf[64];
  if (mib >= 1024.0)
    std::snprintf(buf, sizeof buf, "%.1f GiB", mib / 1024.0);
  else
    std::snprintf(buf, sizeof buf, "%.0f MiB", mib);
  return buf;
}

std::string Join(const std::vector<std::string>& items, const char* sep = ", ") {
  std::string out;
  for (const std::string& s : items) {
    if (s.empty()) continue;
    if (!out.empty()) out += sep;
    out += s;
  }
  return out;
}

#if defined(_WIN32)
std::string Narrow(const wchar_t* wide) {
  if (!wide || !*wide) return std::string();
  const int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
  if (n <= 1) return std::string();
  std::string out((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), n, nullptr, nullptr);
  out.resize((size_t)n - 1);  // drop the terminating NUL
  return out;
}

std::string OsName() {
  OSVERSIONINFOW vi = {};
  vi.dwOSVersionInfoSize = sizeof vi;
  using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  RtlGetVersionFn rtl =
      ntdll ? (RtlGetVersionFn)GetProcAddress(ntdll, "RtlGetVersion") : nullptr;
  if (!rtl || rtl(&vi) != 0) {
    vi = {};
    vi.dwOSVersionInfoSize = sizeof vi;
    GetVersionExW(&vi);
  }
  const char* name = "Windows";
  if (vi.dwMajorVersion == 6 && vi.dwMinorVersion == 1) name = "Windows 7";
  else if (vi.dwMajorVersion == 6 && vi.dwMinorVersion == 2) name = "Windows 8";
  else if (vi.dwMajorVersion == 6 && vi.dwMinorVersion == 3) name = "Windows 8.1";
  else if (vi.dwMajorVersion == 10 && vi.dwBuildNumber >= 22000) name = "Windows 11";
  else if (vi.dwMajorVersion == 10) name = "Windows 10";
  char buf[160];
  std::snprintf(buf, sizeof buf, "%s %lu.%lu.%lu %s", name, vi.dwMajorVersion,
                vi.dwMinorVersion, vi.dwBuildNumber, sizeof(void*) == 8 ? "x64" : "x86");
  return buf;
}

uint64_t TotalMemory() {
  MEMORYSTATUSEX ms = {};
  ms.dwLength = sizeof ms;
  return GlobalMemoryStatusEx(&ms) ? (uint64_t)ms.ullTotalPhys : 0;
}

std::vector<std::string> GpuNames() {
  std::vector<std::string> out;
  DISPLAY_DEVICEW dd = {};
  dd.cb = sizeof dd;
  for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); i++) {
    const bool active = (dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) != 0;
    if (active) {
      std::string name = Narrow(dd.DeviceString);
      if (!name.empty() && std::find(out.begin(), out.end(), name) == out.end())
        out.push_back(name);
    }
    dd.cb = sizeof dd;
  }
  return out;
}
#else
std::string OsName() {
  utsname u = {};
  std::string pretty;
  std::ifstream in("/etc/os-release");
  for (std::string line; std::getline(in, line);) {
    if (line.compare(0, 13, "PRETTY_NAME=\"") == 0) {
      pretty = line.substr(13);
      if (!pretty.empty() && pretty.back() == '"') pretty.pop_back();
      break;
    }
  }
  if (!uname(&u)) {
    char buf[512];
    std::snprintf(buf, sizeof buf, "%s (%s %s %s)",
                  pretty.empty() ? u.sysname : pretty.c_str(), u.sysname, u.release, u.machine);
    return buf;
  }
  return pretty.empty() ? "POSIX" : pretty;
}

uint64_t TotalMemory() {
  const long pages = sysconf(_SC_PHYS_PAGES);
  const long pageSize = sysconf(_SC_PAGE_SIZE);
  if (pages <= 0 || pageSize <= 0) return 0;
  return (uint64_t)pages * (uint64_t)pageSize;
}

std::vector<std::string> GpuNames() {
  std::vector<std::string> out;
  for (int card = 0; card < 4; card++) {
    char uevent[96];
    std::snprintf(uevent, sizeof uevent, "/sys/class/drm/card%d/device/uevent", card);
    std::ifstream in(uevent);
    if (!in) continue;
    std::string driver, id;
    for (std::string line; std::getline(in, line);) {
      if (line.compare(0, 7, "DRIVER=") == 0) driver = line.substr(7);
      if (line.compare(0, 7, "PCI_ID=") == 0) id = line.substr(7);
    }
    std::string vendor;
    if (id.size() >= 4) {
      std::string vid = id.substr(0, 4);
      for (char& c : vid) c = (char)std::tolower((unsigned char)c);
      if (vid == "10de") vendor = "NVIDIA";
      else if (vid == "1002" || vid == "1022") vendor = "AMD";
      else if (vid == "8086") vendor = "Intel";
      else if (vid == "13b5") vendor = "ARM";
      else if (vid == "1af4" || vid == "1b36") vendor = "virtual";
    }
    std::string name = vendor.empty() ? driver : vendor + " GPU";
    if (!driver.empty() && driver != name) name += " [" + driver + "]";
    if (!id.empty()) name += " PCI " + id;
    if (!name.empty() && std::find(out.begin(), out.end(), name) == out.end())
      out.push_back(name);
  }
  return out;
}
#endif

#if XS_HAS_VULKAN
const char* DeviceTypeName(VkPhysicalDeviceType type) {
  switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual";
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return "software";
    default: break;
  }
  return "other";
}
#endif

void ProbeVulkan(VulkanInfo& info) {
#if XS_HAS_VULKAN
  if (volkInitialize() != VK_SUCCESS) return;
  info.loader = true;
  const uint32_t loaderVersion = volkGetInstanceVersion();
  info.loaderMajor = VK_API_VERSION_MAJOR(loaderVersion);
  info.loaderMinor = VK_API_VERSION_MINOR(loaderVersion);
  info.loaderPatch = VK_API_VERSION_PATCH(loaderVersion);
  if (loaderVersion < VK_API_VERSION_1_1) {
    volkFinalize();
    return;
  }

  VkApplicationInfo app = {};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.pApplicationName = "XSource system probe";
  app.pEngineName = "XSource";
  app.apiVersion = VK_API_VERSION_1_1;
  VkInstanceCreateInfo ci = {};
  ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  ci.pApplicationInfo = &app;
  VkInstance instance = VK_NULL_HANDLE;
  if (vkCreateInstance(&ci, nullptr, &instance) != VK_SUCCESS) {
    volkFinalize();
    return;
  }
  volkLoadInstance(instance);

  uint32_t count = 0;
  if (vkEnumeratePhysicalDevices(instance, &count, nullptr) == VK_SUCCESS && count > 0) {
    std::vector<VkPhysicalDevice> devices(count);
    if (vkEnumeratePhysicalDevices(instance, &count, devices.data()) == VK_SUCCESS) {
      int best = -1;
      for (VkPhysicalDevice device : devices) {
        VkPhysicalDeviceProperties props = {};
        vkGetPhysicalDeviceProperties(device, &props);
        if (props.apiVersion < VK_API_VERSION_1_1) continue;
        const int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 1;
        if (score > best) {
          best = score;
          info.available = true;
          info.deviceMajor = VK_API_VERSION_MAJOR(props.apiVersion);
          info.deviceMinor = VK_API_VERSION_MINOR(props.apiVersion);
          info.devicePatch = VK_API_VERSION_PATCH(props.apiVersion);
          info.deviceName = props.deviceName;
          info.deviceType = DeviceTypeName(props.deviceType);
        }
      }
    }
  }
  vkDestroyInstance(instance, nullptr);
  volkFinalize();
#endif
}

}  // namespace

std::string VersionString(unsigned major, unsigned minor, unsigned patch) {
  char buf[48];
  std::snprintf(buf, sizeof buf, "%u.%u.%u", major, minor, patch);
  return buf;
}

SystemInfo Probe() {
  SystemInfo info;
  info.os = OsName();
  info.cpu = CpuBrand();
  info.logicalCpus = std::max(1u, std::thread::hardware_concurrency());
  info.memoryBytes = TotalMemory();
  info.gpus = GpuNames();
  ProbeVulkan(info.vulkan);
  return info;
}

std::vector<std::string> DescribeLines(const SystemInfo& info) {
  std::vector<std::string> out;
  out.push_back("system: " + (info.os.empty() ? std::string("unknown") : info.os));
  out.push_back("cpu: " + (info.cpu.empty() ? std::string("unknown") : info.cpu) + " (" +
                std::to_string(info.logicalCpus) + " logical cores)");
  out.push_back("memory: " + MemoryLine(info.memoryBytes));
  const std::string gpus = Join(info.gpus);
  out.push_back("gpu: " + (gpus.empty() ? std::string("not identified") : gpus));

  const VulkanInfo& vk = info.vulkan;
  if (!xs::build::kHasVulkan) {
    out.push_back("vulkan: not compiled into this build (OpenGL only)");
    return out;
  }
  const std::string loader = VersionString(vk.loaderMajor, vk.loaderMinor, vk.loaderPatch);
  if (!vk.loader) {
    out.push_back("vulkan: loader not found (OpenGL only)");
  } else if (vk.loaderMajor < 1 || (vk.loaderMajor == 1 && vk.loaderMinor < 1)) {
    out.push_back("vulkan: loader " + loader + ", Vulkan 1.1+ is required (OpenGL only)");
  } else if (!vk.available) {
    out.push_back("vulkan: loader " + loader +
                  ", no physical device with Vulkan 1.1 (OpenGL only)");
  } else {
    out.push_back("vulkan: loader " + loader + ", device " +
                  VersionString(vk.deviceMajor, vk.deviceMinor, vk.devicePatch) + " \"" +
                  vk.deviceName + "\" (" + vk.deviceType + ", Vulkan 1.1 ready)");
  }
  return out;
}

}  // namespace xs::sys
