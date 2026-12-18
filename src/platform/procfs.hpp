#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "collector.hpp"

namespace dww {

enum class ReadStatus { Ok, NotFound, AccessDenied, Error };

struct FileRead {
    ReadStatus status = ReadStatus::Error;
    std::string content;
};

// Reads at most max_bytes of a small file (procfs files report size 0, so this reads to EOF).
// ENOENT and ESRCH map to NotFound (the process exited), EACCES and EPERM to AccessDenied.
FileRead read_small_file(const std::filesystem::path& path, std::size_t max_bytes = 4096);

using FileReader = std::function<FileRead(const std::filesystem::path&)>;

struct ProcStat {
    std::string comm;              // the kernel's 15-byte process name, not the command line
    std::uint64_t start_ticks = 0; // field 22: start time in clock ticks after boot
};

// Parses /proc/<pid>/stat. The name is the text between the first '(' and the last ')', so
// names containing spaces or parentheses are handled.
std::optional<ProcStat> parse_proc_stat(std::string_view content);

// Parses /proc/<pid>/io. Returns nullopt if neither wchar nor write_bytes is present.
std::optional<IoCounters> parse_proc_io(std::string_view content);

// Linux adapter. For every numeric directory under root it reads only two files: stat (name and
// start time) and io (counters). It never reads cmdline, environ, fd, maps or mem.
//
// /proc/<pid>/io is readable only for processes the user could ptrace (same user, or
// CAP_SYS_PTRACE); other processes are reported as AccessDenied. The root and the file reader
// can be replaced so tests run against fake /proc trees.
class ProcfsCollector final : public IoCollector {
public:
    explicit ProcfsCollector(std::filesystem::path root = "/proc", FileReader reader = {});
    CollectorInfo info() const override;
    Snapshot collect() override;

private:
    std::filesystem::path root_;
    FileReader reader_;
};

}  // namespace dww
