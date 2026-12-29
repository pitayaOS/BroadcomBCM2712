//
//  NoteTests.swift
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  When the decoder begins, and when it is left alone (HEVCHelper/Note.swift). Starts of macOS follow each other here, with the note on a pretended disk. In each start helpers come, one after
//  the other, and each begins the decoder or leaves it alone. A start may end while the decoder begins, by a decoder that stops the Pi or because the power went; and a helper may be killed
//  at any moment.
//

import XCTest

/// In place of HEVCHelper/Kernel.swift, which is no part of the tests. begin() of Note.swift needs these to compile; no test calls it
func readNote() -> Note? { nil }
func write(_ note: Note) -> Bool { false }
func start() -> String { "" }
func stay(_ stays: Bool) {}

final class NoteTests: XCTestCase {
    /// Where a helper is killed. Between these nothing is written and nothing is asked
    private enum Killed: CaseIterable { case asked, wrote, begins, never }

    /// One start of macOS, in begin()'s own order: helpers come until one has served or left the decoder alone. `stops`: the Pi ends while the decoder begins. Was the decoder touched, and
    /// does it serve?
    private func run(_ disk: inout String, _ name: String, stops: Bool, killed: [Killed]) -> (touched: Bool, serves: Bool) {
        var works = false, helpers = 0
        while true {
            let killed = helpers < killed.count ? killed[helpers] : .never, first = helpers == 0
            helpers += 1
            if killed == .asked { continue }
            let note = Note(disk)
            if works {
                if note?.word == .first || note?.word == .second { disk = Note(.good, name).text }
                return (true, true)
            }
            switch step(note, start: name, first: first) {
            case .leave(let word, _):
                if let word { disk = Note(word, name).text }
                if killed != .never { continue }
                return (false, false)
            case .begin(let word):
                disk = Note(word, name).text
                if killed == .wrote { continue }
                if stops { return (true, false) }
                works = true                                // the kext's call goes to its end, also for a helper that is killed in it
                if killed == .begins { continue }
                disk = Note(.good, name).text
                return (true, true)
            }
        }
    }

    /// No helper is killed, or one or two are, in each way
    private var ways: [[Killed]] { [[]] + Killed.allCases.flatMap { one in [[one]] + Killed.allCases.map { [one, $0] } } }

    func testTextAndBack() {
        for word in [Word.good, .first, .left, .second, .off] { XCTAssertEqual(Note(Note(word, "ab12").text), Note(word, "ab12")) }
        XCTAssertEqual(Note("\(kWireVersion) first")?.start, "", "a note without the name of its start")
        for text in ["", "\n", "\(kWireVersion)", "first", "2 first a\n", "03 first a", "\(kWireVersion) firs a", "\(kWireVersion) first a b", "\(kWireVersion)first a", "\(kWireVersion + 1) off a\n"] {
            XCTAssertNil(Note(text), "'\(text)' is a note")
        }
    }

    /// One start is lost, one is left alone, one is lost, and then the decoder is off for good
    func testADecoderThatStopsThePi() {
        for killed in ways {
            var disk = ""
            let touched = (0..<8).map { run(&disk, "\($0)", stops: true, killed: killed).touched }
            XCTAssertEqual(touched, [true, false, true, false, false, false, false, false], "helpers killed: \(killed)")
            XCTAssertEqual(step(Note(disk.replacing("\(kWireVersion) ", with: "\(kWireVersion + 1) ")), start: "8", first: true), .begin(.first), "another version's note counts")
        }
    }

    func testADecoderThatWorksIsNeverLeftAlone() {
        for killed in ways {
            var disk = ""
            for n in 0..<8 { XCTAssertTrue(run(&disk, "\(n)", stops: false, killed: killed).serves, "start \(n), helpers killed: \(killed)") }
        }
    }

    /// The power goes in two starts, far apart: each time only the start after it goes without the decoder
    func testThePowerGoesTwice() {
        for killed in ways {
            var disk = ""
            let touched = [false, true, false, false, false, true, false, false].enumerated().map { run(&disk, "\($0.offset)", stops: $0.element, killed: killed).touched }
            XCTAssertEqual(touched, [true, true, false, true, true, true, false, true], "helpers killed: \(killed)")
            XCTAssertEqual(Note(disk)?.word, .good)
        }
    }

    /// As if the kernel's random numbers began alike each time: right as long as no helper is killed
    func testStartsThatHaveTheSameName() {
        var disk = ""
        let touched = (0..<8).map { _ in run(&disk, "0", stops: true, killed: []).touched }
        XCTAssertEqual(touched, [true, false, true, false, false, false, false, false])
    }

    /// Whatever becomes of the helpers, a decoder that never works costs two starts, and never two in a row
    func testItCostsTwoStarts() {
        var seed: UInt64 = 1, inARow = 0, others = 0
        func any(_ n: Int) -> Int { seed = seed &* 6364136223846793005 &+ 1442695040888963407; return Int(seed >> 40) % n }
        for _ in 0..<20000 {
            var disk = "", lost = 0, before = false
            for n in 0..<12 {
                let ends = run(&disk, "\(n)", stops: true, killed: (0..<any(5)).map { _ in Killed.allCases[any(3)] }).touched
                if ends && before { inARow += 1 }
                lost += ends ? 1 : 0
                before = ends
            }
            if lost != 2 { others += 1 }
        }
        XCTAssertEqual(inARow, 0, "two starts in a row were lost")
        XCTAssertEqual(others, 0, "not two starts were lost")
    }

    /// The parser takes the picture that is built into the helper, and it is not larger than the kext allows
    func testTheFirstPicture() throws {
        let numbers = try XCTUnwrap(firstPicture())
        XCTAssertGreaterThan(numbers.count, 0)
        XCTAssertLessThanOrEqual(numbers.count, Int(kWireMostPicture))
        XCTAssertLessThanOrEqual(FirstPicture.frame.count, Int(kWireMostTrial))
        XCTAssertLessThanOrEqual(MemoryLayout<WireTrial>.size + 4 * numbers.count + FirstPicture.frame.count + 3, Int(kWireAnswerBytes))
    }
}
