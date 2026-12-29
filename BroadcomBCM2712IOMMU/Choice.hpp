//
//  Choice.hpp
//  BroadcomBCM2712IOMMU
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Whether a kext of the video decoder works, for both kexts (BroadcomBCM2712IOMMU, BroadcomBCM2712HEVC). No boot argument is needed: with its
//  node in the device tree a kext decides by itself, by the chip's stepping. That is `pin-layout` in the node of the chip's pins, which the
//  loader fills in: "d0", or "c0" for C0 and C1.
//
//  The decoder is the same on both. A tree that says neither is left alone. No register is touched while macOS starts: the helper process begins
//  when macOS is up, and keeps a note of it on the disk, so that a decoder which stops this Pi is left alone in the next start (HEVCHelper/Note.swift).
//
//  The boot arguments `hevc` and `iommu`:
//      none, `on` or 1         as said above
//      `off` or 0              the kext does nothing. hevc=off is enough for both, as BroadcomBCM2712IOMMU touches nothing before the other asks
//      `decoder`               for tests: it works on every chip
//      `look`, `map`           for tests, see each kext
//
//  Up to `#ifdef KERNEL` nothing here depends on the kernel, so Tests/IOMMU/ChoiceTests.mm can try it on a Mac.
//
#pragma once
#include <stdint.h>

namespace BCM2712Choice {

enum class Choice : uint32_t {
    off,                                            ///< Switched off, or the machine has no such hardware. Nothing is said
    work, look, map,
    noChip,                                         ///< The tree does not say which chip this is. These two are said in one line, and nothing is done
    noSuchWord
};

constexpr uint32_t kWord = 16;                      // bytes for the boot argument's text

/// `text` is `word`, also in all of its length
constexpr bool is(const char *text, uint32_t length, const char *word)
{
    uint32_t at = 0;
    for (; at < length && word[at] != 0; at++) if (text[at] != word[at]) return false;
    return at < length && text[at] == 0 && word[at] == 0;
}

/// `word`: the boot argument's text, kWord bytes; empty if it is not there. As the kernel's PE_parse_boot_arg_str() gives it: PE_parse_boot_argn() would make bytes of 0 of `hevc=0`, which look like nothing.
/// `layout`: the bytes of `pin-layout`, with the 0 behind its text; nullptr if there is none
constexpr Choice choose(const char *word, const void *layout, uint32_t length, bool noHardware)
{
    if (is(word, kWord, "map")) return Choice::map;                    // touches nothing, so it is there for a machine without the hardware
    if (noHardware || is(word, kWord, "off") || is(word, kWord, "0")) return Choice::off;
    if (is(word, kWord, "look")) return Choice::look;
    if (is(word, kWord, "decoder")) return Choice::work;
    if (!is(word, kWord, "") && !is(word, kWord, "on") && !is(word, kWord, "1")) return Choice::noSuchWord;
    if (layout == nullptr) return Choice::noChip;
    const char *const step = static_cast<const char *>(layout);
    return is(step, length, "d0") || is(step, length, "c0") ? Choice::work : Choice::noChip;
}

/// For the log; nullptr if nothing is to be said
constexpr const char *line(Choice choice)
{
    switch (choice) {
    case Choice::noChip: return "the device tree does not say which step of the chip this is (pin-layout of the node gpio): the decoder is left alone";
    case Choice::noSuchWord: return "the boot argument is none that is known: the decoder is left alone";
    default: return nullptr;
    }
}

}

#ifdef KERNEL
#include <IOKit/IOService.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <pexpert/pexpert.h>

namespace BCM2712Choice {

/// The same for the kext on `provider`, whose boot argument is called `argument`
inline Choice choose(const char *argument, const IOService *provider)
{
    char word[kWord] = "";
    const bool given = PE_parse_boot_arg_str(argument, word, sizeof(word));
    if (!given) word[0] = 0;
    else if (word[0] == 0) word[0] = '=';           // `hevc=` and nothing behind it: a word that is none
    word[kWord - 1] = 0;
    IORegistryEntry *const pins = IORegistryEntry::fromPath("/arm-io/gpio", gIODTPlane);
    OSObject *layout = pins ? pins->copyProperty("pin-layout") : nullptr;
    const OSData *const bytes = OSDynamicCast(OSData, layout);
    const Choice choice = choose(word, bytes ? bytes->getBytesNoCopy() : nullptr, bytes ? bytes->getLength() : 0, provider->getProperty("no-hardware") != nullptr);
    OSSafeReleaseNULL(layout);
    if (pins) pins->release();
    return choice;
}

/// Says why nothing is done, in the log and where `ioreg` finds it after the log has gone. A word that this kext has no use for has no line of its own
#define BCM2712_LEFT_ALONE(where, choice) do { \
    const char *const why_ = BCM2712Choice::line(choice) ? BCM2712Choice::line(choice) : BCM2712Choice::line(BCM2712Choice::Choice::noSuchWord); \
    PiBasic("%s", why_); \
    (where)->setProperty("left alone", why_); \
} while (0)

}
#endif
