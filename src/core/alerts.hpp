#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "ring_buffer.hpp"
#include "tracker.hpp"
#include "types.hpp"

namespace dww {

struct AlertConfig {
    WriteMetric metric = WriteMetric::Logical;

    // Volume: a process wrote at least volume_bytes within the last volume_window_seconds
    // (0 = since it was first seen in this session).
    bool volume_enabled = true;
    std::uint64_t volume_bytes = 1024ull * 1024 * 1024;  // 1 GiB
    double volume_window_seconds = 600;                  // 10 minutes

    // Sustained rate: every interval for at least rate_duration_seconds was at or above
    // rate_bytes_per_second.
    bool rate_enabled = true;
    double rate_bytes_per_second = 20.0 * 1024 * 1024;  // 20 MiB/s
    double rate_duration_seconds = 30;

    std::size_t log_capacity = 1000;  // alert events kept in memory
};

enum class AlertKind { Volume, SustainedRate };

const char* to_string(AlertKind kind);

struct AlertEvent {
    std::uint64_t sample = 0;
    std::int64_t wall_ms = 0;
    ProcessKey key;
    std::string name;
    AlertKind kind = AlertKind::Volume;
    WriteMetric metric = WriteMetric::Logical;
    std::uint64_t bytes = 0;       // volume alerts: bytes within the window
    double rate = 0;               // sustained-rate alerts: lowest rate during the run
    double seconds = 0;            // window (volume) or run length (rate)
    std::string message;           // human-readable, English
};

// Evaluates alert rules after each tracker update. An alert fires once when its condition becomes
// true and re-arms only after the condition has been false again, so a process that keeps
// writing produces one alert per episode, not one per sample. Alerts only notify: nothing is ever
// done to the process.
class AlertEngine {
public:
    explicit AlertEngine(AlertConfig config = {});

    const AlertConfig& config() const { return config_; }
    // Changing the configuration re-arms all alerts.
    void set_config(const AlertConfig& config);

    // Returns the alerts that fired in this sample (also appended to the log).
    std::vector<AlertEvent> evaluate(const ProcessTracker& tracker);

    const RingBuffer<AlertEvent>& log() const { return log_; }
    std::uint64_t total_fired() const { return total_fired_; }

    bool volume_active(const ProcessKey& key) const;
    bool rate_active(const ProcessKey& key) const;

    void reset();

private:
    struct State {
        bool volume_active = false;
        bool rate_active = false;
        bool in_run = false;
        double run_start = 0;     // steady time at which the current high-rate run began
        double run_min_rate = 0;  // lowest interval rate in the current run
        std::uint64_t last_sample = 0;
    };

    AlertConfig config_;
    std::unordered_map<ProcessKey, State, ProcessKeyHash> state_;
    RingBuffer<AlertEvent> log_;
    std::uint64_t total_fired_ = 0;
};

}  // namespace dww
