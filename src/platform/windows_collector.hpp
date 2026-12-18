#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

#include "collector.hpp"

namespace dww {

#ifdef _WIN32

// Windows adapter. Lists process IDs with EnumProcesses, opens each new process once with
// PROCESS_QUERY_LIMITED_INFORMATION only, reads its creation time (GetProcessTimes, for identity)
// and executable file name (QueryFullProcessImageNameW, reduced to the file name), and then reads
// GetProcessIoCounters on every sample. Names of processes that cannot be opened come from a
// Toolhelp snapshot. Command lines are never read.
//
// Handles stay open while the process is listed, so each sample costs one call per process and
// the PID cannot be reused while it is tracked; a handle is closed as soon as its process no
// longer appears in the snapshot. Holding a query handle does not affect the process.
//
// IO_COUNTERS are logical: they count every byte passed through I/O calls, including network and
// device I/O, and include data served from or absorbed by the cache. Windows has no documented
// per-process counter of bytes that reached a disk, so the storage metric is unavailable.
//
// Without administrator rights Windows refuses to open protected processes and many processes of
// other accounts (services, the System process); those are reported as AccessDenied and retried
// only every few samples.
class WindowsCollector final : public IoCollector {
public:
    WindowsCollector() = default;
    WindowsCollector(const WindowsCollector&) = delete;
    WindowsCollector& operator=(const WindowsCollector&) = delete;
    ~WindowsCollector() override;

    CollectorInfo info() const override;
    Snapshot collect() override;

private:
    struct Open {
        void* handle = nullptr;
        std::uint64_t start_id = 0;
        std::string name;
        std::uint64_t seen = 0;
    };
    struct Refused {
        std::string name;
        SampleStatus status = SampleStatus::AccessDenied;
        std::uint64_t retry_at = 0;
        std::uint64_t seen = 0;
    };
    std::unordered_map<std::uint32_t, Open> open_;
    std::unordered_map<std::uint32_t, Refused> refused_;
    std::uint64_t generation_ = 0;
};

#endif

}  // namespace dww
