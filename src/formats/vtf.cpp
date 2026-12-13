// xsource: VTF header parsing and mip layout (P4 stage 1). SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/vtf.hpp"

#include <cstring>

#include "xsource/io.hpp"

namespace xs::vtf {

int BytesPerUnit(Format f) {
  switch (f) {
    case Format::DXT1:
    case Format::DXT1_ONEBITALPHA:
      return 8;
    case Format::DXT3:
    case Format::DXT5:
      return 16;
    case Format::RGBA8888:
    case Format::ABGR8888:
    case Format::ARGB8888:
    case Format::BGRA8888:
    case Format::BGRX8888:
    case Format::UVWQ8888:
    case Format::UVLX8888:
      return 4;
    case Format::RGB888:
    case Format::BGR888:
    case Format::RGB888_BLUESCREEN:
    case Format::BGR888_BLUESCREEN:
      return 3;
    case Format::RGB565:
    case Format::IA88:
    case Format::BGR565:
    case Format::BGRX5551:
    case Format::BGRA4444:
    case Format::BGRA5551:
    case Format::UV88:
      return 2;
    case Format::I8:
    case Format::P8:  // palette data is not decoded here (stage 1)
    case Format::A8:
      return 1;
    case Format::RGBA16161616F:
    case Format::RGBA16161616:
      return 8;
    case Format::None:
      return 0;
  }
  return 0;
}

bool IsBlockCompressed(Format f) {
  return f == Format::DXT1 || f == Format::DXT1_ONEBITALPHA || f == Format::DXT3 ||
         f == Format::DXT5;
}

size_t MipBytes(Format f, int w, int h) {
  if (w < 1 || h < 1) return 0;
  const size_t unit = (size_t)BytesPerUnit(f);
  if (unit == 0) return 0;
  if (IsBlockCompressed(f)) {
    size_t bw = ((size_t)w + 3) / 4, bh = ((size_t)h + 3) / 4;
    return bw * bh * unit;
  }
  return (size_t)w * (size_t)h * unit;
}

int MipDim(int dim, int level) {
  int v = dim >> level;
  return v < 1 ? 1 : v;
}

bool ParseHeader(const uint8_t* d, size_t size, Info& o, std::string* err) {
  auto fail = [&](const char* msg) {
    if (err) *err = msg;
    return false;
  };
  if (size < 64) return fail("blob smaller than the 64-byte VTF header");
  if (std::memcmp(d, "VTF", 3) != 0 || d[3] != 0) return fail("missing VTF signature");

  o = Info{};
  o.versionMajor = io::u32at(d + 4);
  o.versionMinor = io::u32at(d + 8);
  if (o.versionMajor != 7 || o.versionMinor > 5) return fail("unsupported VTF version");
  // 7.2+ headers are 80 bytes: depth (offset 63) and resource count (68) live there
  if (o.versionMinor >= 2 && size < 80) return fail("7.2+ header needs 80 bytes");

  o.headerSize = io::u32at(d + 12);
  o.width = io::u16at(d + 16);
  o.height = io::u16at(d + 18);
  o.flags = io::u32at(d + 20);
  o.frames = io::u16at(d + 24);
  o.firstFrame = io::u16at(d + 26);
  o.bumpScale = io::f32at(d + 48);
  o.highFormat = (Format)io::s32at(d + 52);
  o.mipCount = d[56];
  o.lowFormat = (Format)io::s32at(d + 57);
  o.lowWidth = d[61];
  o.lowHeight = d[62];
  o.depth = o.versionMinor >= 2 ? io::u16at(d + 63) : 1;
  o.numResources = o.versionMinor >= 3 ? io::u32at(d + 68) : 0;

  const uint32_t minHeader = o.versionMinor >= 2 ? 80 : 64;
  if (o.headerSize < minHeader || o.headerSize > size) return fail("bad header size");
  if (o.width < 1 || o.height < 1) return fail("zero image dimension");
  if (o.frames < 1) return fail("no frames");
  if (o.depth < 1) return fail("zero depth");
  if (o.mipCount < 1) return fail("no mip levels");
  if (MipBytes(o.highFormat, 1, 1) == 0) return fail("unsupported high-res format");

  // 7.3+: the resource table starts at byte 80 and headerSize covers it. Each
  // entry is 8 bytes: 3-byte tag, flags, u32 file offset. Tag 01 00 00 = low-res
  // image, tag 30 00 00 = high-res image. Without resources (7.0-7.2, or a 7.3
  // file with none) the data follows headerSize sequentially.
  bool haveLowRes = false, haveHighRes = false;
  size_t lowResOffset = 0, highResOffset = 0;
  if (o.versionMinor >= 3 && o.numResources > 0) {
    if (80 + (size_t)o.numResources * 8 > size) return fail("resource table truncated");
    for (uint32_t i = 0; i < o.numResources; i++) {
      const uint8_t* e = d + 80 + (size_t)i * 8;
      const uint32_t target = io::u32at(e + 4);
      if (e[0] == 0x01 && e[1] == 0 && e[2] == 0) {
        haveLowRes = true;
        lowResOffset = target;
      } else if (e[0] == 0x30 && e[1] == 0 && e[2] == 0) {
        haveHighRes = true;
        highResOffset = target;
      }
    }
  }

  size_t off = o.headerSize;
  if (o.lowFormat != Format::None && o.lowWidth > 0 && o.lowHeight > 0) {
    o.lowBytes = MipBytes(o.lowFormat, o.lowWidth, o.lowHeight);
    if (o.lowBytes == 0) return fail("unsupported low-res format");
    if (haveLowRes) {
      o.lowOffset = lowResOffset;
    } else {
      o.lowOffset = off;
      off += o.lowBytes;
    }
  }
  o.highBase = haveHighRes ? highResOffset : off;
  if (o.highBase > size) return fail("high-res data offset beyond end of file");

  auto totalFor = [&](int faces) {
    size_t t = o.highBase;
    for (int level = 0; level < o.mipCount; level++) {
      int w = MipDim(o.width, level), h = MipDim(o.height, level), dz = MipDim(o.depth, level);
      t += MipBytes(o.highFormat, w, h) * (size_t)o.frames * (size_t)faces * (size_t)dz;
    }
    return t;
  };
  // cube maps: six faces, or seven when a sphere-map face is appended. Both
  // occur in shipped Half-Life 2 content (21 of 23 environment maps have seven),
  // so the file size decides; the other count is used only when neither fits.
  o.faces = 1;
  if (o.flags & kFlagEnvMap) {
    const size_t t6 = totalFor(6), t7 = totalFor(7);
    if (size == t6) o.faces = 6;
    else if (size == t7) o.faces = 7;
    else o.faces = size >= t7 ? 7 : 6;
  }
  const size_t total = totalFor(o.faces);
  if (total > size) return fail("file truncated: image data incomplete");
  o.totalSize = total;
  return true;
}

bool HighResSliceOffset(const Info& info, int level, int frame, int face, int slice,
                        size_t& offset, size_t& bytes) {
  if (level < 0 || level >= info.mipCount) return false;
  if (frame < 0 || frame >= info.frames) return false;
  if (face < 0 || face >= info.faces) return false;
  int dz = MipDim(info.depth, level);
  if (slice < 0 || slice >= dz) return false;

  // smallest mip first: skip every larger-index level that comes before us
  size_t off = info.highBase;
  for (int l = info.mipCount - 1; l > level; l--) {
    size_t lb = MipBytes(info.highFormat, MipDim(info.width, l), MipDim(info.height, l));
    off += lb * (size_t)info.frames * (size_t)info.faces * (size_t)MipDim(info.depth, l);
  }
  bytes = MipBytes(info.highFormat, MipDim(info.width, level), MipDim(info.height, level));
  size_t index = ((size_t)frame * (size_t)info.faces + (size_t)face) * (size_t)dz + (size_t)slice;
  offset = off + index * bytes;
  return true;
}

}  // namespace xs::vtf
