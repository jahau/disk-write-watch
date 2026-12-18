// Tests for the platform adapters: the procfs parser and collector against fake /proc trees (on
// every platform), and the real adapter of the platform the tests run on.
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "collector.hpp"
#include "harness.hpp"
#include "procfs.hpp"
#include "self_usage.hpp"
#include "tracker.hpp"

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

using namespace dww;
namespace fs = std::filesystem;

namespace {

constexpr std::uint64_t MiB = 1024ull * 1024;

std::uint64_t own_pid() {
#ifdef _WIN32
    return static_cast<std::uint64_t>(_getpid());
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

// A temporary directory removed at the end of the test.
struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& name) {
        path = fs::temp_directory_path() /
               (name + "-" + std::to_string(own_pid()) + "-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void write_file(const fs::path& p, const std::string& content) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << content;
}

std::string stat_line(int pid, const std::string& comm, std::uint64_t start) {
    // Fields 3..21 are placeholders; field 22 is the start time.
    std::string s = std::to_string(pid) + " (" + comm + ") S";
    for (int field = 4; field <= 21; ++field) s += " " + std::to_string(field);
    s += " " + std::to_string(start) + " 1000 2000\n";
    return s;
}

std::string io_text(std::uint64_t wchar, std::uint64_t write_bytes) {
    return "rchar: 1000\nwchar: " + std::to_string(wchar) + "\nsyscr: 10\nsyscw: 20\nread_bytes: 4096\nwrite_bytes: " +
           std::to_string(write_bytes) + "\ncancelled_write_bytes: 512\n";
}

const ProcessSample* find_pid(const Snapshot& s, std::uint64_t pid) {
    for (const auto& p : s.processes)
        if (p.key.pid == pid) return &p;
    return nullptr;
}

}  // namespace

TEST(parse_proc_stat_handles_awkward_names) {
    auto st = parse_proc_stat(stat_line(42, "bash", 12345));
    REQUIRE(st.has_value());
    CHECK_EQ(st->comm, std::string("bash"));
    CHECK_EQ(st->start_ticks, 12345u);
    st = parse_proc_stat(stat_line(43, "a) (b c", 777));  // spaces and parentheses in the name
    REQUIRE(st.has_value());
    CHECK_EQ(st->comm, std::string("a) (b c"));
    CHECK_EQ(st->start_ticks, 777u);
    CHECK(!parse_proc_stat("42 (x) S 1 2 3").has_value());  // truncated
    CHECK(!parse_proc_stat("garbage").has_value());
}

TEST(parse_proc_io_reads_all_counters) {
    const auto io = parse_proc_io(io_text(5000, 8192));
    REQUIRE(io.has_value());
    CHECK_EQ(*io->logical_read_bytes, 1000u);
    CHECK_EQ(*io->logical_write_bytes, 5000u);
    CHECK_EQ(*io->write_operations, 20u);
    CHECK_EQ(*io->storage_read_bytes, 4096u);
    CHECK_EQ(*io->storage_write_bytes, 8192u);
    CHECK_EQ(*io->cancelled_write_bytes, 512u);
    CHECK(!parse_proc_io("").has_value());
    CHECK(!parse_proc_io("rchar: 5\n").has_value());
    const auto partial = parse_proc_io("wchar: 7\nwrite_bytes: oops\n");
    REQUIRE(partial.has_value());
    CHECK_EQ(*partial->logical_write_bytes, 7u);
    CHECK(!partial->storage_write_bytes.has_value());
    CHECK(!parse_proc_io("wchar: 99999999999999999999999\n").has_value());  // overflow is rejected
}

TEST(procfs_collector_reads_a_fake_tree) {
    TempDir root("dww-fakeproc");
    write_file(root.path / "100" / "stat", stat_line(100, "writer", 5000));
    write_file(root.path / "100" / "io", io_text(10 * MiB, 8 * MiB));
    write_file(root.path / "1" / "stat", stat_line(1, "systemd", 1));
    write_file(root.path / "1" / "io", io_text(1, 1));  // made unreadable by the reader below
    write_file(root.path / "200" / "stat", stat_line(200, "noacct", 6000));  // no io file: no accounting
    write_file(root.path / "300" / "io", io_text(1, 1));                     // no stat: exited, skipped
    write_file(root.path / "400" / "stat", "400 broken");                    // malformed: skipped
    write_file(root.path / "500" / "stat", stat_line(500, "bad\x1b[2Jname", 7000));
    write_file(root.path / "500" / "io", io_text(0, 0));
    write_file(root.path / "net" / "dev", "not a process");
    write_file(root.path / "uptime", "1.0 2.0");

    const fs::path denied_io = root.path / "1" / "io";
    ProcfsCollector c(root.path, [denied_io](const fs::path& p) {
        if (p == denied_io) return FileRead{ReadStatus::AccessDenied, {}};
        return read_small_file(p);
    });
    CHECK(c.info().has_storage_writes);
    const Snapshot s = c.collect();
    CHECK(s.error.empty());
    CHECK_EQ(s.processes.size(), 4u);

    const ProcessSample* w = find_pid(s, 100);
    REQUIRE(w != nullptr);
    CHECK(w->status == SampleStatus::Ok);
    CHECK_EQ(w->name, std::string("writer"));
    CHECK_EQ(w->key.start_id, 5000u);
    CHECK_EQ(*w->counters.logical_write_bytes, 10 * MiB);
    CHECK_EQ(*w->counters.storage_write_bytes, 8 * MiB);

    const ProcessSample* d = find_pid(s, 1);
    REQUIRE(d != nullptr);
    CHECK(d->status == SampleStatus::AccessDenied);
    CHECK_EQ(d->name, std::string("systemd"));
    CHECK(!d->counters.logical_write_bytes.has_value());

    const ProcessSample* u = find_pid(s, 200);
    REQUIRE(u != nullptr);
    CHECK(u->status == SampleStatus::Unavailable);

    const ProcessSample* n = find_pid(s, 500);
    REQUIRE(n != nullptr);
    CHECK_EQ(n->name, std::string("bad?[2Jname"));

    CHECK(find_pid(s, 300) == nullptr);
    CHECK(find_pid(s, 400) == nullptr);
}

TEST(procfs_collector_follows_pid_reuse_in_a_fake_tree) {
    TempDir root("dww-fakeproc");
    write_file(root.path / "100" / "stat", stat_line(100, "first", 5000));
    write_file(root.path / "100" / "io", io_text(0, 0));
    ProcfsCollector c(root.path);
    ProcessTracker t;
    t.update(c.collect());
    write_file(root.path / "100" / "io", io_text(4 * MiB, 4 * MiB));
    t.update(c.collect());
    // The process exits and a new one gets PID 100.
    write_file(root.path / "100" / "stat", stat_line(100, "second", 9000));
    write_file(root.path / "100" / "io", io_text(1 * MiB, 0));
    t.update(c.collect());
    const TrackedProcess* first = t.find({100, 5000});
    const TrackedProcess* second = t.find({100, 9000});
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    CHECK(first->state == ProcessState::Exited);
    CHECK_EQ(first->session_storage_write, 4 * MiB);
    CHECK_EQ(second->session_logical_write, 1 * MiB);
    CHECK_EQ(second->name, std::string("second"));
}

TEST(procfs_collector_reports_a_missing_root) {
    ProcfsCollector c(fs::temp_directory_path() / "dww-does-not-exist-4f1c2a");
    const Snapshot s = c.collect();
    CHECK(s.processes.empty());
    CHECK(s.error.find("Cannot list") == 0);
}

TEST(read_small_file_maps_missing_files) {
    const FileRead r = read_small_file(fs::temp_directory_path() / "dww-missing-5d1e" / "io");
    CHECK(r.status == ReadStatus::NotFound);
}

TEST(self_usage_is_available) {
    const auto u = read_self_usage();
    REQUIRE(u.has_value());
    CHECK(u->cpu_seconds >= 0);
    CHECK(u->peak_resident_bytes > 0);
#if defined(_WIN32) || defined(__linux__)
    CHECK(u->resident_bytes > 0);
#endif
}

TEST(platform_collector_sees_own_writes) {
    auto collector = make_platform_collector();
    if (!collector->info().supported) SKIP(collector->info().message);
    const Snapshot before = collector->collect();
    CHECK(before.error.empty());
    const ProcessSample* me = find_pid(before, own_pid());
    REQUIRE(me != nullptr);
    CHECK(me->status == SampleStatus::Ok);
    CHECK(me->key.start_id != 0);
    REQUIRE(me->counters.logical_write_bytes.has_value());
    const std::uint64_t start_value = *me->counters.logical_write_bytes;
    const ProcessKey key = me->key;

    TempDir dir("dww-platform");
    {
        std::ofstream out(dir.path / "data.bin", std::ios::binary);
        const std::string chunk(1024 * 1024, 'x');
        for (int i = 0; i < 8; ++i) out.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    }
    const Snapshot after = collector->collect();
    const ProcessSample* me2 = find_pid(after, own_pid());
    REQUIRE(me2 != nullptr);
    CHECK(me2->key == key);  // same identity across samples
    REQUIRE(me2->counters.logical_write_bytes.has_value());
    CHECK(*me2->counters.logical_write_bytes >= start_value + 8 * MiB);

    std::size_t denied = 0;
    for (const auto& p : after.processes)
        if (p.status == SampleStatus::AccessDenied) ++denied;
    std::printf("  %zu processes, %zu inaccessible to this user\n", after.processes.size(), denied);
#if defined(__linux__)
    // Without CAP_SYS_PTRACE, /proc/1/io (owned by root) is not readable.
    if (geteuid() != 0) {
        const ProcessSample* init = find_pid(after, 1);
        if (init != nullptr) CHECK(init->status == SampleStatus::AccessDenied);
    }
#endif
}

int main(int argc, char** argv) { return harness::run_all(argc > 1 ? argv[1] : ""); }
