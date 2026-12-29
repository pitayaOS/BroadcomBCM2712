//
//  HelperTests.swift
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The helper's work between the parser and the kext (HEVCHelper/Work.swift): messages as Wire.h describes them, and what is answered.
//

import XCTest

/// In place of the way to the kext, which is in HEVCHelper/Kernel.swift and no part of the tests: the messages come from a list, and the answers go into one
struct Channel: ~Copyable {
    final class Talk {
        var messages: [[UInt8]], answers: [[Int32]] = []
        init(_ messages: [[UInt8]]) { self.messages = messages }
    }
    let talk: Talk
    private var written: [Int32] = []

    init(_ talk: Talk) { self.talk = talk }

    // For begin() of HEVCHelper/Note.swift, which no test calls: NoteTests.swift tries the decisions that it takes
    func begun() -> (state: Int, earlier: Int)? { nil }
    func begin(_ numbers: [Int32], _ frame: [UInt8], _ sum: UInt64) -> Bool? { false }
    func leave(_ why: Int) {}

    mutating func next(after request: Request?, length: Int) -> Request? {
        if request != nil {
            talk.answers.append(Array(written[..<(length / 4)]))
            talk.messages.removeFirst()
        }
        return talk.messages.first.map { Request(number: UInt64(talk.answers.count + 1), length: $0.count) }
    }
    mutating func open(_ request: Request, _ body: (Span<UInt8>, inout MutableSpan<Int32>) -> Void) {
        written = [Int32](repeating: -1, count: Int(kWireAnswerBytes) / 4)
        let message = talk.messages[0]
        var answer = written.mutableSpan
        body(message.span, &answer)
    }
}

final class HelperTests: XCTestCase {
    private struct Answer: Equatable { var outcome = 0, numbers: [Int32] = [], state: [Int32] = [] }

    private func message(_ kind: Int, _ data: [UInt8], state: [Int32] = [], id: UInt32 = 0, entered: Int = 0, lost: Int = 0) -> [UInt8] {
        let head = [UInt32(kWireMagic), UInt32(kind), 1, id, UInt32(entered), UInt32(state.count), UInt32(data.count), UInt32(lost)]
        return (head + state.map { UInt32(bitPattern: $0) }).flatMap { word in (0..<4).map { UInt8(word >> (8 * $0) & 255) } } + data
    }
    private func answer(_ words: [Int32]) -> Answer {
        guard words.count >= 4, words[1] >= 0, words[2] >= 0, words[3] == 0, words.count == 4 + Int(words[1]) + Int(words[2]) else { return Answer(outcome: -1) }
        let behind = 4 + Int(words[1])
        return Answer(outcome: Int(words[0]), numbers: Array(words[4..<behind]), state: Array(words[behind...]))
    }
    /// One message to this helper, or to a new one, which knows nothing from before
    private func ask(_ helper: inout Helper, _ message: [UInt8]) -> Answer {
        var words = [Int32](repeating: -1, count: Int(kWireAnswerBytes) / 4), span = words.mutableSpan
        let length = helper.work(on: message.span, answer: &span)
        return answer(Array(words[..<(length / 4)]))
    }
    private func ask(_ message: [UInt8]) -> Answer {
        var helper = Helper()
        return ask(&helper, message)
    }

    private let record = filmRecord([aVPS.bytes, aSPS.bytes, aPPS.bytes])

    func testAFilmHasTheParsersNumbers() throws {
        let record = record
        var helper = Helper(), film = Film(), picture = Picture()
        _ = try film.start(record.span)
        var now = ask(&helper, message(Int(kWireStart), record))
        XCTAssertEqual(now, Answer(outcome: Int(kWireStarted), numbers: [416, 240, 0, 416, 240, 0], state: film.save()))
        for (id, unit) in [aCRA(8), aP(6, [1], type: 9), aP(9), aP(10, [1, 2]), aP(20, [1])].enumerated() {
            let data = packed([unit.bytes]), asked = message(Int(kWireFrame), data, state: now.state, id: UInt32(id))
            var want = Answer()
            do {
                if try film.frame(data.span, id: UInt32(id), into: &picture) == .decode {
                    var words = Words()
                    picture.write(to: &words)
                    want = Answer(outcome: Int(kWireDecode), numbers: words.words)
                } else { want.outcome = Int(kWireSkip) }
            } catch { want.outcome = Int(kWireRefused) + Int(error.fault.rawValue) }
            want.state = film.save()
            XCTAssertEqual(want.outcome, [kWireDecode, kWireSkip, kWireDecode, kWireDecode, kWireRefused + Int(Fault.missingReference.rawValue)][id], "picture \(id)")
            XCTAssertEqual(ask(asked), want, "picture \(id), a helper that knows nothing from before")
            now = ask(&helper, asked)
            XCTAssertEqual(now, want, "picture \(id)")
        }
    }

    func testAFilmThatIsNotOurs() {
        let grey = filmRecord([aVPS.bytes, change(aSPS) { $0["chroma_format_idc"] = 0 }.bytes, aPPS.bytes])
        XCTAssertEqual(ask(message(Int(kWireStart), grey)), Answer(outcome: Int(kWireNotOurs) + Int(Fault.notOurChroma.rawValue)))
    }

    /// What the kext says of frames that no helper answered for reaches the parser
    func testLostFramesAndJumps() {
        let started = ask(message(Int(kWireStart), record)).state, key = ask(message(Int(kWireFrame), packed([anIDR.bytes]), state: started)).state
        func outcome(_ unit: Unit, entered: Int = 0, lost: Int = 0) -> Int { ask(message(Int(kWireFrame), packed([unit.bytes]), state: key, id: 1, entered: entered, lost: lost)).outcome }
        let refused = Int(kWireRefused)
        XCTAssertEqual(outcome(aP(1)), Int(kWireDecode))
        XCTAssertEqual(outcome(aP(1), lost: Int(kLostPicture)), Int(kWireDecode))
        XCTAssertEqual(outcome(aP(1), lost: Int(kLostPicture | kLostBase)), refused + Int(Fault.noKeyPictureYet.rawValue))
        XCTAssertEqual(outcome(aP(1), lost: Int(kLostPicture | kLostKey)), refused + Int(Fault.noKeyPictureYet.rawValue))
        XCTAssertEqual(outcome(anIDR, lost: Int(kLostPicture | kLostKey)), Int(kWireDecode))
        XCTAssertEqual(outcome(anIDR, lost: Int(kLostSPS)), refused + Int(Fault.noSuchSet.rawValue))
        XCTAssertEqual(outcome(anIDR, lost: Int(kLostPPS)), refused + Int(Fault.noSuchSet.rawValue))
        XCTAssertEqual(outcome(anIDR, lost: Int(kLostVPS)), Int(kWireDecode))
        XCTAssertEqual(outcome(aP(1), entered: Int(kWireEntered)), refused + Int(Fault.noKeyPictureYet.rawValue))
        XCTAssertEqual(outcome(aP(1), entered: Int(kWireWentBack)), Int(kWireDecode))
    }

    func testMessagesThatAreNone() {
        let good = message(Int(kWireStart), record), bad = Answer(outcome: Int(kWireBad))
        XCTAssertEqual(ask(good).outcome, Int(kWireStarted))
        for length in 0..<good.count { XCTAssertEqual(ask(Array(good[..<length])), bad, "cut after \(length)") }
        XCTAssertEqual(ask(good + [0]), bad)
        for place in [0, 1, 2, 3, 4, 5, 6, 7, 20, 21, 22, 23, 24, 25, 26, 27] {
            var other = good
            other[place] ^= 0x80
            XCTAssertEqual(ask(other), bad, "byte \(place) is another")
        }
        XCTAssertEqual(ask(message(Int(kWireFrame), packed([anIDR.bytes]), state: [1, 2, 3])), bad, "a state that is none")
    }

    func testMessagesUntilTheKextIsGone() {
        let start = message(Int(kWireStart), record), frame = message(Int(kWireFrame), packed([anIDR.bytes]), state: ask(start).state)
        let talk = Channel.Talk([start, [], frame, start])
        serve(Channel(talk))
        XCTAssertEqual(talk.answers.map { answer($0).outcome }, [kWireStarted, kWireBad, kWireDecode, kWireStarted].map { Int($0) })
    }

    func testTheMostThatFits() {
        XCTAssertEqual(Int(kWireMostPicture), Places.head.at + Most.slices * Places.slice.at + Most.entryPoints)
        XCTAssertEqual(Int(kWireMostState), Film.mostWords)
        XCTAssertGreaterThan(Int(kLostMostUnits), Most.units)
    }
}
