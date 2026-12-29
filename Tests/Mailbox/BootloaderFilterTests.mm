//
//  BootloaderFilterTests.mm
//  BroadcomBCM2712Mailbox
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What of the bootloader's settings and version leaves the driver. All addresses and serial numbers here are invented.
//

#import <XCTest/XCTest.h>
#include <random>
#include <set>
#include <string>
#include <vector>
#include "../../BroadcomBCM2712Mailbox/BootloaderFilter.hpp"

namespace {

struct Result {
    std::string text;
    bool hides, isFull;
    bool operator==(const Result &) const = default;
};

Result filtered(const std::string &from, bool isVersion = false, size_t room = 2048)
{
    std::vector<char> raw(from.begin(), from.end()), to(room + 16, 0x55);      // of its own size, for the address sanitizer
    Mailbox::Filtered out { to.data(), room };
    Mailbox::filter(raw.data(), raw.size(), isVersion, out);
    XCTAssertLessThanOrEqual(out.length, room);
    for (size_t i = out.length; i < to.size(); i++) {
        XCTAssertEqual(to[i], 0x55);
    }
    return { std::string(to.data(), out.length), out.hides, out.isFull };
}
bool isOpen(const std::string &line, bool isVersion = false) { return filtered(line, isVersion) == Result { line, false, false }; }
bool becomes(const std::string &line, const std::string &wanted, bool isVersion = false) { return filtered(line, isVersion) == Result { wanted, true, false }; }

// The agreement, written out here once more: a key too many in the driver's list is seen, too
const std::set<std::string> kKeys = {
    "BOOT_UART", "UART_BAUD", "WAKE_ON_GPIO", "POWER_OFF_ON_HALT", "WAIT_FOR_POWER_BUTTON", "BOOT_ORDER", "BOOT_WATCHDOG_TIMEOUT", "BOOT_WATCHDOG_PARTITION", "MAX_RESTARTS",
    "REBOOT_ON_FATAL_ERROR", "SD_BOOT_MAX_RETRIES", "SD_OVERCURRENT_CHECK", "SD_QUIRKS", "NET_BOOT_MAX_RETRIES", "DHCP_TIMEOUT", "DHCP_REQ_TIMEOUT", "TFTP_FILE_TIMEOUT", "TFTP_PREFIX",
    "DISABLE_HDMI", "HDMI_DELAY", "ENABLE_SELF_UPDATE", "FREEZE_VERSION", "NET_INSTALL_ENABLED", "NET_INSTALL_AT_POWER_ON", "NET_INSTALL_KEYBOARD_WAIT", "PARTITION", "PARTITION_WALK",
    "PCIE_PROBE", "PSU_MAX_CURRENT", "USB_MSD_DISCOVER_TIMEOUT", "USB_MSD_LUN_TIMEOUT", "USB_MSD_PWR_OFF_TIME", "USB_MSD_STARTUP_DELAY", "XHCI_DEBUG", "SDRAM_BANKLOW",
};
const std::set<std::string> kFilters = { "[all]", "[none]", "[tryboot]", "[config.txt]", "[pi0]", "[pi0w]", "[pi02]", "[pi1]", "[pi2]", "[pi3]", "[pi3+]", "[pi4]", "[pi400]", "[pi5]",
    "[pi500]", "[cm0]", "[cm1]", "[cm3]", "[cm3+]", "[cm4]", "[cm4s]", "[cm5]" };
const char *const kPrivate[] = { "MAC_ADDRESS", "MAC_ADDRESS_OTP", "CLIENT_IP", "SUBNET", "GATEWAY", "TFTP_IP", "TFTP_PREFIX_STR", "PXE_OPTION43", "DHCP_OPTION97", "HTTP_HOST", "HTTP_PORT",
    "HTTP_PATH", "HTTP_CACERT_HASH", "IMAGER_REPO_URL", "NETCONSOLE", "BOOTVAR0", "USB_MSD_EXCLUDE_VID_PID" };
const char *const kSecrets[] = { "02:00:5e:12:34:56", "02-00-5E-12-34-56", "02005e123456", "0x02005e123456", "192.0.2.77", "192.0.2.77/24", "2001:db8::77", "10000000deadbeef", "0x10000000deadbeef",
    "1152921508340846319", "example.invalid", "6665@192.0.2.1/,6666@192.0.2.77/02:00:5e:12:34:56" };

} // namespace

@interface BootloaderFilterTests : XCTestCase
@end

@implementation BootloaderFilterTests

- (void)testTheLists
{
    XCTAssertEqual(kKeys.size(), 35u);
    XCTAssertEqual(std::size(Mailbox::kHarmlessKeys), 35u);
    XCTAssertTrue(std::set<std::string>(std::begin(Mailbox::kHarmlessKeys), std::end(Mailbox::kHarmlessKeys)) == kKeys);
    XCTAssertEqual(std::size(Mailbox::kOpenFilters), kFilters.size());
    XCTAssertTrue(std::set<std::string>(std::begin(Mailbox::kOpenFilters), std::end(Mailbox::kOpenFilters)) == kFilters);
    for (const std::string key : kPrivate) {
        XCTAssertFalse(kKeys.contains(key));
    }
}

/// Every key as it is, and with a character too few, too many or another one: then it is not that key
- (void)testKeysAtTheirEdges
{
    for (const std::string &key : kKeys) {
        XCTAssertTrue(isOpen(key + "=1"), @"%s", key.c_str());
        XCTAssertTrue(becomes(key + "=", key + "=hidden"), @"%s", key.c_str());
        XCTAssertTrue(becomes(key, "hidden"), @"%s", key.c_str());
        for (const std::string &other : { key + "X", "X" + key, key + "_", key.substr(1), key.substr(0, key.size() - 1), key + key }) {
            if (!kKeys.contains(other)) {                       // PARTITION_WALK and the like
                XCTAssertTrue(becomes(other + "=1", other + "=hidden"), @"%s", other.c_str());
            }
        }
        std::string small = key;
        small[0] = static_cast<char>(small[0] + 32);
        XCTAssertTrue(becomes("#" + key + "=1", "#hidden"), @"%s", key.c_str());
        for (const std::string &odd : { small, " " + key, key + " ", key + "\t", " #" + key, key + "#", key + "\r", key + "-", key + ".", key + "\x80", key + "\xff", key + "\x7f" }) {
            XCTAssertTrue(becomes(odd + "=1", "hidden"), @"%s", odd.c_str());
        }
        XCTAssertTrue(becomes("[" + key + "=1", "[hidden]"));
    }
    for (const std::string key : kPrivate) {
        for (const std::string value : { "1", "0x1", "" }) {
            XCTAssertTrue(becomes(key + "=" + value, key + "=hidden"), @"%s", key.c_str());
        }
    }
    XCTAssertTrue(becomes("=1", "hidden"));
    XCTAssertTrue(becomes("=", "hidden"));
    XCTAssertTrue(becomes("A=", "A=hidden"));
    XCTAssertTrue(becomes("AZ09_=x", "AZ09_=hidden"));
    for (int c = 1; c < 256; c++) {                             // each character there is, as a whole key
        if (c != '\n' && c != '=') {
            const std::string key(1, static_cast<char>(c));
            const bool fits = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
            XCTAssertTrue(becomes(key + "=1", fits ? key + "=hidden" : c == '[' ? "[hidden]" : c == '#' ? "#hidden" : "hidden"), @"%d", c);
            XCTAssertTrue(becomes(key, c == '[' ? "[hidden]" : c == '#' ? "#hidden" : "hidden"), @"%d", c);
        }
    }
}

- (void)testValuesAtTheirEdges
{
    for (const std::string value : { "0", "9", "00", "-0", "-1", "115200", "0xf461", "0xF461", "0x0", "0xffffffff", "0xFFFFFFFF", "0x00000000", "4294967295", "0000000001", "-2147483648", "2147483648" }) {
        XCTAssertTrue(isOpen("BOOT_ORDER=" + value), @"%s", value.c_str());
        XCTAssertTrue(becomes("BOOT_ORDERS=" + value, "BOOT_ORDERS=hidden"));
    }
    for (const std::string value : { "", "-", "--1", "+1", "0x", "-0x1", "0X1", "x1", "0x100000000", "0x000000001", "0xg", "0x1g", "1x", "f461", "4294967296", "9999999999", "00000000001", "00000000000",
             "-2147483649", "-4294967295", "-9999999999", "99999999999999999999999", "18446744073709551617", " 1", "1 ", "1\t", "1\r", "\t1", "1\x80", "\xb2", "1,2", "1.5", "1=1", "=1", "1#", "1 # one", "0x1 0x2", "hidden", "0:1", "0/1" }) {
        XCTAssertTrue(becomes("BOOT_ORDER=" + value, "BOOT_ORDER=hidden"), @"%s", value.c_str());
    }
    for (int c = 1; c < 256; c++) {                             // each character there is, alone and after a digit
        if (c != '\n') {
            const bool digit = c >= '0' && c <= '9';
            const std::string one(1, static_cast<char>(c));
            XCTAssertEqual(isOpen("BOOT_ORDER=" + one), digit, @"%d", c);
            XCTAssertEqual(isOpen("BOOT_ORDER=1" + one), digit, @"%d", c);
            XCTAssertEqual(isOpen("BOOT_ORDER=0x" + one), digit || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'), @"%d", c);
        }
    }
}

- (void)testFiltersAtTheirEdges
{
    for (const std::string &one : kFilters) {
        XCTAssertTrue(isOpen(one), @"%s", one.c_str());
        const std::string name = one.substr(1, one.size() - 2);
        for (const std::string &odd : { "[" + name + "x]", "[x" + name + "]", "[ " + name + "]", "[" + name + " ]", "[[" + name + "]]", "[" + name + "]]",
                 "[" + name, one + " ", " " + one, "\t " + one, one + "\t", one + "\r", one + "#", one + " # only there", one + "x", one + "=1", one + one }) {
            XCTAssertTrue(becomes(odd, "[hidden]"), @"%s", odd.c_str());
        }
        XCTAssertTrue(becomes("#" + one, "#hidden") && becomes("# " + one, "#hidden"), @"%s", one.c_str());
        for (const std::string &odd : { name, name + "]", " #" + one, "x" + one, "\x80" + one, "\x01" + one }) {
            XCTAssertTrue(becomes(odd, "hidden"), @"%s", odd.c_str());
        }
    }
    for (const std::string pin : { "0", "8", "27", "99", "00" }) {
        XCTAssertTrue(isOpen("[gpio" + pin + "=0]") && isOpen("[gpio" + pin + "=1]"), @"%s", pin.c_str());
    }
    for (const std::string odd : { "[gpio=0]", "[gpio100=1]", "[gpio8=2]", "[gpio8=10]", "[gpio8=]", "[gpio8]", "[gpio8 =1]", "[gpio8=1 ]", "[gpio-8=1]", "[gpio0x8=1]", "[GPIO8=1]", "[ALL]", "[Pi5]", "[pi6]", "[]", "[]]", "[[]",
             "[0x10000000deadbeef]", "[0xdeadbeef]", "[10000000deadbeef]", "[EDID=ABC-DEF]", "[partition=2]", "[board-type=0x17]", "[boot_partition=1]", "[hidden]", "[gpio8=1][all]", "[bootvar0&0x1=1]",
             "[", " [", "\t[", "\r[", "\v\f[", "[ ", "[0x10000000deadbeef", " [0x10000000deadbeef] ", "[all]=1", "[gpio8=1] ", " [gpio8=1]", "[gpio8=1]\r", "[gpio8=1", "[BOOT_ORDER=0xf41", "[=" }) {
        XCTAssertTrue(becomes(odd, "[hidden]"), @"%s", odd.c_str());
    }
    for (const std::string odd : { "]", "][", "0x10000000deadbeef]", " ", "\t ", "\r", "=[", " # [all]" }) {
        XCTAssertTrue(becomes(odd, "hidden"), @"%s", odd.c_str());
    }
}

- (void)testLinesAndTheirOrder
{
    XCTAssertTrue(filtered("") == (Result { "", false, false }));
    XCTAssertTrue(isOpen("[all]\nBOOT_UART=1\nPOWER_OFF_ON_HALT=0\nBOOT_ORDER=0xf461"));
    XCTAssertTrue(isOpen("BOOT_ORDER=0xf41\n[gpio8=0]\nBOOT_ORDER=0xf1"));
    XCTAssertTrue(becomes("[all]\n# from the shop\nBOOT_UART=0\n\nTFTP_IP=192.0.2.1\n[0xdeadbeef]\nBOOT_ORDER=0xf41 \nDHCP_TIMEOUT=45000",
        "[all]\n#hidden\nBOOT_UART=0\n\nTFTP_IP=hidden\n[hidden]\nBOOT_ORDER=hidden\nDHCP_TIMEOUT=45000"));
    XCTAssertTrue(isOpen("\n\nBOOT_UART=0"));
    XCTAssertTrue(isOpen("BOOT_UART=0\n"));                     // the driver gives it no newline at the end, but it would not read beyond one
    XCTAssertTrue(becomes("BOOT_UART=0\r\nBOOT_ORDER=0xf41\r", "BOOT_UART=hidden\nBOOT_ORDER=hidden"));
    XCTAssertTrue(becomes("BOOT_UART=0\nx", "BOOT_UART=0\nhidden"));
    XCTAssertTrue(becomes("BOOT_UART=hidden", "BOOT_UART=hidden"));     // says so, too: nobody can tell it from one that the driver has hidden
    XCTAssertTrue(becomes("#hidden", "#hidden"));
}

/// An empty line is one, a comment is one, and only the plain word is perhaps a setting. The empty line alone hides nothing; the comment does, as whoever writes the text back would lose it
- (void)testEmptyLinesAndComments
{
    XCTAssertTrue(isOpen("[all]\n\nBOOT_UART=1\n\n\nBOOT_ORDER=0xf41"));
    XCTAssertTrue(isOpen("\n"));
    for (const std::string comment : { "#", "# ", "##", "#hidden", "# BOOT_ORDER=0xf41", "#BOOT_ORDER=0xf41", "#[none]", "#\r", "#\t", "# 02:00:5e:12:34:56", "#\x80", "#=1" }) {
        XCTAssertTrue(becomes(comment, "#hidden"), @"%s", comment.c_str());
        XCTAssertTrue(becomes("BOOT_UART=1\n" + comment + "\n\nBOOT_ORDER=0xf41", "BOOT_UART=1\n#hidden\n\nBOOT_ORDER=0xf41"), @"%s", comment.c_str());
        XCTAssertTrue(becomes("[config.txt]\n\n" + comment + "\narm_freq=1", "[config.txt]\n\n#hidden\narm_freq=hidden"), @"%s", comment.c_str());
        XCTAssertTrue(becomes(" " + comment, "hidden") && becomes("\t" + comment, "hidden") && becomes("x" + comment, "hidden"), @"%s", comment.c_str());     // perhaps a setting
        XCTAssertTrue(becomes(comment, "hidden", true), @"%s", comment.c_str());             // the version has no comments
    }
    for (const std::string blank : { " ", "\t", "\r", "\v", "\f", "  ", "\x80" }) {   // not empty
        XCTAssertTrue(becomes("BOOT_UART=1\n" + blank + "\nBOOT_UART=1", "BOOT_UART=1\nhidden\nBOOT_UART=1"));
    }
    XCTAssertTrue(becomes("timestamp 1\n\ntimestamp 2", "timestamp 1\nhidden\ntimestamp 2", true));
}

/// Whoever reads the filtered text has to see that what comes after such a line is perhaps not for every board
- (void)testWhatIsPerhapsAFilterIsNoSetting
{
    for (const std::string almost : { "[none] ", "[none]\r", " [none]", "[pi4] # only there", "[none", "[all]\t" }) {
        XCTAssertTrue(becomes("BOOT_ORDER=0xf416\n" + almost + "\nBOOT_ORDER=0xf41\n[all]\nBOOT_UART=1", "BOOT_ORDER=0xf416\n[hidden]\nBOOT_ORDER=0xf41\n[all]\nBOOT_UART=1"), @"%s", almost.c_str());
    }
    XCTAssertTrue(becomes("BOOT_ORDER=0xf416\n# [none]\nBOOT_ORDER=0xf41", "BOOT_ORDER=0xf416\n#hidden\nBOOT_ORDER=0xf41"));
}

/// From [config.txt] to the end only keys go out, also of what is harmless before it
- (void)testWhatIsForConfigTxt
{
    XCTAssertTrue(isOpen("BOOT_UART=1\n[config.txt]"));
    XCTAssertTrue(becomes("arm_freq=2400\n[config.txt]\narm_freq=2400\nBOOT_ORDER=0xf41\ndtparam=nvme\n[all]\nBOOT_UART=1\n[0xdeadbeef]\n# note\n\ninitial turbo=1\n[config.txt]\nkernel=x",
        "hidden\n[config.txt]\narm_freq=hidden\nBOOT_ORDER=hidden\ndtparam=hidden\n[all]\nBOOT_UART=hidden\n[hidden]\n#hidden\n\nhidden\n[config.txt]\nkernel=hidden"));
    XCTAssertTrue(becomes("[config.txt]\n=1\n-a=1\na-b=1\nA_z09=1", "[config.txt]\nhidden\nhidden\nhidden\nA_z09=hidden"));
    // Perhaps that filter: no value comes out any more, also after another filter, but names with small letters do not come out either
    for (const std::string almost : { "[config.txt", "[config.txt] ", " [config.txt]", "\t[config.txt]", "[config.txt]\r", "[config.txt] # note", "[config.txt]x" }) {
        XCTAssertTrue(becomes("BOOT_UART=1\n" + almost + "\narm_freq=1\nBOOT_UART=1\n[all]\nBOOT_ORDER=0xf41\narm_freq=1", "BOOT_UART=1\n[hidden]\nhidden\nBOOT_UART=hidden\n[all]\nBOOT_ORDER=hidden\nhidden"), @"%s", almost.c_str());
        XCTAssertTrue(becomes(almost + "\n[config.txt]\narm_freq=1", "[hidden]\n[config.txt]\narm_freq=hidden"), @"%s", almost.c_str());
        XCTAssertTrue(becomes("[config.txt]\n" + almost + "\narm_freq=1\nBOOT_UART=1", "[config.txt]\n[hidden]\narm_freq=hidden\nBOOT_UART=hidden"), @"%s", almost.c_str());
    }
    for (const std::string other : { "[config.tx]", "[Config.txt]", "[ config.txt]" }) {     // another filter
        XCTAssertTrue(becomes(other + "\narm_freq=1\nBOOT_UART=1", "[hidden]\nhidden\nBOOT_UART=1"), @"%s", other.c_str());
    }
    XCTAssertTrue(becomes("# [config.txt]\nBOOT_UART=1", "#hidden\nBOOT_UART=1"));
}

- (void)testTheVersion
{
    const std::string whole = "2026/12/02 07:14:07\nversion 8f7662130123456789abcdef0123456789abcdef (release)\ntimestamp 1796195647\nupdate-time 0\ncapabilities 0x0000007f";
    XCTAssertTrue(isOpen(whole, true));
    for (const std::string line : { "2026/12/02 07:14:07", "2026/12/02 07:14:07 ", "version 8f766213 (release)", "version 8F766213 (beta)", "timestamp 1796195647", "timestamp 4294967295", "update-time 0", "capabilities 0x7f", "capabilities 0xffffffff" }) {
        XCTAssertTrue(isOpen(line, true), @"%s", line.c_str());
        XCTAssertTrue(becomes(line, "hidden"), @"%s", line.c_str());                   // and is nothing for the settings
        for (const std::string &odd : { " " + line, line + "  ", line + "\t", line + "\r", line + "x", line + " 10000000deadbeef", line.substr(1) }) {
            XCTAssertTrue(becomes(odd, "hidden", true), @"%s", odd.c_str());
        }
    }
    for (const std::string line : { "", "2026/12/02", "2026-12-02 07:14:07", "2026/12/02 07:14", "2026/12/2 07:14:07", "2026/12/02T07:14:07", "2026/12/0a 07:14:07", "version", "version ", "version (release)", "version  (release)",
             "version 8f766213", "version 8f766213 ()", "version 8f766213 release", "version 8f766213 (release", "version 8f766213 (release) (embedded)", "version 8f766213 (Release)", "version 8f766213 (re lease)", "version 8f766213  (release)",
             "version 8f76621z (release)", "version 8f7662130123456789abcdef0123456789abcdef0 (release)", "version 8f766213 (abcdefghijklmnopq)", "timestamp", "timestamp ", "timestamp -1", "timestamp 0x1", "timestamp 4294967296", "timestamp 17961956470",
             "update-time", "update-time x", "update-time 192.0.2.77", "update_time 0", "capabilities 7f", "capabilities 0x", "capabilities 0x100000000", "capabilities 0x0000007g", "serial 10000000deadbeef", "BOOT_ORDER=0xf41", "[all]",
             "02:00:5e:12:34:56", "error=1 error_msg=\"Command not registered\"" }) {
        XCTAssertTrue(line.empty() || becomes(line, "hidden", true), @"%s", line.c_str());
    }
    XCTAssertTrue(becomes("2026/12/02 07:14:07\n\nserial 10000000deadbeef\ntimestamp 1", "2026/12/02 07:14:07\nhidden\nhidden\ntimestamp 1", true));
    XCTAssertTrue(isOpen("version 8f766213 (abcdefghijklmnop)", true));
}

/// Invented addresses and numbers behind right and wrong keys, in brackets, in comments and alone: nothing of them comes out
- (void)testNothingPrivateComesOut
{
    for (const std::string secret : kSecrets) {
        for (const std::string &line : { "BOOT_ORDER=" + secret, "MAC_ADDRESS=" + secret, "PARTITION=0" + secret, "PARTITION=0 " + secret, "[" + secret + "]", "[all" + secret + "]", "[gpio" + secret + "=1]", "#" + secret, "# x " + secret, " " + secret,
                 "BOOT ORDER=" + secret, "x=" + secret, "BOOT_ORDER =" + secret, "BOOT_ORDER= " + secret, "BOOT_ORDER:" + secret, "[config.txt]\nx=" + secret, "[config.txt]\n" + secret, secret }) {
            for (const bool isVersion : { false, true }) {
                const Result r = filtered("BOOT_UART=1\n" + line + "\nBOOT_UART=1", isVersion);
                XCTAssertTrue(r.hides && r.text.find(secret) == std::string::npos, @"%s: %s", line.c_str(), r.text.c_str());
                for (const char *part : { "02:00", "5e", "5E", "192.0", "db8", "dead", "11529", "invalid" }) {
                    XCTAssertTrue(r.text.find(part) == std::string::npos, @"%s: %s", line.c_str(), r.text.c_str());
                }
            }
        }
    }
}

- (void)testThereIsAlwaysRoom
{
    for (size_t size = 0; size <= 228; size++) {
        for (const std::string part : { "\n", "x\n", "#\n", "[\n", " [\n", "A=\n", "[]\n", "=\n", "BOOT_UART=\n", "BOOT_UART=1\n" }) {
            std::string text;
            while (text.size() < size) { text += part; }
            text.resize(size);
            while (text.ends_with('\n')) { text.pop_back(); }   // the filter gets none
            for (const bool isVersion : { false, true }) {
                const Result r = filtered(text, isVersion);
                XCTAssertFalse(r.isFull);
                XCTAssertLessThanOrEqual(r.text.size(), Mailbox::filteredLimit(text.size()));
                XCTAssertEqual(std::count(r.text.begin(), r.text.end(), '\n'), std::count(text.begin(), text.end(), '\n'));
            }
        }
    }
    XCTAssertEqual(filtered("[").text.size(), Mailbox::filteredLimit(1));      // what grows most: one bracket alone, and in the version empty lines
    for (const size_t size : { 2, 227 }) {
        XCTAssertEqual(filtered(std::string(size - 1, '\n') + "x", true).text.size(), Mailbox::filteredLimit(size) - 2);
    }
    XCTAssertTrue(filtered("BOOT_UART=1", false, 11) == (Result { "BOOT_UART=1", false, false }));
    XCTAssertTrue(filtered("BOOT_UART=1", false, 10).isFull);
    XCTAssertTrue(filtered("x\nx", false, 13) == (Result { "hidden\nhidden", true, false }));
    XCTAssertTrue(filtered("x\nx", false, 12).isFull);
    XCTAssertTrue(filtered("x", false, 0).isFull);
    XCTAssertTrue(filtered("BOOT_ORDER=0xffffffff\nx", false, 12).isFull);     // also if what comes after it would fit
}

/// Texts put together at random from pieces that nearly fit: each line that comes out has one of the forms of the contract, looked at in another way than the driver does
- (void)testAtRandom
{
    NSRegularExpression *open = [NSRegularExpression regularExpressionWithPattern:@"\\A(?:([A-Z0-9_]+)=(?:-?[0-9]{1,10}|0x[0-9a-fA-F]{1,8})|(\\[[a-z0-9.+]+\\])|\\[gpio[0-9]{1,2}=[01]\\])\\z" options:0 error:nil];
    NSRegularExpression *shut = [NSRegularExpression regularExpressionWithPattern:@"\\A(?:hidden|#hidden|\\[hidden\\]|[A-Za-z0-9_]+=hidden)\\z" options:0 error:nil];
    std::mt19937 random(2712);
    const std::vector<std::string> pieces = { "BOOT_ORDER", "PARTITION", "TFTP_IP", "arm_freq", "=", "=", "=", "\n", "\n", "\n", "\n", "0xf41", "0x", "1", "-", "4294967296", "[", "]", "[all]", "[pi5]", "[config.txt]", "[gpio8=1]", "0xdeadbeef",
        "192.0.2.77", "02:00:5e:12:34:56", " ", "\t", "\r", "#", "\x80", "_", "A", "z", "hidden" };
    int shown = 0, hidden = 0;
    for (int i = 0; i < 20'000; i++) {
        std::string text;
        for (size_t n = random() % 12; n > 0; n--) {
            text += random() % 3 == 0 ? "\n" + *std::next(kKeys.begin(), static_cast<long>(random() % kKeys.size())) + "=" + std::to_string(random()) + "\n" : pieces[random() % pieces.size()];
        }
        while (text.ends_with('\n')) { text.pop_back(); }       // the filter gets none
        const Result r = filtered(text);
        bool isConfig = false;
        size_t from = 0, at = 0;
        const auto next = [](const std::string &s, size_t &p) { const size_t e = std::min(s.find('\n', p), s.size()); const std::string l = s.substr(p, e - p); p = e + 1; return l; };
        bool hides = false;
        while (from <= text.size() && !text.empty()) {
            const std::string was = next(text, from), is = next(r.text, at);
            NSString *line = [[NSString alloc] initWithBytes:is.data() length:is.size() encoding:NSISOLatin1StringEncoding];
            NSTextCheckingResult *match = [open firstMatchInString:line options:0 range:NSMakeRange(0, line.length)];
            const std::string key = match && [match rangeAtIndex:1].length ? is.substr(0, is.find('=')) : "";
            const bool good = match && is == was && (key.empty() || (kKeys.contains(key) && !isConfig)) && (![match rangeAtIndex:2].length || kFilters.contains(is));
            const bool gone = [shut numberOfMatchesInString:line options:0 range:NSMakeRange(0, line.length)] == 1;
            XCTAssertEqual(was.empty(), is.empty(), @"%s gives %s", text.c_str(), r.text.c_str());
            XCTAssertEqual(was.starts_with('#'), is == "#hidden", @"%s gives %s", text.c_str(), r.text.c_str());
            if (was.empty()) {
                continue;                                       // hides nothing
            }
            XCTAssertTrue(good || gone, @"%s gives %s", text.c_str(), r.text.c_str());
            const size_t first = was.find_first_not_of(" \t\r");
            const bool isBracket = first != std::string::npos && was[first] == '[';
            XCTAssertEqual(isBracket, is.starts_with('['), @"%s gives %s", text.c_str(), r.text.c_str());
            hides = hides || !good;
            (good ? shown : hidden)++;
            isConfig = isConfig || was == "[config.txt]";
        }
        XCTAssertEqual(r.hides, hides, @"%s gives %s", text.c_str(), r.text.c_str());
    }
    XCTAssertTrue(shown > 2000 && hidden > 2000, @"%d and %d", shown, hidden);
}

@end
