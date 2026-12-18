// dww-workload: a controlled, self-cleaning write workload for trying out and testing Disk Write
// Watch. It writes a fixed amount of pseudo-random data to a new temporary file at an even pace,
// flushes it to the device, deletes the file, waits a moment so a monitor can take a final sample,
// and exits. It touches no other file.
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <io.h>
#include <process.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

int usage(const char* error) {
    if (error) std::fprintf(stderr, "dww-workload: %s\n\n", error);
    std::fprintf(error ? stderr : stdout,
                 "Usage: dww-workload [--mib N] [--seconds S] [--dir DIR] [--linger S]\n"
                 "\n"
                 "Writes N MiB (default 256, max 16384) of pseudo-random data to a new temporary file\n"
                 "in DIR (default: the system temporary directory) evenly over S seconds (default 10,\n"
                 "0 = as fast as possible), flushes it to the device, deletes the file, then waits\n"
                 "--linger seconds (default 3) before exiting so a monitor can take a final sample.\n");
    return error ? 2 : 0;
}

bool parse_number(const char* text, double min, double max, double& out) {
    char* end = nullptr;
    const double v = std::strtod(text, &end);
    if (end == text || *end != '\0' || !(v >= min && v <= max)) return false;
    out = v;
    return true;
}

long current_pid() {
#ifdef _WIN32
    return static_cast<long>(_getpid());
#else
    return static_cast<long>(getpid());
#endif
}

bool flush_to_device(std::FILE* f) {
    if (std::fflush(f) != 0) return false;
#ifdef _WIN32
    return _commit(_fileno(f)) == 0;
#else
    return fsync(fileno(f)) == 0;
#endif
}

}  // namespace

int main(int argc, char** argv) {
    double mib = 256, seconds = 10, linger = 3;
    fs::path dir;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") return usage(nullptr);
        if (i + 1 >= argc) return usage(("missing value for " + arg).c_str());
        const char* value = argv[++i];
        if (arg == "--mib") {
            if (!parse_number(value, 1, 16384, mib)) return usage("--mib must be between 1 and 16384");
        } else if (arg == "--seconds") {
            if (!parse_number(value, 0, 3600, seconds)) return usage("--seconds must be between 0 and 3600");
        } else if (arg == "--linger") {
            if (!parse_number(value, 0, 600, linger)) return usage("--linger must be between 0 and 600");
        } else if (arg == "--dir") {
            dir = value;
        } else {
            return usage(("unknown option " + arg).c_str());
        }
    }
    std::error_code ec;
    if (dir.empty()) dir = fs::temp_directory_path(ec);
    if (ec || !fs::is_directory(dir, ec)) {
        std::fprintf(stderr, "dww-workload: not a directory: %s\n", dir.string().c_str());
        return 1;
    }

    const long pid = current_pid();
    const fs::path file = dir / ("dww-workload-" + std::to_string(pid) + ".tmp");
    const auto chunks = static_cast<std::uint64_t>(mib);
    std::printf("dww-workload: pid %ld, writing %llu MiB to %s over %.1f s\n", pid,
                static_cast<unsigned long long>(chunks), file.string().c_str(), seconds);
    std::fflush(stdout);

#ifdef _WIN32
    std::FILE* f = _wfopen(file.c_str(), L"wbx");
#else
    std::FILE* f = std::fopen(file.c_str(), "wbx");
#endif
    if (f == nullptr) {
        std::fprintf(stderr, "dww-workload: cannot create %s: %s\n", file.string().c_str(), std::strerror(errno));
        return 1;
    }

    std::vector<unsigned char> chunk(1024 * 1024);
    std::uint64_t state = 0x9E3779B97F4A7C15ull ^ static_cast<std::uint64_t>(pid);
    const auto start = std::chrono::steady_clock::now();
    bool ok = true;
    for (std::uint64_t i = 0; i < chunks && ok; ++i) {
        for (auto& b : chunk) {  // xorshift64: incompressible, so compressing file systems still write it
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            b = static_cast<unsigned char>(state);
        }
        ok = std::fwrite(chunk.data(), 1, chunk.size(), f) == chunk.size();
        if (ok && (i + 1) % 16 == 0) ok = flush_to_device(f);
        if (seconds > 0) {
            const auto due = start + std::chrono::duration<double>(seconds * static_cast<double>(i + 1) /
                                                                   static_cast<double>(chunks));
            std::this_thread::sleep_until(std::chrono::time_point_cast<std::chrono::steady_clock::duration>(due));
        }
    }
    if (ok) ok = flush_to_device(f);
    std::fclose(f);
    fs::remove(file, ec);
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (!ok) {
        std::fprintf(stderr, "dww-workload: write failed (disk full?); the file was removed\n");
        return 1;
    }
    std::printf("dww-workload: wrote %llu MiB in %.1f s and deleted the file%s\n",
                static_cast<unsigned long long>(chunks), elapsed, ec ? " (delete failed!)" : "");
    std::fflush(stdout);
    if (linger > 0) std::this_thread::sleep_for(std::chrono::duration<double>(linger));
    return ec ? 1 : 0;
}
