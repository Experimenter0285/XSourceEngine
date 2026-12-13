// xsource: Source save-game container and typed save/restore records.
//
// The layout is the one Source writes (engine/host_saverestore.cpp):
//   .sav     : JSAV, version, data size, token count/size, token table,
//              game header/global data, directory of *.HL1/*.HL2/*.HL3
//   *.HL1    : VALV, version, SaveFileSectionsInfo (symbols, headers, data),
//              symbol table, ETABLE field blocks, save-data field blocks
//
// This file is a clean-room implementation from the format facts. It does not
// contain Valve code. A FieldBlock is Source's CSave::WriteFields shape:
// an int32 field count followed by {u16 size, u16 symbol} records.
// SPDX-License-Identifier: MIT OR Apache-2.0.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "xsource/datamap.hpp"
#include "xsource/math.hpp"

namespace xs::demo::sav {

constexpr uint32_t kSaveVersion = 0x73;
constexpr uint32_t kValveMagic = 0x564C4156u;  // "VALV" little endian
constexpr uint32_t kJsavMagic = 0x5641534Au;   // "JSAV" little endian

inline uint16_t ReadLE16(const uint8_t* p) {
  return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
inline uint32_t ReadLE32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}
inline void WriteLE16(std::vector<uint8_t>& out, uint16_t v) {
  out.push_back((uint8_t)(v & 0xFF));
  out.push_back((uint8_t)(v >> 8));
}
inline void WriteLE32(std::vector<uint8_t>& out, uint32_t v) {
  for (int i = 0; i < 4; i++) out.push_back((uint8_t)((v >> (i * 8)) & 0xFF));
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

// bounds-checked little-endian reader
class Reader {
 public:
  Reader() = default;
  Reader(const uint8_t* data, size_t size) : data_(data), size_(size) {}
  explicit Reader(const std::vector<uint8_t>& b) : Reader(b.data(), b.size()) {}

  bool ok() const { return ok_; }
  size_t Tell() const { return pos_; }
  size_t Remaining() const { return pos_ <= size_ ? size_ - pos_ : 0; }
  bool Seek(size_t p) {
    if (p > size_) return Fail();
    pos_ = p;
    return true;
  }
  bool Skip(size_t n) {
    if (n > Remaining()) return Fail();
    pos_ += n;
    return true;
  }
  bool U8(uint8_t& v) {
    if (Remaining() < 1) return Fail();
    v = data_[pos_++];
    return true;
  }
  bool U16(uint16_t& v) {
    if (Remaining() < 2) return Fail();
    v = ReadLE16(data_ + pos_);
    pos_ += 2;
    return true;
  }
  bool U32(uint32_t& v) {
    if (Remaining() < 4) return Fail();
    v = ReadLE32(data_ + pos_);
    pos_ += 4;
    return true;
  }
  bool I32(int32_t& v) {
    uint32_t u = 0;
    if (!U32(u)) return false;
    v = (int32_t)u;
    return true;
  }
  bool F32(float& v) {
    uint32_t u = 0;
    if (!U32(u)) return false;
    v = BitsToFloat(u);
    return true;
  }
  bool Bytes(void* dst, size_t n) {
    if (n > Remaining()) return Fail();
    if (n) std::memcpy(dst, data_ + pos_, n);
    pos_ += n;
    return true;
  }
  bool Vector(std::vector<uint8_t>& out, size_t n) {
    if (n > Remaining()) return Fail();
    out.assign(data_ + pos_, data_ + pos_ + n);
    pos_ += n;
    return true;
  }
  bool CString(std::string& out) {
    out.clear();
    while (pos_ < size_) {
      const uint8_t c = data_[pos_++];
      if (c == 0) return true;
      out.push_back((char)c);
    }
    return Fail();
  }
  bool FixedString(std::string& out, size_t n) {
    if (n > Remaining()) return Fail();
    const char* p = reinterpret_cast<const char*>(data_ + pos_);
    size_t len = 0;
    while (len < n && p[len]) len++;
    out.assign(p, len);
    pos_ += n;
    return true;
  }
  const uint8_t* Data() const { return data_; }
  size_t Size() const { return size_; }

 private:
  bool Fail() {
    ok_ = false;
    return false;
  }
  const uint8_t* data_ = nullptr;
  size_t size_ = 0;
  size_t pos_ = 0;
  bool ok_ = true;
};

// little-endian writer
class Writer {
 public:
  void U8(uint8_t v) { bytes_.push_back(v); }
  void U16(uint16_t v) { WriteLE16(bytes_, v); }
  void U32(uint32_t v) { WriteLE32(bytes_, v); }
  void I32(int32_t v) { U32((uint32_t)v); }
  void F32(float v) { U32(FloatToBits(v)); }
  void Bytes(const void* p, size_t n) {
    const uint8_t* b = (const uint8_t*)p;
    bytes_.insert(bytes_.end(), b, b + n);
  }
  void CString(const std::string& s) {
    Bytes(s.data(), s.size());
    U8(0);
  }
  void FixedString(const std::string& s, size_t n) {
    const size_t copy = std::min(n, s.size());
    Bytes(s.data(), copy);
    for (size_t i = copy; i < n; i++) U8(0);
  }
  size_t Tell() const { return bytes_.size(); }
  void PatchU32(size_t at, uint32_t v) {
    if (at + 4 > bytes_.size()) return;
    bytes_[at] = (uint8_t)v;
    bytes_[at + 1] = (uint8_t)(v >> 8);
    bytes_[at + 2] = (uint8_t)(v >> 16);
    bytes_[at + 3] = (uint8_t)(v >> 24);
  }
  std::vector<uint8_t>& Data() { return bytes_; }
  const std::vector<uint8_t>& Data() const { return bytes_; }

 private:
  std::vector<uint8_t> bytes_;
};

class TokenTable {
 public:
  int Add(const std::string& s) {
    auto it = index_.find(s);
    if (it != index_.end()) return it->second;
    const int id = (int)tokens_.size();
    tokens_.push_back(s);
    index_.emplace(s, id);
    return id;
  }
  // Parsing keeps every positional entry: Source's token table has empty
  // slots, and a field's u16 symbol is an index into that table, not a
  // deduplicated name map.
  int Append(const std::string& s) {
    const int id = (int)tokens_.size();
    tokens_.push_back(s);
    index_.emplace(s, id);  // the first occurrence wins for writer lookups
    return id;
  }
  int Find(const std::string& s) const {
    auto it = index_.find(s);
    return it == index_.end() ? -1 : it->second;
  }
  const std::string& Get(int id) const {
    static const std::string empty;
    return id >= 0 && (size_t)id < tokens_.size() ? tokens_[(size_t)id] : empty;
  }
  size_t Size() const { return tokens_.size(); }
  const std::vector<std::string>& All() const { return tokens_; }

 private:
  std::vector<std::string> tokens_;
  std::unordered_map<std::string, int> index_;
};

using SaveField = xs::datamap::Field;
using FieldBlock = xs::datamap::FieldBlock;

struct GameHeader {
  std::string mapName;
  std::string comment;
  std::string originMapName;
  std::string landmark;
  int mapCount = 0;
  int skillLevel = 0;
  int buildNumber = 0;
  float time = 0.f;
};

struct EntityTableEntry {
  int id = -1;
  int edictindex = -1;
  int saveentityindex = -1;
  int restoreentityindex = -1;
  int location = 0;
  int size = 0;
  int flags = 0;
  std::string classname;
  std::string globalname;
  std::string modelname;
  Vec3 landmark;
};

struct SourceEntity {
  EntityTableEntry table;
  FieldBlock data;
};

struct SourceSaveGame {
  GameHeader header;
  FieldBlock globals;
  std::vector<SourceEntity> entities;
  size_t tableEntries = 0;  // including empty ETABLE slots (real saves use 4095)
  bool fromSourceFile = false;
};

inline FieldBlock HeaderBlock(const GameHeader& h) {
  FieldBlock b;
  b.blockName = "GameHeader";
  b.SetString("mapName", h.mapName);
  b.SetString("comment", h.comment);
  b.SetString("originMapName", h.originMapName);
  b.SetString("landmark", h.landmark);
  b.SetInt("mapCount", h.mapCount);
  b.SetInt("skillLevel", h.skillLevel);
  b.SetInt("buildNumber", h.buildNumber);
  b.SetFloat("time", h.time);
  return b;
}

inline GameHeader HeaderFromBlock(const FieldBlock& b) {
  GameHeader h;
  h.mapName = b.String("mapName");
  h.comment = b.String("comment");
  h.originMapName = b.String("originMapName");
  h.landmark = b.String("landmark");
  h.mapCount = b.Int("mapCount");
  h.skillLevel = b.Int("skillLevel");
  h.buildNumber = b.Int("buildNumber");
  h.time = b.Float("time");
  return h;
}

inline void AddBlockTokens(TokenTable& t, const FieldBlock& b) {
  t.Add(b.blockName);
  for (const SaveField& f : b.fields) t.Add(f.name);
}

// CSave::WriteFields writes {u16 4, u16 symbol(blockName), u32 fieldCount}
// followed by the field records. The blockName record is rewritten with the
// final count after the fields are written.
inline bool WriteBlock(Writer& w, const FieldBlock& b, TokenTable& t, std::string* err) {
  const int blockSym = t.Add(b.blockName);
  if (blockSym < 0 || blockSym > 0xFFFF) {
    if (err) *err = "block symbol overflow";
    return false;
  }
  w.U16(4);
  w.U16((uint16_t)blockSym);
  const size_t count = w.Tell();
  w.U32(0);
  uint32_t n = 0;
  for (const SaveField& f : b.fields) {
    if (f.data.size() > 0xFFFF) {
      if (err) *err = "field too large: " + f.name;
      return false;
    }
    const int sym = t.Add(f.name);
    if (sym < 0 || sym > 0xFFFF) {
      if (err) *err = "symbol table overflow";
      return false;
    }
    w.U16((uint16_t)f.data.size());
    w.U16((uint16_t)sym);
    w.Bytes(f.data.data(), f.data.size());
    n++;
  }
  w.PatchU32(count, n);
  return true;
}

inline bool ReadBlock(Reader& r, const TokenTable& t, FieldBlock& out, std::string* err) {
  uint16_t headerSize = 0, blockSym = 0;
  if (!r.U16(headerSize) || !r.U16(blockSym)) {
    if (err) *err = "truncated block header";
    return false;
  }
  if (headerSize != 4 || (size_t)blockSym >= t.Size()) {
    if (err) *err = "invalid block header";
    return false;
  }
  out.blockName = t.Get(blockSym);
  int32_t count = 0;
  if (!r.I32(count)) {
    if (err) *err = "truncated field count";
    return false;
  }
  if (count < 0 || count > 1000000) {
    if (err) *err = "invalid field count";
    return false;
  }
  out.fields.clear();
  out.fields.reserve((size_t)count);
  for (int32_t i = 0; i < count; i++) {
    uint16_t size = 0, sym = 0;
    if (!r.U16(size) || !r.U16(sym)) {
      if (err) *err = "truncated field record";
      return false;
    }
    if ((size_t)sym >= t.Size()) {
      if (err) *err = "field symbol out of range";
      return false;
    }
    SaveField f;
    f.name = t.Get(sym);
    if (!r.Vector(f.data, size)) {
      if (err) *err = "truncated field data: " + f.name;
      return false;
    }
    out.fields.push_back(std::move(f));
  }
  return true;
}

inline FieldBlock EntityTableBlock(const EntityTableEntry& e) {
  FieldBlock b;
  b.blockName = "ETABLE";
  b.SetInt("id", e.id);
  b.SetInt("edictindex", e.edictindex);
  b.SetInt("saveentityindex", e.saveentityindex);
  b.SetInt("restoreentityindex", e.restoreentityindex);
  b.SetInt("location", e.location);
  b.SetInt("size", e.size);
  b.SetInt("flags", e.flags);
  b.SetString("classname", e.classname);
  b.SetString("globalname", e.globalname);
  b.SetVector("landmarkModelSpace", e.landmark);
  b.SetString("modelname", e.modelname);
  return b;
}

inline EntityTableEntry EntityTableFromBlock(const FieldBlock& b) {
  EntityTableEntry e;
  e.id = b.Int("id", -1);
  e.edictindex = b.Int("edictindex", -1);
  e.saveentityindex = b.Int("saveentityindex", -1);
  e.restoreentityindex = b.Int("restoreentityindex", -1);
  e.location = b.Int("location");
  e.size = b.Int("size");
  e.flags = b.Int("flags");
  e.classname = b.String("classname");
  e.globalname = b.String("globalname");
  e.modelname = b.String("modelname");
  e.landmark = b.Vector("landmarkModelSpace");
  return e;
}

inline bool ParseTokenTable(Reader& r, size_t count, TokenTable& t, std::string* err) {
  for (size_t i = 0; i < count; i++) {
    std::string s;
    if (!r.CString(s)) {
      if (err) *err = "truncated token table";
      return false;
    }
    t.Append(s);
  }
  return true;
}

inline std::vector<uint8_t> TokenBytes(const TokenTable& t) {
  Writer w;
  for (const std::string& s : t.All()) w.CString(s);
  return w.Data();
}

// Serialize a synthetic save in the real JSAV/VALV shape.
inline bool WriteSaveGame(const SourceSaveGame& save, std::vector<uint8_t>& out,
                          std::string* err = nullptr) {
  out.clear();
  TokenTable tokens;
  const FieldBlock headerBlock = HeaderBlock(save.header);
  AddBlockTokens(tokens, headerBlock);
  AddBlockTokens(tokens, save.globals);

  // Entity data first: its offsets become the ETABLE location/size fields.
  Writer data;
  FieldBlock global = save.globals;
  if (global.blockName == "Block") global.blockName = "GlobalState";
  AddBlockTokens(tokens, global);
  if (!WriteBlock(data, global, tokens, err)) return false;
  std::vector<EntityTableEntry> table;
  table.reserve(save.entities.size());
  for (const SourceEntity& ent : save.entities) {
    EntityTableEntry e = ent.table;
    e.location = (int)data.Tell();
    FieldBlock entityData = ent.data;
    if (entityData.blockName == "Block") entityData.blockName = "Entity";
    AddBlockTokens(tokens, entityData);
    const size_t before = data.Tell();
    if (!WriteBlock(data, entityData, tokens, err)) return false;
    e.size = (int)(data.Tell() - before);
    if (e.classname.empty()) e.classname = ent.table.classname;
    table.push_back(std::move(e));
  }

  Writer headers;
  for (const EntityTableEntry& e : table) {
    const FieldBlock b = EntityTableBlock(e);
    AddBlockTokens(tokens, b);
    if (!WriteBlock(headers, b, tokens, err)) return false;
  }

  Writer symbols;
  for (const std::string& s : tokens.All()) symbols.CString(s);
  const std::vector<uint8_t> symbolsBytes = symbols.Data();

  Writer valve;
  valve.U32(kValveMagic);
  valve.U32(kSaveVersion);
  valve.U32((uint32_t)symbolsBytes.size());
  valve.U32((uint32_t)tokens.Size());
  valve.U32((uint32_t)headers.Tell());
  valve.U32((uint32_t)data.Tell());
  valve.Bytes(symbolsBytes.data(), symbolsBytes.size());
  valve.Bytes(headers.Data().data(), headers.Tell());
  valve.Bytes(data.Data().data(), data.Tell());

  Writer outerData;
  if (!WriteBlock(outerData, headerBlock, tokens, err)) return false;
  if (!WriteBlock(outerData, global, tokens, err)) return false;

  // outer token table is written before data in Source
  Writer outerTokens;
  for (const std::string& s : tokens.All()) outerTokens.CString(s);
  const std::vector<uint8_t> outerTokenBytes = outerTokens.Data();

  Writer w;
  w.U32(kJsavMagic);
  w.U32(kSaveVersion);
  w.U32((uint32_t)outerData.Tell());
  w.U32((uint32_t)tokens.Size());
  w.U32((uint32_t)outerTokenBytes.size());
  w.Bytes(outerTokenBytes.data(), outerTokenBytes.size());
  w.Bytes(outerData.Data().data(), outerData.Tell());
  w.U32(1);  // directory file count
  const std::string name = (save.header.mapName.empty() ? std::string("save") : save.header.mapName) + ".HL1";
  w.FixedString(name, 260);
  w.U32((uint32_t)valve.Tell());
  w.Bytes(valve.Data().data(), valve.Tell());
  out = std::move(w.Data());
  return true;
}

inline bool ParseValvePayload(const std::vector<uint8_t>& payload, SourceSaveGame& save,
                              std::string* err) {
  Reader r(payload);
  uint32_t magic = 0, version = 0, symbolBytes = 0, symbolCount = 0, headerBytes = 0,
           dataBytes = 0;
  if (!r.U32(magic) || magic != kValveMagic) {
    if (err) *err = "invalid VALV magic";
    return false;
  }
  if (!r.U32(version) || version != kSaveVersion) {
    if (err) *err = "invalid VALV version";
    return false;
  }
  if (!r.U32(symbolBytes) || !r.U32(symbolCount) || !r.U32(headerBytes) || !r.U32(dataBytes)) {
    if (err) *err = "truncated VALV header";
    return false;
  }
  if ((uint64_t)r.Tell() + symbolBytes + headerBytes + dataBytes > payload.size()) {
    if (err) *err = "VALV section sizes exceed payload";
    return false;
  }
  // symbols
  std::vector<uint8_t> symData, headerData, data;
  if (!r.Vector(symData, symbolBytes)) return false;
  Reader sr(symData);
  TokenTable tokens;
  if (!ParseTokenTable(sr, symbolCount, tokens, err)) return false;
  if (!r.Vector(headerData, headerBytes)) return false;
  if (!r.Vector(data, dataBytes)) return false;

  // ETABLE lives inside the data-headers section after the SaveRestoreBlockSet
  // header table. Find the first ETABLE block header (u16 size=4, u16 symbol),
  // then consume consecutive ETABLE blocks. Real saves have 4095 slots,
  // including empty ones; synthetic saves contain only their entities.
  const int etableSym = tokens.Find("ETABLE");
  size_t etableAt = (size_t)-1;
  if (etableSym >= 0) {
    for (size_t i = 0; i + 4 <= headerData.size(); i++) {
      if (ReadLE16(headerData.data() + i) == 4 &&
          ReadLE16(headerData.data() + i + 2) == (uint16_t)etableSym) {
        etableAt = i;
        break;
      }
    }
  }
  Reader hr(headerData);
  if (etableAt == (size_t)-1) {
    // Synthetic files written by this module have ETABLE at offset 0; old
    // minimal files also start there.
    etableAt = 0;
  }
  hr.Seek(etableAt);
  save.tableEntries = 0;
  while (hr.Remaining() >= 8) {
    const size_t before = hr.Tell();
    FieldBlock b;
    std::string blockErr;
    if (!ReadBlock(hr, tokens, b, &blockErr)) {
      hr.Seek(before);
      break;
    }
    if (b.blockName != "ETABLE") break;
    save.tableEntries++;
    EntityTableEntry e = EntityTableFromBlock(b);
    if (e.classname.empty() && e.id < 0) continue;
    SourceEntity ent;
    ent.table = e;
    if (e.location >= 0 && e.size > 0 && (size_t)e.location + (size_t)e.size <= data.size()) {
      Reader dr(data.data() + e.location, (size_t)e.size);
      if (!ReadBlock(dr, tokens, ent.data, err)) return false;
    }
    save.entities.push_back(std::move(ent));
  }
  if (save.tableEntries == 0 && etableSym >= 0) {
    if (err) *err = "ETABLE not found";
    return false;
  }

  // The first data block is the game's SAVE_HEADER; keep it in globals if the
  // outer header did not provide values.
  if (!data.empty()) {
    Reader dr(data);
    FieldBlock b;
    if (ReadBlock(dr, tokens, b, err)) {
      if (save.header.mapName.empty()) {
        const std::string map = b.String("mapName");
        if (!map.empty()) save.header.mapName = map;
      }
      if (save.header.time == 0.f) save.header.time = b.Float("time");
      for (const SaveField& f : b.fields) {
        if (!save.globals.Find(f.name)) save.globals.fields.push_back(f);
      }
    }
  }
  save.fromSourceFile = true;
  return true;
}

inline bool ParseSaveGame(const std::vector<uint8_t>& bytes, SourceSaveGame& save,
                          std::string* err = nullptr) {
  save = SourceSaveGame{};
  Reader r(bytes);
  uint32_t magic = 0, version = 0, dataSize = 0, tokenCount = 0, tokenSize = 0;
  if (!r.U32(magic) || magic != kJsavMagic) {
    if (err) *err = "invalid JSAV magic";
    return false;
  }
  if (!r.U32(version) || version != kSaveVersion) {
    if (err) *err = "invalid JSAV version";
    return false;
  }
  if (!r.U32(dataSize) || !r.U32(tokenCount) || !r.U32(tokenSize)) {
    if (err) *err = "truncated JSAV header";
    return false;
  }
  std::vector<uint8_t> tokenBytes, data;
  if (!r.Vector(tokenBytes, tokenSize)) {
    if (err) *err = "truncated JSAV token table";
    return false;
  }
  Reader tr(tokenBytes);
  TokenTable tokens;
  if (!ParseTokenTable(tr, tokenCount, tokens, err)) return false;
  if (!r.Vector(data, dataSize)) {
    if (err) *err = "truncated JSAV data";
    return false;
  }

  // Outer data: GameHeader block then one or more global-state blocks.
  Reader dr(data);
  bool first = true;
  while (dr.Remaining() > 0) {
    FieldBlock b;
    if (!ReadBlock(dr, tokens, b, err)) return false;
    if (first) {
      save.header = HeaderFromBlock(b);
      first = false;
    } else {
      for (const SaveField& f : b.fields)
        if (!save.globals.Find(f.name)) save.globals.fields.push_back(f);
    }
  }

  uint32_t fileCount = 0;
  if (!r.U32(fileCount)) {
    if (err) *err = "missing save directory";
    return false;
  }
  if (fileCount > 64) {
    if (err) *err = "invalid save directory count";
    return false;
  }
  bool foundValve = false;
  for (uint32_t i = 0; i < fileCount; i++) {
    std::string name;
    uint32_t size = 0;
    if (!r.FixedString(name, 260) || !r.U32(size)) {
      if (err) *err = "truncated save directory";
      return false;
    }
    std::vector<uint8_t> payload;
    if (!r.Vector(payload, size)) {
      if (err) *err = "truncated save payload";
      return false;
    }
    std::string lower = name;
    for (char& c : lower) c = (char)std::tolower((unsigned char)c);
    if (lower.size() >= 4 && lower.substr(lower.size() - 4) == ".hl1") {
      if (!ParseValvePayload(payload, save, err)) return false;
      foundValve = true;
    }
  }
  if (!foundValve && save.header.mapName.empty()) {
    if (err) *err = "save has no .HL1 payload or map name";
    return false;
  }
  save.fromSourceFile = foundValve;
  return true;
}

}  // namespace xs::demo::sav
