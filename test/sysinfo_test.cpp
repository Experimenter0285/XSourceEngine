// xsource: the system analyzer reports plausible facts and never crashes when
// Vulkan is absent. The probe is also the API-choice input, so this test keeps
// a machine without a Vulkan loader on the normal path.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/sysinfo.hpp"

#include <cstdio>
#include <string>

int main() {
  const xs::sys::SystemInfo info = xs::sys::Probe();
  const auto lines = xs::sys::DescribeLines(info);
  if (info.os.empty()) {
    std::fprintf(stderr, "sysinfo: empty OS name\n");
    return 1;
  }
  if (info.logicalCpus == 0) {
    std::fprintf(stderr, "sysinfo: no logical CPUs\n");
    return 2;
  }
  if (lines.size() < 4) {
    std::fprintf(stderr, "sysinfo: short report (%zu lines)\n", lines.size());
    return 3;
  }
  if (xs::sys::VersionString(1, 1, 70) != "1.1.70") {
    std::fprintf(stderr, "sysinfo: bad version formatting\n");
    return 4;
  }
  if (info.vulkan.available) {
    if (info.vulkan.loaderMajor < 1 ||
        (info.vulkan.loaderMajor == 1 && info.vulkan.loaderMinor < 1)) {
      std::fprintf(stderr, "sysinfo: Vulkan marked available below 1.1\n");
      return 5;
    }
    if (info.vulkan.deviceName.empty()) {
      std::fprintf(stderr, "sysinfo: Vulkan device has no name\n");
      return 6;
    }
  }
  for (const std::string& line : lines) std::printf("[sys] %s\n", line.c_str());
  return 0;
}
