#include "procfs.hpp"

#include <cerrno>
#include <cstdio>
#include <system_error>
#include <vector>

#include "format.hpp"

namespace dww {

namespace fs = std::filesystem;

namespace {

std::optional<std::uint64_t> parse_u64(std::string_view s) {
    if (s.empty() || s.size() > 20) return std::nullopt;
    std::uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return std::nullopt;
        const auto digit = static_cast<std::uint64_t>(c - '0');
        if (v > (UINT64_MAX - digit) / 10) return std::nullopt;
        v = v * 10 + digit;
    }
    return v;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

}  // namespace

FileRead read_small_file(const fs::path& path, std::size_t max_bytes) {
    FileRead result;
    errno = 0;
#ifdef _WIN32
    std::FILE* f = _wfopen(path.c_str(), L"rb");
#elif defined(__linux__)
    std::FILE* f = std::fopen(path.c_str(), "re");  // O_CLOEXEC
#else
    std::FILE* f = std::fopen(path.c_str(), "r");
#endif
    if (f == nullptr) {
        const int e = errno;
        if (e == ENOENT || e == ESRCH || e == ENOTDIR) {
            result.status = ReadStatus::NotFound;
        } else if (e == EACCES || e == EPERM) {
            result.status = ReadStatus::AccessDenied;
        } else {
            result.status = ReadStatus::Error;
        }
        return result;
    }
    std::vector<char> buf(max_bytes);
    std::size_t total = 0;
    while (total < max_bytes) {
        const std::size_t n = std::fread(buf.data() + total, 1, max_bytes - total, f);
        if (n == 0) break;
        total += n;
    }
    const bool failed = std::ferror(f) != 0;
    const int e = errno;
    std::fclose(f);
    if (failed) {
        // Reading /proc/<pid>/io can fail with ESRCH (exited) or EACCES after open.
        result.status = (e == ESRCH || e == ENOENT) ? ReadStatus::NotFound
                        : (e == EACCES || e == EPERM) ? ReadStatus::AccessDenied
                                                      : ReadStatus::Error;
        return result;
    }
    result.status = ReadStatus::Ok;
    result.content.assign(buf.data(), total);
    return result;
}

std::optional<ProcStat> parse_proc_stat(std::string_view content) {
    const auto open = content.find('(');
    const auto close = content.rfind(')');
    if (open == std::string_view::npos || close == std::string_view::npos || close < open) return std::nullopt;
    ProcStat st;
    st.comm.assign(content.substr(open + 1, close - open - 1));

    // Fields after the name start with field 3 (state); starttime is field 22, the 20th of them.
    std::string_view rest = content.substr(close + 1);
    int field = 2;
    std::size_t pos = 0;
    while (pos < rest.size()) {
        while (pos < rest.size() && rest[pos] == ' ') ++pos;
        if (pos >= rest.size()) break;
        std::size_t end = rest.find(' ', pos);
        if (end == std::string_view::npos) end = rest.size();
        ++field;
        if (field == 22) {
            const auto v = parse_u64(trim(rest.substr(pos, end - pos)));
            if (!v) return std::nullopt;
            st.start_ticks = *v;
            return st;
        }
        pos = end;
    }
    return std::nullopt;
}

std::optional<IoCounters> parse_proc_io(std::string_view content) {
    IoCounters c;
    std::size_t pos = 0;
    while (pos < content.size()) {
        std::size_t end = content.find('\n', pos);
        if (end == std::string_view::npos) end = content.size();
        const std::string_view line = content.substr(pos, end - pos);
        pos = end + 1;
        const auto colon = line.find(':');
        if (colon == std::string_view::npos) continue;
        const std::string_view key = trim(line.substr(0, colon));
        const auto value = parse_u64(trim(line.substr(colon + 1)));
        if (!value) continue;
        if (key == "rchar") {
            c.logical_read_bytes = value;
        } else if (key == "wchar") {
            c.logical_write_bytes = value;
        } else if (key == "syscw") {
            c.write_operations = value;
        } else if (key == "read_bytes") {
            c.storage_read_bytes = value;
        } else if (key == "write_bytes") {
            c.storage_write_bytes = value;
        } else if (key == "cancelled_write_bytes") {
            c.cancelled_write_bytes = value;
        }
    }
    if (!c.logical_write_bytes && !c.storage_write_bytes) return std::nullopt;
    return c;
}

ProcfsCollector::ProcfsCollector(fs::path root, FileReader reader)
    : root_(std::move(root)), reader_(std::move(reader)) {
    if (!reader_) reader_ = [](const fs::path& p) { return read_small_file(p); };
}

CollectorInfo ProcfsCollector::info() const {
    CollectorInfo info;
    info.name = "Linux procfs (/proc/<pid>/io)";
    info.has_logical_writes = true;
    info.has_storage_writes = true;
    info.logical_write_label = "wchar";
    info.storage_write_label = "write_bytes";
    info.message =
        "write_bytes counts bytes the kernel attributes to the process at the storage layer when it "
        "dirties page-cache pages; wchar counts bytes passed to write() and similar calls, including "
        "pipes, sockets and terminals. Neither is the amount physically written to flash.";
    info.access_denied_hint =
        "Linux shows /proc/<pid>/io only for your own processes, unless the monitor runs as root or with "
        "CAP_SYS_PTRACE. Disk Write Watch does not need or ask for these rights; other users' processes "
        "and system services are listed as \"Access denied\".";
    return info;
}

Snapshot ProcfsCollector::collect() {
    Snapshot snap;
    stamp_now(snap);
    std::error_code ec;
    fs::directory_iterator it(root_, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        snap.error = "Cannot list " + root_.string() + ": " + ec.message();
        return snap;
    }
    const fs::directory_iterator end;
    for (; it != end; it.increment(ec)) {
        if (ec) {
            snap.error = "Listing " + root_.string() + " stopped early: " + ec.message();
            break;
        }
        const fs::path& dir = it->path();
        const std::string leaf = dir.filename().string();
        const auto pid = parse_u64(leaf);
        if (!pid) continue;

        const FileRead stat = reader_(dir / "stat");
        if (stat.status == ReadStatus::NotFound) continue;  // exited after the listing

        ProcessSample s;
        s.key.pid = *pid;
        if (stat.status != ReadStatus::Ok) {
            // stat is normally world-readable; this happens with hidepid or similar hardening.
            s.status = SampleStatus::AccessDenied;
            s.name = "(unknown)";
            snap.processes.push_back(std::move(s));
            continue;
        }
        const auto parsed = parse_proc_stat(stat.content);
        if (!parsed) continue;
        s.key.start_id = parsed->start_ticks;
        s.name = sanitize_name(parsed->comm, 64);

        const FileRead io = reader_(dir / "io");
        switch (io.status) {
            case ReadStatus::Ok: {
                const auto counters = parse_proc_io(io.content);
                if (counters) {
                    s.counters = *counters;
                } else {
                    s.status = SampleStatus::Unavailable;
                }
                break;
            }
            case ReadStatus::AccessDenied: s.status = SampleStatus::AccessDenied; break;
            case ReadStatus::NotFound: {
                std::error_code ec2;
                if (!fs::exists(dir, ec2)) continue;  // exited between the two reads
                s.status = SampleStatus::Unavailable;  // kernel without task I/O accounting
                break;
            }
            case ReadStatus::Error: s.status = SampleStatus::Unavailable; break;
        }
        snap.processes.push_back(std::move(s));
    }
    return snap;
}

}  // namespace dww
