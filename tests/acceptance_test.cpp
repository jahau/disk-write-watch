// Acceptance test: starts the demo workload (dww-workload) as a separate process, monitors the real
// system with the platform adapter while it writes, and checks that
//   - the workload's writes are attributed to its process,
//   - the volume and sustained-rate alerts fire for it,
//   - the monitor itself wrote nothing while sampling (it is read-only),
//   - the workload ended on its own with exit code 0 (the monitor never terminates processes).
//
// Usage: dww_acceptance <path-to-dww-workload> <directory-for-the-temporary-file>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "alerts.hpp"
#include "collector.hpp"
#include "format.hpp"
#include "self_usage.hpp"
#include "tracker.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <process.h>
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

using namespace dww;
namespace fs = std::filesystem;

namespace {

constexpr std::uint64_t MiB = 1024ull * 1024;
constexpr int kWorkloadMiB = 64;

struct Child {
    std::uint64_t pid = 0;
#ifdef _WIN32
    HANDLE process = nullptr;
#endif
    bool exited = false;
    int exit_code = -1;
};

bool spawn(const fs::path& exe, const std::vector<std::string>& args, Child& child) {
#ifdef _WIN32
    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    for (const auto& a : args) cmd += L" \"" + fs::path(a).wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.wstring().c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        nullptr, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    child.process = pi.hProcess;
    child.pid = pi.dwProcessId;
    return true;
#else
    std::vector<std::string> storage;
    storage.push_back(exe.string());
    storage.insert(storage.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (auto& s : storage) argv.push_back(s.data());
    argv.push_back(nullptr);
    pid_t pid = 0;
    if (posix_spawn(&pid, storage[0].c_str(), nullptr, nullptr, argv.data(), environ) != 0) return false;
    child.pid = static_cast<std::uint64_t>(pid);
    return true;
#endif
}

void poll(Child& child) {
    if (child.exited) return;
#ifdef _WIN32
    if (WaitForSingleObject(child.process, 0) == WAIT_OBJECT_0) {
        DWORD code = 0;
        GetExitCodeProcess(child.process, &code);
        CloseHandle(child.process);
        child.exited = true;
        child.exit_code = static_cast<int>(code);
    }
#else
    int status = 0;
    if (waitpid(static_cast<pid_t>(child.pid), &status, WNOHANG) == static_cast<pid_t>(child.pid)) {
        child.exited = true;
        child.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
#endif
}

std::uint64_t own_pid() {
#ifdef _WIN32
    return static_cast<std::uint64_t>(_getpid());
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: dww_acceptance <dww-workload> <work-dir>\n");
        return 2;
    }
    const fs::path workload = argv[1];
    const fs::path work_dir = argv[2];
    std::error_code ec;
    fs::create_directories(work_dir, ec);

    auto collector = make_platform_collector();
    const CollectorInfo info = collector->info();
    if (!info.supported) {
        std::printf("SKIP: %s\n", info.message.c_str());
        return 0;
    }

    ProcessTracker tracker;
    AlertConfig cfg;
    cfg.metric = WriteMetric::Logical;
    cfg.volume_bytes = 32 * MiB;
    cfg.volume_window_seconds = 60;
    cfg.rate_bytes_per_second = 5.0 * MiB;
    cfg.rate_duration_seconds = 1;
    AlertEngine logical_alerts(cfg);
    cfg.metric = WriteMetric::Storage;
    AlertEngine storage_alerts(cfg);

    const auto usage_before = read_self_usage();
    std::vector<double> sample_ms;
    auto take_sample = [&]() {
        const auto t0 = std::chrono::steady_clock::now();
        const Snapshot snap = collector->collect();
        tracker.update(snap);
        logical_alerts.evaluate(tracker);
        if (info.has_storage_writes) storage_alerts.evaluate(tracker);
        sample_ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        return snap;
    };

    // Baseline first, then start the workload: it is new to the tracker, so all of its writes count.
    take_sample();
    Child child;
    if (!spawn(workload, {"--mib", std::to_string(kWorkloadMiB), "--seconds", "3", "--linger", "2", "--dir",
                          work_dir.string()},
               child)) {
        std::fprintf(stderr, "FAIL: could not start %s\n", workload.string().c_str());
        return 1;
    }
    // Nothing is printed while sampling, so the monitor's own write counters stay untouched.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (!child.exited && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        poll(child);
        if (!child.exited) take_sample();
    }
    const auto usage_after = read_self_usage();

    int failures = 0;
    auto check = [&](bool ok, const std::string& what) {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
        if (!ok) ++failures;
    };

    check(child.exited, "workload finished within 60 s");
    check(child.exit_code == 0, "workload exited on its own with code 0 (got " + std::to_string(child.exit_code) + ")");

    const TrackedProcess* found = nullptr;
    for (const auto& e : tracker.processes())
        if (e.first.pid == child.pid) found = &e.second;
    check(found != nullptr, "workload process (PID " + std::to_string(child.pid) + ") was tracked");
    if (found != nullptr) {
        double peak = 0;
        for (std::size_t i = 0; i < found->history.size(); ++i) {
            const auto s = tracker.sample(found->history[i].sample);
            if (s && s->interval_seconds > 0) {
                const double rate = static_cast<double>(found->history[i].logical_write) / s->interval_seconds;
                if (rate > peak) peak = rate;
            }
        }
        std::printf("     workload: %s, logical writes %s, storage-layer writes %s, peak logical rate %s\n",
                    found->name.c_str(), format_bytes(found->session_logical_write).c_str(),
                    found->has_storage_write ? format_bytes(found->session_storage_write).c_str() : "n/a",
                    format_rate(peak).c_str());
        check(found->status == SampleStatus::Ok, "workload counters were readable");
        check(found->session_logical_write >= kWorkloadMiB * MiB,
              "logical writes attributed to the workload >= " + std::to_string(kWorkloadMiB) + " MiB");
        if (info.has_storage_writes) {
            check(found->session_storage_write >= kWorkloadMiB * MiB * 9 / 10,
                  "storage-layer writes attributed to the workload >= 90% of " + std::to_string(kWorkloadMiB) +
                      " MiB (needs a disk-backed directory, not tmpfs)");
        }
    }

    auto fired_for_child = [&](const AlertEngine& engine, AlertKind kind) {
        for (std::size_t i = 0; i < engine.log().size(); ++i) {
            const AlertEvent& e = engine.log()[i];
            if (e.key.pid == child.pid && e.kind == kind) {
                std::printf("     alert: %s\n", e.message.c_str());
                return true;
            }
        }
        return false;
    };
    check(fired_for_child(logical_alerts, AlertKind::Volume), "volume alert fired for the workload (logical)");
    check(fired_for_child(logical_alerts, AlertKind::SustainedRate), "sustained-rate alert fired for the workload (logical)");
    if (info.has_storage_writes) {
        check(fired_for_child(storage_alerts, AlertKind::Volume), "volume alert fired for the workload (storage-layer)");
    }

    const TrackedProcess* self = nullptr;
    for (const auto& e : tracker.processes())
        if (e.first.pid == own_pid()) self = &e.second;
    check(self != nullptr && self->status == SampleStatus::Ok, "monitor process was readable");
    if (self != nullptr) {
        check(self->session_logical_write == 0,
              "monitor wrote nothing while sampling (logical writes: " + std::to_string(self->session_logical_write) +
                  " bytes)");
    }

    // Overhead of one sample (collect + track + alerts) on this machine.
    double sum = 0, worst = 0;
    for (double ms : sample_ms) {
        sum += ms;
        if (ms > worst) worst = ms;
    }
    std::size_t processes = 0;
    for (const auto& e : tracker.processes())
        if (e.second.state == ProcessState::Running) ++processes;
    std::printf("     %zu samples, %zu running processes; per sample: mean %.2f ms, max %.2f ms\n", sample_ms.size(),
                processes, sample_ms.empty() ? 0.0 : sum / static_cast<double>(sample_ms.size()), worst);
    if (usage_before && usage_after) {
        std::printf("     monitor CPU time during the test: %.3f s; resident memory %s (peak %s)\n",
                    usage_after->cpu_seconds - usage_before->cpu_seconds,
                    format_bytes(usage_after->resident_bytes).c_str(),
                    format_bytes(usage_after->peak_resident_bytes).c_str());
    }
    std::printf("%s\n", failures == 0 ? "PASS" : "FAILED");
    return failures == 0 ? 0 : 1;
}
