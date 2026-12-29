//
//  Saved.swift
//  A film's state as plain numbers of 32 bits. The kext keeps it between the frames, and gives it to the next helper if this one dies.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The parameter sets are saved as they came, four bytes in a number: a helper that takes a state back reads them again, with every check. So a state that is wrong,
//  whatever made it so, can do no more than a film with the same parameter sets. The rest is a few numbers, and each is checked here.
//

extension Film {
    private static let mark: Int32 = 0x4865_0005                                    // the lowest digits are the version of this format

    /// No state is longer: 8 numbers at the start (11 are counted here, which does no harm), 3 for each picture, and all parameter sets and the active one, each with 2 more
    static let mostWords = 11 + 3 * Most.references + (16 + 16 + 64 + 1) * (2 + Most.setBytes / 4)

    /// The numbers: the mark, how many there are, six about the film, three for each picture. Then the parameter sets, each with its kind and its length in bytes in front. The kinds are
    /// the types of the units, 32 to 34, and 1 for the sequence parameter set that is active
    func save() -> [Int32] {
        let flags: Int32 = (needsKeyPicture ? 1 : 0) + 2 * Int32(setsInFrames) + 16 * Int32(trailing), reads: Int32 = (skipsRASL ? 1 : decodesRASL ? 2 : 0) + 4 * Int32(losses.rawValue)
        var words = [Self.mark, 0, Int32(lengthSize), begins ? 1 : 0, flags, reads, Int32(prevPicOrderCntVal), Int32(pictures.count)]
        for one in pictures { words += [Int32(one.PicOrderCntVal), Int32(bitPattern: one.id), (one.longTerm ? 1 : 0) | (one.old ? 2 : 0)] }
        func add(_ kind: Int32, _ unit: [UInt8]) {
            words += [kind, Int32(unit.count)]
            for i in stride(from: 0, to: unit.count, by: 4) {
                var word: UInt32 = 0
                for j in i..<i + 4 { word = word << 8 | (j < unit.count ? UInt32(unit[j]) : 0) }
                words.append(Int32(bitPattern: word))
            }
        }
        for case let set? in vps { add(32, set.unit) }
        for case let set? in sps { add(33, set.unit) }
        for case let set? in pps { add(34, set.unit) }
        if !active.isEmpty { add(1, active) }
        words[1] = Int32(words.count)
        return words
    }

    /// `words` may be longer than what was saved: what is behind it is not looked at
    init(saved words: Span<Int32>) throws(Refusal) {
        self.init()
        func flag(_ i: Int) throws(Refusal) -> Bool {
            guard words[i] == 0 || words[i] == 1 else { throw Refusal(.badState, .none, i) }
            return words[i] == 1
        }
        guard words.count >= 8 && words[0] == Self.mark else { throw Refusal(.badState) }
        let count = Int(words[1])
        guard count >= 8 && count <= min(words.count, Self.mostWords) else { throw Refusal(.badState, .none, 1) }
        lengthSize = Int(words[2])
        guard lengthSize == 1 || lengthSize == 2 || lengthSize == 4 else { throw Refusal(.badState, .none, 2) }
        begins = try flag(3)
        guard words[4] >= 0 && words[4] >> 4 <= 2 else { throw Refusal(.badState, .none, 4) }
        needsKeyPicture = words[4] & 1 != 0
        setsInFrames = Int(words[4] >> 1 & 7)
        trailing = Int(words[4] >> 4)
        guard words[5] >= 0 && words[5] & 3 <= 2 && words[5] >> 2 <= Losses.all else { throw Refusal(.badState, .none, 5) }
        skipsRASL = words[5] & 3 == 1
        decodesRASL = words[5] & 3 == 2
        losses = Losses(rawValue: Int(words[5] >> 2))
        prevPicOrderCntVal = Int(words[6])
        guard words[7] >= 0 && words[7] <= Most.references && 8 + 3 * Int(words[7]) <= count else { throw Refusal(.badState, .none, 7) }
        var at = 8
        for _ in 0..<words[7] {
            guard words[at + 2] >= 0 && words[at + 2] <= 3 else { throw Refusal(.badState, .none, at + 2) }
            pictures.append(Decoded(PicOrderCntVal: Int(words[at]), id: UInt32(bitPattern: words[at + 1]), longTerm: words[at + 2] & 1 != 0, old: words[at + 2] & 2 != 0))
            at += 3
        }
        var bytes: [UInt8] = []
        while at < count {
            guard at + 2 <= count else { throw Refusal(.badState, .none, at) }
            let kind = Int(words[at]), length = Int(words[at + 1])
            at += 2
            guard length >= 3 && length <= Most.setBytes && (length + 3) / 4 <= count - at else { throw Refusal(.badState, .none, at - 1) }
            bytes.removeAll(keepingCapacity: true)
            for i in 0..<length { bytes.append(UInt8(truncatingIfNeeded: words[at + i / 4] >> Int32(24 - 8 * (i % 4)))) }
            at += (length + 3) / 4
            switch kind {
            case 1: active = bytes
            case 32...34:
                guard Int(bytes[0]) == kind << 1 else { throw Refusal(.badState, .none, at) }
                try keep(bytes.span, kind)
            default: throw Refusal(.badState, .none, at)
            }
        }
    }
}
