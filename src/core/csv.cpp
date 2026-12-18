#include "csv.hpp"

#include <algorithm>
#include <cstdio>
#include <tuple>
#include <vector>

#include "format.hpp"

namespace dww {

namespace {

std::string number(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.1f", v);
    return buf;
}

std::string optional_number(bool present, std::uint64_t v) { return present ? std::to_string(v) : std::string(); }

const char* state_name(const TrackedProcess& p) { return p.state == ProcessState::Running ? "running" : "exited"; }

}  // namespace

std::string csv_text(std::string_view value) {
    std::string v(value);
    if (!v.empty() && (v[0] == '=' || v[0] == '+' || v[0] == '-' || v[0] == '@' || v[0] == '\t' || v[0] == '\r')) {
        v.insert(v.begin(), '\'');
    }
    if (v.find_first_of(",\"\r\n") == std::string::npos) return v;
    std::string out = "\"";
    for (char c : v) {
        if (c == '"') out += '"';
        out += c;
    }
    out += '"';
    return out;
}

void write_summary_csv(std::ostream& out, const ProcessTracker& tracker) {
    out << "pid,start_id,name,status,state,first_seen_utc,last_seen_utc,"
           "session_logical_write_bytes,session_storage_write_bytes,session_cancelled_write_bytes,"
           "session_logical_read_bytes,session_storage_read_bytes,session_write_operations,"
           "last_logical_write_rate_bps,last_storage_write_rate_bps,counter_resets\r\n";

    std::vector<const TrackedProcess*> rows;
    rows.reserve(tracker.processes().size());
    for (const auto& entry : tracker.processes()) rows.push_back(&entry.second);
    std::sort(rows.begin(), rows.end(), [](const TrackedProcess* a, const TrackedProcess* b) {
        return std::make_tuple(b->session_logical_write, a->key.pid, a->key.start_id) <
               std::make_tuple(a->session_logical_write, b->key.pid, b->key.start_id);
    });

    for (const TrackedProcess* p : rows) {
        const bool ok = p->status == SampleStatus::Ok;
        const bool lw = ok && p->has_logical_write;
        const bool sw = ok && p->has_storage_write;
        out << p->key.pid << ',' << p->key.start_id << ',' << csv_text(p->name) << ',' << to_string(p->status) << ','
            << state_name(*p) << ',' << format_utc(p->first_seen_wall_ms) << ',' << format_utc(p->last_seen_wall_ms)
            << ',' << optional_number(lw, p->session_logical_write) << ','
            << optional_number(sw, p->session_storage_write) << ','
            << optional_number(ok && p->last.cancelled_write_bytes.has_value(), p->session_cancelled_write) << ','
            << optional_number(ok && p->last.logical_read_bytes.has_value(), p->session_logical_read) << ','
            << optional_number(ok && p->last.storage_read_bytes.has_value(), p->session_storage_read) << ','
            << optional_number(ok && p->last.write_operations.has_value(), p->session_write_operations) << ','
            << (lw ? number(p->logical_write_rate) : std::string()) << ','
            << (sw ? number(p->storage_write_rate) : std::string()) << ',' << p->counter_resets << "\r\n";
    }
}

void write_history_csv(std::ostream& out, const ProcessTracker& tracker) {
    out << "sample,time_utc,interval_seconds,pid,start_id,name,logical_write_bytes,storage_write_bytes,"
           "logical_write_rate_bps,storage_write_rate_bps\r\n";

    struct Row {
        std::uint64_t sample;
        const TrackedProcess* process;
        const HistoryPoint* point;
    };
    std::vector<Row> rows;
    for (const auto& entry : tracker.processes()) {
        const TrackedProcess& p = entry.second;
        for (std::size_t i = 0; i < p.history.size(); ++i) rows.push_back({p.history[i].sample, &p, &p.history[i]});
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        return std::make_tuple(a.sample, a.process->key.pid, a.process->key.start_id) <
               std::make_tuple(b.sample, b.process->key.pid, b.process->key.start_id);
    });

    for (const Row& r : rows) {
        const auto s = tracker.sample(r.sample);
        if (!s) continue;  // older than the kept timeline
        const TrackedProcess& p = *r.process;
        const double interval = s->interval_seconds;
        out << r.sample << ',' << format_utc(s->wall_ms) << ',' << number(interval) << ',' << p.key.pid << ','
            << p.key.start_id << ',' << csv_text(p.name) << ','
            << optional_number(p.has_logical_write, r.point->logical_write) << ','
            << optional_number(p.has_storage_write, r.point->storage_write) << ','
            << (p.has_logical_write && interval > 0 ? number(static_cast<double>(r.point->logical_write) / interval)
                                                    : std::string())
            << ','
            << (p.has_storage_write && interval > 0 ? number(static_cast<double>(r.point->storage_write) / interval)
                                                    : std::string())
            << "\r\n";
    }
}

void write_alerts_csv(std::ostream& out, const AlertEngine& alerts) {
    out << "time_utc,sample,pid,start_id,name,alert,metric,bytes,rate_bps,seconds,message\r\n";
    const auto& log = alerts.log();
    for (std::size_t i = 0; i < log.size(); ++i) {
        const AlertEvent& e = log[i];
        out << format_utc(e.wall_ms) << ',' << e.sample << ',' << e.key.pid << ',' << e.key.start_id << ','
            << csv_text(e.name) << ',' << csv_text(to_string(e.kind)) << ',' << to_string(e.metric) << ','
            << (e.kind == AlertKind::Volume ? std::to_string(e.bytes) : std::string()) << ','
            << (e.kind == AlertKind::SustainedRate ? number(e.rate) : std::string()) << ',' << number(e.seconds) << ','
            << csv_text(e.message) << "\r\n";
    }
}

}  // namespace dww
