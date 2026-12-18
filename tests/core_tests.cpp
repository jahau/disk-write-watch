// Unit tests for the core (tracker, alerts, history, CSV, formatting) using scripted snapshots.
#include <cmath>
#include <sstream>
#include <string>
#include <vector>

#include "alerts.hpp"
#include "collector.hpp"
#include "csv.hpp"
#include "format.hpp"
#include "harness.hpp"
#include "ring_buffer.hpp"
#include "tracker.hpp"

using namespace dww;

namespace {

constexpr std::uint64_t MiB = 1024ull * 1024;

ProcessSample proc(std::uint64_t pid, std::uint64_t start, const std::string& name, std::uint64_t logical_write,
                   std::optional<std::uint64_t> storage_write = std::nullopt) {
    ProcessSample s;
    s.key = {pid, start};
    s.name = name;
    s.counters.logical_write_bytes = logical_write;
    s.counters.storage_write_bytes = storage_write;
    s.counters.logical_read_bytes = 0;
    s.counters.write_operations = logical_write / 4096;
    return s;
}

ProcessSample denied(std::uint64_t pid, std::uint64_t start, const std::string& name) {
    ProcessSample s;
    s.key = {pid, start};
    s.name = name;
    s.status = SampleStatus::AccessDenied;
    return s;
}

Snapshot snap(double t, std::vector<ProcessSample> processes) {
    Snapshot s;
    s.steady_seconds = t;
    s.wall_ms = 1'700'000'000'000 + static_cast<std::int64_t>(t * 1000);
    s.processes = std::move(processes);
    return s;
}

bool near(double a, double b) { return std::fabs(a - b) < 1e-6 * (1 + std::fabs(b)); }

}  // namespace

TEST(ring_buffer_keeps_newest_within_capacity) {
    RingBuffer<int> rb(3);
    for (int i = 1; i <= 5; ++i) rb.push(i);
    CHECK_EQ(rb.size(), 3u);
    CHECK_EQ(rb.front(), 3);
    CHECK_EQ(rb.back(), 5);
    CHECK_EQ(rb[1], 4);
    rb.set_capacity(2);
    CHECK_EQ(rb.size(), 2u);
    CHECK_EQ(rb.front(), 4);
    rb.push(6);
    CHECK_EQ(rb.front(), 5);
    CHECK_EQ(rb.back(), 6);
    rb.set_capacity(4);
    rb.push(7);
    rb.push(8);
    CHECK_EQ(rb.size(), 4u);
    CHECK_EQ(rb.front(), 5);
    CHECK_EQ(rb.back(), 8);
    RingBuffer<int> zero(0);
    zero.push(1);
    CHECK(zero.empty());
}

TEST(format_helpers) {
    CHECK_EQ(format_bytes(std::uint64_t{0}), std::string("0 B"));
    CHECK_EQ(format_bytes(std::uint64_t{512}), std::string("512 B"));
    CHECK_EQ(format_bytes(std::uint64_t{1536}), std::string("1.50 KiB"));
    CHECK_EQ(format_bytes(25 * MiB), std::string("25.0 MiB"));
    CHECK_EQ(format_bytes(300 * MiB), std::string("300 MiB"));
    CHECK_EQ(format_rate(2.0 * MiB), std::string("2.00 MiB/s"));
    CHECK_EQ(format_duration(30), std::string("30 s"));
    CHECK_EQ(format_duration(2.5), std::string("2.5 s"));
    CHECK_EQ(format_duration(600), std::string("10 min"));
    CHECK_EQ(format_duration(90), std::string("1 min 30 s"));
    CHECK_EQ(format_duration(5400), std::string("1 h 30 min"));
    CHECK_EQ(format_utc(0), std::string("1970-01-01T00:00:00.000Z"));
    CHECK_EQ(format_utc(946684800123), std::string("2000-01-01T00:00:00.123Z"));
    CHECK_EQ(format_utc(1709210096000), std::string("2024-02-29T12:34:56.000Z"));
    CHECK_EQ(format_utc(-1), std::string("1969-12-31T23:59:59.999Z"));
}

TEST(sanitize_name_removes_controls_and_bidi) {
    CHECK_EQ(sanitize_name("bash"), std::string("bash"));
    CHECK_EQ(sanitize_name("a\nb\x1b[31m"), std::string("a?b?[31m"));
    CHECK_EQ(sanitize_name("evil\xE2\x80\xAEgnp.exe"), std::string("evil?gnp.exe"));  // U+202E
    CHECK_EQ(sanitize_name("caf\xC3\xA9"), std::string("caf\xC3\xA9"));
    CHECK_EQ(sanitize_name("bad\xFF"), std::string("bad\xEF\xBF\xBD"));
    CHECK_EQ(sanitize_name("\xC0\xAF"), std::string("\xEF\xBF\xBD\xEF\xBF\xBD"));  // overlong '/'
    CHECK_EQ(sanitize_name("abcdef", 4), std::string("abcd"));
    CHECK_EQ(sanitize_name("ab\xC3\xA9", 3), std::string("ab"));  // never cuts a character in half
}

TEST(tracker_first_snapshot_is_a_baseline) {
    ProcessTracker t;
    const auto r = t.update(snap(0, {proc(10, 1, "db", 500 * MiB, 400 * MiB)}));
    CHECK_EQ(r.readable, 1u);
    CHECK_EQ(r.started, 0u);
    const TrackedProcess* p = t.find({10, 1});
    REQUIRE(p != nullptr);
    CHECK_EQ(p->session_logical_write, 0u);
    CHECK_EQ(p->session_storage_write, 0u);
    CHECK(p->history.empty());
    CHECK_EQ(t.session_logical_write(), 0u);
}

TEST(tracker_computes_deltas_rates_and_totals) {
    ProcessTracker t;
    t.update(snap(0, {proc(10, 1, "db", 100 * MiB, 80 * MiB)}));
    const auto r = t.update(snap(2, {proc(10, 1, "db", 110 * MiB, 84 * MiB)}));
    CHECK(near(r.interval_seconds, 2));
    const TrackedProcess* p = t.find({10, 1});
    REQUIRE(p != nullptr);
    CHECK_EQ(p->session_logical_write, 10 * MiB);
    CHECK_EQ(p->session_storage_write, 4 * MiB);
    CHECK(near(p->logical_write_rate, 5.0 * MiB));
    CHECK(near(p->storage_write_rate, 2.0 * MiB));
    REQUIRE(p->history.size() == 1);
    CHECK_EQ(p->history.back().sample, 2u);
    CHECK_EQ(p->history.back().logical_write, 10 * MiB);

    t.update(snap(3, {proc(10, 1, "db", 110 * MiB, 84 * MiB)}));
    p = t.find({10, 1});
    CHECK(near(p->logical_write_rate, 0));
    CHECK_EQ(p->history.size(), 1u);  // idle intervals are not stored
    CHECK_EQ(t.session_logical_write(), 10 * MiB);
    CHECK_EQ(t.session_storage_write(), 4 * MiB);
    REQUIRE(t.timeline().size() == 3);
    CHECK_EQ(t.timeline()[1].logical_write, 10 * MiB);
    CHECK(near(t.timeline()[1].interval_seconds, 2));
}

TEST(tracker_counts_processes_started_during_the_session_from_zero) {
    ProcessTracker t;
    t.update(snap(0, {proc(10, 1, "db", 100 * MiB)}));
    const auto r = t.update(snap(1, {proc(10, 1, "db", 100 * MiB), proc(20, 5, "backup", 30 * MiB)}));
    CHECK_EQ(r.started, 1u);
    const TrackedProcess* p = t.find({20, 5});
    REQUIRE(p != nullptr);
    CHECK_EQ(p->session_logical_write, 30 * MiB);
    CHECK(near(p->logical_write_rate, 30.0 * MiB));
    CHECK_EQ(t.session_logical_write(), 30 * MiB);
}

TEST(tracker_separates_reused_pids) {
    ProcessTracker t;
    t.update(snap(0, {proc(42, 100, "old", 0)}));
    t.update(snap(1, {proc(42, 100, "old", 50 * MiB)}));
    // PID 42 now belongs to a new process with a smaller counter. It must not look like a reset of
    // the old process, nor inherit its total.
    const auto r = t.update(snap(2, {proc(42, 200, "new", 5 * MiB)}));
    CHECK_EQ(r.exited, 1u);
    CHECK_EQ(r.started, 1u);
    CHECK_EQ(r.resets, 0u);
    const TrackedProcess* old_p = t.find({42, 100});
    const TrackedProcess* new_p = t.find({42, 200});
    REQUIRE(old_p != nullptr);
    REQUIRE(new_p != nullptr);
    CHECK(old_p->state == ProcessState::Exited);
    CHECK_EQ(old_p->session_logical_write, 50 * MiB);
    CHECK(new_p->state == ProcessState::Running);
    CHECK_EQ(new_p->session_logical_write, 5 * MiB);
    CHECK_EQ(new_p->name, std::string("new"));
}

TEST(tracker_treats_decreasing_counters_as_resets) {
    ProcessTracker t;
    t.update(snap(0, {proc(7, 1, "svc", 100 * MiB, 100 * MiB)}));
    t.update(snap(1, {proc(7, 1, "svc", 110 * MiB, 110 * MiB)}));
    const auto r = t.update(snap(2, {proc(7, 1, "svc", 3 * MiB, 3 * MiB)}));
    CHECK_EQ(r.resets, 1u);
    const TrackedProcess* p = t.find({7, 1});
    REQUIRE(p != nullptr);
    CHECK_EQ(p->counter_resets, 1u);
    CHECK_EQ(p->session_logical_write, 10 * MiB);  // the reset interval counts nothing
    CHECK(near(p->logical_write_rate, 0));
    t.update(snap(3, {proc(7, 1, "svc", 5 * MiB, 4 * MiB)}));
    p = t.find({7, 1});
    CHECK_EQ(p->session_logical_write, 12 * MiB);  // counted again from the new baseline
    CHECK_EQ(p->session_storage_write, 11 * MiB);
}

TEST(tracker_marks_exited_processes_and_bounds_them) {
    TrackerConfig cfg;
    cfg.max_exited_processes = 2;
    ProcessTracker t(cfg);
    t.update(snap(0, {proc(1, 1, "a", 0), proc(2, 1, "b", 0), proc(3, 1, "c", 0), proc(4, 1, "d", 0)}));
    auto r = t.update(snap(1, {proc(2, 1, "b", 0), proc(3, 1, "c", 0), proc(4, 1, "d", 0)}));
    CHECK_EQ(r.exited, 1u);
    CHECK(t.find({1, 1})->state == ProcessState::Exited);
    t.update(snap(2, {proc(3, 1, "c", 0), proc(4, 1, "d", 0)}));
    t.update(snap(3, {proc(4, 1, "d", 0)}));
    CHECK_EQ(t.processes().size(), 3u);  // d plus the two most recently exited
    CHECK(t.find({1, 1}) == nullptr);    // the oldest exited entry was dropped
    CHECK(t.find({2, 1}) != nullptr);
    const TrackedProcess* d = t.find({4, 1});
    REQUIRE(d != nullptr);
    CHECK(d->state == ProcessState::Running);
    r = t.update(snap(4, {}));
    CHECK_EQ(r.exited, 1u);
    CHECK(t.find({4, 1})->state == ProcessState::Exited);
}

TEST(tracker_reports_access_denied_and_baselines_when_readable) {
    ProcessTracker t;
    auto r = t.update(snap(0, {denied(1, 1, "init"), proc(2, 1, "me", 0)}));
    CHECK_EQ(r.access_denied, 1u);
    CHECK_EQ(r.readable, 1u);
    const TrackedProcess* p = t.find({1, 1});
    REQUIRE(p != nullptr);
    CHECK(p->status == SampleStatus::AccessDenied);
    t.update(snap(1, {denied(1, 1, "init"), proc(2, 1, "me", 0)}));
    // Becomes readable (e.g. the monitor was given more rights): no spike from old counters.
    t.update(snap(2, {proc(1, 1, "init", 900 * MiB), proc(2, 1, "me", 0)}));
    p = t.find({1, 1});
    CHECK(p->status == SampleStatus::Ok);
    CHECK_EQ(p->session_logical_write, 0u);
    t.update(snap(3, {proc(1, 1, "init", 901 * MiB), proc(2, 1, "me", 0)}));
    CHECK_EQ(t.find({1, 1})->session_logical_write, 1 * MiB);
}

TEST(tracker_handles_missing_storage_counters) {
    ProcessTracker t;
    t.update(snap(0, {proc(5, 1, "win", 0)}));
    t.update(snap(1, {proc(5, 1, "win", 8 * MiB)}));
    const TrackedProcess* p = t.find({5, 1});
    REQUIRE(p != nullptr);
    CHECK(p->has_logical_write);
    CHECK(!p->has_storage_write);
    CHECK_EQ(p->session_logical_write, 8 * MiB);
    CHECK_EQ(p->session_storage_write, 0u);
}

TEST(tracker_failed_collection_does_not_end_processes) {
    ProcessTracker t;
    t.update(snap(0, {proc(5, 1, "x", 0)}));
    Snapshot bad = snap(1, {});
    bad.error = "Cannot list /proc";
    const auto r = t.update(bad);
    CHECK_EQ(r.error, std::string("Cannot list /proc"));
    CHECK_EQ(r.exited, 0u);
    CHECK(t.find({5, 1})->state == ProcessState::Running);
}

TEST(tracker_ignores_duplicate_entries_in_one_snapshot) {
    ProcessTracker t;
    t.update(snap(0, {proc(5, 1, "x", 0)}));
    t.update(snap(1, {proc(5, 1, "x", 1 * MiB), proc(5, 1, "x", 1 * MiB)}));
    CHECK_EQ(t.find({5, 1})->session_logical_write, 1 * MiB);
}

TEST(tracker_written_within_window) {
    ProcessTracker t;
    t.update(snap(0, {proc(1, 1, "w", 0)}));
    t.update(snap(10, {proc(1, 1, "w", 10 * MiB)}));
    t.update(snap(20, {proc(1, 1, "w", 30 * MiB)}));
    t.update(snap(30, {proc(1, 1, "w", 60 * MiB)}));
    const ProcessKey k{1, 1};
    // Counts the intervals that ended within the window.
    CHECK_EQ(t.written_within(&k, WriteMetric::Logical, 5), 30 * MiB);
    CHECK_EQ(t.written_within(&k, WriteMetric::Logical, 15), 50 * MiB);
    CHECK_EQ(t.written_within(&k, WriteMetric::Logical, 25), 60 * MiB);
    CHECK_EQ(t.written_within(&k, WriteMetric::Logical, 0), 60 * MiB);  // session
    CHECK_EQ(t.written_within(nullptr, WriteMetric::Logical, 15), 50 * MiB);
    CHECK_EQ(t.written_within(nullptr, WriteMetric::Logical, 0), 60 * MiB);
}

TEST(tracker_long_session_stays_bounded) {
    TrackerConfig cfg;
    cfg.history_samples = 600;
    cfg.max_exited_processes = 64;
    ProcessTracker t(cfg);
    const int samples = 5000;
    const std::uint64_t live = 200;
    std::uint64_t expected_total = 0;
    std::vector<std::uint64_t> counters(live, 0);
    std::vector<std::uint64_t> starts(live, 1);
    for (int i = 0; i < samples; ++i) {
        std::vector<ProcessSample> ps;
        ps.reserve(live);
        for (std::uint64_t p = 0; p < live; ++p) {
            // Every 50 samples one slot's process exits and a new one takes over its PID.
            if (i > 0 && p == static_cast<std::uint64_t>(i / 50) % live && i % 50 == 0) {
                ++starts[p];
                counters[p] = 0;
            }
            const std::uint64_t add = (p % 7 == 0) ? 4096 * (p + 1) : 0;
            counters[p] += add;
            if (i > 0) expected_total += add;
            ps.push_back(proc(p + 100, starts[p], "proc" + std::to_string(p), counters[p], counters[p]));
        }
        t.update(snap(i * 1.0, std::move(ps)));
    }
    CHECK(t.processes().size() <= live + cfg.max_exited_processes);
    CHECK_EQ(t.timeline().size(), cfg.history_samples);
    for (const auto& e : t.processes()) CHECK(e.second.history.size() <= cfg.history_samples);
    CHECK_EQ(t.session_logical_write(), expected_total);
    CHECK_EQ(t.session_storage_write(), expected_total);
    CHECK_EQ(t.sample_count(), static_cast<std::uint64_t>(samples));
    CHECK(!t.sample(1).has_value());  // aged out
    CHECK(t.sample(static_cast<std::uint64_t>(samples)).has_value());
}

TEST(tracker_reset_starts_a_new_session) {
    ProcessTracker t;
    t.update(snap(0, {proc(1, 1, "w", 0)}));
    t.update(snap(1, {proc(1, 1, "w", 5 * MiB)}));
    t.reset();
    CHECK(t.processes().empty());
    CHECK_EQ(t.sample_count(), 0u);
    t.update(snap(2, {proc(1, 1, "w", 5 * MiB)}));
    CHECK_EQ(t.find({1, 1})->session_logical_write, 0u);  // baseline again
}

TEST(alerts_volume_fires_once_per_episode) {
    ProcessTracker t;
    AlertConfig cfg;
    cfg.metric = WriteMetric::Logical;
    cfg.rate_enabled = false;
    cfg.volume_bytes = 100 * MiB;
    cfg.volume_window_seconds = 30;
    AlertEngine a(cfg);
    std::uint64_t c = 0;
    t.update(snap(0, {proc(1, 1, "w", c)}));
    CHECK(a.evaluate(t).empty());
    std::vector<std::size_t> fired_per_sample;
    for (int i = 1; i <= 6; ++i) {
        c += 40 * MiB;  // 40 MiB every 10 s: 120 MiB within 30 s from the third interval on
        t.update(snap(i * 10.0, {proc(1, 1, "w", c)}));
        fired_per_sample.push_back(a.evaluate(t).size());
    }
    CHECK_EQ(fired_per_sample[0], 0u);
    CHECK_EQ(fired_per_sample[1], 0u);
    CHECK_EQ(fired_per_sample[2], 1u);
    CHECK_EQ(fired_per_sample[3], 0u);  // still active: no repeat
    CHECK_EQ(fired_per_sample[5], 0u);
    CHECK(a.volume_active({1, 1}));
    // Quiet for long enough that the window empties, then a new burst fires again.
    for (int i = 7; i <= 10; ++i) {
        t.update(snap(i * 10.0, {proc(1, 1, "w", c)}));
        CHECK(a.evaluate(t).empty());
    }
    CHECK(!a.volume_active({1, 1}));
    c += 150 * MiB;
    t.update(snap(110, {proc(1, 1, "w", c)}));
    const auto fired = a.evaluate(t);
    REQUIRE(fired.size() == 1);
    CHECK(fired[0].kind == AlertKind::Volume);
    CHECK_EQ(fired[0].bytes, 150 * MiB);
    CHECK(fired[0].message.find("w (PID 1) wrote 150 MiB within 30 s") != std::string::npos);
    CHECK_EQ(a.total_fired(), 2u);
    CHECK_EQ(a.log().size(), 2u);
}

TEST(alerts_volume_session_window) {
    ProcessTracker t;
    AlertConfig cfg;
    cfg.rate_enabled = false;
    cfg.volume_bytes = 10 * MiB;
    cfg.volume_window_seconds = 0;
    AlertEngine a(cfg);
    t.update(snap(0, {proc(1, 1, "w", 0)}));
    a.evaluate(t);
    std::size_t total = 0;
    for (int i = 1; i <= 20; ++i) {
        t.update(snap(i * 100.0, {proc(1, 1, "w", static_cast<std::uint64_t>(i) * MiB)}));
        total += a.evaluate(t).size();
        if (i == 9) CHECK_EQ(total, 0u);
        if (i == 10) CHECK_EQ(total, 1u);
    }
    CHECK_EQ(total, 1u);
}

TEST(alerts_rate_requires_sustained_duration) {
    ProcessTracker t;
    AlertConfig cfg;
    cfg.volume_enabled = false;
    cfg.rate_bytes_per_second = 10.0 * MiB;
    cfg.rate_duration_seconds = 5;
    AlertEngine a(cfg);
    std::uint64_t c = 0;
    t.update(snap(0, {proc(1, 1, "w", c)}));
    a.evaluate(t);
    // Four seconds above the threshold, then a dip: no alert.
    for (int i = 1; i <= 4; ++i) {
        c += 20 * MiB;
        t.update(snap(i, {proc(1, 1, "w", c)}));
        CHECK(a.evaluate(t).empty());
    }
    c += 1 * MiB;
    t.update(snap(5, {proc(1, 1, "w", c)}));
    CHECK(a.evaluate(t).empty());
    // Five seconds above the threshold: fires once, at the fifth.
    std::size_t fired = 0;
    for (int i = 6; i <= 12; ++i) {
        c += 12 * MiB;
        t.update(snap(i, {proc(1, 1, "w", c)}));
        const auto f = a.evaluate(t);
        if (i < 10) CHECK(f.empty());
        if (i == 10) {
            REQUIRE(f.size() == 1);
            CHECK(f[0].kind == AlertKind::SustainedRate);
            CHECK(near(f[0].seconds, 5));
            CHECK(near(f[0].rate, 12.0 * MiB));
        }
        fired += f.size();
    }
    CHECK_EQ(fired, 1u);
    CHECK(a.rate_active({1, 1}));
    t.update(snap(13, {proc(1, 1, "w", c)}));  // stops writing
    a.evaluate(t);
    CHECK(!a.rate_active({1, 1}));
}

TEST(alerts_rate_ends_when_process_exits) {
    ProcessTracker t;
    AlertConfig cfg;
    cfg.volume_enabled = false;
    cfg.rate_bytes_per_second = 1.0 * MiB;
    cfg.rate_duration_seconds = 0;
    AlertEngine a(cfg);
    t.update(snap(0, {proc(1, 1, "w", 0)}));
    a.evaluate(t);
    t.update(snap(1, {proc(1, 1, "w", 5 * MiB)}));
    CHECK_EQ(a.evaluate(t).size(), 1u);
    t.update(snap(2, {}));
    CHECK(a.evaluate(t).empty());
    CHECK(!a.rate_active({1, 1}));
}

TEST(alerts_use_the_selected_metric) {
    ProcessTracker t;
    AlertConfig cfg;
    cfg.rate_enabled = false;
    cfg.volume_bytes = 50 * MiB;
    cfg.volume_window_seconds = 0;
    cfg.metric = WriteMetric::Storage;
    AlertEngine storage(cfg);
    cfg.metric = WriteMetric::Logical;
    AlertEngine logical(cfg);
    t.update(snap(0, {proc(1, 1, "w", 0, 0)}));
    // 80 MiB of logical writes (e.g. to a pipe) but only 10 MiB attributed to storage.
    t.update(snap(1, {proc(1, 1, "w", 80 * MiB, 10 * MiB)}));
    CHECK(storage.evaluate(t).empty());
    const auto f = logical.evaluate(t);
    REQUIRE(f.size() == 1);
    CHECK(f[0].metric == WriteMetric::Logical);
    CHECK(f[0].message.find("logical writes") != std::string::npos);
}

TEST(alerts_disabled_never_fire) {
    ProcessTracker t;
    AlertConfig cfg;
    cfg.volume_enabled = false;
    cfg.rate_enabled = false;
    AlertEngine a(cfg);
    t.update(snap(0, {proc(1, 1, "w", 0)}));
    t.update(snap(1, {proc(1, 1, "w", 100000 * MiB)}));
    CHECK(a.evaluate(t).empty());
}

TEST(alerts_ignore_inaccessible_processes) {
    ProcessTracker t;
    AlertConfig cfg;
    cfg.volume_bytes = 1;
    cfg.volume_window_seconds = 0;
    AlertEngine a(cfg);
    t.update(snap(0, {denied(1, 1, "root-only")}));
    t.update(snap(1, {denied(1, 1, "root-only")}));
    CHECK(a.evaluate(t).empty());
}

TEST(csv_text_escapes_and_neutralises_formulas) {
    CHECK_EQ(csv_text("bash"), std::string("bash"));
    CHECK_EQ(csv_text("a,b"), std::string("\"a,b\""));
    CHECK_EQ(csv_text("say \"hi\""), std::string("\"say \"\"hi\"\"\""));
    CHECK_EQ(csv_text("line\nbreak"), std::string("\"line\nbreak\""));
    CHECK_EQ(csv_text("=HYPERLINK(1)"), std::string("'=HYPERLINK(1)"));
    CHECK_EQ(csv_text("+1"), std::string("'+1"));
    CHECK_EQ(csv_text("-x"), std::string("'-x"));
    CHECK_EQ(csv_text("@sum"), std::string("'@sum"));
    CHECK_EQ(csv_text("=a,b"), std::string("\"'=a,b\""));
}

TEST(csv_exports_summary_history_and_alerts) {
    ProcessTracker t;
    AlertConfig cfg;
    cfg.rate_enabled = false;
    cfg.volume_bytes = 1 * MiB;
    cfg.volume_window_seconds = 0;
    AlertEngine a(cfg);
    t.update(snap(0, {proc(1, 1, "=calc", 0, 0), denied(2, 9, "root")}));
    a.evaluate(t);
    t.update(snap(2, {proc(1, 1, "=calc", 4 * MiB, 2 * MiB), denied(2, 9, "root")}));
    a.evaluate(t);

    std::ostringstream summary;
    write_summary_csv(summary, t);
    const std::string s = summary.str();
    CHECK(s.rfind("pid,start_id,name,status,state,", 0) == 0);
    CHECK(s.find("1,1,'=calc,ok,running,2023-11-14T22:13:20.000Z,2023-11-14T22:13:22.000Z,4194304,2097152,,0,,") !=
          std::string::npos);
    CHECK(s.find("2,9,root,access_denied,running,") != std::string::npos);
    CHECK(s.find(",2097152.0,1048576.0,0\r\n") != std::string::npos);

    std::ostringstream history;
    write_history_csv(history, t);
    CHECK_EQ(history.str(), std::string("sample,time_utc,interval_seconds,pid,start_id,name,logical_write_bytes,"
                                        "storage_write_bytes,logical_write_rate_bps,storage_write_rate_bps\r\n"
                                        "2,2023-11-14T22:13:22.000Z,2.0,1,1,'=calc,4194304,2097152,2097152.0,"
                                        "1048576.0\r\n"));

    std::ostringstream alerts;
    write_alerts_csv(alerts, a);
    const std::string al = alerts.str();
    CHECK(al.rfind("time_utc,sample,pid,start_id,name,alert,metric,bytes,rate_bps,seconds,message\r\n", 0) == 0);
    CHECK(al.find("2023-11-14T22:13:22.000Z,2,1,1,'=calc,write volume,logical,4194304,,0.0,") != std::string::npos);
}

TEST(scripted_collector_replays_then_repeats) {
    ScriptedCollector c(scripted_linux_like_info());
    c.push(snap(5, {proc(1, 1, "a", 0)}));
    const Snapshot first = c.collect();
    CHECK(near(first.steady_seconds, 5));
    const Snapshot again = c.collect();
    CHECK(near(again.steady_seconds, 6));
    CHECK_EQ(again.processes.size(), 1u);
    CHECK(c.info().has_storage_writes);
}

TEST(unsupported_collector_explains_itself) {
    UnsupportedCollector c("macOS");
    CHECK(!c.info().supported);
    CHECK(c.info().message.find("not implemented for macOS") != std::string::npos);
    const Snapshot s = c.collect();
    CHECK(s.processes.empty());
    CHECK(!s.error.empty());
}

int main(int argc, char** argv) { return harness::run_all(argc > 1 ? argv[1] : ""); }
