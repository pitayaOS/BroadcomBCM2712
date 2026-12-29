//
//  MadeFilms.swift
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Films made up at random, which know which pictures each of theirs is made from, and with which parameter sets. The same number always makes the same film.
//

/// SplitMix64, a generator that is in the public domain
struct RandomNumbers: RandomNumberGenerator {
    var state: UInt64
    mutating func next() -> UInt64 {
        state &+= 0x9e37_79b9_7f4a_7c15
        var z = state
        z = (z ^ z >> 30) &* 0xbf58_476d_1ce4_e5b9
        z = (z ^ z >> 27) &* 0x94d0_49bb_1331_11eb
        return z ^ z >> 31
    }
    mutating func below(_ n: Int) -> Int { Int(next() % UInt64(n)) }
    mutating func chance(_ percent: Int) -> Bool { below(100) < percent }
}

/// A picture that others refer to. `number`: its place in the film; -1 is one of another film
struct MadeReference { var poc: Int, number: Int, long = false }

/// What is true of a picture, whatever the parser says
struct MadeTruth {
    var poc = 0, type = 0
    var references: [Int] = []                      // their numbers in the film; -1: one that is not there
    var pps = 0, sps = 0                            // the versions of its sets
    var skip = false                                // a leading picture that nobody can decode, as the film begins at the key picture before it
    var whole = false                               // a key picture with all sets in its frame
}

/// A unit of a frame
struct MadePart {
    var name: String, bytes: [UInt8]
    var picture = -1                                // of a slice: its picture's number
    var slice = false, first = false, set = false
}

struct MadeFrame {
    var parts: [MadePart], pictures: [Int]
    var damaged = false, note = ""
    var cut: [UInt8]?                               // the bytes, if they are no longer all of the parts
    var bytes: [UInt8] { cut ?? packed(parts.map(\.bytes)) }
}

struct MadeFilm {
    private(set) var truths: [MadeTruth] = [], frames: [MadeFrame] = [], record: [[UInt8]] = []

    private enum SetsCome: Int { case inTheRecordOnly, withEachBeginning, atAnyTime, withKeyPictures }
    private var random: RandomNumbers, order: RandomNumbers
    private var bits = 4                            // of the order count that a slice says
    private var longs = false                       // with long-term references
    private var setsCome = SetsCome.inTheRecordOnly
    private var mostSlices = 3
    private var version = 1, spsVersion = 1, pps = [0, 1]                       // of the newest sets
    private var held: [MadeReference] = []                                      // what later pictures may refer to
    private var buffer: [MadeReference] = []                                    // all that a decoder has now, also a picture that nothing refers to

    init(_ seed: Int) {
        random = RandomNumbers(state: UInt64(seed) &* 7919 &+ 13)
        order = RandomNumbers(state: UInt64(seed) &+ 99)
        make()
    }

    /// Each version of a set says another number, so that a picture shows with which one it was read
    private static func pps(_ version: Int, _ id: Int) -> Unit {
        change(aPPS) {
            $0["pps_pic_parameter_set_id"] = id
            $0["init_qp_minus26"] = version % 52 - 26
            $0["pps_cb_qp_offset"] = version / 52 % 25 - 12
        }
    }
    static func versions(of picture: Picture) -> (pps: Int, sps: Int) {
        ((picture.pps.init_qp_minus26 + 26) + 52 * (picture.pps.pps_cb_qp_offset + 12), picture.sps.sps_max_latency_increase_plus1[0])
    }
    private func sps(_ version: Int) -> Unit {
        change(aSPS) {
            $0["log2_max_pic_order_cnt_lsb_minus4"] = bits - 4
            $0["sps_max_latency_increase_plus1"] = version
            $0["sps_max_num_reorder_pics"] = 4
            if longs {
                $0["long_term_ref_pics_present_flag"] = 1
                $0.add(after: "long_term_ref_pics_present_flag", [.ue("num_long_term_ref_pics_sps", 0)])
            }
        }
    }
    private mutating func newPPS(_ id: Int) -> MadePart {
        version += 1
        pps[id] = version
        return MadePart(name: "PPS\(id)v\(version)", bytes: Self.pps(version, id).bytes, set: true)
    }

    /// The slices of a picture. `before`: its references, and whether each is used by this very picture
    private mutating func picture(_ type: Int, _ poc: Int, _ before: [(MadeReference, Bool)], pps: Int, number: Int, name: String) -> [MadePart] {
        let mask = 1 << bits - 1, used = before.filter { $0.1 }.count
        var fields: [Field] = [.f("first_slice_segment_in_pic_flag", 1)]
        if type >= 16 { fields.append(.f("no_output_of_prior_pics_flag", 0)) }
        fields += [.ue("slice_pic_parameter_set_id", pps), .ue("slice_type", used == 0 ? 2 : 1)]
        if type != 19 && type != 20 {
            fields += [.u("slice_pic_order_cnt_lsb", bits, poc & mask), .f("short_term_ref_pic_set_sps_flag", 0)]
            let short = before.filter { !$0.0.long }
            let negative = short.filter { $0.0.poc < poc }.sorted { $0.0.poc > $1.0.poc }, positive = short.filter { $0.0.poc > poc }.sorted { $0.0.poc < $1.0.poc }
            fields += [.ue("num_negative_pics", negative.count), .ue("num_positive_pics", positive.count)]
            var last = poc
            for (one, isUsed) in negative {
                fields += [.ue("delta_poc_s0_minus1", last - one.poc - 1), .f("used_by_curr_pic_s0_flag", isUsed ? 1 : 0)]
                last = one.poc
            }
            last = poc
            for (one, isUsed) in positive {
                fields += [.ue("delta_poc_s1_minus1", one.poc - last - 1), .f("used_by_curr_pic_s1_flag", isUsed ? 1 : 0)]
                last = one.poc
            }
            if longs {
                let long = before.filter { $0.0.long }
                fields.append(.ue("num_long_term_pics", long.count))
                for (one, isUsed) in long {
                    // All bits of the order count, if there is another picture with the same lower ones; and now and then without need
                    let all = random.chance(30) || before.contains { $0.0.number != one.number && ($0.0.poc - one.poc) & mask == 0 } || buffer.contains { $0.number != one.number && ($0.poc - one.poc) & mask == 0 }
                    fields += [.u("poc_lsb_lt", bits, one.poc & mask), .f("used_by_curr_pic_lt_flag", isUsed ? 1 : 0), .f("delta_poc_msb_present_flag", all ? 1 : 0)]
                    if all { fields.append(.ue("delta_poc_msb_cycle_lt", (poc >> bits) - (one.poc >> bits))) }
                }
            }
            if used > 0 { fields += [.f("num_ref_idx_active_override_flag", 1), .ue("num_ref_idx_l0_active_minus1", used - 1), .ue("five_minus_max_num_merge_cand", 0)] }
        }
        fields.append(.se("slice_qp_delta", 0))
        let unit = Unit(type, fields, data: someData)
        var parts = [MadePart(name: name + ".0", bytes: unit.bytes, picture: number, slice: true, first: true)], address = 0
        for i in 1..<max(1, random.below(mostSlices) + 1) {
            address += 1 + random.below(8)
            if address < 28 { parts.append(MadePart(name: name + ".\(i)", bytes: next(unit, address).bytes, picture: number, slice: true)) }
        }
        return parts
    }

    private mutating func make() {
        bits = [4, 4, 5, 8][random.below(4)]
        longs = random.chance(35)
        setsCome = SetsCome(rawValue: random.below(4)) ?? .inTheRecordOnly
        mostSlices = 1 + random.below(3)
        record = [aVPS.bytes, sps(1).bytes, Self.pps(0, 0).bytes, Self.pps(1, 1).bytes]
        var poc = 0, base = 0                                                   // of this picture, and of the one that the numbers of later ones are counted from
        var lastKey = 0, begins = true                                          // the number of the last key picture; the next one begins a sequence
        var leading: [Int] = [], key = MadeReference(poc: 0, number: 0)         // leading pictures that are still to come, and the CRA or BLA that they belong to
        var skips = false, beforeKey: [MadeReference] = []                      // the RASL pictures of that one are skipped; what they may refer to from before it
        let count = 14 + random.below(14)
        while truths.count < count {
            var parts: [MadePart] = [], truth = MadeTruth(), references: [(MadeReference, Bool)] = []
            let number = truths.count
            if random.chance(10) { parts.append(MadePart(name: "AUD", bytes: Unit(35, [.u("pic_type", 3, 7)]).bytes)) }
            if !leading.isEmpty {
                poc = leading.removeFirst()
                let rasl = random.chance(75)
                if setsCome == .atAnyTime && random.chance(20) { parts.append(newPPS(random.below(2))) }
                truth.type = rasl ? 8 + random.below(2) : 6 + random.below(2)
                truth.poc = poc
                var pool = skips && rasl ? beforeKey : held
                if !pool.contains(where: { $0.number == key.number }) { pool.append(key) }
                for one in pool {
                    let old = one.number != key.number
                    references.append((one, rasl ? (old ? random.chance(60) : random.chance(50)) : !old && random.chance(60)))
                }
                if rasl && !references.contains(where: { $0.1 && $0.0.number != key.number }), let i = references.firstIndex(where: { $0.0.number != key.number }) { references[i].1 = true }
                truth.skip = rasl && skips
                truth.references = references.filter { $0.1 }.map { skips && $0.0.number != key.number ? -1 : $0.0.number }
                if !truth.skip { held = references.map { $0.0 } }
                if truth.type % 2 == 1 && !truth.skip && held.count < 4 && random.chance(50) { held.append(MadeReference(poc: poc, number: number)) }
            } else {
                // Behind the leading pictures nothing refers to them, nor to what lies before the key picture
                held = held.filter { $0.number >= lastKey && !(6...9 ~= truths[$0.number].type) }
                let kind = begins ? random.below(26) : random.below(100)
                if kind < 26 {
                    let isNew = begins || kind < 14
                    if setsCome == .withEachBeginning && (isNew || random.chance(30)) || setsCome == .withKeyPictures || setsCome == .atAnyTime && random.chance(40) {
                        if random.chance(60) && (kind < 14 || begins) { spsVersion += 1 }
                        parts.append(MadePart(name: "VPS", bytes: aVPS.bytes, set: true))
                        parts.append(MadePart(name: "SPSv\(spsVersion)", bytes: sps(spsVersion).bytes, set: true))
                        parts += [newPPS(0), newPPS(1)]
                        truth.whole = true
                    }
                    if kind < 8 {                                               // IDR
                        truth.type = 19 + random.below(2)
                        poc = 0
                        beforeKey = []
                        held = [MadeReference(poc: 0, number: number)]
                        leading = []
                    } else {                                                    // BLA or CRA
                        truth.type = kind < 14 ? 16 : 21
                        skips = begins || truth.type == 16
                        let gap = 1 + random.below(5)
                        poc = base + gap
                        if skips { poc = max(5, random.below(1 << bits)) }
                        let kept = skips ? [] : Array(held.shuffled(using: &order).prefix(2))
                        references = kept.map { ($0, false) }
                        // What the RASL pictures of a beginning name: pictures of another film, with numbers near
                        beforeKey = skips ? [MadeReference(poc: poc - gap, number: -1)] : kept
                        key = MadeReference(poc: poc, number: number)
                        held = kept + [key]
                        leading = Array((poc - gap + 1..<poc).shuffled(using: &order).prefix(random.below(4)))
                        if !skips && kept.isEmpty { leading = [] }
                    }
                    base = poc
                    begins = false
                    truth.poc = poc
                    lastKey = number
                } else {
                    if setsCome == .atAnyTime && random.chance(25) { parts.append(newPPS(random.below(2))) }
                    var reference = random.chance(70)
                    // No two pictures of a sequence have one number
                    let taken = Set(truths[lastKey...].map(\.poc)), free = (base + 1...base + min(7, (1 << bits) / 2 - 1)).filter { !taken.contains($0) }
                    if free.count < 3 { reference = true }
                    poc = free.count < 3 ? free[free.count - 1] : free[random.below(free.count)]
                    truth.poc = poc
                    truth.type = reference ? 1 : 0
                    var kept = Array(held.filter { poc - $0.poc < 1 << bits - 1 || $0.long }.shuffled(using: &order).prefix(3))
                    if longs, !kept.contains(where: { $0.long }), random.chance(30), !kept.isEmpty { kept[0].long = true }
                    references = kept.map { ($0, random.chance(60)) }
                    if !references.isEmpty && !references.contains(where: { $0.1 }) && random.chance(85) { references[0].1 = true }
                    truth.references = references.filter { $0.1 }.map { $0.0.number }
                }
            }
            let id = random.below(2), of = references.map { "\($0.0.number)\($0.1 ? "" : "-")\($0.0.long ? "L" : "")" }.joined(separator: ",")
            truth.pps = pps[id]
            truth.sps = spsVersion
            parts += picture(truth.type, truth.poc, references, pps: id, number: number, name: "\(truth.type)#\(number)@\(truth.poc)" + (of.isEmpty ? "" : "<" + of))
            if !truth.skip { buffer = references.map { $0.0 } + [MadeReference(poc: poc, number: number)] }
            if truth.type < 6 {
                held = references.map { $0.0 }
                if truth.type == 1 {
                    held.append(MadeReference(poc: poc, number: number))
                    base = poc
                }
            }
            if random.chance(8) { parts.append(MadePart(name: "SEI", bytes: Unit(40, [.u("x", 8, 5), .u("y", 32, 0x1234_5678)]).bytes)) }
            if setsCome == .atAnyTime && random.chance(10) { parts.append(newPPS(random.below(2))) }
            if leading.isEmpty && random.chance(5) {
                parts.append(MadePart(name: "EOS", bytes: [36 << 1, 1]))
                begins = true
            }
            truths.append(truth)
            frames.append(MadeFrame(parts: parts, pictures: [number]))
        }
    }
}

// MARK: Damage

enum Damage: CaseIterable {
    case none
    case two                                        // two pictures in one frame
    case hurt, twoHurt                              // a unit is missing, or is no longer what it was, and the frame shows it
    case odd, twoOdd                                // the same, and units that nobody can take for what they were
    case typed                                      // the header of a slice says another type, or another layer of time
    case cut, twoCut                                // the frame ends too early
}

extension MadeFrame {
    /// Makes one frame of this one and the next
    mutating func join(_ next: MadeFrame) {
        parts += next.parts
        pictures += next.pictures
        damaged = true
        note += " joined"
    }

    /// One unit of it, so that the frame shows it. `odd`: also units that nobody can take for what they were
    mutating func hurt(_ random: inout RandomNumbers, odd: Bool) {
        for _ in 0..<20 {
            let i = random.below(parts.count), part = parts[i]
            switch random.below(odd ? 7 : 4) {
            case 0:                                 // the first slice of a picture that has more
                let firsts = parts.indices.filter { j in parts[j].first && parts.contains { $0.picture == parts[j].picture && !$0.first } }
                guard !firsts.isEmpty else { continue }
                let j = firsts[random.below(firsts.count)]
                note += " without \(parts[j].name)"
                parts.remove(at: j)
            case 1:
                guard part.slice || part.set, part.bytes.count > 2 else { continue }
                parts[i].bytes = Array(part.bytes.prefix(2))
                note += " \(part.name) of 2 bytes"
            case 2:
                guard part.set && part.name != "VPS" else { continue }
                parts[i].bytes = Array(part.bytes.dropLast(2))
                note += " \(part.name) broken"
            case 3:
                guard part.slice else { continue }
                parts[i].bytes = Array(part.bytes.prefix(3))
                note += " \(part.name) of 3 bytes"
            case 4:
                parts[i].bytes = Array(part.bytes.prefix(random.below(2)))
                note += " \(part.name) of \(parts[i].bytes.count) bytes"
            case 5:
                guard part.bytes.count > 2 else { continue }
                parts[i].bytes[0] |= 0x80
                note += " \(part.name) with the forbidden bit"
            default:
                guard part.bytes.count > 2 else { continue }
                parts[i].bytes[1] &= 0xf8
                note += " \(part.name) of no layer"
            }
            damaged = true
            return
        }
    }

    /// Cuts it anywhere but between two units. HIDES in the note: there were units behind the cut, of which nobody can know
    mutating func cut(_ random: inout RandomNumbers) {
        let whole = bytes
        var starts = [0]
        for part in parts { starts.append(starts[starts.count - 1] + 4 + part.bytes.count) }
        while true {
            let at = random.chance(50) ? 1 + random.below(whole.count - 1) : starts[random.below(parts.count)] + 1 + random.below(8)
            guard at < whole.count && !starts.contains(at), let i = starts.lastIndex(where: { $0 < at }) else { continue }
            note += " cut \(at - starts[i]) bytes into \(parts[i].name)" + (i + 1 < parts.count ? " HIDES \(parts[(i + 1)...].map(\.name))" : "")
            cut = Array(whole[..<at])
            damaged = true
            return
        }
    }

    mutating func retype(_ random: inout RandomNumbers) {
        let slices = parts.indices.filter { parts[$0].slice }, j = slices[random.below(slices.count)], was = parts[j].bytes
        parts[j].bytes[0] = UInt8([0, 1, 2, 3, 6, 7, 8, 9, 16, 19, 21, 22, 36][random.below(13)] << 1)
        if random.chance(30) { parts[j].bytes[1] = 2 }
        guard parts[j].bytes != was else { return }
        damaged = true
        note += " \(parts[j].name) as type \(parts[j].bytes[0] >> 1), layer \(parts[j].bytes[1] - 1)"
    }
}

/// One to three places of a film
func spoil(_ frames: inout [MadeFrame], _ damage: Damage, _ random: inout RandomNumbers) {
    guard damage != .none else { return }
    for _ in 0..<(1 + random.below(3)) {
        let i = 1 + random.below(frames.count - 3)
        if frames[i].damaged || frames[i + 1].damaged { continue }
        if [.two, .twoHurt, .twoOdd, .twoCut].contains(damage) {
            let next = frames.remove(at: i + 1)
            frames[i].join(next)
        }
        switch damage {
        case .none, .two: break
        case .hurt, .twoHurt: frames[i].hurt(&random, odd: false)
        case .odd: frames[i].hurt(&random, odd: true)
        case .twoOdd:
            frames[i].hurt(&random, odd: true)
            if random.chance(40) { frames[i].hurt(&random, odd: true) }
        case .typed: frames[i].retype(&random)
        case .cut, .twoCut: frames[i].cut(&random)
        }
    }
}
