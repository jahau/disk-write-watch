// dww-overhead: measures the monitor's own cost on this machine.
//
// 1. Live sampling: runs the platform adapter, tracker and alert engine at a fixed interval and
//    reports the time per sample, the CPU time used and the resulting CPU share.
// 2. Long session: feeds synthetic snapshots (many processes, all writing, with PID churn) until
//    the history is full several times over and reports resident memory before and after, to show
//    that memory stays bounded.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "alerts.hpp"
#include "collector.hpp"
#include "format.hpp"
#include "self_usage.hpp"
#include "tracker.hpp"

using namespace dww;

namespace {

int usage() {
    std::fprintf(stderr,
                 "Usage: dww-overhead [--samples N] [--interval-ms MS] [--processes P] [--history H]\n"
                 "Defaults: 60 live samples every 250 ms; long session with 500 processes and a\n"
                 "history of 3600 samples.\n");
    return 2;
}

void report_live(int samples, int interval_ms) {
    auto collector = make_platform_collector();
    if (!collector->info().supported) {
        std::printf("live sampling: skipped (%s)\n", collector->info().message.c_str());
        return;
    }
    ProcessTracker tracker;
    AlertEngine alerts;
    std::vector<double> ms;
    ms.reserve(static_cast<std::size_t>(samples));
    std::size_t processes = 0, denied = 0;
    // The first sample opens every process once (and on Windows lists names); it is reported
    // separately because later samples only read counters.
    {
        const auto t0 = std::chrono::steady_clock::now();
        tracker.update(collector->collect());
        alerts.evaluate(tracker);
        std::printf("first sample (warm-up): %.2f ms\n",
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms));
    }
    const auto before = read_self_usage();
    const auto wall0 = std::chrono::steady_clock::now();
    for (int i = 0; i < samples; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        const Snapshot s = collector->collect();
        const UpdateResult r = tracker.update(s);
        alerts.evaluate(tracker);
        ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        processes = s.processes.size();
        denied = r.access_denied;
        std::this_thread::sleep_until(t0 + std::chrono::milliseconds(interval_ms));
    }
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - wall0).count();
    const auto after = read_self_usage();
    std::sort(ms.begin(), ms.end());
    double sum = 0;
    for (double v : ms) sum += v;
    const double mean = sum / static_cast<double>(ms.size());
    const double p95 = ms[static_cast<std::size_t>(static_cast<double>(ms.size() - 1) * 0.95)];
    std::printf("adapter: %s\n", collector->info().name.c_str());
    std::printf("live sampling: %d samples every %d ms, %zu processes (%zu inaccessible)\n", samples, interval_ms,
                processes, denied);
    std::printf("  wall time per sample: mean %.2f ms, median %.2f ms, p95 %.2f ms, max %.2f ms\n", mean,
                ms[ms.size() / 2], p95, ms.back());
    if (before && after) {
        const double cpu = after->cpu_seconds - before->cpu_seconds;
        const double cpu_per_sample_ms = 1000.0 * cpu / static_cast<double>(samples);
        std::printf("  CPU time %.3f s over %.1f s = %.2f ms per sample\n", cpu, wall, cpu_per_sample_ms);
        std::printf("  => at the default 1 s interval about %.2f%% of one core\n", cpu_per_sample_ms / 10.0);
        std::printf("  resident memory %s (peak %s)\n", format_bytes(after->resident_bytes).c_str(),
                    format_bytes(after->peak_resident_bytes).c_str());
    }
}

void report_long_session(std::uint64_t processes, std::size_t history) {
    TrackerConfig cfg;
    cfg.history_samples = history;
    ProcessTracker tracker(cfg);
    AlertEngine alerts;
    const auto before = read_self_usage();
    std::vector<std::uint64_t> counters(processes, 0), starts(processes, 1);
    const std::size_t samples = history * 3;
    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < samples; ++i) {
        Snapshot s;
        s.steady_seconds = static_cast<double>(i);
        s.wall_ms = static_cast<std::int64_t>(i) * 1000;
        s.processes.reserve(processes);
        for (std::uint64_t p = 0; p < processes; ++p) {
            if (i % 10 == 0 && p == (i / 10) % processes) {
                ++starts[p];  // churn: a new process instance in this slot
                counters[p] = 0;
            }
            counters[p] += 4096 * (1 + p % 5);  // every process writes in every interval: worst case
            ProcessSample ps;
            ps.key = {p + 1000, starts[p]};
            ps.name = "synthetic-" + std::to_string(p);
            ps.counters.logical_write_bytes = counters[p];
            ps.counters.storage_write_bytes = counters[p];
            s.processes.push_back(std::move(ps));
        }
        tracker.update(s);
        alerts.evaluate(tracker);
    }
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const auto after = read_self_usage();
    std::size_t points = 0;
    for (const auto& e : tracker.processes()) points += e.second.history.size();
    std::printf("long session (synthetic): %llu processes all writing every sample, %zu samples, history %zu\n",
                static_cast<unsigned long long>(processes), samples, history);
    std::printf("  %.1f us per sample; %zu tracked processes, %zu history points kept\n",
                1e6 * secs / static_cast<double>(samples), tracker.processes().size(), points);
    if (before && after && after->resident_bytes > 0) {
        std::printf("  resident memory %s -> %s (peak %s)\n", format_bytes(before->resident_bytes).c_str(),
                    format_bytes(after->resident_bytes).c_str(), format_bytes(after->peak_resident_bytes).c_str());
    }
}

}  // namespace

int main(int argc, char** argv) {
    int samples = 60, interval_ms = 250;
    std::uint64_t processes = 500;
    std::size_t history = 3600;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (i + 1 >= argc) return usage();
        const long v = std::strtol(argv[++i], nullptr, 10);
        if (v <= 0 || v > 1000000) return usage();
        if (arg == "--samples") {
            samples = static_cast<int>(v);
        } else if (arg == "--interval-ms") {
            interval_ms = static_cast<int>(v);
        } else if (arg == "--processes") {
            processes = static_cast<std::uint64_t>(v);
        } else if (arg == "--history") {
            history = static_cast<std::size_t>(v);
        } else {
            return usage();
        }
    }
    report_live(samples, interval_ms);
    report_long_session(processes, history);
    return 0;
}
