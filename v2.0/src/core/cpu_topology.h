#pragma once
#include "contracts/types.h"
#include <cstdint>
#include <string>
#include <vector>

namespace zapt {

// Opts the current process out of OS power-throttling / efficiency-mode scheduling.
bool disable_process_power_throttling();

// Queries CPU brand, ISA capabilities (SSE4.2/AVX2/AVX-512), L1/L2/L3 cache hierarchy,
// NUMA/processor-group topology, vendor-neutral hybrid core ranking, RAM, and GuardEnv.
CpuInfo query_cpu_info();

// Returns total hardware threads across the first N ranked physical cores.
uint32_t hw_threads_in_first_n_cores(const CpuInfo& cpu, uint32_t core_count);

// Maps a 0-based logical thread index in cpu.all_slots[] back to its ranked PhysicalCore index.
uint32_t core_index_for_logical_slot(const CpuInfo& cpu, uint32_t logical_slot_index);

// Maps requested core/thread counts onto ranked physical-core slots (SMT round-robin).
std::vector<ThreadSlot> build_thread_slots(
    const CpuInfo& cpu,
    uint32_t requested_cores,
    uint32_t requested_threads,
    uint32_t& out_cores_used);

// Additive manual affinity resolver: pins exact user-selected ranked physical cores (PinMode::Cores)
// or exact logical thread slots (PinMode::Threads). Falls back cleanly if selection is empty.
std::vector<ThreadSlot> build_manual_thread_slots(
    const CpuInfo& cpu,
    PinMode pin_mode,
    const std::vector<uint32_t>& pinned_indices,
    uint32_t& out_cores_used);

// Unified request dispatcher: calls build_manual_thread_slots() when manual pinning is active,
// otherwise delegates to ranked auto-best build_thread_slots().
std::vector<ThreadSlot> resolve_thread_slots(
    const CpuInfo& cpu,
    const BenchRequest& req,
    uint32_t& out_cores_used);

// Classifies active working-set fit against reported L3 slices and L3-less LP-E cores.
// When manual pinning is active, inspects the exact pinned core subset (including LP-E-only or CCD-specific runs).
std::string classify_cache_advisory(
    const CpuInfo& cpu,
    uint32_t cores_used,
    uint64_t tree_bytes,
    uint64_t hot_bytes,
    uint64_t cold_and_tex_bytes = 0u,
    PinMode pin_mode = PinMode::Auto,
    const std::vector<uint32_t>* pinned_indices = nullptr);

} // namespace zapt
