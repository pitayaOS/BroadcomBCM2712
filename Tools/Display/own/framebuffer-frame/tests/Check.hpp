// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// What the tests of the frame share: a check, and how many have failed. They run
// in Tests/Display/AppleStateTests.mm.
#pragma once

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

inline int failures;
inline std::string scenario;    // what is being tried, for the message

inline void complain(const char *file, int line, const char *what)
{
    if (failures++ < 10)
        fprintf(stderr, "%s:%d: %s\n    in: %s\n", file, line, what, scenario.c_str());
}
#define CHECK(condition) ((condition) ? (void)0 : complain(__FILE__, __LINE__, #condition))

void testFields();
void testNumbers();
void testHooks();
void testState();
