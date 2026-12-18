#include "tracker.hpp"

#include <unordered_set>

namespace dww {

namespace {

// Delta between two cumulative readings. Returns false when the counter went backwards.
bool counter_delta(const std::optional<std::uint64_t>& previous, const std::optional<std::uint64_t>& current,
                   std::uint64_t& delta) {
    delta = 0;
    if (!previous || !current) return true;
    if (*current < *previous) return false;
    delta = *current - *previous;
    return true;
}

std::uint64_t value_or_zero(const std::optional<std::uint64_t>& v) { return v ? *v : 0; }

}  // namespace

ProcessTracker::ProcessTracker(TrackerConfig config)
    : config_(config), timeline_(config.history_samples) {}

void ProcessTracker::reset() {
    processes_.clear();
    exited_order_.clear();
    timeline_.clear();
    samples_ = 0;
    session_logical_write_ = 0;
    session_storage_write_ = 0;
    last_steady_ = 0;
}

void ProcessTracker::set_history_samples(std::size_t samples) {
    config_.history_samples = samples;
    timeline_.set_capacity(samples);
    for (auto& entry : processes_) entry.second.history.set_capacity(samples);
}

const TrackedProcess* ProcessTracker::find(const ProcessKey& key) const {
    auto it = processes_.find(key);
    return it == processes_.end() ? nullptr : &it->second;
}

std::optional<SampleInfo> ProcessTracker::sample(std::uint64_t index) const {
    if (timeline_.empty()) return std::nullopt;
    const std::uint64_t oldest = timeline_.front().index;
    if (index < oldest || index > timeline_.back().index) return std::nullopt;
    return timeline_[static_cast<std::size_t>(index - oldest)];
}

UpdateResult ProcessTracker::update(const Snapshot& snapshot) {
    UpdateResult result;
    result.error = snapshot.error;
    const bool first = samples_ == 0;
    const std::uint64_t index = ++samples_;
    result.sample = index;

    double interval = 0;
    if (!first && snapshot.steady_seconds > last_steady_) interval = snapshot.steady_seconds - last_steady_;
    last_steady_ = snapshot.steady_seconds;
    result.interval_seconds = interval;

    SampleInfo info;
    info.index = index;
    info.steady_seconds = snapshot.steady_seconds;
    info.wall_ms = snapshot.wall_ms;
    info.interval_seconds = interval;

    // A failed collection (for example /proc unreadable) must not mark every process as exited.
    if (!snapshot.error.empty() && snapshot.processes.empty()) {
        timeline_.push(info);
        return result;
    }

    std::unordered_set<ProcessKey, ProcessKeyHash> seen;
    seen.reserve(snapshot.processes.size());

    for (const ProcessSample& s : snapshot.processes) {
        if (!seen.insert(s.key).second) continue;  // duplicate entry in one snapshot: keep the first

        switch (s.status) {
            case SampleStatus::Ok: ++result.readable; break;
            case SampleStatus::AccessDenied: ++result.access_denied; break;
            case SampleStatus::Unavailable: ++result.unavailable; break;
        }

        auto it = processes_.find(s.key);
        if (it == processes_.end()) {
            if (processes_.size() >= config_.max_live_processes + exited_order_.size()) {
                ++result.skipped;
                continue;
            }
            TrackedProcess p;
            p.key = s.key;
            p.name = s.name;
            p.status = s.status;
            p.first_sample = index;
            p.last_sample = index;
            p.first_seen_wall_ms = snapshot.wall_ms;
            p.last_seen_wall_ms = snapshot.wall_ms;
            p.history = RingBuffer<HistoryPoint>(config_.history_samples);
            if (s.status == SampleStatus::Ok) {
                p.last = s.counters;
                p.has_logical_write = s.counters.logical_write_bytes.has_value();
                p.has_storage_write = s.counters.storage_write_bytes.has_value();
                if (!first) {
                    // Started during the session: everything it did so far happened while we watched.
                    p.session_logical_write = value_or_zero(s.counters.logical_write_bytes);
                    p.session_storage_write = value_or_zero(s.counters.storage_write_bytes);
                    p.session_logical_read = value_or_zero(s.counters.logical_read_bytes);
                    p.session_storage_read = value_or_zero(s.counters.storage_read_bytes);
                    p.session_cancelled_write = value_or_zero(s.counters.cancelled_write_bytes);
                    p.session_write_operations = value_or_zero(s.counters.write_operations);
                    if (interval > 0) {
                        p.logical_write_rate = static_cast<double>(p.session_logical_write) / interval;
                        p.storage_write_rate = static_cast<double>(p.session_storage_write) / interval;
                    }
                    if (p.session_logical_write > 0 || p.session_storage_write > 0) {
                        p.history.push({index, p.session_logical_write, p.session_storage_write});
                    }
                    info.logical_write += p.session_logical_write;
                    info.storage_write += p.session_storage_write;
                }
            }
            if (!first) ++result.started;
            processes_.emplace(s.key, std::move(p));
            continue;
        }

        TrackedProcess& p = it->second;
        if (p.state == ProcessState::Exited) {
            // Seen again after a gap (e.g. one failed read). Same instance: continue tracking it.
            p.state = ProcessState::Running;
            for (auto e = exited_order_.begin(); e != exited_order_.end(); ++e) {
                if (*e == s.key) {
                    exited_order_.erase(e);
                    break;
                }
            }
        }
        p.name = s.name;
        p.last_sample = index;
        p.last_seen_wall_ms = snapshot.wall_ms;

        if (s.status != SampleStatus::Ok) {
            p.status = s.status;
            p.logical_write_rate = 0;
            p.storage_write_rate = 0;
            continue;
        }
        if (p.status != SampleStatus::Ok) {
            // Became readable: start from a baseline instead of counting everything since start.
            p.status = SampleStatus::Ok;
            p.last = s.counters;
            p.has_logical_write = s.counters.logical_write_bytes.has_value();
            p.has_storage_write = s.counters.storage_write_bytes.has_value();
            continue;
        }

        std::uint64_t d_lw = 0, d_sw = 0, d_lr = 0, d_sr = 0, d_cw = 0, d_ops = 0;
        const bool ok[] = {
            counter_delta(p.last.logical_write_bytes, s.counters.logical_write_bytes, d_lw),
            counter_delta(p.last.storage_write_bytes, s.counters.storage_write_bytes, d_sw),
            counter_delta(p.last.logical_read_bytes, s.counters.logical_read_bytes, d_lr),
            counter_delta(p.last.storage_read_bytes, s.counters.storage_read_bytes, d_sr),
            counter_delta(p.last.cancelled_write_bytes, s.counters.cancelled_write_bytes, d_cw),
            counter_delta(p.last.write_operations, s.counters.write_operations, d_ops),
        };
        bool all_ok = true;
        for (bool b : ok) all_ok = all_ok && b;
        if (!all_ok) {
            // At least one counter went backwards: treat the whole reading as a new baseline.
            ++p.counter_resets;
            ++result.resets;
            d_lw = d_sw = d_lr = d_sr = d_cw = d_ops = 0;
        }
        p.last = s.counters;
        p.has_logical_write = s.counters.logical_write_bytes.has_value();
        p.has_storage_write = s.counters.storage_write_bytes.has_value();

        p.session_logical_write += d_lw;
        p.session_storage_write += d_sw;
        p.session_logical_read += d_lr;
        p.session_storage_read += d_sr;
        p.session_cancelled_write += d_cw;
        p.session_write_operations += d_ops;
        p.logical_write_rate = interval > 0 ? static_cast<double>(d_lw) / interval : 0;
        p.storage_write_rate = interval > 0 ? static_cast<double>(d_sw) / interval : 0;
        if (d_lw > 0 || d_sw > 0) p.history.push({index, d_lw, d_sw});
        info.logical_write += d_lw;
        info.storage_write += d_sw;
    }

    for (auto& entry : processes_) {
        TrackedProcess& p = entry.second;
        if (p.state == ProcessState::Running && p.last_sample != index) {
            p.state = ProcessState::Exited;
            p.logical_write_rate = 0;
            p.storage_write_rate = 0;
            exited_order_.push_back(p.key);
            ++result.exited;
        }
    }
    evict_exited();

    session_logical_write_ += info.logical_write;
    session_storage_write_ += info.storage_write;
    timeline_.push(info);
    return result;
}

void ProcessTracker::evict_exited() {
    while (exited_order_.size() > config_.max_exited_processes) {
        processes_.erase(exited_order_.front());
        exited_order_.pop_front();
    }
}

std::uint64_t ProcessTracker::written_within(const ProcessKey* key, WriteMetric metric,
                                             double window_seconds) const {
    if (timeline_.empty()) return 0;
    const double now = timeline_.back().steady_seconds;
    const double since = now - window_seconds;

    if (key == nullptr) {
        if (window_seconds <= 0) return session_write(metric);
        std::uint64_t sum = 0;
        for (std::size_t i = timeline_.size(); i-- > 0;) {
            const SampleInfo& s = timeline_[i];
            if (s.steady_seconds <= since) break;
            sum += metric == WriteMetric::Storage ? s.storage_write : s.logical_write;
        }
        return sum;
    }

    const TrackedProcess* p = find(*key);
    if (p == nullptr) return 0;
    if (window_seconds <= 0) return p->session_write(metric);
    std::uint64_t sum = 0;
    for (std::size_t i = p->history.size(); i-- > 0;) {
        const HistoryPoint& h = p->history[i];
        const auto s = sample(h.sample);
        if (!s || s->steady_seconds <= since) break;
        sum += metric == WriteMetric::Storage ? h.storage_write : h.logical_write;
    }
    return sum;
}

}  // namespace dww
