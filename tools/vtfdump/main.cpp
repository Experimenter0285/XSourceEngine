// vtfdump: decode one VTF from a Half-Life 2 VPK to a PPM image (dev tool).
// Usage: vtfdump <hl2 dir with *_dir.vpk> <vtf path in VPK> <out.ppm> [mip]
// Example: vtfdump "/path/to/hl2" materials/brick/brickwall014b.vtf out.ppm
// The output is game content: write it outside the repository.
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "xsource/vpk.hpp"
#include "xsource/vtf.hpp"

int main(int argc, char** argv) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: vtfdump <hl2 dir> <vtf path> <out.ppm> [mip]\n");
    return 2;
  }
  const std::string hl2 = argv[1];
  const std::string vtfPath = argv[2];
  const std::string outPath = argv[3];
  const int mip = argc > 4 ? std::atoi(argv[4]) : 0;

  // textures live in hl2_textures_dir.vpk; fall back to misc for other content
  xs::vpk::Archive textures;
  std::string err;
  if (!textures.Open(hl2 + "/hl2_textures_dir.vpk", &err)) {
    std::fprintf(stderr, "cannot open textures VPK: %s\n", err.c_str());
    return 1;
  }
  std::vector<uint8_t> data;
  if (!textures.Read(vtfPath, data, &err)) {
    std::fprintf(stderr, "cannot read %s: %s\n", vtfPath.c_str(), err.c_str());
    return 1;
  }

  xs::vtf::Info info;
  if (!xs::vtf::ParseHeader(data.data(), data.size(), info, &err)) {
    std::fprintf(stderr, "header: %s\n", err.c_str());
    return 1;
  }
  xs::ImageRgba img;
  if (!xs::vtf::DecodeHighResMip(data.data(), data.size(), info, mip, 0, 0, img, &err)) {
    std::fprintf(stderr, "decode: %s\n", err.c_str());
    return 1;
  }

  std::FILE* f = std::fopen(outPath.c_str(), "wb");
  if (!f) {
    std::fprintf(stderr, "cannot write %s\n", outPath.c_str());
    return 1;
  }
  std::fprintf(f, "P6\n%d %d\n255\n", img.w, img.h);
  for (int32_t i = 0; i < img.w * img.h; i++) {
    const uint8_t* p = img.pixels.data() + 4 * (size_t)i;
    std::fwrite(p, 1, 3, f);  // RGB; alpha is reported separately below
  }
  std::fclose(f);
  std::printf("%s: %dx%d mip %d, format %d, alpha %s -> %s\n", vtfPath.c_str(), img.w,
              img.h, mip, (int)info.highFormat,
              img.hasTransparency ? "present" : "opaque", outPath.c_str());
  return 0;
}
