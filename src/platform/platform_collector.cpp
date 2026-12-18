#include "collector.hpp"
#include "procfs.hpp"
#include "windows_collector.hpp"

namespace dww {

std::unique_ptr<IoCollector> make_platform_collector() {
#if defined(_WIN32)
    return std::make_unique<WindowsCollector>();
#elif defined(__linux__)
    return std::make_unique<ProcfsCollector>("/proc");
#elif defined(__APPLE__)
    return std::make_unique<UnsupportedCollector>("macOS");
#else
    return std::make_unique<UnsupportedCollector>("this operating system");
#endif
}

}  // namespace dww
