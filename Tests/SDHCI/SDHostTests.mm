//
//  SDHostTests.mm
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The driver's tests are programs of their own (Tools/SDHCI/test): one with a model of host and card for SDHost.hpp, one with a stand-in for the kernel for the whole class. Here each
//  is built and run as it is, and has to end with 0. What it says is in the log of the test.
//
#import <XCTest/XCTest.h>

@interface SDHostTests : XCTestCase
@end

@implementation SDHostTests

- (void)run:(NSString *)script with:(NSString *)word
{
    NSString *const top = [[@__FILE__ stringByDeletingLastPathComponent] stringByAppendingPathComponent:@"../../Tools/SDHCI/test"];
    NSTask *const task = [NSTask new];
    NSPipe *const pipe = [NSPipe pipe];
    task.executableURL = [NSURL fileURLWithPath:@"/bin/bash"];
    task.arguments = word ? @[ [top stringByAppendingPathComponent:script], word ] : @[ [top stringByAppendingPathComponent:script] ];
    task.standardOutput = task.standardError = pipe;
    // Not Xcode's own, which would have the programs built for another target
    NSMutableDictionary *const environment = [NSMutableDictionary dictionary];
    for (NSString *name in @[ @"PATH", @"HOME", @"TMPDIR", @"DEVELOPER_DIR", @"USER" ]) { environment[name] = NSProcessInfo.processInfo.environment[name]; }
    // The driver itself is in its own folder here
    environment[@"PIECE"] = environment[@"HOST"] = [[top stringByAppendingPathComponent:@"../../../BroadcomBCM2712SDHCI"] stringByStandardizingPath];
    task.environment = environment;
    NSError *error = nil;
    XCTAssertTrue([task launchAndReturnError:&error], @"%@", error);
    NSString *const said = [[NSString alloc] initWithData:[pipe.fileHandleForReading readDataToEndOfFile] encoding:NSUTF8StringEncoding] ?: @"";
    [task waitUntilExit];
    NSArray *const lines = [[said stringByTrimmingCharactersInSet:NSCharacterSet.newlineCharacterSet] componentsSeparatedByString:@"\n"];
    NSLog(@"%@ %@: %@", script, word ?: @"", lines.lastObject);
    XCTAssertEqual(task.terminationStatus, 0, @"%@ %@:\n%@", script, word ?: @"", said);
}

- (void)testCardAt3V3 { [self run:@"sd-card-host/tests/run.sh" with:@"old"]; }
- (void)testFastModes { [self run:@"sd-card-host/tests/run.sh" with:@"fast"]; }
- (void)testCardsThatFail { [self run:@"sd-card-host/tests/run.sh" with:@"driver"]; }
- (void)testDiskWithItsMemory { [self run:@"sd-card/tests/run.sh" with:@"address"]; }
- (void)testDiskWithItsThreads { [self run:@"sd-card/tests/run.sh" with:@"thread"]; }

@end
