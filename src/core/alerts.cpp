#include "alerts.hpp"

#include <algorithm>

#include "format.hpp"

namespace dww {

const char* to_string(AlertKind kind) {
    switch (kind) {
        case AlertKind::Volume: return "write volume";
        case AlertKind::SustainedRate: return "sustained write rate";
    }
    return "unknown";
}

AlertEngine::AlertEngine(AlertConfig config) : config_(config), log_(config.log_capacity) {}

void AlertEngine::set_config(const AlertConfig& config) {
    config_ = config;
    state_.clear();
    if (log_.capacity() != config.log_capacity) log_.set_capacity(config.log_capacity);
}

void AlertEngine::reset() {
    state_.clear();
    log_.clear();
    total_fired_ = 0;
}

bool AlertEngine::volume_active(const ProcessKey& key) const {
    auto it = state_.find(key);
    return it != state_.end() && it->second.volume_active;
}

bool AlertEngine::rate_active(const ProcessKey& key) const {
    auto it = state_.find(key);
    return it != state_.end() && it->second.rate_active;
}

std::vector<AlertEvent> AlertEngine::evaluate(const ProcessTracker& tracker) {
    std::vector<AlertEvent> fired;
    if (tracker.timeline().empty()) return fired;
    const SampleInfo& now = tracker.timeline().back();
    const WriteMetric metric = config_.metric;
    const char* metric_name = metric == WriteMetric::Storage ? "storage-layer writes" : "logical writes";

    for (const auto& entry : tracker.processes()) {
        const TrackedProcess& p = entry.second;
        if (p.status != SampleStatus::Ok || !p.has_write(metric)) continue;

        std::uint64_t written_now = 0;
        if (!p.history.empty() && p.history.back().sample == now.index) {
            written_now = metric == WriteMetric::Storage ? p.history.back().storage_write : p.history.back().logical_write;
        }
        auto it = state_.find(p.key);
        if (it == state_.end() && written_now == 0) continue;  // idle and nothing active: nothing to do
        State& st = it == state_.end() ? state_[p.key] : it->second;
        st.last_sample = now.index;

        if (config_.volume_enabled) {
            // The session total bounds every window, so the window sum is computed only for
            // processes that could have reached the threshold.
            const std::uint64_t bytes = p.session_write(metric) < config_.volume_bytes
                                            ? p.session_write(metric)
                                            : tracker.written_within(&p.key, metric, config_.volume_window_seconds);
            if (bytes >= config_.volume_bytes && config_.volume_bytes > 0) {
                if (!st.volume_active) {
                    st.volume_active = true;
                    AlertEvent e;
                    e.sample = now.index;
                    e.wall_ms = now.wall_ms;
                    e.key = p.key;
                    e.name = p.name;
                    e.kind = AlertKind::Volume;
                    e.metric = metric;
                    e.bytes = bytes;
                    e.seconds = config_.volume_window_seconds;
                    e.message = p.name + " (PID " + std::to_string(p.key.pid) + ") wrote " + format_bytes(bytes) +
                                (config_.volume_window_seconds > 0
                                     ? " within " + format_duration(config_.volume_window_seconds)
                                     : std::string(" in this session")) +
                                " (" + metric_name + "; threshold " + format_bytes(config_.volume_bytes) + ")";
                    fired.push_back(std::move(e));
                }
            } else {
                st.volume_active = false;
            }
        } else {
            st.volume_active = false;
        }

        if (config_.rate_enabled) {
            const double rate = p.write_rate(metric);
            if (p.state == ProcessState::Running && p.last_sample == now.index && now.interval_seconds > 0 &&
                rate >= config_.rate_bytes_per_second) {
                if (!st.in_run) {
                    st.in_run = true;
                    st.run_start = now.steady_seconds - now.interval_seconds;
                    st.run_min_rate = rate;
                } else {
                    st.run_min_rate = std::min(st.run_min_rate, rate);
                }
                const double duration = now.steady_seconds - st.run_start;
                if (!st.rate_active && duration + 1e-9 >= config_.rate_duration_seconds) {
                    st.rate_active = true;
                    AlertEvent e;
                    e.sample = now.index;
                    e.wall_ms = now.wall_ms;
                    e.key = p.key;
                    e.name = p.name;
                    e.kind = AlertKind::SustainedRate;
                    e.metric = metric;
                    e.rate = st.run_min_rate;
                    e.seconds = duration;
                    e.message = p.name + " (PID " + std::to_string(p.key.pid) + ") wrote at least " +
                                format_rate(st.run_min_rate) + " for " + format_duration(duration) + " (" +
                                metric_name + "; threshold " + format_rate(config_.rate_bytes_per_second) +
                                " for " + format_duration(config_.rate_duration_seconds) + ")";
                    fired.push_back(std::move(e));
                }
            } else {
                st.in_run = false;
                st.rate_active = false;
            }
        } else {
            st.in_run = false;
            st.rate_active = false;
        }
    }

    // Drop state that no longer matters: inactive entries, and processes the tracker forgot.
    for (auto it = state_.begin(); it != state_.end();) {
        const State& st = it->second;
        const bool idle = !st.volume_active && !st.rate_active && !st.in_run;
        if (idle || st.last_sample != now.index || tracker.find(it->first) == nullptr) {
            it = state_.erase(it);
        } else {
            ++it;
        }
    }

    for (const AlertEvent& e : fired) log_.push(e);
    total_fired_ += fired.size();
    return fired;
}

}  // namespace dww
