#include "self_usage.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#include <unistd.h>

#include <cstdio>
#endif

namespace dww {

#ifdef _WIN32

std::optional<SelfUsage> read_self_usage() {
    SelfUsage u;
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return std::nullopt;
    const auto to_u64 = [](const FILETIME& ft) {
        return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    };
    u.cpu_seconds = static_cast<double>(to_u64(kernel) + to_u64(user)) / 1e7;  // 100 ns units
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc)) {
        u.resident_bytes = pmc.WorkingSetSize;
        u.peak_resident_bytes = pmc.PeakWorkingSetSize;
    }
    return u;
}

#else

std::optional<SelfUsage> read_self_usage() {
    SelfUsage u;
    rusage ru{};
    if (getrusage(RUSAGE_SELF, &ru) != 0) return std::nullopt;
    u.cpu_seconds = static_cast<double>(ru.ru_utime.tv_sec) + static_cast<double>(ru.ru_utime.tv_usec) / 1e6 +
                    static_cast<double>(ru.ru_stime.tv_sec) + static_cast<double>(ru.ru_stime.tv_usec) / 1e6;
#if defined(__APPLE__)
    u.peak_resident_bytes = static_cast<std::uint64_t>(ru.ru_maxrss);  // bytes on macOS
#else
    u.peak_resident_bytes = static_cast<std::uint64_t>(ru.ru_maxrss) * 1024;  // KiB on Linux
#endif
#if defined(__linux__)
    if (std::FILE* f = std::fopen("/proc/self/statm", "r")) {
        unsigned long long size = 0, resident = 0;
        if (std::fscanf(f, "%llu %llu", &size, &resident) == 2) {
            const long page = sysconf(_SC_PAGESIZE);
            u.resident_bytes = static_cast<std::uint64_t>(resident) * static_cast<std::uint64_t>(page > 0 ? page : 4096);
        }
        std::fclose(f);
    }
#endif
    return u;
}

#endif

}  // namespace dww
