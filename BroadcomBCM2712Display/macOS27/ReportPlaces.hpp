// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The offsets of SwapReportLayout.hpp in macOS 27.3.1, and in no other. The
// compiler cannot notice a wrong one, so for a new version of macOS check this
// whole list. layout-check.py does that against Apple's binaries and fails for an
// offset listed here that it has no check for.
//
// The addresses are those of macOS 27.3.1 (26C91):
//   Family    IOMobileGraphicsFamily.kext
//   Paravirt  AppleParavirtGPUIOGPUFamily.kext

#pragma once

namespace swap_report {

// The framebuffer, IOMobileFramebufferLegacy.
constexpr Field<uint64_t> kRefreshTime{0x108};       // Paravirt 0xf19c; Family 0x28774 writes it
constexpr Field<const void *> kCurrentSwap{0x2000};  // Paravirt 0xf17c; Family 0x21148
constexpr Field<uint16_t> kTellLater{0x239a};        // Paravirt 0xf1dc

// A swap request, IOMFBSwapIORequest.
constexpr Field<uint64_t> kWantedTime{0x430};        // Paravirt 0xf1a0; Family 0x241a4 writes it
constexpr Field<uint32_t> kSwapFlags{0x470};         // Paravirt 0xf1a4; Family 0x2bc44
constexpr Field<uint32_t> kSwapStatus{0x48c};        // Paravirt 0xf180; Family 0x213a8

// A program's notify request, IOMFBNotifyRequest.
constexpr Field<uint64_t> kReplyReference{0x18};     // Paravirt 0xf118; Family 0x282cc fills it in
constexpr Field<uint32_t> kMask{0x78};               // Paravirt 0xefe0, 0xf080
constexpr Field<uint64_t> kTimeToldLast{0x80};       // Paravirt 0xf0b4, 0xf114

}  // namespace swap_report
