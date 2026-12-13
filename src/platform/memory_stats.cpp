// xsource: dynamic loader for the Rust memory component (see memory_stats.hpp).
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.
#include "xsource/memory_stats.hpp"

#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace xs::mem {
namespace {

using AbiFn = uint32_t (*)();
using AddFn = void (*)(uint32_t, uint64_t, uint32_t);
using SubFn = void (*)(uint32_t, uint64_t, uint32_t);
using BudgetFn = void (*)(uint64_t, uint64_t);
using OverFn = uint32_t (*)();
using ResetFn = void (*)();
using SnapshotFn = void (*)(Stats*);

struct Api {
  bool loaded = false;
  AbiFn abi = nullptr;
  AddFn add = nullptr;
  SubFn sub = nullptr;
  BudgetFn budget = nullptr;
  OverFn over = nullptr;
  ResetFn reset = nullptr;
  SnapshotFn snapshot = nullptr;
};

Api g_api;
std::once_flag g_once;

#ifdef _WIN32
using Handle = HMODULE;
Handle OpenLib(const char* path) { return LoadLibraryA(path); }
void* Sym(Handle h, const char* name) { return (void*)GetProcAddress(h, name); }
#else
using Handle = void*;
Handle OpenLib(const char* path) { return dlopen(path, RTLD_NOW | RTLD_LOCAL); }
void* Sym(Handle h, const char* name) { return dlsym(h, name); }
#endif

std::string ExecutableDir() {
#ifdef _WIN32
  char buf[MAX_PATH];
  const DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
  if (n == 0 || n >= MAX_PATH) return std::string(".");
  return std::filesystem::path(buf).parent_path().string();
#else
  char buf[4096];
  const ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
  if (n <= 0) return std::string(".");
  buf[n] = '\0';
  return std::filesystem::path(buf).parent_path().string();
#endif
}

bool TryLoad() {
  std::vector<std::string> names;
  if (const char* env = std::getenv("XS_MEMORY_LIB")) names.emplace_back(env);
#ifdef _WIN32
  const char* file = "xs_memory.dll";
#else
  const char* file = "libxs_memory.so";
#endif
  const std::string exe = ExecutableDir();
  names.push_back((std::filesystem::path(exe) / file).string());
  names.push_back(std::string("./") + file);
  names.push_back(file);
  for (const std::string& name : names) {
    Handle h = OpenLib(name.c_str());
    if (!h) continue;
    Api a;
    a.abi = (AbiFn)Sym(h, "xs_mem_abi_version");
    a.add = (AddFn)Sym(h, "xs_mem_add");
    a.sub = (SubFn)Sym(h, "xs_mem_sub");
    a.budget = (BudgetFn)Sym(h, "xs_mem_set_budget");
    a.over = (OverFn)Sym(h, "xs_mem_over_budget");
    a.reset = (ResetFn)Sym(h, "xs_mem_reset_peaks");
    a.snapshot = (SnapshotFn)Sym(h, "xs_mem_snapshot");
    if (!a.abi || !a.add || !a.sub || !a.budget || !a.over || !a.reset || !a.snapshot)
      continue;
    if (a.abi() != 1) continue;  // ABI mismatch: leave the loader quiet
    a.loaded = true;
    g_api = a;
    return true;
  }
  return false;
}

const Api& Get() {
  std::call_once(g_once, [] { TryLoad(); });
  return g_api;
}

}  // namespace

bool Available() { return Get().loaded; }

void Add(Kind kind, uint64_t bytes, bool vram) {
  if (const Api& a = Get(); a.loaded) a.add((uint32_t)kind, bytes, vram ? 1u : 0u);
}

void Sub(Kind kind, uint64_t bytes, bool vram) {
  if (const Api& a = Get(); a.loaded) a.sub((uint32_t)kind, bytes, vram ? 1u : 0u);
}

void SetBudget(uint64_t ram, uint64_t vram) {
  if (const Api& a = Get(); a.loaded) a.budget(ram, vram);
}

uint32_t OverBudget() {
  const Api& a = Get();
  return a.loaded ? a.over() : 0u;
}

void ResetPeaks() {
  if (const Api& a = Get(); a.loaded) a.reset();
}

bool Snapshot(Stats& out) {
  out = Stats{};
  const Api& a = Get();
  if (!a.loaded) return false;
  a.snapshot(&out);
  return out.abiVersion == 1;
}

}  // namespace xs::mem
