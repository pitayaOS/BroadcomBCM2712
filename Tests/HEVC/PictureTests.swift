//
//  PictureTests.swift
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The frames of a film that lacks nothing, one rule or limit at a time: order counts, references, lists, weights, slices and where their parts begin. What has to come out is from the
//  text of H.265, or is our own decision (HEVCHelper/Parser/Limits.swift).
//

import XCTest

final class PictureTests: XCTestCase {
    func testFrames() {
        var trial = Trial()
        expect("a frame", trial.frame(anIDR), "decode")
        expect("and one that refers to it", trial.frame(aP(1)), "decode")
        expect("its reference", Int(trial.picture.references.entries[0].id), 0xfedc_ba98)
        expect("no bytes", trial.frame([]), "noPicture")
        // Whoever made it had a picture in it. So what comes may be made from that one, and the film goes on at the next key picture; the sets are still there
        expect("P after a frame without a picture", trial.frame(aP(2)), "noKeyPictureYet nal_unit_type")
        expect("a CRA after it", trial.frame(aCRA(2)), "decode")
        expect("a message only", trial.frame(Unit(39, [.u("x", 8, 5)])), "noPicture")
        expect("a CRA after that", trial.frame(aCRA(2)), "decode")
        expect("delimiter, message, picture, message, filling", trial.frame(Unit(35, [.u("t", 3, 7)]), Unit(39, [.u("x", 8, 5)]), aP(3), Unit(40, [.u("x", 8, 5)]), Unit(38, [.u("x", 8, 255)])), "decode")
        expect("reserved units", trial.frame(Unit(10, [.f("x", 1)]), Unit(22, [.f("x", 1)]), Unit(41, [.f("x", 1)]), aP(4), Unit(63, [.f("x", 1)])), "decode")
        expect("a slice of another layer", trial.frame(aP(5), change(aP(5)) { $0.layer = 1 }), "decode")
        expect("slices of it", trial.picture.slices.count, 1)
        expect("two pictures", trial.tried(aP(6), aP(7)), "secondPicture first_slice_segment_in_pic_flag")
        expect("a picture after the end of the sequence", trial.frame(aP(6), Unit(36, []), next(aP(6), 5)), "secondPicture")

        for (name, bytes) in [("cut in the length", [0, 0]), ("length 0", [0, 0, 0, 0]), ("length 1", [0, 0, 0, 1, 38]), ("length beyond the end", [0, 0, 0, 3, 38, 1]),
                              ("a length of 2^32 - 1", [255, 255, 255, 255, 38, 1])] as [(String, [UInt8])] {
            trial = Trial()
            expect(name, trial.frame(bytes), "badLength nalUnitLength")
            expect(name + ", then a key picture", trial.frame(anIDR), "decode")
            expect(name + " after a picture", trial.frame(packed([aP(1).bytes]) + bytes), "badLength nalUnitLength")
            // Nobody knows what those bytes were: a second picture can have been among them, and older ones would be taken for it. The film goes on at the next key picture, and its sets are still there
            expect(name + ", then a P", trial.frame(aP(2, [2])), "noKeyPictureYet nal_unit_type")
            expect(name + ", then a CRA", trial.frame(aCRA(9)), "decode")
        }
        trial = Trial()
        expect("no key picture", trial.frame(aP(1)), "noKeyPictureYet nal_unit_type")
        expect("no slice of a picture set", trial.frame(change(anIDR) { $0["slice_pic_parameter_set_id"] = 5 }), "noSuchSet slice_pic_parameter_set_id")
        expect("slice of set 64", trial.frame(change(anIDR) { $0["slice_pic_parameter_set_id"] = 64 }), "outOfRange slice_pic_parameter_set_id")
        let idle = Unit(38, [.u("x", 8, 255)])
        expect("2048 units", trial.frame(packed([anIDR.bytes] + [[UInt8]](repeating: idle.bytes, count: 2047))), "decode")
        expect("2049 units", trial.frame(packed([anIDR.bytes] + [[UInt8]](repeating: idle.bytes, count: 2048))), "tooMany")
        expect("a slice in layer 1 of time first", trial.frame(change(anIDR) { $0.TemporalId = 1 }), "outOfRange nuh_temporal_id_plus1")

        // Parameter sets within the frames
        trial = Trial()
        let fifth = change(aPPS) {
            $0["pps_pic_parameter_set_id"] = 5
            $0["init_qp_minus26"] = 7
        }
        expect("a picture set in the frame", trial.frame(fifth, change(anIDR) { $0["slice_pic_parameter_set_id"] = 5 }), "decode")
        expect("its quantiser", trial.slice.SliceQpY, 33)
        expect("it stays", trial.frame(change(aP(1)) { $0["slice_pic_parameter_set_id"] = 5 }), "decode")
        expect("it is replaced", trial.frame(change(fifth) { $0["init_qp_minus26"] = -1 }, change(aP(2)) { $0["slice_pic_parameter_set_id"] = 5 }), "decode")
        expect("its new quantiser", trial.slice.SliceQpY, 25)
        expect("the same sequence set again", trial.frame(aSPS, aP(3)), "decode")
        let other = change(aSPS) { $0["pic_width_in_luma_samples"] = 640 }
        expect("another sequence set amid the sequence", trial.frame(other, aP(4)), "setChanged sps_seq_parameter_set_id")
        expect("and a key picture", trial.frame(anIDR), "decode")
        expect("its size", trial.picture.sps.pic_width_in_luma_samples, 640)
        expect("a set that is not ours, not used", trial.frame(change(aSPS) {
            $0["sps_seq_parameter_set_id"] = 2
            $0["chroma_format_idc"] = 2
        }, aP(1)), "decode")
        expect("a picture set with it", trial.frame(change(aPPS) {
            $0["pps_pic_parameter_set_id"] = 9
            $0["pps_seq_parameter_set_id"] = 2
        }, change(anIDR) { $0["slice_pic_parameter_set_id"] = 9 }), "notOurChroma chroma_format_idc")
        expect("a broken set", trial.frame(change(aPPS) { $0["pps_cb_qp_offset"] = 13 }, anIDR), "outOfRange pps_cb_qp_offset")
        expect("a slice beyond its temporal layers", trial.frame(aPPS, anIDR) + " " + trial.frame(change(aP(1)) { $0.TemporalId = 1 }), "decode outOfRange nuh_temporal_id_plus1")
    }

    func testOrderCounts() {
        // MaxPicOrderCntLsb 256. Each step up to 128 forward and 127 back is clear
        var trial = Trial()
        _ = trial.frame(anIDR)
        func p(_ poc: Int, _ distance: Int, _ type: Int = 1, tid: Int = 0) -> Unit {
            distance > 0 ? change(aP(poc, [distance], type: type)) { $0.TemporalId = tid } : change(aP(poc, [], type: type)) { $0.TemporalId = tid }
        }
        for poc in [100, 200, 300, 427, 554] {
            expect("order count \(poc)", trial.frame(p(poc, 0)), "decode")
            expect("order count", trial.poc, poc)
        }
        expect("back by 127", trial.frame(p(554 - 127, 0)) + " \(trial.poc)", "decode 427")
        expect("back by 128 is forward", trial.frame(p(427 - 128, 0)) + " \(trial.poc)", "decode 555")
        expect("forward by 128", trial.frame(p(555 + 128, 0)) + " \(trial.poc)", "decode 683")
        expect("and once more", trial.frame(p(683 + 128, 0)) + " \(trial.poc)", "decode 811")
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("below 0", trial.frame(p(-5, 0)) + " \(trial.poc)", "decode -5")

        // What prevTid0Pic is not: a picture of a higher layer, one that others may not refer to, a leading picture
        let layers = change(aSPS) {
            $0["sps_max_sub_layers_minus1"] = 1
            $0.add(after: "general_level_idc", [.f("a", 0), .f("b", 0), .u("reserved", 14, 0)])
            $0["sps_sub_layer_ordering_info_present_flag"] = 0
        }
        for (name, type, tid, counts) in [("trailing", 1, 0, true), ("trailing, no reference", 0, 0, false), ("higher layer", 1, 1, false), ("leading", 7, 0, false), ("leading, no reference", 6, 0, false),
                                          ("reserved, no reference", 0, 1, false)] {
            trial = Trial(layers)
            _ = trial.frame(anIDR)
            _ = trial.frame(p(100, 0, type, tid: tid))
            expect("\(name): the next one", trial.frame(p(150, 0)) + " \(trial.poc)", counts ? "decode 150" : "decode -106")
        }
        // A key picture that begins a sequence has no higher bits; a CRA amid one has
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(p(100, 0))
        _ = trial.frame(p(200, 0))
        expect("CRA amid", trial.frame(aCRA(300)) + " \(trial.poc)", "decode 300")
        expect("BLA", trial.frame(aCRA(301, type: 16)) + " \(trial.poc)", "decode 45")
        expect("after it", trial.frame(p(46, 1)) + " \(trial.poc)", "decode 46")
        // The end of the numbers: 2^31 in steps of 2^15 less 1. Nobody waits for that, so it begins there with a state from outside
        trial = Trial(change(aSPS) { $0["log2_max_pic_order_cnt_lsb_minus4"] = 12 })
        _ = trial.frame(anIDR)
        trial.film.prevPicOrderCntVal = Int(Int32.max) - 5
        trial.film.pictures[0].PicOrderCntVal = Int(Int32.max) - 5
        expect("the largest order count", trial.frame(aP(Int(Int32.max), [5], lsbBits: 16)) + " \(trial.poc)", "decode \(Int32.max)")
        expect("one more", trial.tried(aP(Int(Int32.max) + 1, [1], lsbBits: 16)), "outOfRange slice_pic_order_cnt_lsb")
        trial.film.prevPicOrderCntVal = Int(Int32.min) + 5
        expect("a reference below the smallest", trial.frame(aP(Int(Int32.min) + 1, [2], lsbBits: 16)), "outOfRange slice_pic_order_cnt_lsb")
    }

    func testReferences() {
        var trial = Trial()
        func set(_ picture: Picture) -> String { (0..<picture.references.count).map { "\(picture.references.entries[$0].PicOrderCntVal)" + (picture.references.entries[$0].missing ? "?" : "") }.joined(separator: " ") }
        _ = trial.frame(anIDR)
        for poc in 1...4 { _ = trial.frame(aP(poc, Array(1...poc))) }
        expect("four references", set(trial.picture), "3 2 1 0")
        expect("five are too many", trial.tried(aP(5, [1, 2, 3, 4, 5])), "outOfRange num_negative_pics")
        expect("one missing", trial.frame(aP(5, [1, 2, 6])) + " " + set(trial.picture), "decode 4 3 -1?")
        expect("one missing, wanted", trial.frame(change(aP(6, [2, 7])) { $0.replace("num_ref_idx_active_override_flag", [.f("o", 1), .ue("n", 1)]) }), "missingReference list_entry_l0")
        expect("the one before was refused, so it is not there", trial.frame(aP(7, [1])), "missingReference list_entry_l0")
        expect("a P without any reference", trial.frame(change(aP(8, [1])) { $0["used_by_curr_pic_s0_flag.0"] = 0 }), "outOfRange slice_type")
        trial = Trial()
        _ = trial.frame(anIDR)
        for poc in 1...3 { _ = trial.frame(aP(poc, Array(1...poc))) }
        _ = trial.frame(aP(4, [1]))
        expect("what was not kept is gone", trial.frame(aP(5, [2, 3, 5])) + " " + set(trial.picture), "decode 3 2? 0?")
        expect("the same order count twice", trial.frame(aP(5, [2])) + " " + trial.frame(change(aP(4, [])) { _ in }), "decode decode")

        // Nine may not be used at once
        let many = change(aSPS) { $0["sps_max_dec_pic_buffering_minus1"] = 15 }
        trial = Trial(many)
        _ = trial.frame(anIDR)
        for poc in 1...8 { _ = trial.frame(aP(poc, Array(1...poc))) }
        expect("eight used", set(trial.picture), "7 6 5 4 3 2 1 0")
        expect("nine used", trial.tried(aP(9, Array(1...9))), "outOfRange slice_type")
        expect("nine, eight of them used", trial.frame(change(aP(9, Array(1...9))) { $0["used_by_curr_pic_s0_flag.8"] = 0 }), "decode")

        // A sequence set's candidates
        trial = Trial(change(aSPS) {
            $0["num_short_term_ref_pic_sets"] = 3
            $0.add(after: "num_short_term_ref_pic_sets", [.ue("n", 1), .ue("p", 0), .ue("d", 0), .f("u", 1), .f("i", 0), .ue("n", 2), .ue("p", 0), .ue("d", 0), .f("u", 1), .ue("d", 0), .f("u", 1),
                                                          .f("i", 0), .ue("n", 0), .ue("p", 0)])
        })
        func chosen(_ poc: Int, _ index: Int) -> Unit {
            change(aP(poc, [1])) {
                $0["short_term_ref_pic_set_sps_flag"] = 1
                $0.drop("num_negative_pics", "num_positive_pics", "delta_poc_s0_minus1.0", "used_by_curr_pic_s0_flag.0")
                $0.add(after: "short_term_ref_pic_set_sps_flag", [.u("short_term_ref_pic_set_idx", 2, index)])
            }
        }
        _ = trial.frame(anIDR)
        expect("candidate 0", trial.frame(chosen(1, 0)) + " " + set(trial.picture), "decode 0")
        expect("candidate 1", trial.frame(chosen(2, 1)) + " " + set(trial.picture), "decode 1 0")
        expect("candidate 3 of 3", trial.frame(chosen(3, 3)), "outOfRange short_term_ref_pic_set_idx")
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("a candidate where there is none", trial.tried(chosen(1, 0)), "outOfRange short_term_ref_pic_set_sps_flag")

        expect("bits of a set in the slice", trial.frame(aP(1)) + " \(trial.slice.short_term_ref_pic_set_bits)", "decode 6")
        // One candidate, so a flag before: predicted from it with a distance of 0, which does not count: 1 1 1 1 1 + 1 0 1 + 1
        let one = change(aSPS) {
            $0["num_short_term_ref_pic_sets"] = 1
            $0.add(after: "num_short_term_ref_pic_sets", [.ue("n", 1), .ue("p", 1), .ue("d", 0), .f("u", 1), .ue("d", 0), .f("u", 1)])
        }
        trial = Trial(one)
        _ = trial.frame(anIDR)
        expect("a distance of 0", trial.frame(change(aP(1)) {
            $0.replace("num_negative_pics", [.f("inter", 1), .ue("back", 0), .f("sign", 1), .ue("abs", 0), .f("used", 0), .f("use", 0), .f("used", 1), .f("used", 1)])
            $0.drop("num_positive_pics", "delta_poc_s0_minus1.0", "used_by_curr_pic_s0_flag.0")
        }) + " " + set(trial.picture) + " \(trial.slice.short_term_ref_pic_set_bits)", "decode 0 8")
        // The other way round, in an I slice, as those after it are not there
        trial = Trial(one)
        _ = trial.frame(anIDR)
        expect("a distance of 0, going up", trial.frame(change(aP(1, [])) {
            $0.replace("num_negative_pics", [.f("inter", 1), .ue("back", 0), .f("sign", 0), .ue("abs", 0), .f("used", 1), .f("used", 1), .f("used", 1)])
            $0.drop("num_positive_pics")
        }) + " " + set(trial.picture), "decode 2? 3?")
        // A candidate made by prediction may be larger than the buffer; a picture may not take it
        trial = Trial(change(aSPS) {
            $0["sps_max_dec_pic_buffering_minus1"] = 1
            $0["num_short_term_ref_pic_sets"] = 2
            $0.add(after: "num_short_term_ref_pic_sets", [.ue("n", 1), .ue("p", 0), .ue("d", 0), .f("u", 1), .f("inter", 1), .f("sign", 1), .ue("abs", 0), .f("used", 1), .f("used", 1)])
        })
        _ = trial.frame(anIDR)
        expect("a candidate larger than the buffer", trial.frame(change(aP(1)) {
            $0["short_term_ref_pic_set_sps_flag"] = 1
            $0.drop("num_negative_pics", "num_positive_pics", "delta_poc_s0_minus1.0", "used_by_curr_pic_s0_flag.0")
            $0.add(after: "short_term_ref_pic_set_sps_flag", [.u("short_term_ref_pic_set_idx", 1, 1)])
        }), "outOfRange short_term_ref_pic_set_idx")

        // Long-term
        func long() -> Trial {
            var trial = Trial(longSPS)
            _ = trial.frame(anIDR)
            for poc in 1...4 { _ = trial.frame(aLongP(poc, Array(1...poc), [])) }
            return trial
        }
        trial = long()
        expect("long-term by the lower bits", trial.frame(aLongP(5, [1], [(2, true, nil)])) + " " + set(trial.picture), "decode 4 2")
        expect("marks", (0..<2).map { trial.picture.references.entries[$0].longTerm ? "long" : "short" }.joined(separator: " "), "short long")
        expect("it is no short-term one any more", trial.frame(aLongP(6, [4], [])), "missingReference list_entry_l0")
        trial = long()
        expect("long-term of the sequence set", trial.frame(aLongP(5, [], sps: [(0, nil)], [])) + " " + set(trial.picture), "decode 3")
        trial = long()
        expect("both, one not used", trial.frame(aLongP(5, [], sps: [(1, nil)], [(1, true, nil)])) + " " + set(trial.picture) + " \(trial.picture.references.NumPocLtCurr) \(trial.picture.references.NumPocLtFoll)",
               "decode 1 4 1 1")
        trial = long()
        expect("too many long ones", trial.tried(aLongP(5, [1, 2, 3], [(0, true, nil), (1, true, nil)])), "outOfRange num_long_term_pics")
        expect("the current picture", trial.frame(aLongP(5, [1], [(5, true, 0)])), "doubleReference delta_poc_msb_cycle_lt")
        trial = long()
        expect("one twice", trial.frame(aLongP(5, [1], [(2, true, nil), (2, true, nil)])), "doubleReference poc_lsb_lt")
        trial = long()
        expect("one short and long", trial.frame(aLongP(5, [1], [(4, true, nil)])), "doubleReference poc_lsb_lt")
        trial = long()
        expect("one short and long, all bits", trial.frame(aLongP(5, [1], [(4, true, 0)])), "doubleReference poc_lsb_lt")

        trial = long()
        expect("the same order count again, by its lower bits", trial.frame(aLongP(4, [1], [(4, true, nil)])), "doubleReference slice_pic_order_cnt_lsb")

        // Two pictures with the same lower bits: 0 and 256
        trial = Trial(longSPS)
        _ = trial.frame(anIDR)
        for (poc, before) in [(100, [100]), (200, [100, 200]), (256, [56, 156, 256])] { expect("picture \(poc)", trial.frame(aLongP(poc, before, [])), "decode") }
        var copy = trial
        expect("lower bits of two", copy.frame(aLongP(257, [57], [(0, true, nil)])), "ambiguousReference poc_lsb_lt")
        copy = trial
        expect("the older one", copy.frame(aLongP(257, [57], [(0, true, 1)])) + " " + set(copy.picture), "decode 200 0")
        copy = trial
        expect("the newer one", copy.frame(aLongP(257, [57], [(0, true, 0)])) + " " + set(copy.picture), "decode 200 256")
        copy = trial
        expect("the turns add up", copy.frame(aLongP(257, [57], [(0, true, 0), (0, true, 1)])) + " " + set(copy.picture), "decode 200 256 0")
        // Turns that are both not 0, and whose sum is neither of them: order counts 1025, 768 one turn back, 256 two more
        var turning = Trial(longSPS)
        _ = turning.frame(anIDR)
        for (poc, before) in [(100, [100]), (200, [100]), (256, [56]), (356, [100]), (456, [100, 200]), (556, [100, 300]), (656, [100, 400]), (768, [112, 512]), (868, [100, 612]), (968, [100, 200, 712])] {
            expect("on to \(poc)", turning.frame(aLongP(poc, before, [])), "decode")
        }
        expect("turns of 1 and 2 add up to 3", turning.frame(aLongP(1025, [57], [(0, true, 1), (0, true, 2)])) + " " + set(turning.picture), "decode 968 768 256")
        copy = trial
        expect("a turn, and none more", copy.frame(aLongP(257, [57], [(0, true, 1), (4, false, 0)])) + " " + set(copy.picture), "decode 200 0 4?")
        copy = trial
        expect("they begin anew with the second kind", copy.frame(aLongP(257, [57], sps: [(1, 1)], [(0, true, 1)])) + " " + set(copy.picture), "decode 200 0 4?")
        copy = trial
        expect("far beyond", copy.tried(aLongP(257, [57], [(0, true, 1 << 24)])), "outOfRange slice_pic_order_cnt_lsb")
        expect("a turn too many", copy.frame(aLongP(257, [57], [(0, true, 1 << 24 + 1)])), "outOfRange delta_poc_msb_cycle_lt")

        // 8.3.2: less than 2^24 away. The film would be too long for a test, so the state says that the picture is that old
        trial = Trial(longSPS)
        _ = trial.frame(anIDR)
        trial.film.pictures[0].PicOrderCntVal = 3 - 1 << 24
        copy = trial
        expect("2^24 - 1 away", copy.frame(aLongP(2, [], [(3, true, 65536)])) + " " + set(copy.picture), "decode \(3 - 1 << 24)")
        trial.film.pictures[0].PicOrderCntVal = 2 - 1 << 24
        for (name, long) in [("all bits", (2, true, 65536)), ("lower bits", (2, true, nil)), ("not used", (2, false, 65536))] as [(String, (Int, Bool, Int?))] {
            copy = trial
            expect("2^24 away, \(name)", copy.frame(aLongP(2, [], [long])), "outOfRange delta_poc_msb_cycle_lt")
        }
        trial.film.pictures[0].PicOrderCntVal = 2 + 1 << 24
        copy = trial
        expect("2^24 away on the other side", copy.frame(aLongP(2, [], [(2, true, nil)])), "outOfRange delta_poc_msb_cycle_lt")
        trial.film.pictures = []
        expect("one that far away that is not there and not used", trial.frame(aLongP(2, [], [(2, false, 65536)])) + " " + set(trial.picture), "decode \(2 - 1 << 24)?")

        // A long-term one by its lower bits, 44, beside a short-term one that has them too: 300
        trial = Trial(longSPS)
        _ = trial.frame(anIDR)
        for poc in [100, 200, 300] { expect("on to \(poc)", trial.frame(aLongP(poc, [100], [])), "decode") }
        expect("lower bits of a short-term one", trial.frame(aLongP(301, [1], [(44, true, nil)])), "doubleReference poc_lsb_lt")
    }

    func testLists() {
        // Two before, two after, and what comes out as lists
        var trial = Trial(change(aSPS) { $0["sps_temporal_mvp_enabled_flag"] = 1 }, change(aPPS) { $0["lists_modification_present_flag"] = 1 })
        func p(_ poc: Int, _ before: [Int]) -> Unit {
            change(aP(poc, before)) {
                $0.add(after: before.isEmpty ? "num_positive_pics" : "used_by_curr_pic_s0_flag.\(before.count - 1)", [.f("slice_temporal_mvp_enabled_flag", 0)])
                if before.count > 1 { $0.add(after: "num_ref_idx_active_override_flag", [.f("change", 0)]) }
            }
        }
        _ = trial.frame(anIDR)
        for (poc, before) in [(2, [2]), (8, [6, 8]), (6, [4, 6])] { _ = trial.frame(p(poc, before)) }
        // 6 was decoded without 8 in its set, so 8 is gone: again, with it
        trial = Trial(change(aSPS) { $0["sps_temporal_mvp_enabled_flag"] = 1 }, change(aPPS) { $0["lists_modification_present_flag"] = 1 })
        _ = trial.frame(anIDR)
        _ = trial.frame(p(2, [2]))
        _ = trial.frame(p(8, [6, 8]))
        func b(_ poc: Int, _ before: [Int], _ after: [Int], _ rest: [Field], type: Int = 0) -> Unit {
            var last = 0
            return change(aP(poc, before)) {
                $0["slice_type"] = type
                $0["num_positive_pics"] = after.count
                var fields: [Field] = []
                for distance in after {
                    fields += [.ue("delta_poc_s1_minus1", distance - last - 1), .f("used_by_curr_pic_s1_flag", 1)]
                    last = distance
                }
                $0.add(after: before.isEmpty ? "num_positive_pics" : "used_by_curr_pic_s0_flag.\(before.count - 1)", fields + [.f("slice_temporal_mvp_enabled_flag", 1)] + rest)
                $0.drop("num_ref_idx_active_override_flag", "five_minus_max_num_merge_cand")
            }
        }
        func shown(_ picture: Picture) -> String {
            let slice = picture.slice0
            return (0..<2).map { X in (0..<slice.num_ref_idx_active[X]).map { String(picture.references.entries[Int(slice.RefPicList[X][$0])].PicOrderCntVal) }.joined(separator: " ") }.joined(separator: " | ")
                + " col " + (picture.ColPic < 0 ? "none" : String(picture.references.entries[picture.ColPic].PicOrderCntVal)) + (slice.NoBackwardPredFlag ? " low" : "")
        }
        expect("6", trial.frame(b(6, [4, 6], [2], [.f("o", 1), .ue("n0", 4), .ue("n1", 3), .f("c0", 0), .f("c1", 0), .f("mvd", 0), .f("from0", 0), .ue("ref", 2), .ue("merge", 0)])), "decode")
        expect("lists of 6", shown(trial.picture), "2 0 8 2 0 | 8 2 0 8 col 0")
        expect("4", trial.frame(b(4, [2, 4], [2, 4], [.f("o", 1), .ue("n0", 2), .ue("n1", 1), .f("c0", 1), .u("e", 2, 3), .u("e", 2, 0), .u("e", 2, 3), .f("c1", 1), .u("e", 2, 0), .u("e", 2, 2),
                                                     .f("mvd", 1), .f("from0", 1), .ue("ref", 1), .ue("merge", 4)])), "decode")
        expect("changed lists of 4", shown(trial.picture), "8 2 8 | 6 2 col 2")
        expect("merge candidates", trial.slice.MaxNumMergeCand, 1)
        var copy = trial
        expect("a P has the pictures after it behind those before", copy.frame(b(5, [1, 3], [1], [.f("o", 1), .ue("n0", 3), .f("c0", 0), .ue("ref", 0), .ue("merge", 0)], type: 1)) + " " + shown(copy.picture),
               "decode 4 2 6 4 |  col 4")
        copy = trial
        expect("16 in a list", copy.frame(b(5, [1, 3], [1], [.f("o", 1), .ue("n0", 15)], type: 1)), "outOfRange num_ref_idx_l0_active_minus1")
        copy = trial
        expect("16 in the second list", copy.frame(b(5, [1, 3], [1], [.f("o", 1), .ue("n0", 0), .ue("n1", 15)])), "outOfRange num_ref_idx_l1_active_minus1")
        copy = trial
        expect("an entry beyond the set", copy.frame(b(5, [1, 3], [1], [.f("o", 0), .f("c0", 1), .u("e", 2, 3)], type: 1)), "outOfRange list_entry_l0")
        copy = trial
        expect("a collocated one beyond the list", copy.frame(b(5, [1, 3], [1], [.f("o", 1), .ue("n0", 1), .f("c0", 0), .ue("ref", 2)], type: 1)), "outOfRange collocated_ref_idx")
        copy = trial
        expect("six merge candidates less", copy.frame(b(5, [1, 3], [1], [.f("o", 0), .f("c0", 0), .ue("merge", 5)], type: 1)), "outOfRange five_minus_max_num_merge_cand")
        // The collocated picture of all slices has to be one
        copy = trial
        let one = b(5, [1, 3], [1], [.f("o", 1), .ue("n0", 1), .f("c0", 0), .ue("ref", 0), .ue("merge", 0)], type: 1)
        expect("two collocated pictures", copy.frame(one, next(change(one) { $0["ref"] = 1 }, 9)), "differs collocated_ref_idx")
        copy = trial
        expect("one, by two ways", copy.frame(one, next(change(one) {
            $0["c0"] = 1
            $0.add(after: "c0", [.u("e", 2, 2), .u("e", 2, 0)])
            $0["ref"] = 1
        }, 9)) + " " + shown(copy.picture), "decode 4 2 |  col 4 low")
        copy = trial
        expect("slice type 3", copy.frame(change(one) { $0["slice_type"] = 3 }), "outOfRange slice_type")
    }

    func testWeights() {
        let weighted = change(aPPS) { $0["weighted_pred_flag"] = 1 }
        func p(_ poc: Int, _ fields: [Field], refs: Int = 1) -> Unit {
            change(aP(poc, [1])) {
                $0["num_ref_idx_active_override_flag"] = 1
                $0.add(after: "num_ref_idx_active_override_flag", [.ue("n", refs - 1)] + fields)
            }
        }
        func one(_ fields: [Field]) -> (String, Picture) {
            var trial = Trial(aSPS, weighted)
            _ = trial.frame(anIDR)
            return (trial.frame(p(1, fields)), trial.picture)
        }
        let full: [Field] = [.ue("luma_log2_weight_denom", 6), .se("delta_chroma_log2_weight_denom", -1), .f("luma", 1), .f("chroma", 1), .se("delta_luma_weight_l0", 5), .se("luma_offset_l0", -7),
                             .se("delta_chroma_weight_l0", 3), .se("delta_chroma_offset_l0", 20), .se("w1", -32), .se("o1", -500)]
        let (result, picture) = one(full)
        expect("weights", result, "decode")
        let slice = picture.slice0
        expect("luma", "\(slice.LumaWeight[0][0]) \(slice.luma_offset[0][0])", "69 -7")
        // (7-58): 128 + 20 - (128 * 35 >> 5) = 8, and with weight 0: 128 - 500, cut to -128
        expect("colours", "\(slice.ChromaLog2WeightDenom) \(slice.ChromaWeight[0][0][0]) \(slice.ChromaOffset[0][0][0]) \(slice.ChromaWeight[0][0][1]) \(slice.ChromaOffset[0][0][1])", "5 35 8 0 -128")
        for (name, range) in [("delta_luma_weight_l0", -128...127), ("luma_offset_l0", -128...127), ("delta_chroma_weight_l0", -128...127), ("delta_chroma_offset_l0", -512...511)] {
            limits(name, Unit(0, full), range) { let got = one($0.fields).0; return got == "decode" ? "ours" : got }
        }
        limits("luma_log2_weight_denom", Unit(0, full), 1...7, below: false) { let got = one($0.fields).0; return got == "decode" ? "ours" : got }
        limits("delta_chroma_log2_weight_denom", Unit(0, full), -6...1) { let got = one($0.fields).0; return got == "decode" ? "ours" : got }
        let none = one([.ue("a", 3), .se("b", 1), .f("luma", 0), .f("chroma", 0)]).1.slice0
        expect("no flags", "\(none.LumaWeight[0][0]) \(none.luma_offset[0][0]) \(none.ChromaWeight[0][0][1]) \(none.ChromaOffset[0][0][1])", "8 0 16 0")

        // 24 weights in one slice, and one more
        func many(_ luma: Int, _ chroma: Int) -> String {
            var trial = Trial(aSPS, weighted)
            _ = trial.frame(anIDR)
            let fields: [Field] = [.ue("a", 0), .se("b", 0)] + (0..<15).map { .f("l", $0 < luma ? 1 : 0) } + (0..<15).map { .f("c", $0 < chroma ? 1 : 0) }
                + (0..<15).flatMap { [Field](repeating: .se("x", 0), count: ($0 < luma ? 2 : 0) + ($0 < chroma ? 4 : 0)) }
            return trial.frame(p(1, fields, refs: 15))
        }
        expect("24 weights", many(14, 5), "decode")
        expect("25 weights", many(15, 5), "outOfRange luma_weight_l0_flag")
        var trial = Trial(aSPS, change(aPPS) { $0["weighted_bipred_flag"] = 1 })
        _ = trial.frame(anIDR)
        expect("a P without weights where B have them", trial.frame(aP(1)) + (trial.slice.pred_weight_table ? " table" : ""), "decode")
    }

    func testSlices() {
        // 28 blocks
        let dependent = change(aPPS) { $0["dependent_slice_segments_enabled_flag"] = 1 }
        func follow(_ unit: Unit, _ address: Int) -> Unit {
            change(unit) {
                $0["first_slice_segment_in_pic_flag"] = 0
                $0.add(after: "slice_pic_parameter_set_id", [.f("dependent_slice_segment_flag", 1), .u("slice_segment_address", 5, address)])
                $0.drop("slice_type", "slice_qp_delta")
            }
        }
        var trial = Trial()
        expect("two slices", trial.frame(anIDR, next(anIDR, 27)), "decode")
        expect("address 28 of 28", trial.frame(anIDR, next(anIDR, 28)), "outOfRange slice_segment_address")
        expect("address 0 again", trial.frame(anIDR, next(anIDR, 0)), "wrongOrder slice_segment_address")
        expect("the same twice", trial.frame(anIDR, next(anIDR, 9), next(anIDR, 9)), "wrongOrder slice_segment_address")
        expect("back", trial.frame(anIDR, next(anIDR, 9), next(anIDR, 8)), "wrongOrder slice_segment_address")
        expect("without the first", trial.frame(next(anIDR, 9)), "firstSliceMissing first_slice_segment_in_pic_flag")
        expect("another type", trial.frame(anIDR, change(next(anIDR, 9)) { $0.type = 20 }), "differs nal_unit_type")
        expect("another output flag", trial.frame(anIDR, change(next(anIDR, 9)) { $0["no_output_of_prior_pics_flag"] = 1 }), "differs no_output_of_prior_pics_flag")
        expect("another picture set", trial.frame(change(aPPS) { $0["pps_pic_parameter_set_id"] = 1 }, anIDR, change(next(anIDR, 9)) { $0["slice_pic_parameter_set_id"] = 1 }), "differs slice_pic_parameter_set_id")
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        expect("another order count", trial.frame(aP(2, [1, 2]), next(aP(3, [2, 3]), 9)), "differs slice_pic_order_cnt_lsb")
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        expect("another set of references", trial.frame(aP(2, [1, 2]), next(aP(2, [1]), 9)), "differs short_term_ref_pic_set_idx")
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        expect("the same references, not used", trial.frame(aP(2, [1, 2]), next(change(aP(2, [1, 2])) { $0["used_by_curr_pic_s0_flag.1"] = 0 }, 9)), "differs short_term_ref_pic_set_idx")
        _ = trial.frame(anIDR)
        expect("I beside P", trial.frame(aP(1), next(change(aP(1)) {
            $0["slice_type"] = 2
            $0.drop("num_ref_idx_active_override_flag", "five_minus_max_num_merge_cand")
        }, 9)), "decode")
        expect("P in a key picture", trial.frame(change(anIDR) { $0["slice_type"] = 1 }), "outOfRange slice_type")
        _ = trial.frame(anIDR)
        expect("a change of the layer", trial.frame(aP(1), change(next(aP(1), 9)) { $0.TemporalId = 1 }), "differs nuh_temporal_id_plus1")

        trial = Trial(aSPS, dependent)
        let last = change(anIDR) {
            $0["first_slice_segment_in_pic_flag"] = 0
            $0["slice_qp_delta"] = 9
            $0.add(after: "slice_pic_parameter_set_id", [.f("d", 0), .u("slice_segment_address", 5, 20)])
        }
        expect("dependent ones", trial.frame(change(anIDR) { $0["slice_qp_delta"] = -3 }, follow(anIDR, 7), last, follow(anIDR, 27)), "decode")
        expect("their slices", trial.picture.slices.map { "\($0.SliceAddrRs) \($0.slice_segment_address) \($0.SliceQpY)" }.joined(separator: ", "), "0 0 23, 0 7 23, 20 20 35, 20 27 35")
        expect("the first is dependent", trial.frame(follow(anIDR, 7)), "firstSliceMissing first_slice_segment_in_pic_flag")

        // The quantiser
        trial = Trial()
        let run = { (unit: Unit) -> String in
            var trial = Trial()
            let got = trial.frame(unit)
            return got == "decode" ? "ours" : got
        }
        limits("slice_qp_delta", anIDR, -26...25, run)
        let offsets = change(aPPS) {
            $0["pps_slice_chroma_qp_offsets_present_flag"] = 1
            $0["pps_cb_qp_offset"] = 5
            $0["pps_cr_qp_offset"] = -5
        }
        let withOffsets = change(anIDR) { $0.add(after: "slice_qp_delta", [.se("slice_cb_qp_offset", 0), .se("slice_cr_qp_offset", 0)]) }
        let runOffsets = { (unit: Unit) -> String in
            var trial = Trial(aSPS, offsets)
            let got = trial.frame(unit)
            return got == "decode" ? "ours" : got
        }
        limits("slice_cb_qp_offset", withOffsets, -12...7, runOffsets)
        limits("slice_cr_qp_offset", withOffsets, -7...12, runOffsets)
        let deblocking = change(aPPS) {
            $0["deblocking_filter_control_present_flag"] = 1
            $0.add(after: "deblocking_filter_control_present_flag", [.f("override", 1), .f("off", 1)])
        }
        let own = change(anIDR) { $0.add(after: "slice_qp_delta", [.f("override", 1), .f("off", 0), .se("slice_beta_offset_div2", 0), .se("slice_tc_offset_div2", 0)]) }
        let runOwn = { (unit: Unit) -> String in
            var trial = Trial(aSPS, deblocking)
            let got = trial.frame(unit)
            return got == "decode" ? "ours" : got
        }
        limits("slice_beta_offset_div2", own, -6...6, runOwn)
        limits("slice_tc_offset_div2", own, -6...6, runOwn)

        // The header's end, and where the data begins
        let extended = change(aPPS) { $0["slice_segment_header_extension_present_flag"] = 1 }
        func extension_(_ bytes: [Int]) -> Unit { change(anIDR) { $0.add(after: "slice_qp_delta", [.ue("slice_segment_header_extension_length", bytes.count)] + bytes.map { .u("byte", 8, $0) }) } }
        trial = Trial(aSPS, extended)
        let long = extension_([Int](repeating: 0, count: 256))
        expect("256 bytes more, all 0", trial.frame(long), "decode")
        let slice = trial.slice, raw = packed([long.bytes])
        expect("where the data begins", "\(raw[slice.slice_segment_data_offset]) \(raw[slice.slice_segment_data_offset + 1])", "170 187")
        expect("and without the bytes between", slice.slice_segment_header_bits, (long.plain.count - someData.count) * 8)
        expect("those are many", raw.count - 4 - long.plain.count > 100 ? "yes" : "no", "yes")
        expect("257 bytes more", trial.frame(extension_([Int](repeating: 1, count: 257))), "outOfRange slice_segment_header_extension_length")
        trial = Trial()
        expect("no data", trial.frame(change(anIDR) { $0.data = [] }), "tooShort slice_segment_data")
        expect("without the bit before the data", trial.frame(packed([anIDR.plain.enumerated().map { $0.offset == anIDR.plain.count - someData.count - 1 ? $0.element & $0.element &- 1 : $0.element }])),
               "badEnd alignment_bit_equal_to_one")

        // 600 slices: blocks of 16 in 1920 x 1080
        trial = Trial(change(aSPS) {
            $0["pic_width_in_luma_samples"] = 1920
            $0["pic_height_in_luma_samples"] = 1080
            $0["log2_diff_max_min_luma_coding_block_size"] = 1
            $0["log2_diff_max_min_luma_transform_block_size"] = 2
        })
        let all = (0..<601).map { $0 == 0 ? anIDR.bytes : next(anIDR, $0, 13).bytes }
        expect("600 slices", trial.frame(packed(Array(all[0..<600]))) + " \(trial.picture.slices.count)", "decode 600")
        expect("601 slices", trial.frame(packed(all)), "tooMany slice_segment_address")
    }

    func testEntryPoints() {
        // Wavefront: 4 rows of 7 blocks. Data of 12 bytes, among them one between 0 0 and 1 that does not count for the reader but for the offsets
        let wavefront = change(aPPS) { $0["entropy_coding_sync_enabled_flag"] = 1 }
        let data: [UInt8] = [1, 2, 3, 0, 0, 1, 7, 8, 9, 10, 11]             // comes as 1 2 3 0 0 3 1 7 8 9 10 11
        func with(_ unit: Unit, _ offsets: [Int], bits: Int = 8) -> Unit {
            change(unit) {
                $0.data = data
                $0.add(after: "slice_qp_delta", [.ue("num_entry_point_offsets", offsets.count)] + (offsets.isEmpty ? [] : [.ue("offset_len_minus1", bits - 1)]) + offsets.map { .u("entry", bits, $0 - 1) })
            }
        }
        var trial = Trial(aSPS, wavefront)
        expect("four rows", trial.frame(with(anIDR, [3, 4, 2])) + " \(trial.picture.entryPoints)", "decode [3, 7, 9]")
        expect("up to the last byte", trial.frame(with(anIDR, [3, 4, 4])), "decode")
        expect("nothing left for the last row", trial.frame(with(anIDR, [3, 4, 5])), "wrongEntryPoints entry_point_offset_minus1")
        expect("offsets of 32 bits", trial.frame(with(anIDR, [3, 4, 2], bits: 32)), "decode")
        expect("far beyond", trial.frame(with(anIDR, [1 << 32, 1 << 32, 1 << 32], bits: 32)), "wrongEntryPoints entry_point_offset_minus1")
        expect("offsets of 33 bits", trial.frame(with(anIDR, [3, 4, 2], bits: 33)), "outOfRange offset_len_minus1")
        expect("two offsets for four rows", trial.frame(with(anIDR, [3, 4])), "wrongEntryPoints num_entry_point_offsets")
        expect("four offsets for four rows", trial.frame(with(anIDR, [1, 1, 1, 1])), "outOfRange num_entry_point_offsets")
        expect("a slice of two rows, one of two", trial.frame(with(anIDR, [3]), with(next(anIDR, 14), [2])) + " \(trial.picture.entryPoints) \(trial.picture.slices.last?.first_entry_point ?? -1)", "decode [3, 2] 1")
        expect("a slice that ends within a row", trial.frame(with(anIDR, [3]), with(next(anIDR, 10), []), with(next(anIDR, 14), [2])), "decode")
        expect("a slice from within a row into the next", trial.frame(with(anIDR, []), with(next(anIDR, 3), [2, 2, 2])), "wrongOrder slice_segment_address")
        expect("too many for the first", trial.frame(with(anIDR, [1, 1]), with(next(anIDR, 14), [2])), "wrongEntryPoints num_entry_point_offsets")

        // Tiles: 1024 x 512 in 2 x 2, each of 8 x 4 blocks
        let wide = change(aSPS) {
            $0["pic_width_in_luma_samples"] = 1024
            $0["pic_height_in_luma_samples"] = 512
        }
        let tiles = change(aPPS) {
            $0["tiles_enabled_flag"] = 1
            $0["dependent_slice_segments_enabled_flag"] = 1
            $0.add(after: "entropy_coding_sync_enabled_flag", [.ue("columns", 1), .ue("rows", 1), .f("uniform", 1), .f("across", 1)])
        }
        func at(_ address: Int, _ offsets: [Int] = [], dependent: Bool = false) -> Unit {
            change(with(anIDR, offsets)) {
                if address > 0 {
                    $0["first_slice_segment_in_pic_flag"] = 0
                    $0.add(after: "slice_pic_parameter_set_id", [.f("dependent", dependent ? 1 : 0), .u("slice_segment_address", 7, address)])
                }
                if dependent { $0.drop("slice_type", "slice_qp_delta") }
            }
        }
        trial = Trial(wide, tiles)
        expect("four tiles in one slice", trial.frame(at(0, [2, 2, 2])), "decode")
        expect("four slices", trial.frame(at(0), at(8), at(64), at(72)), "decode")
        expect("the second tile before the first ends", trial.frame(at(0), at(8), at(17)), "wrongOrder slice_segment_address")
        expect("two slices in the first tile", trial.frame(at(0), at(17), at(8, [2, 2])), "decode")
        expect("from within a tile into the next", trial.frame(at(0), at(17, [2]), at(64, [2])), "wrongOrder slice_segment_address")
        expect("a tile and a half", trial.frame(at(0, [2]), at(24), at(64, [2])), "wrongOrder slice_segment_address")
        expect("one tile, then half and half of the next, in one slice", trial.frame(at(0), at(8, dependent: true), at(24, dependent: true), at(64, [2])), "decode")
        expect("a slice of a tile and a half, in two segments", trial.frame(at(0), at(8, dependent: true), at(24), at(64, [2])), "wrongOrder slice_segment_address")
        expect("the tiles", "\(trial.picture.tiles.find(17)) \(trial.picture.tiles.find(8)) \(trial.picture.tiles.find(127))",
               "(TileId: 0, CtbAddrInTs: 9, first: false) (TileId: 1, CtbAddrInTs: 32, first: true) (TileId: 3, CtbAddrInTs: 127, first: false)")
    }

    /// 7.4.7.1 and 7.4.8: what all slices of a picture have to say alike
    func testWhatAllSlicesSayAlike() {
        func two(_ sps: Unit, _ one: Unit, _ other: Unit, _ pps: Unit = aPPS) -> String {
            var trial = Trial(sps, pps)
            expect("before the slices", trial.frame(anIDR), "decode")
            if sps["long_term_ref_pics_present_flag"] == 1 { for poc in 1...3 { _ = trial.frame(aLongP(poc, Array(1...poc), [])) } }
            expect("the same twice", { var trial = trial; return trial.frame(one, next(one, 7)) }(), "decode")
            expect("the same twice, the other way", { var trial = trial; return trial.frame(other, next(other, 7)) }(), "decode")
            return trial.frame(one, next(other, 7))
        }
        // Two candidates that are the same, which the header can also write by itself, with or without prediction
        let sps = change(aSPS) {
            $0["num_short_term_ref_pic_sets"] = 2
            $0.add(after: "num_short_term_ref_pic_sets", [.ue("n", 1), .ue("p", 0), .ue("d", 0), .f("u", 1), .f("inter", 0), .ue("n", 1), .ue("p", 0), .ue("d", 0), .f("u", 1)])
        }
        func set(_ fields: [Field]) -> Unit {
            change(aP(1)) {
                $0.replace("short_term_ref_pic_set_sps_flag", fields)
                $0.drop("num_negative_pics", "num_positive_pics", "delta_poc_s0_minus1.0", "used_by_curr_pic_s0_flag.0")
            }
        }
        let first = set([.f("sps", 1), .u("idx", 1, 0)]), second = set([.f("sps", 1), .u("idx", 1, 1)])
        let written = set([.f("sps", 0), .f("inter", 0), .ue("n", 1), .ue("p", 0), .ue("d", 0), .f("u", 1)])
        func predicted(_ back: Int) -> Unit { set([.f("sps", 0), .f("inter", 1), .ue("back", back), .f("sign", 1), .ue("abs", 0), .f("used", 0), .f("use", 0), .f("used", 1)]) }
        expect("a candidate, and written", two(sps, first, written), "differs short_term_ref_pic_set_sps_flag")
        expect("two candidates", two(sps, first, second), "differs short_term_ref_pic_set_idx")
        expect("written in two ways, 7 bits and 9", two(sps, written, predicted(1)), "differs inter_ref_pic_set_prediction_flag")
        expect("two ways of 7 bits: the numbers are the same", two(sps, written, predicted(0)), "decode")
        // Long-term: 3 is also a candidate
        expect("a long-term candidate, and written", two(longSPS, aLongP(4, [], sps: [(0, nil)], []), aLongP(4, [], [(3, true, nil)])), "differs num_long_term_sps")
        expect("one long-term picture more", two(longSPS, aLongP(4, [], [(3, true, nil)]), aLongP(4, [], [(3, true, nil), (2, false, nil)])), "differs short_term_ref_pic_set_idx")
        expect("all bits, and the lower ones", two(longSPS, aLongP(4, [], [(3, true, 0)]), aLongP(4, [], [(3, true, nil)])), "differs short_term_ref_pic_set_idx")

        let temporal = change(aSPS) { $0["sps_temporal_mvp_enabled_flag"] = 1 }
        var trial = Trial(temporal)
        _ = trial.frame(anIDR)
        let with = change(aP(1)) { $0.add(after: "used_by_curr_pic_s0_flag.0", [.f("mvp", 1)]) }
        expect("vectors of another picture in one slice only", trial.frame(with, next(change(with) { $0["mvp"] = 0 }, 7)), "differs slice_temporal_mvp_enabled_flag")

        // What a dependent segment says itself
        trial = Trial(aSPS, change(aPPS) {
            $0["dependent_slice_segments_enabled_flag"] = 1
            $0["entropy_coding_sync_enabled_flag"] = 1
        })
        func dependent(_ prior: Int) -> Unit {
            Unit(19, [.f("first", 0), .f("prior", prior), .ue("pps", 0), .f("dependent", 1), .u("address", 5, 21), .ue("num_entry_point_offsets", 0)], data: someData)
        }
        let three = change(anIDR) { $0.add(after: "slice_qp_delta", [.ue("num_entry_point_offsets", 2), .ue("offset_len_minus1", 9), .u("a", 10, 1), .u("b", 10, 1)]) }
        expect("another output flag in a dependent segment", trial.frame(three, dependent(1)), "differs no_output_of_prior_pics_flag")
        expect("a dependent segment", trial.frame(three, dependent(0)), "decode")
        expect("its offsets are its own", trial.picture.slices.map { "\($0.num_entry_point_offsets) \($0.offset_len_minus1)" }.joined(separator: ", "), "2 9, 0 0")
    }

    /// Two temporal layers: the buffer of the lower one is smaller
    func testTemporalLayers() {
        func layered(_ buffering: Int) -> Unit {
            change(longSPS) {
                $0["sps_max_sub_layers_minus1"] = 1
                $0.add(after: "general_level_idc", [.f("a", 0), .f("b", 0), .u("reserved", 14, 0)])
                $0["sps_max_dec_pic_buffering_minus1"] = buffering
                $0.add(after: "sps_max_latency_increase_plus1", [.ue("buffering.1", 4), .ue("reorder.1", 0), .ue("latency.1", 0)])
            }
        }
        let both = aLongP(2, [1], [(0, true, nil)])
        var trial = Trial(layered(1))
        _ = trial.frame(anIDR)
        _ = trial.frame(aLongP(1, [1], []))
        var copy = trial
        expect("two references with room for one", copy.frame(both), "outOfRange num_long_term_pics")
        expect("the same in the layer above", trial.frame(change(both) { $0.TemporalId = 1 }), "decode")
        trial = Trial(layered(0))
        _ = trial.frame(anIDR)
        copy = trial
        expect("P with no room for a reference", copy.frame(aLongP(1, [1], [])), "outOfRange slice_type")
        expect("the same P in the layer above", trial.frame(change(aLongP(1, [1], [])) { $0.TemporalId = 1 }), "decode")

        // A key picture that begins a sequence, and names pictures from before it: they are gone (8.3.2)
        func key(_ type: Int) -> Unit {
            change(aP(2, [1], type: type)) {
                $0["slice_type"] = 2
                $0["used_by_curr_pic_s0_flag.0"] = 0
                $0.drop("num_ref_idx_active_override_flag", "five_minus_max_num_merge_cand")
                $0.add(after: "first_slice_segment_in_pic_flag", [.f("no_output_of_prior_pics_flag", 0)])
            }
        }
        for (name, type, entered, missing) in [("a CRA amid the film", 21, false, false), ("a CRA after a jump", 21, true, true), ("a BLA", 18, false, true)] {
            trial = Trial()
            _ = trial.frame(anIDR)
            _ = trial.frame(aP(1))
            expect("\(name) with a set", trial.frame(key(type), entered: entered) + (trial.picture.references.entries[0].missing ? " missing" : " there"), missing ? "decode missing" : "decode there")
        }
    }

    /// The numbers as the kext reads them, at their places of Layout.h: missing references, the caller's numbers, and those that need all 32 bits
    func testNumbersForTheKext() {
        var trial = Trial(longSPS)
        _ = trial.frame(anIDR)
        _ = trial.frame(aLongP(1, [1], []))
        _ = trial.frame(aLongP(2, [1, 2], []))
        expect("a frame for its numbers", trial.frame(aLongP(3, [1, 5], [(0, false, nil)])), "decode")
        let n = Numbers(trial.picture)
        expect("number of the frame", n["id"], 0xfedc_ba9b)
        expect("its references", "\(n.list("reference_PicOrderCntVal")[0..<4]) \(n.list("reference_id")[0..<4]) \(n.list("reference_longTerm")[0..<4]) \(n.list("reference_missing")[0..<4])",
               "[2, -2, 0, 0] [\(0xfedc_ba9a), 0, \(0xfedc_ba98), 0] [0, 0, 1, 0] [0, 1, 0, 0]")
        expect("how many of each", "\(["NumPocStCurrBefore", "NumPocStCurrAfter", "NumPocLtCurr", "NumPocStFoll", "NumPocLtFoll"].map { n[$0] })", "[2, 0, 0, 0, 1]")
        expect("all of them", n.words.count, Places.head.at + Places.slice.at)

        // Layout.h marks some numbers as unsigned. Each of them can have its highest bit set, and is below 0 for whoever reads it with a sign; the entry points never get that far
        trial = Trial(change(aSPS) {
            $0["compatibility"] = 0xe000_0000
            $0["sps_max_latency_increase_plus1"] = 0xffff_fffe
        })
        _ = trial.frame(anIDR)
        expect("a frame for the numbers without a sign", trial.frame(aP(1)), "decode")
        let wide = Numbers(trial.picture)
        expect("the profile's flags", wide["general_profile_compatibility_flags"], 0xe000_0000)
        expect("the latency", wide.list("sps_max_latency_increase_plus1")[0], 0xffff_fffe)
        expect("the frame's number", wide["id"], 0xfedc_ba99)
        expect("its reference's number", wide.list("reference_id")[0], 0xfedc_ba98)
        let marked = (Places.head.lines + Places.slice.lines).filter { $0.hasSuffix("// unsigned") }.map { String($0.split(separator: " ")[0]) }
        expect("marked in Layout.h", "\(marked)", "[\"id\", \"reference_id\", \"general_profile_compatibility_flags\", \"sps_max_latency_increase_plus1\"]")
        expect("the list of them", "\(unsignedNumbers.sorted())", "\((marked + ["firstByte"]).sorted())")
        for name in marked { expect("\(name) read with a sign", wide.words[Places.head.of[name]?.place ?? 0] < 0 ? "below 0" : "not below 0", "below 0") }
    }

    func testSavedStates() {
        var trial = Trial(longSPS)
        _ = trial.frame(anIDR)
        for poc in 1...4 { _ = trial.frame(aLongP(poc, Array(1...poc), [])) }
        _ = trial.frame(aLongP(5, [1], [(2, true, nil)]))
        let good = trial.film.save()
        func load(_ words: [Int32]) -> String {
            do {
                _ = try Film(saved: words.span)
                return "ours"
            } catch { return text(error) }
        }
        expect("a state", load(good), "ours")
        expect("a state with more behind it", load(good + [1, 2, 3]), "ours")
        expect("no state", load([]), "badState none 0")
        for length in 0..<good.count { expect("state cut after \(length)", load(Array(good[0..<length])).hasPrefix("badState") ? "bad" : "good", "bad") }
        for (place, value, want) in [(0, 0, "badState none 0"), (1, 7, "badState none 1"), (1, Int32.max, "badState none 1"), (1, -1, "badState none 1"), (2, 3, "badState none 2"), (3, 2, "badState none 3"),
                                     (4, -1, "badState none 4"), (4, 48, "badState none 4"), (5, 3, "badState none 5"), (5, 64, "badState none 5"), (5, -1, "badState none 5"), (7, 17, "badState none 7"), (7, -1, "badState none 7"), (10, 4, "badState none 10"), (10, -1, "badState none 10")] as [(Int, Int32, String)] {
            var words = good
            words[place] = value
            expect("state with \(value) at \(place)", load(words), want)
        }
        // Whatever stands in it: a refusal or a film, and never more pictures than there may be
        for place in 0..<good.count {
            for value in [0, 1, -1, 5, 32, 255, 4097, Int32.max, Int32.min, good[place] ^ 1, good[place] ^ 0x0100_0000] as [Int32] {
                var words = good
                words[place] = value
                guard var film = try? Film(saved: words.span) else { continue }
                var picture = Picture()
                _ = try? film.frame(packed([aLongP(6, [1], []).bytes]).span, id: 9, into: &picture)
                expect("pictures", film.pictures.count <= 17 ? "few" : "many", "few")
            }
        }
        expect("the longest state", Film.mostWords, 11 + 48 + 97 * 1026)
    }
}
