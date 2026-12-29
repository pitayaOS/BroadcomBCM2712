//
//  BootloaderFilter.hpp
//  BroadcomBCM2712Mailbox
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What of the bootloader's settings and version any program gets from the driver, without the kernel, for the unit tests. The settings can hold MAC and IP addresses, names and
//  serial numbers. So the rule is a list of what is harmless, and all else is hidden: MailboxCalls.h, "What is hidden", describes it for the apps.
//

#ifndef BootloaderFilter_hpp
#define BootloaderFilter_hpp

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace Mailbox {

/// Keys whose line goes out as it is, if the value is a number. From Raspberry Pi's documentation of the bootloader. Left out are, on purpose, all that stand for an address, a
/// name, a place or a number of somebody's own: MAC_ADDRESS, MAC_ADDRESS_OTP, CLIENT_IP, SUBNET, GATEWAY, TFTP_IP, TFTP_PREFIX_STR, PXE_OPTION43, DHCP_OPTION97, HTTP_HOST,
/// HTTP_PORT, HTTP_PATH, HTTP_CACERT_HASH, IMAGER_REPO_URL, NETCONSOLE, BOOTVAR0 and USB_MSD_EXCLUDE_VID_PID.
constexpr const char *kHarmlessKeys[] = {
    "BOOT_UART", "UART_BAUD", "WAKE_ON_GPIO", "POWER_OFF_ON_HALT", "WAIT_FOR_POWER_BUTTON", "BOOT_ORDER", "BOOT_WATCHDOG_TIMEOUT", "BOOT_WATCHDOG_PARTITION", "MAX_RESTARTS",
    "REBOOT_ON_FATAL_ERROR", "SD_BOOT_MAX_RETRIES", "SD_OVERCURRENT_CHECK", "SD_QUIRKS", "NET_BOOT_MAX_RETRIES", "DHCP_TIMEOUT", "DHCP_REQ_TIMEOUT", "TFTP_FILE_TIMEOUT", "TFTP_PREFIX",
    "DISABLE_HDMI", "HDMI_DELAY", "ENABLE_SELF_UPDATE", "FREEZE_VERSION", "NET_INSTALL_ENABLED", "NET_INSTALL_AT_POWER_ON", "NET_INSTALL_KEYBOARD_WAIT", "PARTITION", "PARTITION_WALK",
    "PCIE_PROBE", "PSU_MAX_CURRENT", "USB_MSD_DISCOVER_TIMEOUT", "USB_MSD_LUN_TIMEOUT", "USB_MSD_PWR_OFF_TIME", "USB_MSD_STARTUP_DELAY", "XHCI_DEBUG", "SDRAM_BANKLOW",
};
/// Filters that go out as they are, besides [gpioN=0] and [gpioN=1]
constexpr const char *kOpenFilters[] = {
    "[all]", "[none]", "[tryboot]", "[config.txt]",
    "[pi0]", "[pi0w]", "[pi02]", "[pi1]", "[pi2]", "[pi3]", "[pi3+]", "[pi4]", "[pi400]", "[pi5]", "[pi500]", "[cm0]", "[cm1]", "[cm3]", "[cm3+]", "[cm4]", "[cm4s]", "[cm5]",
};
constexpr const char kHidden[] = "hidden", kHiddenFilter[] = "[hidden]", kHiddenComment[] = "#hidden", kConfigFilter[] = "[config.txt]", kLikeConfigFilter[] = "[config.txt";

/// The most bytes that a filtered text can have for so many of the firmware's: in the version "\n" becomes "hidden\n", and no other line grows by more for each of its bytes, but for a
/// last one that is "[" and becomes "[hidden]": one byte more
constexpr size_t filteredLimit(size_t size) { return size * sizeof(kHidden) + 1; }

/// A line, read from its beginning. What does not fit is not taken
struct Line {
    const char *at, *end;

    size_t left() const { return static_cast<size_t>(end - at); }
    bool ended() const { return at == end; }
    bool is(const char *text) const { return strlen(text) == left() && memcmp(at, text, left()) == 0; }
    bool takes(const char *text)
    {
        const size_t size = strlen(text);
        if (size > left() || memcmp(at, text, size) != 0) {
            return false;
        }
        at += size;
        return true;
    }
    /// At least one and at most `most` characters that `fits` likes, and none more after them
    template <typename Fits> bool takesRun(size_t most, Fits fits)
    {
        const char *const from = at;
        while (at != end && fits(*at)) {
            at++;
        }
        return at != from && static_cast<size_t>(at - from) <= most;
    }
};

// By number, not by the kernel's isdigit() and its like: nothing here depends on a language
constexpr bool isDigit(char c) { return c >= '0' && c <= '9'; }
constexpr bool isHexDigit(char c) { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
constexpr bool isSmall(char c) { return c >= 'a' && c <= 'z'; }
constexpr bool isBlank(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
constexpr bool isOfKey(char c) { return (c >= 'A' && c <= 'Z') || isDigit(c) || c == '_'; }

/// Digits of a number of 32 bits
inline bool takesDigits(Line &line, uint64_t largest)
{
    const char *const from = line.at;
    if (!line.takesRun(10, isDigit)) {
        return false;
    }
    uint64_t value = 0;
    for (const char *c = from; c != line.at; c++) {
        value = 10 * value + static_cast<uint64_t>(*c - '0');
    }
    return value <= largest;
}

/// All of the rest is a number of at most 32 bits, as in 0xf461, 115200 or -1
inline bool isNumber(Line line)
{
    if (line.takes("0x")) {
        return line.takesRun(8, isHexDigit) && line.ended();
    }
    const bool isNegative = line.takes("-");
    return takesDigits(line, isNegative ? 0x80000000ull : 0xffffffffull) && line.ended();
}

template <size_t count> bool isOneOf(const char *const (&list)[count], const Line &line)
{
    for (const char *one : list) {
        if (line.is(one)) {
            return true;
        }
    }
    return false;
}

inline bool isOpenFilter(Line line)
{
    return isOneOf(kOpenFilters, line) || (line.takes("[gpio") && line.takesRun(2, isDigit) && line.takes("=") && (line.takes("0]") || line.takes("1]")) && line.ended());
}

/// A line of the bootloader's version, as in
///     2026/12/02 07:14:07
///     version 8f766213 (release)
///     timestamp 1796195647
///     update-time 0
///     capabilities 0x0000007f
inline bool isOfVersion(Line line)
{
    if (line.takes("version ")) {
        return line.takesRun(40, isHexDigit) && line.takes(" (") && line.takesRun(16, isSmall) && line.takes(")") && line.ended();
    }
    if (line.takes("timestamp ") || line.takes("update-time ")) {
        return takesDigits(line, 0xffffffff) && line.ended();
    }
    if (line.takes("capabilities 0x")) {
        return line.takesRun(8, isHexDigit) && line.ended();
    }
    for (const char *c = "dddd/dd/dd dd:dd:dd"; *c != 0; c++, line.at++) {
        if (line.ended() || (*c == 'd' ? !isDigit(*line.at) : *line.at != *c)) {
            return false;
        }
    }
    line.takes(" ");                                            // the firmware's own version has one there
    return line.ended();
}

/// Where the filtered text goes
struct Filtered {
    char *text;
    size_t room;
    size_t length = 0;
    bool hides = false, isFull = false;

    void adds(const char *from, size_t size)
    {
        isFull = isFull || size > room - length;
        if (!isFull) {
            memcpy(text + length, from, size);
            length += size;
        }
    }
    void hidesAs(const char *word)
    {
        hides = true;
        adds(word, strlen(word));
    }
};

/// What the lines so far mean for the next one, up to the end of the settings
struct Part {
    bool isConfig = false;                                      ///< After [config.txt]: names may have small letters
    bool hidesValues = false;                                   ///< After that, or a line that begins like it
};

inline void filterSetting(Line line, Part &part, Filtered &out)
{
    const char *const from = line.at;
    if (line.ended()) {                                         // an empty line stays one, and says nothing of anybody
        return;
    }
    if (*line.at == '#') {                                      // no setting, and yet something that whoever writes the settings back would lose
        out.hidesAs(kHiddenComment);
        return;
    }
    Line bracket = line;
    while (!bracket.ended() && isBlank(*bracket.at)) {
        bracket.at++;
    }
    // Any line with a bracket at its beginning, also "[none] " or "[pi4] # note": perhaps the bootloader takes it for a filter. As "hidden" it would look like a setting, and what comes
    // after it as if it were for every board
    if (!bracket.ended() && *bracket.at == '[') {
        part.isConfig = part.isConfig || line.is(kConfigFilter);
        part.hidesValues = part.hidesValues || bracket.takes(kLikeConfigFilter);
        if (isOpenFilter(line)) {
            out.adds(from, line.left());
        } else {
            out.hidesAs(kHiddenFilter);
        }
        return;
    }
    const bool isKey = line.takesRun(line.left(), [&](char c) { return isOfKey(c) || (part.isConfig && isSmall(c)); });
    const Line key { from, line.at };
    if (!isKey || !line.takes("=")) {
        out.hidesAs(kHidden);
    } else if (!part.hidesValues && isOneOf(kHarmlessKeys, key) && isNumber(line)) {
        out.adds(from, static_cast<size_t>(line.end - from));
    } else {
        out.adds(from, key.left() + 1);
        out.hidesAs(kHidden);
    }
}

/// `size` bytes, without newlines at the end, line by line into `out`. Every line gives one line
inline void filter(const char *text, size_t size, bool isVersion, Filtered &out)
{
    const char *const end = text + size;
    Part part;
    for (const char *at = text; size != 0;) {
        const void *const newline = memchr(at, '\n', static_cast<size_t>(end - at));
        const Line line { at, newline != nullptr ? static_cast<const char *>(newline) : end };
        if (!isVersion) {
            filterSetting(line, part, out);
        } else if (isOfVersion(line)) {
            out.adds(at, line.left());
        } else {
            out.hidesAs(kHidden);
        }
        if (newline == nullptr) {
            break;
        }
        out.adds("\n", 1);
        at = line.end + 1;
    }
}

} // namespace Mailbox

#endif /* BootloaderFilter_hpp */
