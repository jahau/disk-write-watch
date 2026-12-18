#include "windows_collector.hpp"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <iterator>
#include <string>
#include <vector>

#include "format.hpp"

namespace dww {

namespace {

// Samples to wait before trying again to open a process that was refused.
constexpr std::uint64_t kRetryRefusedAfter = 10;

std::string narrow(const wchar_t* text) {
    const int len = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return std::string();
    std::string out(static_cast<std::size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), len, nullptr, nullptr);
    out.resize(static_cast<std::size_t>(len - 1));
    return out;
}

std::uint64_t filetime_value(const FILETIME& ft) {
    return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

// Executable file name (not the path, not the command line) of an opened process.
std::string image_name(HANDLE h) {
    std::vector<wchar_t> buf(1024);
    DWORD len = static_cast<DWORD>(buf.size());
    if (!QueryFullProcessImageNameW(h, 0, buf.data(), &len)) return std::string();
    std::wstring path(buf.data(), len);
    const auto slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) path.erase(0, slash + 1);
    return sanitize_name(narrow(path.c_str()), 128);
}

std::vector<DWORD> list_pids() {
    std::vector<DWORD> pids(1024);
    for (;;) {
        DWORD bytes = 0;
        const auto capacity = static_cast<DWORD>(pids.size() * sizeof(DWORD));
        if (!EnumProcesses(pids.data(), capacity, &bytes)) return {};
        if (bytes < capacity) {
            pids.resize(bytes / sizeof(DWORD));
            return pids;
        }
        pids.resize(pids.size() * 2);  // the buffer was full: there may be more
    }
}

}  // namespace

WindowsCollector::~WindowsCollector() {
    for (auto& entry : open_) CloseHandle(static_cast<HANDLE>(entry.second.handle));
}

CollectorInfo WindowsCollector::info() const {
    CollectorInfo info;
    info.name = "Windows process I/O counters (GetProcessIoCounters)";
    info.has_logical_writes = true;
    info.has_storage_writes = false;
    info.logical_write_label = "WriteTransferCount";
    info.message =
        "WriteTransferCount counts bytes passed to write operations of every kind, including network "
        "and device I/O and writes absorbed by the file cache. It is not the amount written to disk, "
        "and says nothing about SSD wear.";
    info.access_denied_hint =
        "Windows lets only administrators query protected processes and many processes of other accounts "
        "(services, System). Disk Write Watch does not need or ask for administrator rights; those "
        "processes are listed as \"Access denied\".";
    return info;
}

Snapshot WindowsCollector::collect() {
    Snapshot snap;
    stamp_now(snap);
    ++generation_;

    const std::vector<DWORD> pids = list_pids();
    if (pids.empty()) {
        snap.error = "EnumProcesses failed (error " + std::to_string(GetLastError()) + ")";
        return snap;
    }
    bool missing_names = false;
    snap.processes.reserve(pids.size());

    for (const DWORD pid : pids) {
        if (pid == 0) continue;  // System Idle Process: a placeholder without I/O counters

        ProcessSample s;
        s.key.pid = pid;

        // A process that refused access recently: do not ask again on every sample.
        if (auto r = refused_.find(pid); r != refused_.end()) {
            if (generation_ < r->second.retry_at) {
                r->second.seen = generation_;
                s.status = r->second.status;
                s.name = r->second.name;
                missing_names = missing_names || s.name.empty();
                snap.processes.push_back(std::move(s));
                continue;
            }
            refused_.erase(r);
        }

        auto o = open_.find(pid);
        if (o == open_.end()) {
            HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (h == nullptr) {
                const DWORD err = GetLastError();
                if (err == ERROR_INVALID_PARAMETER) continue;  // exited after the listing
                Refused rf;
                rf.status = err == ERROR_ACCESS_DENIED ? SampleStatus::AccessDenied : SampleStatus::Unavailable;
                rf.retry_at = generation_ + kRetryRefusedAfter;
                rf.seen = generation_;
                s.status = rf.status;
                refused_[pid] = std::move(rf);
                missing_names = true;
                snap.processes.push_back(std::move(s));
                continue;
            }
            Open op;
            op.handle = h;
            FILETIME created{}, exited{}, kernel{}, user{};
            if (GetProcessTimes(h, &created, &exited, &kernel, &user)) op.start_id = filetime_value(created);
            op.name = image_name(h);
            o = open_.emplace(pid, std::move(op)).first;
        }
        Open& op = o->second;
        op.seen = generation_;
        s.key.start_id = op.start_id;
        s.name = op.name;
        missing_names = missing_names || s.name.empty();

        IO_COUNTERS io{};
        if (GetProcessIoCounters(static_cast<HANDLE>(op.handle), &io)) {
            s.counters.logical_read_bytes = io.ReadTransferCount;
            s.counters.logical_write_bytes = io.WriteTransferCount;
            s.counters.write_operations = io.WriteOperationCount;
        } else {
            s.status = GetLastError() == ERROR_ACCESS_DENIED ? SampleStatus::AccessDenied : SampleStatus::Unavailable;
        }
        snap.processes.push_back(std::move(s));
    }

    // Processes that cannot be opened (and a few special ones such as System) have no image name
    // through a handle. A Toolhelp snapshot lists every name without opening anything; it is slow
    // (tens of milliseconds), so it runs only when a name is missing, which after the first sample
    // happens only when new inaccessible processes start.
    if (missing_names) {
        HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (list != INVALID_HANDLE_VALUE) {
            std::unordered_map<std::uint32_t, std::string> names;
            PROCESSENTRY32W entry{};
            entry.dwSize = sizeof entry;
            for (BOOL more = Process32FirstW(list, &entry); more; more = Process32NextW(list, &entry)) {
                names[entry.th32ProcessID] = sanitize_name(narrow(entry.szExeFile), 128);
            }
            CloseHandle(list);
            for (ProcessSample& s : snap.processes) {
                if (!s.name.empty()) continue;
                const auto pid = static_cast<std::uint32_t>(s.key.pid);
                auto n = names.find(pid);
                s.name = n != names.end() && !n->second.empty() ? n->second : "(unknown)";
                if (auto r = refused_.find(pid); r != refused_.end()) r->second.name = s.name;
                if (auto op = open_.find(pid); op != open_.end()) op->second.name = s.name;
            }
        }
    }

    // Close handles of processes that are gone, so their PIDs can be reused.
    for (auto it = open_.begin(); it != open_.end();) {
        if (it->second.seen != generation_) {
            CloseHandle(static_cast<HANDLE>(it->second.handle));
            it = open_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = refused_.begin(); it != refused_.end();) {
        it = it->second.seen != generation_ ? refused_.erase(it) : std::next(it);
    }
    return snap;
}

}  // namespace dww

#endif  // _WIN32
