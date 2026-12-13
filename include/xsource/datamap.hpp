// xsource: Source-style datamap/field serialization core.
//
// A datamap names the fields of an object, along with their type and byte
// offset. Save/restore converts those fields to the typed blocks used by the
// JSAV/VALV container. This is the engine-side piece that entities use; the
// container syntax itself is in apps/xs_demo/source_sav.hpp.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "xsource/math.hpp"

namespace xs::datamap {

inline uint32_t ReadLE32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}
inline uint64_t ReadLE64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; i++) v |= ((uint64_t)p[i]) << (i * 8);
  return v;
}
inline void WriteLE64(std::vector<uint8_t>& out, uint64_t v) {
  for (int i = 0; i < 8; i++) out.push_back((uint8_t)((v >> (i * 8)) & 0xFF));
}
inline double BitsToDouble(uint64_t v) {
  double d = 0.0;
  std::memcpy(&d, &v, sizeof(d));
  return d;
}
inline uint64_t DoubleToBits(double d) {
  uint64_t v = 0;
  std::memcpy(&v, &d, sizeof(v));
  return v;
}
inline float BitsToFloat(uint32_t v) {
  float f = 0.f;
  std::memcpy(&f, &v, sizeof(f));
  return f;
}
inline uint32_t FloatToBits(float f) {
  uint32_t v = 0;
  std::memcpy(&v, &f, sizeof(v));
  return v;
}

struct Field {
  std::string name;
  std::vector<uint8_t> data;
};

struct FieldBlock {
  std::string blockName = "Block";
  std::vector<Field> fields;

  const Field* Find(const std::string& name) const {
    for (const Field& f : fields)
      if (f.name == name) return &f;
    return nullptr;
  }
  Field* Find(const std::string& name) {
    for (Field& f : fields)
      if (f.name == name) return &f;
    return nullptr;
  }
  int Int(const std::string& name, int def = 0) const {
    const Field* f = Find(name);
    return f && f->data.size() >= 4 ? (int)ReadLE32(f->data.data()) : def;
  }
  float Float(const std::string& name, float def = 0.f) const {
    const Field* f = Find(name);
    return f && f->data.size() >= 4 ? BitsToFloat(ReadLE32(f->data.data())) : def;
  }
  double Double(const std::string& name, double def = 0.0) const {
    const Field* f = Find(name);
    return f && f->data.size() >= 8 ? BitsToDouble(ReadLE64(f->data.data())) : def;
  }
  bool Bool(const std::string& name, bool def = false) const {
    const Field* f = Find(name);
    return f && !f->data.empty() ? f->data[0] != 0 : def;
  }
  std::string String(const std::string& name, const std::string& def = {}) const {
    const Field* f = Find(name);
    if (!f) return def;
    const char* p = reinterpret_cast<const char*>(f->data.data());
    size_t n = 0;
    while (n < f->data.size() && p[n]) n++;
    return std::string(p, n);
  }
  Vec3 Vector(const std::string& name, const Vec3& def = {}) const {
    const Field* f = Find(name);
    if (!f || f->data.size() < 12) return def;
    return Vec3(BitsToFloat(ReadLE32(f->data.data())),
                BitsToFloat(ReadLE32(f->data.data() + 4)),
                BitsToFloat(ReadLE32(f->data.data() + 8)));
  }
  void SetInt(const std::string& name, int v) {
    Field* f = Find(name);
    if (!f) {
      fields.push_back({name, {}});
      f = &fields.back();
    }
    f->data.resize(4);
    const uint32_t u = (uint32_t)v;
    f->data[0] = (uint8_t)u;
    f->data[1] = (uint8_t)(u >> 8);
    f->data[2] = (uint8_t)(u >> 16);
    f->data[3] = (uint8_t)(u >> 24);
  }
  void SetFloat(const std::string& name, float v) { SetInt(name, (int)FloatToBits(v)); }
  void SetDouble(const std::string& name, double v) {
    Field* f = Find(name);
    if (!f) {
      fields.push_back({name, {}});
      f = &fields.back();
    }
    f->data.clear();
    WriteLE64(f->data, DoubleToBits(v));
  }
  void SetBool(const std::string& name, bool v) {
    Field* f = Find(name);
    if (!f) {
      fields.push_back({name, {}});
      f = &fields.back();
    }
    f->data.assign(1, v ? 1 : 0);
  }
  void SetString(const std::string& name, const std::string& v) {
    Field* f = Find(name);
    if (!f) {
      fields.push_back({name, {}});
      f = &fields.back();
    }
    f->data.assign(v.begin(), v.end());
    f->data.push_back(0);
  }
  void SetVector(const std::string& name, const Vec3& v) {
    Field* f = Find(name);
    if (!f) {
      fields.push_back({name, {}});
      f = &fields.back();
    }
    f->data.resize(12);
    const uint32_t bits[3] = {FloatToBits(v.x), FloatToBits(v.y), FloatToBits(v.z)};
    std::memcpy(f->data.data(), bits, sizeof(bits));
  }
  void AddRaw(const std::string& name, const std::vector<uint8_t>& data) {
    fields.push_back({name, data});
  }
};

// The subset of Source field types the engine entities currently use.
enum class Type { Int, Float, Double, Bool, String, Vector, EntityIndex };

struct FieldDesc {
  std::string name;
  Type type = Type::Int;
  size_t offset = 0;
  int count = 1;  // 1 for now; arrays are the next extension
};

// A named field table for one C++ object. Offsets are from the object base.
class DataMap {
 public:
  void Int(const std::string& name, size_t offset) { Add({name, Type::Int, offset, 1}); }
  void Float(const std::string& name, size_t offset) { Add({name, Type::Float, offset, 1}); }
  void Double(const std::string& name, size_t offset) { Add({name, Type::Double, offset, 1}); }
  void Bool(const std::string& name, size_t offset) { Add({name, Type::Bool, offset, 1}); }
  void String(const std::string& name, size_t offset) { Add({name, Type::String, offset, 1}); }
  void Vector(const std::string& name, size_t offset) { Add({name, Type::Vector, offset, 1}); }
  void Entity(const std::string& name, size_t offset) { Add({name, Type::EntityIndex, offset, 1}); }

  const std::vector<FieldDesc>& Fields() const { return fields_; }

  // Write every field of `object` into a Source field block.
  bool Save(const void* object, FieldBlock& out) const {
    out.fields.clear();
    const char* base = static_cast<const char*>(object);
    for (const FieldDesc& d : fields_) {
      if (d.count != 1) return false;  // arrays are not implemented yet
      const char* p = base + d.offset;
      switch (d.type) {
        case Type::Int:
        case Type::EntityIndex: {
          int v = 0;
          std::memcpy(&v, p, sizeof(v));
          out.SetInt(d.name, v);
          break;
        }
        case Type::Float: {
          float v = 0.f;
          std::memcpy(&v, p, sizeof(v));
          out.SetFloat(d.name, v);
          break;
        }
        case Type::Double: {
          double v = 0.0;
          std::memcpy(&v, p, sizeof(v));
          out.SetDouble(d.name, v);
          break;
        }
        case Type::Bool: {
          bool v = false;
          std::memcpy(&v, p, sizeof(v));
          out.SetBool(d.name, v);
          break;
        }
        case Type::String: {
          out.SetString(d.name, *reinterpret_cast<const std::string*>(p));
          break;
        }
        case Type::Vector: {
          out.SetVector(d.name, *reinterpret_cast<const Vec3*>(p));
          break;
        }
      }
    }
    return true;
  }

  // Restore the fields that exist in the block; missing fields keep their
  // current value (Source's ReadFields behaviour for absent fields).
  bool Load(void* object, const FieldBlock& in) const {
    char* base = static_cast<char*>(object);
    for (const FieldDesc& d : fields_) {
      if (d.count != 1) return false;
      const Field* f = in.Find(d.name);
      if (!f) continue;
      char* p = base + d.offset;
      switch (d.type) {
        case Type::Int:
        case Type::EntityIndex: {
          if (f->data.size() < 4) return false;
          int v = (int)ReadLE32(f->data.data());
          std::memcpy(p, &v, sizeof(v));
          break;
        }
        case Type::Float: {
          if (f->data.size() < 4) return false;
          float v = BitsToFloat(ReadLE32(f->data.data()));
          std::memcpy(p, &v, sizeof(v));
          break;
        }
        case Type::Double: {
          if (f->data.size() < 8) return false;
          double v = BitsToDouble(ReadLE64(f->data.data()));
          std::memcpy(p, &v, sizeof(v));
          break;
        }
        case Type::Bool: {
          if (f->data.empty()) return false;
          bool v = f->data[0] != 0;
          std::memcpy(p, &v, sizeof(v));
          break;
        }
        case Type::String: {
          *reinterpret_cast<std::string*>(p) = in.String(d.name);
          break;
        }
        case Type::Vector: {
          if (f->data.size() < 12) return false;
          *reinterpret_cast<Vec3*>(p) = in.Vector(d.name);
          break;
        }
      }
    }
    return true;
  }

 private:
  void Add(FieldDesc d) { fields_.push_back(std::move(d)); }
  std::vector<FieldDesc> fields_;
};

}  // namespace xs::datamap
