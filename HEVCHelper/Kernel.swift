//
//  Kernel.swift
//  The way to the kext BroadcomBCM2712HEVC (Wire.h). The only Swift file of the helper that uses unsafe pointers: the others get spans, whose bounds are checked.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

import Darwin
import IOKit

/// The connection to the kext, and the two pieces of memory that belong to it.
/// Not copyable, and next() is mutating: so the compiler refuses a call of it while the spans of open() are in use. The kext relies on that.
@safe struct Channel: ~Copyable {
    private let connection: io_connect_t
    private let messages: UnsafeRawBufferPointer
    private let answers: UnsafeMutableRawBufferPointer

    /// Nil, with a line to the standard error, if the kext is not there or not ready, if it has a helper already, or if it does not take this one: it wants root, and a version that is new enough
    init?() {
        let service = unsafe IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching(kWireService))
        guard service != 0 else {
            say("no service \(kWireService)")
            return nil
        }
        defer { IOObjectRelease(service) }
        var connection: io_connect_t = 0
        var result = unsafe IOServiceOpen(service, mach_task_self_, UInt32(kWireHelper + kWireVersion), &connection)
        // A kext of version 1 knows only the type 0, and calls every other one a bad argument. After any other error 0 is not tried: a newer kext that is not ready, or has a helper,
        // would take this helper for one of version 1
        if result == kIOReturnBadArgument { result = unsafe IOServiceOpen(service, mach_task_self_, 0, &connection) }
        guard result == kIOReturnSuccess else {
            say("not taken as the helper: \(String(UInt32(bitPattern: result), radix: 16))")
            return nil
        }
        guard let messages = unsafe map(connection, kWireMessageMemory), let answers = unsafe map(connection, kWireAnswerMemory) else {
            say("no memory")
            return nil
        }
        self.connection = connection
        unsafe self.messages = UnsafeRawBufferPointer(messages)
        unsafe self.answers = answers
    }

    /// Tells the kext that the answer to `request`, `length` bytes, is in place, and waits for the next message. Nil if the kext is gone, or refuses the answer
    mutating func next(after request: Request?, length: Int) -> Request? {
        var number = request?.number ?? 0, bytes = UInt64(length)
        while true {
            let input = [number, bytes]
            var output: [UInt64] = [0, 0], count: UInt32 = 2
            let result = unsafe IOConnectCallScalarMethod(connection, UInt32(kWireNext), input, 2, &output, &count)
            switch result {
            case kIOReturnSuccess: return Request(number: output[0], length: Int(output[1]))
            case kIOReturnAborted: break                                    // a signal ended the wait; the answer was taken
            case kIOReturnTimeout: break                                    // the answer came too late, and the kext goes on without it
            default:
                say("the kext refuses: \(String(UInt32(bitPattern: result), radix: 16))")
                return nil
            }
            number = 0
            bytes = 0
        }
    }

    /// Gives `body` the message, to read, and the room for its answer. Both are the helper's until next() is called
    func open(_ request: Request, _ body: (Span<UInt8>, inout MutableSpan<Int32>) -> Void) {
        let room = unsafe (messages.count, answers.count)
        precondition(request.length >= 0 && request.length <= room.0)
        let message = unsafe Span<UInt8>(_unsafeStart: messages.baseAddress!.assumingMemoryBound(to: UInt8.self), count: request.length)
        var answer = unsafe MutableSpan<Int32>(_unsafeStart: answers.baseAddress!.assumingMemoryBound(to: Int32.self), count: room.1 / 4)
        body(message, &answer)
    }
}

/// Maps one of the connection's two pieces of memory (Wire.h) into this process
@unsafe private func map(_ connection: io_connect_t, _ type: Int) -> UnsafeMutableRawBufferPointer? {
    var address: mach_vm_address_t = 0, size: mach_vm_size_t = 0
    guard unsafe IOConnectMapMemory64(connection, UInt32(type), mach_task_self_, &address, &size, UInt32(kIOMapAnywhere)) == kIOReturnSuccess,
          let start = unsafe UnsafeMutableRawPointer(bitPattern: UInt(address)) else { return nil }
    return unsafe UnsafeMutableRawBufferPointer(start: start, count: Int(size))
}

/// To be called once the kext has taken the helper, and before the first message. The kext takes only a process of root's, but after that the helper needs nothing else of the system,
/// and from here on it reads bytes that come out of films, which anybody may have made. So it gives up root for good and takes the sandbox that allows computing and nothing else
/// (helperConfine() in Kernel.h). False, with a line to the standard error, if a step failed: the helper then has to end.
func confine() -> Bool {
    let step = helperConfine()
    if step != 0 { say("not confined, step \(step)") }
    return step == 0
}

private func say(_ what: String) {
    unsafe fputs("helper: \(what)\n", stderr)
}
