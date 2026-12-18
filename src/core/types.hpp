#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dww {

// One process instance. Operating systems reuse process IDs, so the start time is part of the key:
// a new process that receives an old PID is a different ProcessKey and starts from a new baseline.
struct ProcessKey {
    std::uint64_t pid = 0;
    // Linux: start time in clock ticks after boot (/proc/<pid>/stat field 22).
    // Windows: creation time as a FILETIME value (GetProcessTimes).
    // 0 when the start time could not be read (processes the user may not query).
    std::uint64_t start_id = 0;

    friend bool operator==(const ProcessKey& a, const ProcessKey& b) {
        return a.pid == b.pid && a.start_id == b.start_id;
    }
    friend bool operator!=(const ProcessKey& a, const ProcessKey& b) { return !(a == b); }
    friend bool operator<(const ProcessKey& a, const ProcessKey& b) {
        return a.pid != b.pid ? a.pid < b.pid : a.start_id < b.start_id;
    }
};

struct ProcessKeyHash {
    std::size_t operator()(const ProcessKey& k) const noexcept {
        return std::hash<std::uint64_t>{}(k.pid * 0x9E3779B97F4A7C15ull ^ k.start_id);
    }
};

// Cumulative counters since the process started, exactly as the operating system reports them.
// Each value is optional because what exists depends on the platform and kernel configuration.
//
// "Logical" counters count bytes the process passed to read/write-style calls. They include I/O
// that never reaches a storage device (page cache hits, pipes, sockets on Linux; network and
// device I/O on Windows). "Storage" counters (Linux only) count bytes the kernel attributes to
// the process at the block layer. Neither is the amount of data physically written to flash:
// file system journaling, write amplification in the SSD controller, compression and caching
// all happen below these counters, so they say nothing about SSD wear.
struct IoCounters {
    std::optional<std::uint64_t> logical_read_bytes;     // Linux rchar, Windows ReadTransferCount
    std::optional<std::uint64_t> logical_write_bytes;    // Linux wchar, Windows WriteTransferCount
    std::optional<std::uint64_t> storage_read_bytes;     // Linux read_bytes
    std::optional<std::uint64_t> storage_write_bytes;    // Linux write_bytes
    std::optional<std::uint64_t> cancelled_write_bytes;  // Linux cancelled_write_bytes
    std::optional<std::uint64_t> write_operations;       // Linux syscw, Windows WriteOperationCount
};

enum class SampleStatus {
    Ok,            // counters were read
    AccessDenied,  // the operating system refused to let this user read the process's counters
    Unavailable,   // the process exists but exposes no I/O counters (e.g. kernel without accounting)
};

struct ProcessSample {
    ProcessKey key;
    std::string name;  // process (executable) name only; never the command line
    SampleStatus status = SampleStatus::Ok;
    IoCounters counters;
};

struct Snapshot {
    double steady_seconds = 0;    // monotonic clock, used for intervals and rates
    std::int64_t wall_ms = 0;     // wall clock (Unix epoch, milliseconds), used for display and CSV
    std::vector<ProcessSample> processes;
    std::string error;            // collector-level failure (e.g. /proc cannot be listed); empty if none
};

// Which write counter the user interface, charts and alerts use.
enum class WriteMetric {
    Storage,  // Linux write_bytes: block-layer attribution
    Logical,  // Linux wchar / Windows WriteTransferCount: bytes passed to write calls
};

// Fills steady_seconds and wall_ms from the system clocks.
void stamp_now(Snapshot& snapshot);

const char* to_string(SampleStatus status);
const char* to_string(WriteMetric metric);

}  // namespace dww
