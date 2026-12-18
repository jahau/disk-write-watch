#include "format.hpp"

#include <cmath>
#include <cstdio>

namespace dww {

std::string format_bytes(double bytes) {
    if (!(bytes > 0)) return "0 B";
    static const char* const units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
    int unit = 0;
    double v = bytes;
    while (v >= 1024.0 && unit < 5) {
        v /= 1024.0;
        ++unit;
    }
    char buf[32];
    if (unit == 0) {
        std::snprintf(buf, sizeof buf, "%.0f B", v);
    } else if (v < 10) {
        std::snprintf(buf, sizeof buf, "%.2f %s", v, units[unit]);
    } else if (v < 100) {
        std::snprintf(buf, sizeof buf, "%.1f %s", v, units[unit]);
    } else {
        std::snprintf(buf, sizeof buf, "%.0f %s", v, units[unit]);
    }
    return buf;
}

std::string format_bytes(std::uint64_t bytes) { return format_bytes(static_cast<double>(bytes)); }

std::string format_rate(double bytes_per_second) { return format_bytes(bytes_per_second) + "/s"; }

std::string format_duration(double seconds) {
    if (!(seconds > 0)) return "0 s";
    char buf[48];
    if (seconds < 60) {
        if (seconds < 10 && std::floor(seconds) != seconds) {
            std::snprintf(buf, sizeof buf, "%.1f s", seconds);
        } else {
            std::snprintf(buf, sizeof buf, "%.0f s", seconds);
        }
        return buf;
    }
    const auto total = static_cast<long long>(std::llround(seconds));
    const long long h = total / 3600;
    const long long m = (total % 3600) / 60;
    const long long s = total % 60;
    if (h > 0) {
        if (m > 0) {
            std::snprintf(buf, sizeof buf, "%lld h %lld min", h, m);
        } else {
            std::snprintf(buf, sizeof buf, "%lld h", h);
        }
    } else if (s > 0) {
        std::snprintf(buf, sizeof buf, "%lld min %lld s", m, s);
    } else {
        std::snprintf(buf, sizeof buf, "%lld min", m);
    }
    return buf;
}

std::string format_utc(std::int64_t wall_ms) {
    // Civil date from days since 1970-01-01 (Howard Hinnant's algorithm); avoids gmtime's
    // platform differences and thread-safety issues.
    std::int64_t ms = wall_ms % 1000;
    std::int64_t secs = wall_ms / 1000;
    if (ms < 0) {
        ms += 1000;
        --secs;
    }
    std::int64_t days = secs / 86400;
    std::int64_t rem = secs % 86400;
    if (rem < 0) {
        rem += 86400;
        --days;
    }
    const std::int64_t z = days + 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const std::int64_t doe = z - era * 146097;
    const std::int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    std::int64_t y = yoe + era * 400;
    const std::int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const std::int64_t mp = (5 * doy + 2) / 153;
    const std::int64_t d = doy - (153 * mp + 2) / 5 + 1;
    const std::int64_t m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) ++y;
    char buf[128];  // room for any int64 values, which GCC's -Wformat-truncation assumes
    std::snprintf(buf, sizeof buf, "%04lld-%02lld-%02lldT%02lld:%02lld:%02lld.%03lldZ", static_cast<long long>(y),
                  static_cast<long long>(m), static_cast<long long>(d), static_cast<long long>(rem / 3600),
                  static_cast<long long>((rem % 3600) / 60), static_cast<long long>(rem % 60),
                  static_cast<long long>(ms));
    return buf;
}

std::string sanitize_name(std::string_view name, std::size_t max_bytes) {
    std::string out;
    out.reserve(name.size() < max_bytes ? name.size() : max_bytes);
    std::size_t i = 0;
    while (i < name.size()) {
        const auto c = static_cast<unsigned char>(name[i]);
        std::size_t len = 0;
        std::uint32_t cp = 0;
        if (c < 0x80) {
            len = 1;
            cp = c;
        } else if ((c & 0xE0) == 0xC0) {
            len = 2;
            cp = c & 0x1Fu;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
            cp = c & 0x0Fu;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
            cp = c & 0x07u;
        }
        bool valid = len > 0 && i + len <= name.size();
        for (std::size_t k = 1; valid && k < len; ++k) {
            const auto cc = static_cast<unsigned char>(name[i + k]);
            if ((cc & 0xC0) != 0x80) {
                valid = false;
            } else {
                cp = (cp << 6) | (cc & 0x3Fu);
            }
        }
        if (valid) {
            // Reject overlong encodings, surrogates and values beyond Unicode.
            if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000) ||
                (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) {
                valid = false;
            }
        }
        std::string piece;
        if (!valid) {
            piece = "\xEF\xBF\xBD";  // U+FFFD
            len = 1;
        } else if (cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp <= 0x9F) || (cp >= 0x202A && cp <= 0x202E) ||
                   (cp >= 0x2066 && cp <= 0x2069) || cp == 0x200E || cp == 0x200F) {
            piece = "?";
        } else {
            piece.assign(name.substr(i, len));
        }
        if (out.size() + piece.size() > max_bytes) break;
        out += piece;
        i += len;
    }
    return out;
}

}  // namespace dww
