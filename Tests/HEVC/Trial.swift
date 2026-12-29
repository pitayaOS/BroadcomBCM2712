//
//  Trial.swift
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What the tests of the parser share: a film under test, and the checks. What a call to the parser gives is a text: "decode", "skip", "ours", or what a refusal says.
//

import XCTest

func expect(_ name: String, _ got: String, _ want: String, file: StaticString = #filePath, line: UInt = #line) {
    XCTAssertEqual(got, want, name, file: file, line: line)
}
func expect(_ name: String, _ got: Int, _ want: Int, file: StaticString = #filePath, line: UInt = #line) {
    XCTAssertEqual(got, want, name, file: file, line: line)
}

func text(_ refusal: Refusal) -> String { "\(refusal.fault) \(refusal.element) \(refusal.value)" }
func short(_ refusal: Refusal) -> String { refusal.element == .none ? "\(refusal.fault)" : "\(refusal.fault) \(refusal.element)" }

/// A film under test
struct Trial {
    var remembers = false                                                           // the state does not go out and come back between the frames
    var film = Film(), picture = Picture(), count: UInt32 = 0xfedc_ba97               // the caller's numbers may have all 32 bits

    /// Without any set yet
    init(empty: Void) {}
    init(_ sps: Unit = aSPS, _ pps: Unit = aPPS) {
        expect("start", begin([aVPS, sps, pps]), "ours")
    }
    mutating func begin(_ units: [Unit], lengthSize: Int = 4) -> String { begin(filmRecord(units.map(\.bytes), lengthSize: lengthSize)) }
    mutating func begin(_ bytes: [UInt8]) -> String {
        do {
            _ = try film.start(bytes.span)
            return "ours"
        } catch { return short(error) }
    }
    mutating func frame(_ units: Unit..., entered: Bool = false, wentBack: Bool = false) -> String { frame(packed(units.map(\.bytes), lengthSize: film.lengthSize), entered: entered, wentBack: wentBack) }
    mutating func frame(_ bytes: [UInt8], entered: Bool = false, wentBack: Bool = false) -> String {
        count += 1
        // The state goes out and comes back before each frame, as it does when a new helper takes over; but not with `remembers`, as it is while one helper goes on
        if !remembers { do {
            let saved = film.save()
            film = try Film(saved: saved.span)
            expect("saved again", film.save() == saved ? "same" : "other", "same")
        } catch { return "state: " + text(error) } }
        do { return "\(try film.frame(bytes.span, id: count, entered: entered, wentBack: wentBack, into: &picture))" } catch { return short(error) }
    }
    /// The same, and the film does not know of it: a base picture that is refused ends all until the next key picture
    func tried(_ units: Unit...) -> String {
        var copy = self
        return copy.frame(packed(units.map(\.bytes), lengthSize: film.lengthSize))
    }
    var poc: Int { picture.PicOrderCntVal }
    var slice: SliceSegment { picture.slice0 }
}

extension Picture {
    /// Of a refused picture there may be none: then all is 0
    var slice0: SliceSegment { slices.first ?? SliceSegment() }
}

func change(_ unit: Unit, _ edit: (inout Unit) -> Void) -> Unit {
    var unit = unit
    edit(&unit)
    return unit
}

/// What the start says to these sets
func start(_ sps: Unit = aSPS, _ pps: Unit = aPPS, _ vps: Unit = aVPS) -> String {
    var trial = Trial(empty: ())
    return trial.begin([vps, sps, pps])
}

/// An element has to be taken at `range`'s ends, and refused just outside. `below` and `above` are false where the coding itself has no such value, or another rule comes first
func limits(_ name: String, _ unit: Unit, _ range: ClosedRange<Int>, below: Bool = true, above: Bool = true, file: StaticString = #filePath, line: UInt = #line, _ run: (Unit) -> String) {
    var unit = unit
    for (value, good) in [(range.lowerBound - 1, false), (range.lowerBound, true), (range.upperBound, true), (range.upperBound + 1, false)] {
        if value < range.lowerBound && !below || value > range.upperBound && !above { continue }
        unit[name] = value
        let element = name.split(separator: ".")[0]
        expect("\(name) = \(value)", run(unit), good ? "ours" : "outOfRange \(element)", file: file, line: line)
    }
}

/// With long-term references and candidates for them: lower bits 3 used, 4 not used
let longSPS = change(aSPS) {
    $0["long_term_ref_pics_present_flag"] = 1
    $0.add(after: "long_term_ref_pics_present_flag", [.ue("num_long_term_ref_pics_sps", 2), .u("lt.0", 8, 3), .f("used.0", 1), .u("lt.1", 8, 4), .f("used.1", 0)])
}

/// `long`: (lower bits, used, turns)
func aLongP(_ poc: Int, _ before: [Int], sps: [(Int, Int?)] = [], _ long: [(Int, Bool, Int?)]) -> Unit {
    change(aP(poc, before)) {
        var fields: [Field] = [.ue("num_long_term_sps", sps.count), .ue("num_long_term_pics", long.count)]
        for (index, turns) in sps { fields += [.u("lt_idx_sps", 1, index), .f("delta_poc_msb_present_flag", turns == nil ? 0 : 1)] + (turns.map { [.ue("delta_poc_msb_cycle_lt", $0)] } ?? []) }
        for (low, used, turns) in long {
            fields += [.u("poc_lsb_lt", 8, low), .f("used_by_curr_pic_lt_flag", used ? 1 : 0), .f("delta_poc_msb_present_flag", turns == nil ? 0 : 1)]
            fields += turns.map { [.ue("delta_poc_msb_cycle_lt", $0)] } ?? []
        }
        let last = before.isEmpty ? "num_positive_pics" : "used_by_curr_pic_s0_flag.\(before.count - 1)"
        $0.add(after: last, fields)
        if before.isEmpty && (long.contains { $0.1 } || sps.contains { $0.0 == 0 }) {
            $0["slice_type"] = 1
            $0.replace("slice_qp_delta", [.f("num_ref_idx_active_override_flag", 0), .ue("five_minus_max_num_merge_cand", 0), .se("slice_qp_delta", 0)])
        }
    }
}
