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

    /// The kext may come after the helper, as it waits for other drivers. So this tries for a minute. Nil after that: the kext is off, or leaves this chip alone, or does not take this helper
    init?() {
        for _ in 0..<60 {
            if let channel = Channel(now: ()) {
                self = channel
                return
            }
            sleep(1)
        }
        return nil
    }

    /// Nil, with a line to the standard error, if the kext is not there or not ready, if it has a helper already, or if it does not take this one: it wants root, and a version that is new enough
    private init?(now: Void) {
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
            IOServiceClose(connection)                                      // or the next try would find that the kext has a helper already: this one
            return nil
        }
        self.connection = connection
        unsafe self.messages = UnsafeRawBufferPointer(messages)
        unsafe self.answers = answers
    }

    /// Has the decoder begun (kWireNotBegun ...), and how often had helpers asked that before in this start of macOS? Nil: a kext that does not know the question
    func begun() -> (state: Int, earlier: Int)? { ask(0, 0) }

    private func ask(_ bytes: Int, _ sum: UInt64) -> (state: Int, earlier: Int)? {
        let input = [UInt64(bytes), sum]
        var output: [UInt64] = [0, 0], count: UInt32 = 2
        guard unsafe IOConnectCallScalarMethod(connection, UInt32(kWireBegin), input, 2, &output, &count) == kIOReturnSuccess else { return nil }
        return (Int(output[0]), Int(output[1]))
    }

    /// The first touch of the decoder: this picture, which has to come to `sum`. Does the decoder work? Nil: this start of macOS is about to end
    func begin(_ numbers: [Int32], _ frame: [UInt8], _ sum: UInt64) -> Bool? {
        let head = MemoryLayout<WireTrial>.size, bytes = (head + 4 * numbers.count + frame.count + 3) & ~3
        guard unsafe bytes <= answers.count else { return false }
        unsafe answers.storeBytes(of: WireTrial(magic: UInt32(kWireMagic), pictureWords: UInt32(numbers.count), dataBytes: UInt32(frame.count), zero: 0), as: WireTrial.self)
        numbers.withUnsafeBytes { unsafe UnsafeMutableRawBufferPointer(rebasing: answers[head...]).copyMemory(from: $0) }
        frame.withUnsafeBytes { unsafe UnsafeMutableRawBufferPointer(rebasing: answers[(head + 4 * numbers.count)...]).copyMemory(from: $0) }
        guard let after = ask(bytes, sum) else { return nil }
        return after.state == Int(kWireWorks)
    }

    /// Tells the kext why the decoder does not begin (kWireEnded ...)
    func leave(_ why: Int) {
        let input = [UInt64(why)]
        _ = unsafe IOConnectCallScalarMethod(connection, UInt32(kWireLeave), input, 1, nil, nil)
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

private func text(_ fill: (UnsafeMutablePointer<CChar>, Int) -> Void) -> String {
    var room = [CChar](repeating: 0, count: 64)
    room.withUnsafeMutableBufferPointer { if let first = $0.baseAddress { unsafe fill(first, $0.count) } }
    return String(decoding: room.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
}

func readNote() -> Note? { Note(unsafe text { unsafe helperReadNote($0, $1) }) }
/// The name of this start of macOS
func start() -> String { unsafe text { unsafe helperStart($0, $1) } }
/// While it is true, a wish that the helper ends (SIGTERM) is not heard
func stay(_ stays: Bool) { helperStay(stays ? 1 : 0) }

/// Is it on the disk?
func write(_ note: Note) -> Bool {
    let wrong = unsafe helperWriteNote(note.text)
    if wrong != 0 { say("no note, error \(wrong)") }
    return wrong == 0
}

/// To be called once the kext has taken the helper and the decoder has begun, and before the first message. The kext takes only a process of root's, but after that the helper needs nothing
/// else of the system, and from here on it reads bytes that come out of films, which anybody may have made. So it gives up root for good and takes the sandbox that allows computing and
/// nothing else (helperConfine() in Kernel.h). False, with a line to the standard error, if a step failed: the helper then has to end.
func confine() -> Bool {
    let step = helperConfine()
    if step != 0 { say("not confined, step \(step)") }
    return step == 0
}

private func say(_ what: String) {
    unsafe fputs("helper: \(what)\n", stderr)
}
