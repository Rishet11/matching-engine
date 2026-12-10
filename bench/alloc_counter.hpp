// Global allocation counters, fed by the replaced operator new/delete in
// alloc_counter.cpp (linked ONLY into me_alloc_proof so the latency/throughput
// binaries pay nothing for it).
#pragma once

#include <cstdint>

namespace me::bench {
std::uint64_t alloc_count();  // number of operator new calls so far (all threads)
std::uint64_t alloc_bytes();  // bytes requested so far
std::uint64_t free_count();
}  // namespace me::bench
