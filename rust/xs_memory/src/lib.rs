// XSource memory accounting component (Rust).
//
// This is the first memory subsystem written in Rust instead of C++: the
// engine's resource code reports every texture/mesh/buffer allocation here and
// the console `memstats` command reads the snapshot. The crate has no external
// dependencies and exposes a stable C ABI; `include/xsource/memory_stats.hpp`
// loads it dynamically, so a build without the Rust library still runs.
// SPDX-License-Identifier: MIT OR Apache-2.0. 2026.

use std::sync::atomic::{AtomicU64, Ordering};

pub const XS_MEM_ABI_VERSION: u32 = 1;

#[repr(u32)]
#[derive(Clone, Copy)]
pub enum Kind {
    Texture = 0,
    Mesh = 1,
    Buffer = 2,
    Staging = 3,
    Other = 4,
}

const KIND_COUNT: usize = 5;

struct Counters {
    used_ram: [AtomicU64; KIND_COUNT],
    used_vram: [AtomicU64; KIND_COUNT],
    peak_ram: AtomicU64,
    peak_vram: AtomicU64,
    budget_ram: AtomicU64,
    budget_vram: AtomicU64,
}

impl Counters {
    const fn new() -> Self {
        Counters {
            used_ram: [
                AtomicU64::new(0),
                AtomicU64::new(0),
                AtomicU64::new(0),
                AtomicU64::new(0),
                AtomicU64::new(0),
            ],
            used_vram: [
                AtomicU64::new(0),
                AtomicU64::new(0),
                AtomicU64::new(0),
                AtomicU64::new(0),
                AtomicU64::new(0),
            ],
            peak_ram: AtomicU64::new(0),
            peak_vram: AtomicU64::new(0),
            budget_ram: AtomicU64::new(0),
            budget_vram: AtomicU64::new(0),
        }
    }

    fn total_ram(&self) -> u64 {
        self.used_ram.iter().map(|v| v.load(Ordering::Relaxed)).sum()
    }

    fn total_vram(&self) -> u64 {
        self.used_vram.iter().map(|v| v.load(Ordering::Relaxed)).sum()
    }

    fn update_peaks(&self) {
        self.peak_ram.fetch_max(self.total_ram(), Ordering::Relaxed);
        self.peak_vram.fetch_max(self.total_vram(), Ordering::Relaxed);
    }
}

static COUNTERS: Counters = Counters::new();

#[repr(C)]
pub struct Stats {
    pub abi_version: u32,
    pub used_ram: u64,
    pub used_vram: u64,
    pub peak_ram: u64,
    pub peak_vram: u64,
    pub budget_ram: u64,
    pub budget_vram: u64,
    pub texture_vram: u64,
    pub mesh_vram: u64,
    pub buffer_vram: u64,
    pub staging_ram: u64,
    pub other_ram: u64,
    pub other_vram: u64,
}

fn kind_index(kind: u32) -> usize {
    (kind as usize).min(KIND_COUNT - 1)
}

#[no_mangle]
pub extern "C" fn xs_mem_abi_version() -> u32 {
    XS_MEM_ABI_VERSION
}

#[no_mangle]
pub extern "C" fn xs_mem_add(kind: u32, bytes: u64, vram: u32) {
    let i = kind_index(kind);
    let target = if vram != 0 {
        &COUNTERS.used_vram[i]
    } else {
        &COUNTERS.used_ram[i]
    };
    target.fetch_add(bytes, Ordering::Relaxed);
    COUNTERS.update_peaks();
}

#[no_mangle]
pub extern "C" fn xs_mem_sub(kind: u32, bytes: u64, vram: u32) {
    let i = kind_index(kind);
    let target = if vram != 0 {
        &COUNTERS.used_vram[i]
    } else {
        &COUNTERS.used_ram[i]
    };
    // Saturating subtraction: a mismatched free must not wrap the counter to
    // an enormous value (it is a diagnostic, not an allocator).
    let mut old = target.load(Ordering::Relaxed);
    loop {
        let next = old.saturating_sub(bytes);
        match target.compare_exchange_weak(old, next, Ordering::Relaxed, Ordering::Relaxed) {
            Ok(_) => break,
            Err(v) => old = v,
        }
    }
}

#[no_mangle]
pub extern "C" fn xs_mem_set_budget(ram: u64, vram: u64) {
    COUNTERS.budget_ram.store(ram, Ordering::Relaxed);
    COUNTERS.budget_vram.store(vram, Ordering::Relaxed);
}

#[no_mangle]
pub extern "C" fn xs_mem_over_budget() -> u32 {
    let over_ram = {
        let b = COUNTERS.budget_ram.load(Ordering::Relaxed);
        b != 0 && COUNTERS.total_ram() > b
    };
    let over_vram = {
        let b = COUNTERS.budget_vram.load(Ordering::Relaxed);
        b != 0 && COUNTERS.total_vram() > b
    };
    (over_ram as u32) | ((over_vram as u32) << 1)
}

#[no_mangle]
pub extern "C" fn xs_mem_reset_peaks() {
    COUNTERS.peak_ram.store(COUNTERS.total_ram(), Ordering::Relaxed);
    COUNTERS.peak_vram.store(COUNTERS.total_vram(), Ordering::Relaxed);
}

#[no_mangle]
pub extern "C" fn xs_mem_snapshot(out: *mut Stats) {
    if out.is_null() {
        return;
    }
    let used_ram = COUNTERS.total_ram();
    let used_vram = COUNTERS.total_vram();
    let stats = Stats {
        abi_version: XS_MEM_ABI_VERSION,
        used_ram,
        used_vram,
        peak_ram: COUNTERS.peak_ram.load(Ordering::Relaxed),
        peak_vram: COUNTERS.peak_vram.load(Ordering::Relaxed),
        budget_ram: COUNTERS.budget_ram.load(Ordering::Relaxed),
        budget_vram: COUNTERS.budget_vram.load(Ordering::Relaxed),
        texture_vram: COUNTERS.used_vram[Kind::Texture as usize].load(Ordering::Relaxed),
        mesh_vram: COUNTERS.used_vram[Kind::Mesh as usize].load(Ordering::Relaxed),
        buffer_vram: COUNTERS.used_vram[Kind::Buffer as usize].load(Ordering::Relaxed),
        staging_ram: COUNTERS.used_ram[Kind::Staging as usize].load(Ordering::Relaxed),
        other_ram: COUNTERS.used_ram[Kind::Other as usize].load(Ordering::Relaxed),
        other_vram: COUNTERS.used_vram[Kind::Other as usize].load(Ordering::Relaxed),
    };
    // Safety: the caller passes a valid, writable Stats pointer (C ABI).
    unsafe { *out = stats };
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn counts_and_saturates() {
        xs_mem_add(Kind::Texture as u32, 100, 1);
        xs_mem_add(Kind::Mesh as u32, 40, 1);
        assert_eq!(COUNTERS.total_vram(), 140);
        xs_mem_sub(Kind::Texture as u32, 200, 1); // saturates at zero
        assert_eq!(COUNTERS.total_vram(), 40);
        xs_mem_sub(Kind::Mesh as u32, 40, 1);
        assert_eq!(COUNTERS.total_vram(), 0);
    }
}
