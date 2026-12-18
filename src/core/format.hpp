#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace dww {

// "0 B", "512 B", "1.5 KiB", "12.3 MiB", "4.00 GiB" (binary units).
std::string format_bytes(std::uint64_t bytes);
std::string format_bytes(double bytes);
// format_bytes + "/s".
std::string format_rate(double bytes_per_second);
// "45 s", "10 min", "1 h 30 min".
std::string format_duration(double seconds);
// "2026-12-18T10:15:30.250Z" (UTC, milliseconds).
std::string format_utc(std::int64_t wall_ms);
// Replaces control characters and invalid UTF-8 so an untrusted process name is safe to show or
// export, and caps its length.
std::string sanitize_name(std::string_view name, std::size_t max_bytes = 255);

}  // namespace dww
