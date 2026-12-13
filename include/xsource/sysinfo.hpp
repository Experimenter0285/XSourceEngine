// xsource: the system analyzer (CPU, memory, GPU and Vulkan readiness).
//
// It runs before the window exists, so the renderer can be picked without
// opening a context: a Vulkan 1.1+ loader and device get Vulkan automatically,
// every other machine starts on OpenGL. The probe never links the Vulkan
// loader and never fails the process when the loader is absent.
//
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace xs::sys {

struct VulkanInfo {
  bool loader = false;       // a Vulkan loader was found and loaded
  bool available = false;    // the loader and at least one device support 1.1
  unsigned loaderMajor = 0;
  unsigned loaderMinor = 0;
  unsigned loaderPatch = 0;
  unsigned deviceMajor = 0;
  unsigned deviceMinor = 0;
  unsigned devicePatch = 0;
  std::string deviceName;    // the best physical device's name
  std::string deviceType;    // "discrete", "integrated", "virtual", ...
};

struct SystemInfo {
  std::string os;            // "Windows 7 6.1.7601 x64" or the uname line
  std::string cpu;           // the processor brand string
  unsigned logicalCpus = 0;
  uint64_t memoryBytes = 0;
  std::vector<std::string> gpus;
  VulkanInfo vulkan;
};

// Probes the machine. Safe to call before SDL/Vulkan is initialised.
SystemInfo Probe();

// One line per fact, without a prefix. main.cpp prints them with "[sys] ".
std::vector<std::string> DescribeLines(const SystemInfo& info);

// The version as it appears in a report ("1.1.70"); 0.0.0 when absent.
std::string VersionString(unsigned major, unsigned minor, unsigned patch = 0);

}  // namespace xs::sys
