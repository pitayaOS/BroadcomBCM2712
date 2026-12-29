//
//  Work.swift
//  The helper's work: takes the kext's messages apart, lets the parser (Parser/) read the headers in them, and puts the answers together. The form of both is in Wire.h.
//  No unsafe pointers: only Kernel.swift has them.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

struct Request {
    var number: UInt64                  // the kext's number for the message. 0: none
    var length: Int                     // of the message in bytes
}

struct Helper {
    /// What the parser made of a film's state the last time: if the kext sends that very state again, it need not be read again. That only saves work: the answers are the same without
    private struct Known {
        var state: [Int32]
        var film: Film
    }
    private var known: [UInt32: Known] = [:]
    private var picture = Picture()
    private static let mostKnown = 16

    /// The number of 32 bits that begins at byte `at`, lower byte first
    private static func number(_ message: Span<UInt8>, _ at: Int) -> UInt32 {
        UInt32(message[at]) | UInt32(message[at + 1]) << 8 | UInt32(message[at + 2]) << 16 | UInt32(message[at + 3]) << 24
    }

    /// Reads one message and writes its answer. Gives the answer's length in bytes
    mutating func work(on message: Span<UInt8>, answer: inout MutableSpan<Int32>) -> Int {
        var outcome = kWireBad, numbers: [Int32] = [], state: [Int32] = []
        if message.count >= 32, Self.number(message, 0) == UInt32(kWireMagic) {
            let kind = Self.number(message, 4), name = Self.number(message, 8), id = Self.number(message, 12), entered = Self.number(message, 16)
            let stateWords = Int(Self.number(message, 20)), dataBytes = Int(Self.number(message, 24)), lost = Self.number(message, 28)
            if stateWords <= Int(kWireMostState), dataBytes <= Int(kWireMostData), message.count == 32 + 4 * stateWords + dataBytes {
                let data = message.extracting((32 + 4 * stateWords)...)
                if kind == UInt32(kWireStart) {
                    (outcome, numbers, state) = start(name, data)
                } else if kind == UInt32(kWireFrame) {
                    var old = [Int32](repeating: 0, count: stateWords)
                    for i in 0..<stateWords { old[i] = Int32(bitPattern: Self.number(message, 32 + 4 * i)) }
                    (outcome, numbers, state) = frame(name, old, data, id, entered, lost)
                }
            }
        }
        let count = 4 + numbers.count + state.count
        guard answer.count >= count else {
            if answer.count >= 4 {
                answer[0] = Int32(kWireBad)
                for i in 1..<4 { answer[i] = 0 }
            }
            return answer.count >= 4 ? 16 : 0
        }
        answer[0] = Int32(outcome)
        answer[1] = Int32(numbers.count)
        answer[2] = Int32(state.count)
        answer[3] = 0
        for i in numbers.indices { answer[4 + i] = numbers[i] }
        for i in state.indices { answer[4 + numbers.count + i] = state[i] }
        return 4 * count
    }

    /// kWireStart: outcome, numbers and state for a film's record
    private mutating func start(_ name: UInt32, _ record: Span<UInt8>) -> (Int, [Int32], [Int32]) {
        var film = Film()
        do throws(Refusal) {
            let sps = try film.start(record)
            let across = sps.chroma_format_idc == 1 || sps.chroma_format_idc == 2 ? 2 : 1, down = sps.chroma_format_idc == 1 ? 2 : 1
            let numbers = [sps.pic_width_in_luma_samples, sps.pic_height_in_luma_samples, sps.bit_depth_luma_minus8 > 0 ? 1 : 0,
                           sps.pic_width_in_luma_samples - across * (sps.conf_win_left_offset + sps.conf_win_right_offset),
                           sps.pic_height_in_luma_samples - down * (sps.conf_win_top_offset + sps.conf_win_bottom_offset),
                           sps.vui.video_full_range_flag ? 1 : 0].map { Int32(truncatingIfNeeded: $0) }
            let state = film.save()
            remember(name, state, film)
            return (Int(kWireStarted), numbers, state)
        } catch {
            return (Int(kWireNotOurs) + Int(error.fault.rawValue), [], [])
        }
    }

    /// kWireFrame: outcome, numbers and state for a frame. Also a refused frame changes the state
    private mutating func frame(_ name: UInt32, _ old: [Int32], _ data: Span<UInt8>, _ id: UInt32, _ entered: UInt32, _ lost: UInt32) -> (Int, [Int32], [Int32]) {
        var film: Film
        if let has = known[name], has.state == old {
            film = has.film
        } else {
            do throws(Refusal) {
                film = try Film(saved: old.span)
            } catch {
                return (Int(kWireBad), [], [])
            }
        }
        if lost != 0 { film.lost(lost) }
        var outcome = Int(kWireRefused), numbers: [Int32] = []
        do throws(Refusal) {
            if try film.frame(data, id: id, entered: entered == UInt32(kWireEntered), wentBack: entered == UInt32(kWireWentBack), into: &picture) == .decode {
                var words = Words()
                picture.write(to: &words)
                numbers = words.words
                outcome = Int(kWireDecode)
            } else {
                outcome = Int(kWireSkip)
            }
        } catch {
            outcome = Int(kWireRefused) + Int(error.fault.rawValue)
        }
        let state = film.save()
        remember(name, state, film)
        return (outcome, numbers, state)
    }

    /// Of at most 16 films. If there are more it forgets all and begins anew
    private mutating func remember(_ name: UInt32, _ state: [Int32], _ film: Film) {
        if known[name] == nil, known.count >= Self.mostKnown { known.removeAll() }
        known[name] = Known(state: state, film: film)
    }
}

extension Film {
    /// Frames were lost before the next one. `what` was in them: the bits of Lost.h
    mutating func lost(_ what: UInt32) {
        func has(_ bit: Int) -> Bool { what & UInt32(bit) != 0 }
        setsInFrames |= (has(kLostVPS) ? 1 : 0) | (has(kLostSPS) ? 2 : 0) | (has(kLostPPS) ? 4 : 0)
        if has(kLostSets) { lostUnknown() }
        lost(picture: has(kLostPicture), base: has(kLostBase) || has(kLostKey), vps: has(kLostVPS), sps: has(kLostSPS), pps: has(kLostPPS))
    }
}

/// Answers one message after the other, until the kext is gone
func serve(_ channel: consuming Channel) {
    var helper = Helper()
    var request = channel.next(after: nil, length: 0)
    while let now = request {
        var length = 0
        channel.open(now) { message, answer in length = helper.work(on: message, answer: &answer) }
        request = channel.next(after: now, length: length)
    }
}
