// Minimal test harness: keeps the core tests free of third-party dependencies.
#pragma once

#include <exception>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace harness {

struct TestCase {
    const char* name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

inline int& failures() {
    static int n = 0;
    return n;
}

inline const char*& current() {
    static const char* name = "";
    return name;
}

inline void fail(const char* file, int line, const std::string& what) {
    ++failures();
    std::cerr << "  FAILED " << current() << " (" << file << ":" << line << "): " << what << "\n";
}

struct Skip {
    std::string why;
};

// Runs every registered test whose name contains filter (all when empty).
inline int run_all(const std::string& filter = {}) {
    int run = 0, skipped = 0;
    for (const TestCase& t : registry()) {
        if (!filter.empty() && std::string(t.name).find(filter) == std::string::npos) continue;
        current() = t.name;
        const int before = failures();
        try {
            t.fn();
        } catch (const Skip& s) {
            ++skipped;
            std::cout << "SKIP " << t.name << ": " << s.why << "\n";
            continue;
        } catch (const std::exception& e) {
            fail(__FILE__, __LINE__, std::string("exception: ") + e.what());
        } catch (...) {
            fail(__FILE__, __LINE__, "unknown exception");
        }
        ++run;
        std::cout << (failures() == before ? "ok   " : "FAIL ") << t.name << "\n";
    }
    std::cout << run << " tests run, " << skipped << " skipped, " << failures() << " failed checks\n";
    return failures() == 0 ? 0 : 1;
}

}  // namespace harness

#define TEST(name)                                                    \
    static void name();                                               \
    static const harness::Registrar registrar_##name(#name, name);    \
    static void name()

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) harness::fail(__FILE__, __LINE__, "CHECK(" #cond ")");      \
    } while (0)

#define CHECK_EQ(a, b)                                                                  \
    do {                                                                                \
        const auto& va_ = (a);                                                          \
        const auto& vb_ = (b);                                                          \
        if (!(va_ == vb_)) {                                                            \
            std::ostringstream msg_;                                                    \
            msg_ << #a " == " #b " (got \"" << va_ << "\" vs \"" << vb_ << "\")";       \
            harness::fail(__FILE__, __LINE__, msg_.str());                              \
        }                                                                               \
    } while (0)

#define REQUIRE(cond)                                                                       \
    do {                                                                                    \
        if (!(cond)) {                                                                      \
            harness::fail(__FILE__, __LINE__, "REQUIRE(" #cond ")");                         \
            return;                                                                         \
        }                                                                                   \
    } while (0)

#define SKIP(why) throw harness::Skip{why}
