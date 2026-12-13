// xsource: the Rust memory-accounting component's C ABI.
//
// The implementation is rust/xs_memory (a cdylib loaded at runtime). If the
// library is absent the engine still runs: every function here is a no-op and
// Available() is false. This keeps the Rust component optional for builds that
// do not have cargo while giving cargo builds real RAM/VRAM numbers.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#pragma once
#include <cstdint>

namespace xs::mem {

enum class Kind : uint32_t {
  Texture = 0,
  Mesh = 1,
  Buffer = 2,
  Staging = 3,
  Other = 4,
};

struct Stats {
  uint32_t abiVersion = 0;
  uint64_t usedRam = 0;
  uint64_t usedVram = 0;
  uint64_t peakRam = 0;
  uint64_t peakVram = 0;
  uint64_t budgetRam = 0;
  uint64_t budgetVram = 0;
  uint64_t textureVram = 0;
  uint64_t meshVram = 0;
  uint64_t bufferVram = 0;
  uint64_t stagingRam = 0;
  uint64_t otherRam = 0;
  uint64_t otherVram = 0;
};

bool Available();
void Add(Kind kind, uint64_t bytes, bool vram);
void Sub(Kind kind, uint64_t bytes, bool vram);
void SetBudget(uint64_t ram, uint64_t vram);
uint32_t OverBudget();  // bit 0 = RAM, bit 1 = VRAM
void ResetPeaks();
bool Snapshot(Stats& out);

}  // namespace xs::mem
