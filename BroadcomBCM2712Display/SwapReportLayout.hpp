// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// Every place in Apple's objects that the swap report reads or writes, and
// nothing else. The offsets are those of the macOS for which the driver is built,
// 26.5 and 26.7.5 or 27.3.1: macOS26/ReportPlaces.hpp or macOS27/ReportPlaces.hpp.

#pragma once

#include <stdint.h>

#include "AppleSystem.hpp"

namespace swap_report {

// A place in an object whose type we do not have. Only ReportPlaces.hpp makes any.
template <typename Value>
struct Field {
    uint32_t offset;
};

}  // namespace swap_report

#include APPLE_REPORT_PLACES

namespace swap_report {

template <typename Value>
inline auto *place(void *object, Field<Value> field)
{
    typedef Value Foreign __attribute__((may_alias));
    return reinterpret_cast<Foreign *>(reinterpret_cast<uintptr_t>(object) + field.offset);
}

// One undivided load. The refresh time may change under us, from an interrupt.
template <typename Value>
inline Value load(const void *object, Field<Value> field)
{
    return __atomic_load_n(place(const_cast<void *>(object), field), __ATOMIC_RELAXED);
}

template <typename Value>
inline void store(void *object, Field<Value> field, Value value)
{
    __atomic_store_n(place(object, field), value, __ATOMIC_RELAXED);
}

}  // namespace swap_report
