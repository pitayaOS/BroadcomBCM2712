//
//  LayoutTests.swift
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The kext finds the parser's numbers at the places of BroadcomBCM2712HEVC/Layout.h. That file is made from the parser, and this test holds it against the parser as it is now.
//  If it fails after a change on purpose, the right text of the file, from `namespace hevc {` on, is in the test's attachment.
//

import XCTest

/// The numbers that are written as bit patterns without a sign, as they can need all 32 bits: all others have a sign. Layout.h marks these. Picture.swift says "all 32 bits" where it writes each
let unsignedNumbers: Set = ["id", "reference_id", "general_profile_compatibility_flags", "sps_max_latency_increase_plus1", "firstByte"]

/// Notes the places instead of the numbers
struct Places: Sink {
    var lines: [String] = [], at = 0, of: [String: (place: Int, count: Int)] = [:]

    private mutating func note(_ name: String, _ line: String, _ count: Int) {
        lines.append("    " + line + (unsignedNumbers.contains(name) ? String(repeating: " ", count: max(1, 96 - line.count)) + "// unsigned" : ""))
        of[name] = (at, count)
        at += count
    }
    mutating func put(_ name: StaticString, _ value: Int) { note("\(name)", "\(name) = \(at),", 1) }
    mutating func list(_ name: StaticString, _ count: Int, _ value: (Int) -> Int) { note("\(name)", "\(name) = \(at), \(name)_count = \(count),", count) }

    static let head = {
        var places = Places()
        Picture().writeHead(to: &places)
        return places
    }()
    static let slice = {
        var places = Places()
        SliceSegment().write(to: &places)
        return places
    }()
}

/// A picture as the kext gets it: only the numbers, each found at its place of Layout.h. What the tests look at through this is right all the way to there
struct Numbers {
    let words: [Int32]

    init(_ picture: Picture) {
        var all = Words()
        picture.write(to: &all)
        words = all.words
    }

    private func value(_ places: Places, _ from: Int, _ name: String) -> [Int] {
        guard let (place, count) = places.of[name] else { fatalError("no \(name) in Layout.h") }
        return words[from + place..<from + place + count].map { Self.read(name, $0) }
    }
    func list(_ name: String) -> [Int] { value(.head, 0, name) }
    func list(_ name: String, slice: Int) -> [Int] { value(.slice, Places.head.at + slice * Places.slice.at, name) }
    subscript(_ name: String) -> Int { list(name)[0] }
    subscript(_ name: String, slice slice: Int) -> Int { list(name, slice: slice)[0] }
    /// The entry points of all slices, one after the other
    var firstByte: [Int] { words[(Places.head.at + self["slice_segments"] * Places.slice.at)...].map { Self.read("firstByte", $0) } }
    /// A number as the kext has to read it: Layout.h says of which kind it is
    private static func read(_ name: String, _ word: Int32) -> Int { unsignedNumbers.contains(name) ? Int(UInt32(bitPattern: word)) : Int(word) }
}

final class LayoutTests: XCTestCase {
    private func layout() -> String {
        let head = Places.head, slice = Places.slice
        var lines = ["namespace hevc {", "namespace Picture { enum : uint32_t {"] + head.lines + ["    words = \(head.at)", "}; }", "namespace Slice { enum : uint32_t {"] + slice.lines
        lines += ["    words = \(slice.at)", "}; }", "// The most that can come: \(Most.slices) segments and \(Most.entryPoints) entry points. The state between the frames"]
        lines += ["inline constexpr uint32_t kMostWords = \(head.at + Most.slices * slice.at + Most.entryPoints), kMostStateWords = \(Film.mostWords);", ""]
        lines += ["// 1 and up: the data is broken. 100 and up: it may be right, but this picture cannot be decoded. 200 and up: not ours", "enum class Fault : int32_t {"]
        lines += Fault.allCases.map { "    \($0) = \($0.rawValue)," } + ["};", "inline constexpr const char *kElements[] = {"]
        var line = "   "
        for one in Element.allCases {
            if line.count + "\(one)".count > 180 {
                lines.append(line)
                line = "   "
            }
            line += " \"\(one)\","
        }
        return (lines + [line, "};", "}"]).joined(separator: "\n") + "\n"
    }

    func testLayoutIsTheParsers() throws {
        let path = URL(filePath: #filePath).deletingLastPathComponent().appending(path: "../../BroadcomBCM2712HEVC/Layout.h").standardizedFileURL
        let file = try String(contentsOf: path, encoding: .utf8), want = layout()
        let start = try XCTUnwrap(file.range(of: "namespace hevc {\n"))
        let got = file[start.lowerBound...]
        guard got != want else { return }
        let attachment = XCTAttachment(string: want)
        attachment.name = "Layout.h"
        attachment.lifetime = .keepAlways
        add(attachment)
        let first = zip(got.split(separator: "\n", omittingEmptySubsequences: false), want.split(separator: "\n", omittingEmptySubsequences: false)).first { $0 != $1 }
        XCTFail("Layout.h has \"\(first?.0 ?? "another length")\", the parser \"\(first?.1 ?? "")\"")
    }
}
