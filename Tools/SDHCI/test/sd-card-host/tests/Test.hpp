// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// What both files of tests use

#ifndef Test_hpp
#define Test_hpp

#include "Pi.hpp"
#include <chrono>

using namespace SD;
using Fault = SDModel::Fault;
constexpr int kOften = 1 << 30;

static unsigned failures = 0;
static const char *current = "";
static bool said(int line) { static std::map<std::pair<const char *, int>, int> times; return ++times[{ current, line }] <= 3; }     // each place that fails speaks three times
#define CHECK(x) do { if (!(x)) { failures++; if (said(__LINE__)) { printf("  %s:%d: %s\n", current, __LINE__, #x); } } } while (0)

static void clean(Pi &pi, int line)
{
    for (auto &v : pi.model.violations) { failures++; if (said(line)) { printf("  %s:%d: violation: %s\n", current, line, v.c_str()); } break; }
    if (pi.longest >= 1000000) { failures++; printf("  %s:%d: a call took %llu us\n", current, line, (unsigned long long)pi.longest); }
}
#define CLEAN(pi) clean(pi, __LINE__)

struct Test { const char *name; void (*run)(); };
static std::vector<Test> &tests() { static std::vector<Test> all; return all; }
#define TEST(name) static void name(); static const bool name##_ = (tests().push_back({ #name, name }), true); static void name()

int main(int argc, char **argv)
{
    setvbuf(stdout, nullptr, _IOLBF, 0);
    unsigned run = 0, failed = 0;
    for (auto &test : tests()) {
        if (argc > 1 && !strstr(test.name, argv[1])) { continue; }
        current = test.name;
        const unsigned before = failures;
        const auto start = std::chrono::steady_clock::now();
        test.run();
        run++;
        if (getenv("TIMES")) { printf("%7lld ms %s\n", (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count(), test.name); }
        if (failures != before) { failed++; printf("FAILED %s\n", test.name); }
        if (failed && getenv("FIRST")) { return 1; }
    }
    printf("%u of %u tests pass\n", run - failed, run);
    return failed != 0;
}

#endif /* Test_hpp */
