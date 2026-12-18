#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "ring_buffer.hpp"
#include "types.hpp"

namespace dww {

struct TrackerConfig {
    // Samples kept in the session history (global timeline and, at most, points per process).
    std::size_t history_samples = 3600;
    // Exited processes kept for display and export; the oldest are dropped first.
    std::size_t max_exited_processes = 256;
    // Safety limit for processes tracked at once; further new processes are counted as skipped.
    std::size_t max_live_processes = 16384;
};

// Bytes counted during one sampling interval for one process. Only intervals with activity are
// stored, which keeps idle processes almost free.
struct HistoryPoint {
    std::uint64_t sample = 0;  // index of the sample that ended the interval
    std::uint64_t logical_write = 0;
    std::uint64_t storage_write = 0;
};

// One entry of the global timeline.
struct SampleInfo {
    std::uint64_t index = 0;
    double steady_seconds = 0;
    std::int64_t wall_ms = 0;
    double interval_seconds = 0;  // 0 for the first sample of a session
    std::uint64_t logical_write = 0;  // all readable processes, this interval
    std::uint64_t storage_write = 0;
};

enum class ProcessState { Running, Exited };

struct TrackedProcess {
    ProcessKey key;
    std::string name;
    SampleStatus status = SampleStatus::Ok;
    ProcessState state = ProcessState::Running;
    std::uint64_t first_sample = 0;
    std::uint64_t last_sample = 0;
    std::int64_t first_seen_wall_ms = 0;
    std::int64_t last_seen_wall_ms = 0;

    IoCounters last;  // raw cumulative counters at the last successful read
    bool has_logical_write = false;
    bool has_storage_write = false;

    // Totals since the process was first seen in this session. Bytes a process wrote before
    // monitoring started are not included.
    std::uint64_t session_logical_write = 0;
    std::uint64_t session_storage_write = 0;
    std::uint64_t session_logical_read = 0;
    std::uint64_t session_storage_read = 0;
    std::uint64_t session_cancelled_write = 0;
    std::uint64_t session_write_operations = 0;

    // Rates over the last interval in bytes per second (0 when exited).
    double logical_write_rate = 0;
    double storage_write_rate = 0;

    std::uint32_t counter_resets = 0;
    RingBuffer<HistoryPoint> history;

    std::uint64_t session_write(WriteMetric m) const {
        return m == WriteMetric::Storage ? session_storage_write : session_logical_write;
    }
    double write_rate(WriteMetric m) const {
        return m == WriteMetric::Storage ? storage_write_rate : logical_write_rate;
    }
    bool has_write(WriteMetric m) const {
        return m == WriteMetric::Storage ? has_storage_write : has_logical_write;
    }
};

struct UpdateResult {
    std::uint64_t sample = 0;
    double interval_seconds = 0;
    std::size_t readable = 0;
    std::size_t access_denied = 0;
    std::size_t unavailable = 0;
    std::size_t started = 0;   // processes first seen in this sample
    std::size_t exited = 0;    // processes that disappeared since the previous sample
    std::size_t resets = 0;    // counter decreases treated as resets in this sample
    std::size_t skipped = 0;   // new processes ignored because max_live_processes was reached
    std::string error;         // copied from the snapshot
};

// Turns snapshots of cumulative counters into per-interval deltas, rates, session totals and a
// bounded history.
//
// Rules:
// - Processes present in the first snapshot of a session start from a baseline (their earlier
//   I/O is not counted). Processes that appear later started during the session, so their whole
//   counter value is counted in the interval in which they first appear.
// - A counter that decreases for the same process instance is a reset: the interval counts 0
//   for that counter, the new value becomes the baseline and counter_resets is incremented.
// - A process missing from a snapshot has exited. A PID that reappears with a different start
//   time is a new process (PID reuse) and never inherits the old one's counters.
// - A process that becomes readable after being inaccessible starts from a baseline, so a
//   permission change cannot produce a spike.
class ProcessTracker {
public:
    explicit ProcessTracker(TrackerConfig config = {});

    UpdateResult update(const Snapshot& snapshot);

    // Forgets everything; the next snapshot starts a new session.
    void reset();

    const TrackerConfig& config() const { return config_; }
    // Applies a new history length; existing history keeps its newest entries.
    void set_history_samples(std::size_t samples);

    const std::unordered_map<ProcessKey, TrackedProcess, ProcessKeyHash>& processes() const {
        return processes_;
    }
    const TrackedProcess* find(const ProcessKey& key) const;

    const RingBuffer<SampleInfo>& timeline() const { return timeline_; }
    std::uint64_t sample_count() const { return samples_; }
    std::optional<SampleInfo> sample(std::uint64_t index) const;

    std::uint64_t session_logical_write() const { return session_logical_write_; }
    std::uint64_t session_storage_write() const { return session_storage_write_; }
    std::uint64_t session_write(WriteMetric m) const {
        return m == WriteMetric::Storage ? session_storage_write_ : session_logical_write_;
    }

    // Bytes written by one process (or by all processes when key is null) in samples whose time is
    // later than now - window_seconds; window_seconds <= 0 means the whole session.
    std::uint64_t written_within(const ProcessKey* key, WriteMetric metric, double window_seconds) const;

private:
    void evict_exited();

    TrackerConfig config_;
    std::unordered_map<ProcessKey, TrackedProcess, ProcessKeyHash> processes_;
    std::deque<ProcessKey> exited_order_;
    RingBuffer<SampleInfo> timeline_;
    std::uint64_t samples_ = 0;
    std::uint64_t session_logical_write_ = 0;
    std::uint64_t session_storage_write_ = 0;
    double last_steady_ = 0;
};

}  // namespace dww
