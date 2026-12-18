#include "collector.hpp"

#include <chrono>

namespace dww {

void stamp_now(Snapshot& snapshot) {
    using namespace std::chrono;
    snapshot.steady_seconds = duration<double>(steady_clock::now().time_since_epoch()).count();
    snapshot.wall_ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

const char* to_string(SampleStatus status) {
    switch (status) {
        case SampleStatus::Ok: return "ok";
        case SampleStatus::AccessDenied: return "access_denied";
        case SampleStatus::Unavailable: return "unavailable";
    }
    return "unknown";
}

const char* to_string(WriteMetric metric) {
    return metric == WriteMetric::Storage ? "storage" : "logical";
}

UnsupportedCollector::UnsupportedCollector(std::string platform) : platform_(std::move(platform)) {}

CollectorInfo UnsupportedCollector::info() const {
    CollectorInfo info;
    info.name = "Unsupported platform";
    info.supported = false;
    info.message = "Per-process I/O counters are not implemented for " + platform_ +
                   ". Disk Write Watch supports Linux (procfs) and Windows.";
    return info;
}

Snapshot UnsupportedCollector::collect() {
    Snapshot s;
    stamp_now(s);
    s.error = info().message;
    return s;
}

ScriptedCollector::ScriptedCollector(CollectorInfo info) : info_(std::move(info)) {}

void ScriptedCollector::push(Snapshot snapshot) { script_.push_back(std::move(snapshot)); }

Snapshot ScriptedCollector::collect() {
    if (!script_.empty()) {
        last_ = std::move(script_.front());
        script_.pop_front();
        has_last_ = true;
        return last_;
    }
    if (has_last_) {
        last_.steady_seconds += 1.0;
        last_.wall_ms += 1000;
        return last_;
    }
    Snapshot s;
    stamp_now(s);
    return s;
}

CollectorInfo scripted_linux_like_info() {
    CollectorInfo info;
    info.name = "Scripted (test data)";
    info.has_logical_writes = true;
    info.has_storage_writes = true;
    info.logical_write_label = "wchar";
    info.storage_write_label = "write_bytes";
    return info;
}

}  // namespace dww
