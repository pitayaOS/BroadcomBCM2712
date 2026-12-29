//
//  MadeFilmsTests.swift
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Made-up films, whole and damaged in several ways, go through the parser. As each film knows what its pictures are made from, a picture that comes out can be held against that. Wrong is:
//
//      wrong reference             a picture is decoded from others than its own
//      older set                   a picture is decoded with a parameter set that a newer one had replaced
//      skipped without a word      a whole picture is left out, and there is no error
//      dead                        a whole picture is refused, though a whole key picture with its sets came after the damage
//
//  Where the frame itself shows the damage, nothing of this may happen. Where it does not, nobody can know, and the tests say what they let pass.
//

import XCTest

final class MadeFilmsTests: XCTestCase {
    private enum Wrong: String { case reference = "wrong reference", set = "older set", skipped = "skipped without a word", dead }

    private struct Outcome {
        var wrong: Set<Wrong> = [], lines: [String] = []
        var decoded = 0, skipped = 0, refused = 0
        var unseen = false                          // there was damage that nobody could see, or in a place where nobody looked
        var hides: Bool { lines.contains { $0.contains(" HIDES ") } }
    }

    private static let films = 300

    private func play(_ seed: Int, _ damage: Damage) throws -> Outcome {
        let made = MadeFilm(seed)
        var random = RandomNumbers(state: UInt64(seed) &* 31 &+ 5), frames = made.frames
        spoil(&frames, damage, &random)

        var film = Film(), picture = Picture(), outcome = Outcome()
        _ = try film.start(filmRecord(made.record).span)
        let saves = random.chance(50)               // the state goes out and comes back before each frame
        var good = false                            // a whole key picture came after the last damage, and its sets are known: from here on nothing may be refused
        for (i, frame) in frames.enumerated() {
            if saves { film = try Film(saved: film.save().span) }
            var said = ""
            let first = frame.pictures[0], truth = made.truths[first], isRASL = truth.type == 8 || truth.type == 9
            if frame.damaged { good = false } else if truth.type >= 16 { good = truth.whole || (19...21 ~= truth.type && good) }
            func wrong(_ what: Wrong) {
                outcome.wrong.insert(what)
                said += " WRONG: \(what.rawValue)"
            }
            do {
                switch try film.frame(frame.bytes.span, id: UInt32(i), into: &picture) {
                case .skip:
                    said = "skip"
                    outcome.skipped += 1
                    if frame.damaged {
                        // Behind a CRA or BLA, with at most one trailing picture between, it can be a leading picture
                        if let key = made.truths[..<first].lastIndex(where: { $0.type >= 16 }), !(19...20 ~= made.truths[key].type), made.truths[key..<first].count(where: { $0.type < 6 }) < 2 { outcome.unseen = true }
                    } else if !truth.skip { wrong(.skipped) }
                case .decode:
                    said = "decode"
                    outcome.decoded += 1
                    let references = picture.references, count = references.NumPocStCurrBefore + references.NumPocStCurrAfter + references.NumPocLtCurr
                    let got = (0..<count).filter { !references.entries[$0].missing }.map { frames[Int(references.entries[$0].id)].pictures }
                    if got.count != truth.references.count || !truth.references.allSatisfy({ one in got.contains { $0.contains(one) } }) { wrong(.reference) }
                    if MadeFilm.versions(of: picture) != (truth.pps, truth.sps) { wrong(.set) }
                    if frame.damaged { outcome.unseen = true }
                }
            } catch {
                said = text(error)
                outcome.refused += 1
                // A set behind what is refused is forgotten, on purpose: what needs it waits for the next ones
                if !frame.damaged { if good && !isRASL { wrong(.dead) } else if frame.parts.contains(where: { $0.set }) { good = false } }
            }
            outcome.lines.append("  \(frame.parts.map(\.name))\(frame.note): \(said)")
        }
        return outcome
    }

    /// `allowed`: whether this may be wrong in this film
    private func playAll(_ damage: Damage, allowed: (Wrong, Outcome) -> Bool = { _, _ in false }) throws {
        var decoded = 0, skipped = 0, refused = 0, shown = 0
        for seed in 0..<Self.films {
            let outcome = try play(seed, damage)
            decoded += outcome.decoded
            skipped += outcome.skipped
            refused += outcome.refused
            let wrong = outcome.wrong.filter { !allowed($0, outcome) }
            if !wrong.isEmpty && shown < 3 {
                shown += 1
                XCTFail("film \(seed), \(damage): \(wrong.map(\.rawValue).sorted())\n" + outcome.lines.joined(separator: "\n"))
            }
        }
        // Else all of this could be right because nothing happened
        XCTAssertGreaterThan(decoded, 10 * Self.films, "too few pictures were decoded")
        XCTAssertGreaterThan(skipped, Self.films / 2, "too few leading pictures were skipped")
        if damage == .none { XCTAssertEqual(refused, 0, "a picture of a whole film was refused") } else { XCTAssertGreaterThan(refused, Self.films, "too few pictures were refused") }
    }

    func testUndamagedFilms() throws { try playAll(.none) }
    func testTwoPicturesInAFrame() throws { try playAll(.two) }
    func testDamagedUnits() throws { try playAll(.hurt) }
    func testDamagedUnitsAndTwoPicturesInAFrame() throws { try playAll(.twoHurt) }

    /// An older set can come where the first set that ever came within a frame is the very unit that nobody can read: the film is then taken for one that has its sets in the record alone
    func testUnitsThatNobodyCanRead() throws { try playAll(.odd) { wrong, _ in wrong == .set } }
    func testUnitsThatNobodyCanReadAndTwoPicturesInAFrame() throws { try playAll(.twoOdd) { wrong, _ in wrong == .set } }

    /// Where the picture was decoded or skipped all the same nobody could see the damage, and what comes of it does not count. And a key picture behind the end of a sequence that says it is an
    /// ordinary one is refused as such: then the leading pictures of the next CRA are skipped, as if a program had begun there
    func testSlicesThatSayAnotherType() throws { try playAll(.typed) { wrong, outcome in outcome.unseen || wrong == .skipped } }

    /// Only what lay behind the cut can be missed, as nobody can see it
    func testFramesThatAreCut() throws { try playAll(.cut) { _, outcome in outcome.hides } }
    func testFramesThatAreCutAndTwoPicturesInAFrame() throws { try playAll(.twoCut) { _, outcome in outcome.hides } }
}
