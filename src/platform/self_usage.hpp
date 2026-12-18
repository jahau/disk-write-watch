#pragma once

#include <cstdint>
#include <optional>

namespace dww {

// Resource use of the monitor itself, for the overhead display and the benchmark.
struct SelfUsage {
    double cpu_seconds = 0;              // user + kernel CPU time since this process started
    std::uint64_t resident_bytes = 0;    // current resident set / working set (0 if unknown)
    std::uint64_t peak_resident_bytes = 0;
};

std::optional<SelfUsage> read_self_usage();

}  // namespace dww
