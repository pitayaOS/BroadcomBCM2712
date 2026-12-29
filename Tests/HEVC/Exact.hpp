//
//  Exact.hpp
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  A copy of some bytes with nothing behind them: the page after the last byte cannot be read. So a function that looks beyond its input ends the tests with EXC_BAD_ACCESS, also without the
//  address sanitizer.
//
#pragma once
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

class Exact {
public:
    explicit Exact(size_t most)
        : fPage(size_t(getpagesize())), fRoom((most + fPage - 1) / fPage * fPage), fStart(static_cast<uint8_t *>(mmap(nullptr, fRoom + fPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0)))
    {
        if (fStart == MAP_FAILED || mprotect(fStart + fRoom, fPage, PROT_NONE)) abort();
    }
    ~Exact() { munmap(fStart, fRoom + fPage); }
    Exact(const Exact &) = delete;
    Exact &operator=(const Exact &) = delete;

    /// Good until the next call
    const uint8_t *copy(const std::vector<uint8_t> &bytes)
    {
        if (bytes.size() > fRoom) abort();
        uint8_t *at = fStart + fRoom - bytes.size();
        if (!bytes.empty()) memcpy(at, bytes.data(), bytes.size());
        return at;
    }

private:
    size_t fPage, fRoom;
    uint8_t *fStart;
};
