//
//  Bits.swift
//  Reads the elements of one unit (NAL unit), H.265 (V9, 09/2023), 7.2 and 9.2. It has a copy of the unit's first bytes, without the emulation prevention bytes, and never reads beyond it.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

/// An element that was read, for a comparison with HM, the standard's reference decoder. Only for test programs, which are built with TRACE
#if TRACE
struct Traced { var element: Element, bits: Int, value: Int }
#endif

struct Bits {
    private var bytes = [UInt8](repeating: 0, count: Most.headerBytes)      // the first `count` of them are the unit's, with its header of two bytes
    private var count = 0
    private var removed: [Int] = []                 // for each emulation prevention byte: how many bytes lie before it in `bytes`
    private(set) var end = 0                        // how many bits may be read
    private(set) var at = 0                         // the next bit
    private var startCode = -1                      // where one is in the unit, or -1. For us the unit ends there
#if TRACE
    var trace: [Traced] = []
#endif

    /// Takes the unit's first `most` bytes; 7.3.1.1. The rest is not looked at: behind a slice's header is the coded picture, which only the hardware reads
    mutating func open(_ unit: Span<UInt8>, most: Int) {
        removed.removeAll(keepingCapacity: true)
        (count, startCode) = Self.copy(unit, most, to: &bytes, &removed)
        at = 0
        end = count * 8
    }

    /// Gives the number of bytes, and the place of a start code, or -1
    private static func copy(_ unit: Span<UInt8>, _ most: Int, to bytes: inout [UInt8], _ removed: inout [Int]) -> (Int, Int) {
        var zeros = 0, to = 0
        var copy = bytes.mutableSpan                // one span for all bytes: the array itself would ask at each byte whether another copy of it exists
        for i in 0..<min(unit.count, most, copy.count) {
            let byte = unit[i]
            if zeros >= 2 && byte <= 3 {
                guard byte == 3 else { return (to, i) }
                removed.append(to)
                zeros = 0
                continue
            }
            zeros = byte == 0 ? zeros + 1 : 0
            copy[to] = byte
            to += 1
        }
        return (to, -1)
    }

    /// For parameter sets: the last bit that is 1 is the stop bit, and neither it nor what is behind it can be read
    mutating func endAtStopBit() throws(Refusal) {
        guard startCode < 0 else { throw Refusal(.startCode, .none, startCode) }
        while count > 0 && bytes[count - 1] == 0 { count -= 1 }
        guard count > 2 else { throw Refusal(.tooShort) }
        end = count * 8 - bytes[count - 1].trailingZeroBitCount - 1
    }

    /// rbsp_trailing_bits() of a parameter set: every element was read, and nothing else is there
    func expectEnd() throws(Refusal) {
        guard at == end else { throw Refusal(.badEnd, .none, end - at) }
    }

    /// byte_alignment()
    mutating func align() throws(Refusal) {
        guard at < end else { throw Refusal(.tooShort, .alignment_bit_equal_to_one) }
        let left = 8 - at & 7
        guard Int(peek(at) >> (32 - UInt32(left))) == 1 << (left - 1) else { throw Refusal(.badEnd, .alignment_bit_equal_to_one) }
        at += left
    }

    /// Where the byte with the next bit is in the unit as it came, with the emulation prevention bytes. Only after align()
    var rawByte: Int { at / 8 + removed.reduce(0) { $1 <= at / 8 ? $0 + 1 : $0 } }

    /// The 32 bits from `place` on, with zeros behind the end
    private func peek(_ place: Int) -> UInt32 {
        var word: UInt64 = 0
        let first = place >> 3
        for i in first..<first + 5 { word = word << 8 | (i < count ? UInt64(bytes[i]) : 0) }
        return UInt32(truncatingIfNeeded: word >> UInt64(8 - place & 7))
    }

    /// u(n), n up to 32
    mutating func u(_ element: Element, _ bits: Int) throws(Refusal) -> Int {
        guard bits > 0 else { return 0 }
        guard at + bits <= end else { throw Refusal(.tooShort, element) }
        let value = Int(peek(at) >> (32 - UInt32(bits)))
        at += bits
        note(element, bits, value)
        return value
    }

    mutating func u(_ element: Element, _ bits: Int, _ range: ClosedRange<Int>) throws(Refusal) -> Int {
        let value = try u(element, bits)
        guard range.contains(value) else { throw Refusal(.outOfRange, element, value) }
        return value
    }

    mutating func flag(_ element: Element) throws(Refusal) -> Bool { try u(element, 1) == 1 }

    /// ue(v)
    mutating func ue(_ element: Element, _ range: ClosedRange<Int>) throws(Refusal) -> Int {
        let value = try code(element)
        note(element, 0, value)
        guard range.contains(value) else { throw Refusal(.outOfRange, element, value) }
        return value
    }

    /// se(v), 9.2.2
    mutating func se(_ element: Element, _ range: ClosedRange<Int>) throws(Refusal) -> Int {
        let code = try code(element)
        let value = code & 1 == 1 ? (code + 1) / 2 : -(code / 2)
        note(element, 0, value)
        guard range.contains(value) else { throw Refusal(.outOfRange, element, value) }
        return value
    }

    /// An Exp-Golomb code, 9.2: 0 to 2^32 - 2, the largest that the standard has
    private mutating func code(_ element: Element) throws(Refusal) -> Int {
        let zeros = peek(at).leadingZeroBitCount
        guard at + 2 * zeros + 1 <= end else { throw Refusal(.tooShort, element) }
        guard zeros < 32 else { throw Refusal(.badCode, element) }
        let value = Int(peek(at + zeros) >> UInt32(31 - zeros)) - 1
        at += 2 * zeros + 1
        return value
    }

    /// Does nothing without TRACE
    @inline(__always) private mutating func note(_ element: Element, _ bits: Int, _ value: Int) {
#if TRACE
        trace.append(Traced(element: element, bits: bits, value: value))
#endif
    }
}

/// Ceil(Log2(x)) for x of at least 1
func ceilLog2(_ x: Int) -> Int { x <= 1 ? 0 : Int.bitWidth - (x - 1).leadingZeroBitCount }
