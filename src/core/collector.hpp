#pragma once

#include <deque>
#include <memory>
#include <string>

#include "types.hpp"

namespace dww {

struct CollectorInfo {
    std::string name;               // e.g. "Linux procfs", "Windows process I/O counters"
    bool supported = true;          // false: this platform has no adapter
    bool has_logical_writes = false;
    bool has_storage_writes = false;
    std::string logical_write_label;  // what the logical counter is called on this platform
    std::string storage_write_label;
    std::string message;            // unsupported reason, or a note about the counters
    std::string access_denied_hint; // why some processes may be inaccessible on this platform
};

// Reads a snapshot of per-process cumulative I/O counters. Adapters only read: they never open
// process memory, command lines, environment blocks or files the processes use, and never signal
// or terminate a process.
class IoCollector {
public:
    virtual ~IoCollector() = default;
    virtual CollectorInfo info() const = 0;
    virtual Snapshot collect() = 0;
};

// The adapter for the platform this program was built for (procfs on Linux, process I/O counters
// on Windows); an UnsupportedCollector elsewhere.
std::unique_ptr<IoCollector> make_platform_collector();

// Returned on platforms without an adapter. collect() produces an empty snapshot with an error.
class UnsupportedCollector final : public IoCollector {
public:
    explicit UnsupportedCollector(std::string platform);
    CollectorInfo info() const override;
    Snapshot collect() override;

private:
    std::string platform_;
};

// Replays prepared snapshots; used by tests and to exercise the UI without a real system.
// When the script runs out it repeats the last snapshot with the clock advanced by one second.
class ScriptedCollector final : public IoCollector {
public:
    explicit ScriptedCollector(CollectorInfo info);
    void push(Snapshot snapshot);
    std::size_t pending() const { return script_.size(); }
    CollectorInfo info() const override { return info_; }
    Snapshot collect() override;

private:
    CollectorInfo info_;
    std::deque<Snapshot> script_;
    Snapshot last_;
    bool has_last_ = false;
};

// CollectorInfo matching a Linux procfs adapter (storage and logical counters); for tests.
CollectorInfo scripted_linux_like_info();

}  // namespace dww
