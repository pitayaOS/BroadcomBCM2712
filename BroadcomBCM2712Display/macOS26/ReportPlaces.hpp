// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0
//
// The offsets of SwapReportLayout.hpp in macOS 26.5 and 26.7.5, and in no other. The
// compiler cannot notice a wrong one, so for a new version of macOS check this
// whole list. layout-check.py does that against Apple's binaries and fails for an
// offset listed here that it has no check for.
//
// The addresses are those of macOS 26.5 (25F71):
//   Family    IOMobileGraphicsFamily.kext
//   Paravirt  AppleParavirtGPUIOGPUFamily.kext

#pragma once

namespace swap_report {

// The framebuffer, IOMobileFramebufferLegacy.
constexpr Field<uint64_t> kRefreshTime{0x108};       // Paravirt 0xca90; Family 0x27480 writes it
constexpr Field<const void *> kCurrentSwap{0x1790};  // Paravirt 0xca70; Family 0x1ffdc
constexpr Field<uint16_t> kTellLater{0x1af6};        // Paravirt 0xcad0

// A swap request, IOMFBSwapIORequest.
constexpr Field<uint64_t> kWantedTime{0x2f0};        // Paravirt 0xca94; Family 0x22ff8 writes it
constexpr Field<uint32_t> kSwapFlags{0x330};         // Paravirt 0xca98; Family 0x2aa78
constexpr Field<uint32_t> kSwapStatus{0x34c};        // Paravirt 0xca74; Family 0x20238

// A program's notify request, IOMFBNotifyRequest.
constexpr Field<uint64_t> kReplyReference{0x18};     // Paravirt 0xca10; Family 0x26ff8 fills it in
constexpr Field<uint32_t> kMask{0x78};               // Paravirt 0xc8d0, 0xc96c
constexpr Field<uint64_t> kTimeToldLast{0x80};       // Paravirt 0xc9a0, 0xca0c

}  // namespace swap_report
