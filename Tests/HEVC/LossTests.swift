//
//  LossTests.swift
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What becomes of a film when something in it is missing or broken. The rule: no picture may be made from another one than the film means without an error. So a picture whose references are
//  in doubt is refused, and if need be all others up to the next key picture. What counts as a doubt is our own decision, as H.265 does not say what a decoder does with a broken film.
//

import XCTest

final class LossTests: XCTestCase {
    func testKeyPicturesAndJumps() {
        let end = Unit(36, []), endOfAll = Unit(37, [])
        var trial = Trial()
        expect("begins with a CRA", trial.frame(aCRA(50)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode true")
        expect("its leading picture", trial.frame(aP(48, [1], type: 9)), "skip")
        expect("its leading picture, no reference", trial.frame(aP(47, [1], type: 8)), "skip")
        expect("one that can be decoded", trial.frame(aP(49, [], type: 7)), "decode")
        expect("a trailing one", trial.frame(aP(51, [])), "decode")
        expect("a CRA amid the film", trial.frame(aCRA(60)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode false")
        // The CRA's own set is empty: nothing before it is there any more
        expect("its leading picture without a reference", trial.frame(aP(58, [], type: 9)), "decode")
        expect("BLA", trial.frame(aCRA(70, type: 16)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode true")
        expect("its leading picture is skipped", trial.frame(aP(68, [1], type: 9)), "skip")
        expect("a CRA after a jump", trial.frame(aCRA(80), entered: true) + " \(trial.picture.context.NoRaslOutputFlag)", "decode true")
        expect("P after a jump", trial.frame(aP(81), entered: true), "noKeyPictureYet nal_unit_type")
        expect("and the next one", trial.frame(aP(82)), "noKeyPictureYet nal_unit_type")
        expect("until a key picture", trial.frame(aCRA(90)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode true")
        expect("its leading picture is skipped, as somebody jumped", trial.frame(aP(88, [1], type: 9)), "skip")

        // A jump that nobody told, forward: a reference that is not there gives it away, and then the other leading pictures go, too. After the CRA all is as ever
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        expect("a CRA after a jump that nobody told", trial.frame(aCRA(40)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode false")
        expect("its leading picture without its reference", trial.frame(aP(38, [1], type: 9)), "skip")
        expect("the next one, whose reference is there", trial.frame(aP(39, [], type: 8)), "skip")
        expect("the trailing one", trial.frame(aP(41, [1])), "decode")
        expect("and one without its reference is an error still", trial.frame(aP(43, [1])), "missingReference list_entry_l0")
        expect("the next CRA, reached rightly", trial.frame(aCRA(50)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode false")
        expect("its leading picture is there", trial.frame(aP(48, [], type: 9)), "decode")
        // A leading picture that needs nothing from before the CRA proves nothing: the next one gives the jump away all the same
        expect("a CRA after another jump that nobody told", trial.frame(aCRA(70)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode false")
        expect("its leading picture that needs no other", trial.frame(aP(66, [], type: 9)), "decode")
        expect("the next one without its reference", trial.frame(aP(68, [1], type: 9)), "skip")
        expect("and one that needs no other", trial.frame(aP(69, [], type: 8)), "skip")
        // One picture lost amid the leading ones of a CRA that was reached rightly, as one of them was made from a picture before it: an error for what needs it, and the others come
        for remembers in [false, true] {
            trial = Trial()
            trial.remembers = remembers
            _ = trial.frame(anIDR)
            _ = trial.frame(aP(1))
            _ = trial.frame(aP(2, [1]))
            expect("a CRA that keeps a picture", trial.frame(change(aP(8, [6], type: 21)) {
                $0["slice_type"] = 2
                $0["used_by_curr_pic_s0_flag.0"] = 0
                $0.drop("num_ref_idx_active_override_flag", "five_minus_max_num_merge_cand")
                $0.add(after: "first_slice_segment_in_pic_flag", [.f("no_output_of_prior_pics_flag", 0)])
            }) + " \(trial.picture.context.NoRaslOutputFlag)", "decode false")
            expect("its leading picture made from the one before", trial.frame(aP(5, [3], type: 9)), "decode")
            expect("one of whose references one was lost on the way", trial.frame(aP(7, [1, 2], type: 9)), "missingReference list_entry_l0")
            expect("the next one, whose reference is there", trial.frame(aP(6, [1], type: 8)), "decode")
            // What that CRA has proven counts for no other: the next one is reached by a jump that nobody told. As a picture was missing before, it could be that, too: so they go with an error
            expect("a CRA after a jump that nobody told, behind that one", trial.frame(aCRA(90)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode false")
            expect("its leading picture that needs no other proves nothing", trial.frame(aP(86, [], type: 9)), "decode")
            expect("the next one without its reference goes", trial.frame(aP(88, [1], type: 9)), "missingReference list_entry_l0")
            expect("and one that needs no other goes, too", trial.frame(aP(89, [], type: 8)), "missingReference nal_unit_type")
        }
        // Back: the times say it, at a CRA. The picture before has the very number that the leading picture asks for, and is another
        for (wentBack, outcome) in [(false, "decode"), (true, "skip")] {
            trial = Trial()
            _ = trial.frame(anIDR)
            _ = trial.frame(aP(1))
            expect("times that go back mean nothing to a P", trial.frame(aP(2, [1]), wentBack: true), "decode")
            // Its set names the picture before, for its leading pictures
            let key = change(aP(4, [2], type: 21)) {
                $0["slice_type"] = 2
                $0["used_by_curr_pic_s0_flag.0"] = 0
                $0.drop("num_ref_idx_active_override_flag", "five_minus_max_num_merge_cand")
                $0.add(after: "first_slice_segment_in_pic_flag", [.f("no_output_of_prior_pics_flag", 0)])
            }
            expect("a CRA with a set, went back: \(wentBack)", trial.frame(key, wentBack: wentBack) + " \(trial.picture.context.NoRaslOutputFlag)", "decode \(wentBack)")
            expect("a leading picture whose reference is another picture, went back: \(wentBack)", trial.frame(aP(3, [1], type: 9)), outcome)
        }

        for unit in [end, endOfAll] {
            trial = Trial()
            _ = trial.frame(anIDR)
            _ = trial.frame(aP(100, []))
            _ = trial.frame(aP(200, []))
            expect("the end behind a picture", trial.frame(aP(201), unit), "decode")
            expect("P after the end", trial.frame(aP(202)), "noKeyPictureYet nal_unit_type")
            expect("a CRA after the end", trial.frame(aCRA(300)) + " \(trial.poc)", "decode 44")
            expect("the end before a picture", trial.frame(unit, aCRA(400)) + " \(trial.poc)", "decode 144")
            expect("the end behind a broken picture", trial.frame(change(aP(401)) { $0["slice_qp_delta"] = 90 }, unit), "outOfRange slice_qp_delta")
            expect("a CRA after that", trial.frame(aCRA(500)) + " \(trial.poc) \(trial.picture.context.NoRaslOutputFlag)", "decode 244 true")
            expect("the end behind a skipped picture", trial.frame(aP(499, [1], type: 9), unit), "skip")
            expect("a CRA after that one", trial.frame(aCRA(501)) + " \(trial.poc) \(trial.picture.context.NoRaslOutputFlag)", "decode 245 true")
            expect("the end alone", trial.frame(unit) + " " + trial.frame(aCRA(510)) + " \(trial.poc)", "noPicture decode 254")
        }
        // A key picture that is lost
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("a broken key picture", trial.frame(change(anIDR) { $0["slice_pic_parameter_set_id"] = 3 }), "noSuchSet slice_pic_parameter_set_id")
        expect("nothing goes on from before it", trial.frame(aP(1)), "noKeyPictureYet nal_unit_type")
        _ = trial.frame(anIDR)
        expect("a key picture broken in its first header", trial.frame(change(aCRA(5)) { $0["slice_qp_delta"] = 90 }), "outOfRange slice_qp_delta")
        expect("what refers to that", trial.frame(aP(6)), "noKeyPictureYet nal_unit_type")
        _ = trial.frame(anIDR)
        expect("a key picture broken in its second slice", trial.frame(aCRA(5), change(next(aCRA(5), 9)) { $0["slice_qp_delta"] = 90 }), "outOfRange slice_qp_delta")
        expect("what refers to it", trial.frame(aP(6)), "missingReference list_entry_l0")
        _ = trial.frame(anIDR)
        expect("a broken P", trial.frame(change(aP(1)) { $0["slice_qp_delta"] = 90 }), "outOfRange slice_qp_delta")
        expect("what comes behind it, as the numbers of that are counted from it", trial.frame(aP(2, [2])), "noKeyPictureYet nal_unit_type")
        _ = trial.frame(anIDR)
        expect("a key picture with references in use", trial.frame(change(aCRA(9)) {
            $0["num_negative_pics"] = 1
            $0.add(after: "num_positive_pics", [.ue("d", 0), .f("u", 1)])
        }), "outOfRange used_by_curr_pic_flag")
    }

    /// A parameter set that could not be read. Nobody may go on with the older one
    func testParameterSetsThatCannotBeRead() {
        let bigger = change(aSPS) {
            $0["pic_width_in_luma_samples"] = 832
            $0["pic_height_in_luma_samples"] = 480
        }
        let other = change(aPPS) { $0["init_qp_minus26"] = 9 }, noSPS = "noSuchSet pps_seq_parameter_set_id", noPPS = "noSuchSet slice_pic_parameter_set_id"
        func bytes(_ units: [UInt8]...) -> [UInt8] { packed(units) }
        func cut(_ unit: Unit) -> [UInt8] { unit.bytes.dropLast(2) }
        func begun() -> Trial {
            var trial = Trial()
            expect("before it", trial.frame(anIDR), "decode")
            return trial
        }
        func size(_ trial: Trial) -> String { " \(trial.picture.sps.pic_width_in_luma_samples)" }

        var trial = begun()
        expect("sequence set cut", trial.frame(bytes(cut(bigger), aPPS.bytes, anIDR.bytes)), "tooShort max_transform_hierarchy_depth_intra")
        expect("the next key picture, as the picture set behind it is the known one", trial.frame(anIDR), noSPS)
        expect("with the picture set", trial.frame(aPPS, anIDR), noSPS)
        expect("with both", trial.frame(bigger, aPPS, anIDR) + size(trial), "decode 832")
        trial = begun()
        expect("sequence set cut, alone", trial.frame(bytes(cut(bigger))), "tooShort max_transform_hierarchy_depth_intra")
        expect("the picture set is still there", trial.frame(anIDR), noSPS)
        expect("all goes on with a new one", trial.frame(bigger, anIDR) + size(trial), "decode 832")
        trial = begun()
        expect("picture set cut", trial.frame(bytes(cut(other), anIDR.bytes)), "tooShort pps_cb_qp_offset")
        expect("P after it", trial.frame(aP(1)), "noKeyPictureYet nal_unit_type")
        expect("key picture after it", trial.frame(anIDR), noPPS)
        expect("with a new one", trial.frame(other, anIDR) + " \(trial.slice.SliceQpY)", "decode 35")
        // Too long for us, but allowed
        trial = begun()
        let long = change(bigger) { $0["sps_extension_present_flag"] = 1; $0.fields += [.u("flags", 8, 1)] + (0..<1100).map { _ in .u("data", 32, 0x5555_5555) } }
        expect("a long set", trial.frame(long, anIDR), "tooLong")
        expect("key picture after the long set", trial.frame(anIDR), noSPS)
        // The number in a broken set may be broken: here 0 or 7 became 5
        trial = begun()
        let seventh = change(anIDR) { $0["slice_pic_parameter_set_id"] = 7 }
        expect("a second picture set", trial.frame(change(aPPS) { $0["pps_pic_parameter_set_id"] = 7 }, seventh), "decode")
        expect("broken, of another number", trial.frame(bytes(cut(change(other) { $0["pps_pic_parameter_set_id"] = 5 }), anIDR.bytes)), "tooShort pps_cr_qp_offset")
        expect("key picture after that", trial.frame(anIDR), noPPS)
        expect("one with the second set", trial.frame(seventh), noPPS)
        // A video set is needed for nothing (7.4.3.1): within a frame, one that is too long for us or cannot be read costs neither the frame nor the sets behind it. But no older one is
        // shown for it, whatever its number: the pictures have what VPS() says, as when none was ever there. The numbers are read where Layout.h has them
        func video(_ trial: Trial) -> String {
            let n = Numbers(trial.picture)
            return " video set " + ["vps_video_parameter_set_id", "vps_base_layer_internal_flag", "vps_base_layer_available_flag", "vps_max_layers_minus1", "vps_max_sub_layers_minus1",
                                    "vps_temporal_id_nesting_flag"].map { "\(n[$0])" }.joined(separator: " ")
        }
        func kept(_ trial: Trial) -> String { ", kept: " + trial.film.vps.enumerated().compactMap { $0.element == nil ? nil : "\($0.offset)" }.joined(separator: " ") }
        let known = " video set 0 1 1 0 0 1", none = " video set 0 0 0 0 0 0"
        let longVPS = change(aVPS) { $0["vps_extension_flag"] = 1; $0.fields += (0..<1100).map { _ in .u("data", 32, 0x5555_5555) } }
        let third = change(aVPS) {
            $0["vps_video_parameter_set_id"] = 3
            $0["vps_max_layers_minus1"] = 5
        }
        expect("the long video set's bytes", longVPS.bytes.count > 4096 ? "above 4096" : "\(longVPS.bytes.count)", "above 4096")
        trial = begun()
        expect("the video set is known", video(trial) + kept(trial), known + ", kept: 0")
        expect("a long video set, the other sets and a key picture", trial.frame(longVPS, bigger, other, anIDR) + size(trial) + " \(trial.slice.SliceQpY)" + video(trial) + kept(trial),
               "decode 832 35" + none + ", kept: ")
        expect("a picture after the long video set", trial.frame(aP(1)) + video(trial), "decode" + none)
        expect("a video set again", trial.frame(aVPS, anIDR) + video(trial) + kept(trial), "decode" + known + ", kept: 0")
        trial = begun()
        expect("a video set cut short, the other sets and a key picture", trial.frame(bytes(cut(aVPS), bigger.bytes, other.bytes, anIDR.bytes)) + size(trial) + " \(trial.slice.SliceQpY)" + video(trial) + kept(trial),
               "decode 832 35" + none + ", kept: ")
        expect("a picture after the video set cut short", trial.frame(aP(1)) + video(trial), "decode" + none)
        // The number in it may be the broken part: sets of other numbers go too
        trial = begun()
        expect("a second video set", trial.frame(third, anIDR) + video(trial) + kept(trial), "decode" + known + ", kept: 0 3")
        expect("a long one of another number", trial.frame(change(longVPS) { $0["vps_video_parameter_set_id"] = 5 }, anIDR) + video(trial) + kept(trial), "decode" + none + ", kept: ")
        expect("two video sets again", trial.frame(third, aVPS, aP(1)) + video(trial) + kept(trial), "decode" + known + ", kept: 0 3")
        expect("one cut short, of another number", trial.frame(bytes(cut(change(aVPS) { $0["vps_video_parameter_set_id"] = 5 }), aP(2).bytes)) + video(trial) + kept(trial), "decode" + none + ", kept: ")
        // What comes behind it in the frame counts, what came before it does not
        expect("a good video set behind a long one", trial.frame(longVPS, aVPS, aP(3)) + video(trial) + kept(trial), "decode" + known + ", kept: 0")
        expect("a good video set before a long one", trial.frame(third, aVPS, longVPS, aP(4)) + video(trial) + kept(trial), "decode" + none + ", kept: ")
        expect("a long video set behind the picture", trial.frame(aVPS, aP(5), longVPS) + video(trial) + kept(trial), "decode" + known + ", kept: ")
        expect("the picture after it", trial.frame(aP(6)) + video(trial), "decode" + none)
        // Every way in which one cannot be read
        for (name, unit) in [("rubbish behind", change(aVPS) { $0.fields.append(.f("rubbish", 1)) }.bytes), ("7 temporal layers", change(aVPS) { $0["vps_max_sub_layers_minus1"] = 7 }.bytes),
                             ("a start code within", aVPS.bytes + [0, 0, 1, 0x80]), ("nothing but its header", [32 << 1, 1]), ("only zeros", [32 << 1, 1, 0, 0, 0])] as [(String, [UInt8])] {
            trial = begun()
            expect("a video set with \(name)", trial.frame(bytes(unit, other.bytes, anIDR.bytes)) + " \(trial.slice.SliceQpY)" + video(trial) + kept(trial), "decode 35" + none + ", kept: ")
        }
        // It is a set and a unit all the same, for the limits on them
        trial = begun()
        expect("96 sets, 95 of them long video sets", trial.frame(packed([[UInt8]](repeating: longVPS.bytes, count: 95) + [other.bytes, anIDR.bytes])) + " \(trial.slice.SliceQpY)" + video(trial), "decode 35" + none)
        expect("97 sets, 96 of them long video sets", trial.frame(packed([[UInt8]](repeating: longVPS.bytes, count: 96) + [aPPS.bytes, anIDR.bytes])), "tooMany")
        expect("key picture after these", trial.frame(anIDR), noPPS)
        // The unit's own header is another matter (7.4.2.2): with a forbidden bit or without a temporal layer, nobody knows what the unit is. The frame is refused, as before
        trial = begun()
        expect("a video set with the forbidden bit", trial.frame(bytes([0x80 | 32 << 1] + aVPS.bytes.dropFirst(), other.bytes, anIDR.bytes)), "outOfRange forbidden_zero_bit")
        expect("key picture after that video set", trial.frame(anIDR), noPPS)
        trial = begun()
        expect("a video set in no temporal layer", trial.frame(bytes([32 << 1, 0] + aVPS.bytes.dropFirst(2), other.bytes, anIDR.bytes)), "outOfRange nuh_temporal_id_plus1")
        expect("key picture after this video set", trial.frame(anIDR), noPPS)
        expect("with a picture set, as the unit can have been any set and another one came behind it", trial.frame(aPPS, anIDR), "noSuchSet pps_seq_parameter_set_id")
        expect("with both, and no video set", trial.frame(aSPS, aPPS, anIDR) + video(trial) + kept(trial), "decode" + none + ", kept: ")
        // In the record nothing of this holds: there a set that is not ours refuses the film, so that Apple's decoder plays it
        var fresh = Trial(empty: ())
        expect("a long video set in the record", fresh.begin([longVPS, aSPS, aPPS]), "tooLong")
        expect("a video set cut short in the record", fresh.begin(filmRecord([cut(aVPS), aSPS.bytes, aPPS.bytes])), "tooShort vps_max_latency_increase_plus1")
        expect("a video set with rubbish behind in the record", fresh.begin([change(aVPS) { $0.fields.append(.f("rubbish", 1)) }, aSPS, aPPS]), "badEnd")

        // Sets that were not read, as something before them was refused
        trial = begun()
        let message: [UInt8] = [0x80 | 39 << 1, 1, 5, 0x80]
        expect("a broken message before the sets", trial.frame(bytes(message, bigger.bytes, other.bytes, anIDR.bytes)), "outOfRange forbidden_zero_bit")
        expect("key picture after the message", trial.frame(anIDR), noPPS)
        trial = begun()
        expect("a broken unit header of a set", trial.frame(bytes([0x80 | 34 << 1] + other.bytes.dropFirst(), anIDR.bytes)), "outOfRange forbidden_zero_bit")
        expect("key picture after that header", trial.frame(anIDR), noPPS)
        trial = begun()
        expect("a set longer than the frame", trial.frame(Array(bytes(bigger.bytes).dropLast(5))), "badLength nalUnitLength")
        expect("key picture after it, as all sets that came behind it in that frame are lost with it", trial.frame(anIDR), noPPS)
        expect("key picture after it with a picture set", trial.frame(aPPS, anIDR), noSPS)
        expect("key picture after it with both", trial.frame(aSPS, aPPS, anIDR), "decode")
        trial = begun()
        let broken = change(aP(1)) { $0["slice_qp_delta"] = 90 }
        expect("a set behind a broken slice", trial.frame(broken, other), "outOfRange slice_qp_delta")
        expect("key picture after that slice", trial.frame(anIDR), noPPS)
        // What is not lost: sets before the unit that was refused, and those of other layers
        trial = begun()
        expect("a set before a broken slice", trial.frame(other, broken), "outOfRange slice_qp_delta")
        expect("it is known", trial.frame(anIDR) + " \(trial.slice.SliceQpY)", "decode 35")
        expect("another layer's set behind a broken slice", trial.frame(change(aP(3)) { $0["slice_qp_delta"] = 90 }, change(aPPS) { $0.layer = 1 }, change(aSPS) { $0.layer = 32 }), "outOfRange slice_qp_delta")
        expect("ours are still there", trial.frame(anIDR), "decode")
        expect("sets alone in a frame", trial.frame(aPPS, bigger) + " " + trial.frame(anIDR) + size(trial), "noPicture decode 832")
        // The end of the sequence, with a broken unit behind it
        expect("the end before a broken unit", trial.frame(bytes(aP(1).bytes, [36 << 1, 1], message)), "outOfRange forbidden_zero_bit")
        expect("a CRA after that, without the sets, which may have come there", trial.tried(aCRA(9)), noPPS)
        expect("a CRA after that", trial.frame(aSPS, aPPS, aCRA(9)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode true")

        // Not more sets in a frame than there are numbers
        trial = begun()
        expect("96 sets", trial.frame(packed([[UInt8]](repeating: aVPS.bytes, count: 95) + [other.bytes, anIDR.bytes])) + " \(trial.slice.SliceQpY)", "decode 35")
        expect("97 sets", trial.frame(packed([[UInt8]](repeating: aVPS.bytes, count: 96) + [aPPS.bytes, anIDR.bytes])), "tooMany")
        expect("key picture after them", trial.frame(anIDR), noPPS)
    }

    /// Frames that nobody read, as the helper ended before it gave an answer: the kext tells the next helper what was in them (Lost.h)
    func testLostFrames() {
        func lose(_ trial: inout Trial, base: Bool = false, vps: Bool = false, sps: Bool = false, pps: Bool = false) { trial.film.lost(picture: true, base: base, vps: vps, sps: sps, pps: pps) }
        var trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        // The picture that is lost was a second IDR: 0 is there again, and is another
        lose(&trial, base: true)
        expect("behind a lost key picture nothing is made from an older one", trial.frame(aP(1, [1])), "noKeyPictureYet nal_unit_type")
        expect("until the next one", trial.frame(aCRA(20)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode true")
        expect("whose leading pictures end with an error, as nobody jumped", trial.frame(aP(18, [1], type: 9)), "missingReference nal_unit_type")
        expect("a trailing one", trial.frame(aP(21, [1])), "decode")
        expect("a jump after that", trial.frame(aCRA(40), entered: true), "decode")
        expect("its leading pictures go without one", trial.frame(aP(38, [1], type: 9)), "skip")
        // Another picture: only what needs it
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        lose(&trial)
        expect("what needs a lost picture", trial.frame(aP(3, [1])), "missingReference list_entry_l0")
        expect("what does not", trial.frame(aP(4, [], type: 0)), "decode")
        // The CRA behind it: its leading picture misses the lost one, and nobody jumped. Behind the next CRA that is over
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        lose(&trial)
        expect("a CRA behind a lost picture", trial.frame(aCRA(10)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode false")
        expect("its leading picture ends with an error", trial.frame(aP(8, [1], type: 9)), "missingReference list_entry_l0")
        expect("and the others", trial.frame(aP(9, [], type: 8)), "missingReference nal_unit_type")
        _ = trial.frame(aCRA(20))
        _ = trial.frame(aCRA(30))
        expect("two CRA later a missing one shows a jump again", trial.frame(aP(28, [1], type: 9)), "skip")
        // One that the parser refuses before it knows its number counts like a lost one. First a film where a set goes with an ordinary picture and all behind it are refused until
        // the set comes again. The numbers have gone round once by then (MaxPicOrderCntLsb is 256 here), and an old picture must not be found
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        lose(&trial, pps: true)
        expect("a base picture without its set", trial.frame(aP(3)), "noSuchSet slice_pic_parameter_set_id")
        expect("the set comes again, and no key picture", trial.frame(aPPS, aP(258, [1])), "noKeyPictureYet nal_unit_type")
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        expect("a base picture's header is broken", trial.frame(change(aP(2)) { $0["slice_pic_parameter_set_id"] = 3 }), "noSuchSet slice_pic_parameter_set_id")
        expect("a CRA behind that", trial.frame(aCRA(10)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode true")
        expect("its leading pictures end with an error", trial.frame(aP(8, [6], type: 9)), "missingReference nal_unit_type")
        // One of a type that nothing is counted from: the film goes on, but not if it reads well as a key picture, as its type is the broken part then
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        expect("an ordinary picture's header is broken", trial.frame(change(aP(3, [2], type: 0)) { $0["slice_pic_parameter_set_id"] = 3 }), "noSuchSet slice_pic_parameter_set_id")
        expect("the film goes on behind it", trial.frame(aP(2, [1])), "decode")
        trial = Trial()
        _ = trial.frame(anIDR)
        lose(&trial, pps: true)
        expect("one whose set went with an earlier loss", trial.frame(aP(2, [2], type: 0)), "noSuchSet slice_pic_parameter_set_id")
        expect("says nothing against its type", trial.frame(aPPS, aP(3, [3])), "decode")
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        let named = change(aPPS) { $0["pps_pic_parameter_set_id"] = 5 }, keyOf5 = change(anIDR) { $0["slice_pic_parameter_set_id"] = 5 }.bytes
        expect("a set by itself", trial.frame(named, aP(2)), "decode")
        let fifth = trial.frame(packed([[0, 1] + keyOf5.dropFirst(2)]))
        expect("a key picture of the other set, which says type 0", fifth == "decode" || fifth == "skip" ? fifth : "refused", "refused")
        expect("a P behind this one", trial.frame(aP(1)), "noKeyPictureYet nal_unit_type")
        // Another sequence set amid the sequence, or a layer of time that is not there: whatever its type says
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("another sequence set at a picture of type 0", trial.frame(change(aSPS) { $0["sps_max_latency_increase_plus1"] = 1 }, aP(1, [1], type: 0)), "setChanged sps_seq_parameter_set_id")
        expect("a P behind it, with the old one", trial.frame(aSPS, aP(2, [2])), "noKeyPictureYet nal_unit_type")
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("a P of a layer that is not there", trial.frame(change(aP(1)) { $0.TemporalId = 1 }), "outOfRange nuh_temporal_id_plus1")
        expect("a P behind that layer", trial.frame(aP(2, [2])), "noKeyPictureYet nal_unit_type")
        // A CRA reads as one with its order count, and only if it is made from nothing
        trial = Trial()
        _ = trial.frame(anIDR)
        let asOther = trial.frame(packed([[6 << 1, 1] + aCRA(20).bytes.dropFirst(2)]))
        expect("a CRA that says it is of type 6", asOther == "decode" || asOther == "skip" ? asOther : "refused", "refused")
        expect("a P behind that CRA", trial.frame(aP(21, [21])), "noKeyPictureYet nal_unit_type")
        // Broken in more than its type, so that it reads as nothing: but a video or sequence set before it says that it is a key picture. A picture set alone does not
        for (name, sets, want) in [("a video set", [aVPS], "noKeyPictureYet nal_unit_type"), ("a sequence set", [aSPS], "noKeyPictureYet nal_unit_type"), ("a picture set", [aPPS], "decode"), ("nothing", [], "decode")] as [(String, [Unit], String)] {
            trial = Trial()
            _ = trial.frame(anIDR)
            expect("a picture that is broken all over, behind \(name)", trial.frame(packed(sets.map(\.bytes) + [[0, 2, 0x8d, 0x1c] + anIDR.bytes.dropFirst(4)])).hasPrefix("decode") ? "taken" : "refused", "refused")
            expect("a P behind it and \(name)", trial.frame(aP(1)), want)
        }
        // One that is refused unread, as a leading picture behind a loss: read as a key picture it is right, or it is not
        for (name, unit, want) in [("a key picture that says type 9", [9 << 1, 1] + anIDR.bytes.dropFirst(2), "noKeyPictureYet nal_unit_type"), ("a leading picture", aP(18, [8], type: 9).bytes, "decode")] as [(String, [UInt8], String)] {
            trial = Trial()
            _ = trial.frame(anIDR)
            lose(&trial, base: true)
            expect("a CRA behind the loss, then \(name)", trial.frame(aCRA(20)), "decode")
            expect("\(name) behind a loss, with a set", trial.frame(packed([aSPS.bytes, unit])), "missingReference nal_unit_type")
            expect("a P behind \(name)", trial.frame(aP(21)), want)
        }
        // Some leading pictures read well as key pictures too, by chance. As what they say they do as well, so that is what they are
        var both = 0
        for poc in 0..<256 {
            trial = Trial()
            _ = trial.frame(change(aPPS) { $0["pps_pic_parameter_set_id"] = 1 }, anIDR)
            lose(&trial, base: true)
            _ = trial.frame(aCRA(poc + 2))
            var one = aP(poc, [1], type: 9)
            for (k, delta) in [0, 1, -1, 3, -3, 7].enumerated() {
                one["slice_qp_delta"] = delta
                var asKey = trial
                asKey.film.losses = []
                _ = asKey.frame(anIDR)
                let read = asKey.frame(packed([[19 << 1, 1] + one.bytes.dropFirst(2)]))
                if read == "decode" { both += 1 } else if k > 0 { continue }
                if read == "decode" {                                               // in a layer that is not there it does not read well as what it says
                    var high = trial
                    _ = high.frame(change(one) { $0.TemporalId = 6 })
                    expect("a P behind \(poc) with \(delta) in a layer that is not there", high.frame(aP(poc + 3)), "noKeyPictureYet nal_unit_type")
                }
                var copy = trial
                _ = copy.frame(one)
                let next = copy.frame(aP(poc + 3))
                if next != "decode" { expect("a P behind the leading picture \(poc) with \(delta)", next, "decode") }
            }
        }
        expect("leading pictures that read as key pictures too", both > 0 ? "some" : "none", "some")
        trial = Trial()
        _ = trial.frame(anIDR)
        lose(&trial, base: true)
        _ = trial.frame(aCRA(20))
        expect("a leading picture of a high layer", trial.frame(change(aP(18, [8], type: 9)) { $0.TemporalId = 6 }), "missingReference nal_unit_type")
        // Types 8 and 9 are skipped behind an IDR by nobody: there are none
        for type in [8, 9] as [UInt8] {
            trial = Trial()
            _ = trial.frame(anIDR)
            expect("a second key picture that says it is of type \(type)", trial.frame(packed([[type << 1, 1] + anIDR.bytes.dropFirst(2)])), "outOfRange nal_unit_type")
            expect("a P that was made from it, \(type)", trial.frame(aP(1)), "noKeyPictureYet nal_unit_type")
            // Behind a CRA they are, also behind one trailing picture, but not behind two
            trial = Trial()
            _ = trial.frame(aCRA(8))
            expect("a leading picture of type \(type)", trial.frame(aP(6, [8], type: Int(type))), "skip")
            _ = trial.frame(aP(9))
            expect("one behind a trailing picture, \(type)", trial.frame(aP(7, [8], type: Int(type))), "skip")
            _ = trial.frame(aP(10, [1], type: 0))
            expect("one behind two, \(type)", trial.frame(aP(7, [8], type: Int(type))), "outOfRange nal_unit_type")
            expect("a P behind that, as it was perhaps one, \(type)", trial.frame(aP(11, [1])), "noKeyPictureYet nal_unit_type")
            _ = trial.frame(aCRA(20))
            _ = trial.frame(aCRA(30), entered: true)
            expect("one behind the next CRA, \(type)", trial.frame(aP(28, [8], type: Int(type))), "skip")
        }
        for (name, first, second) in [("0", 0, 1), ("1 of the upper layer", 1, 2), ("2", 2, 1), ("6", 6, 1)] as [(String, UInt8, UInt8)] {
            trial = Trial()
            _ = trial.frame(anIDR)
            let said = trial.frame(packed([[first << 1, second] + anIDR.bytes.dropFirst(2)]))
            expect("a second key picture that says it is of type \(name)", said == "decode" || said == "skip" ? said : "refused", "refused")
            expect("a P that was made from that one, \(name)", trial.frame(aP(1)), "noKeyPictureYet nal_unit_type")
            expect("the next key picture, \(name)", trial.frame(anIDR), "decode")
        }
        // Its header is whole, and only its tools are not ours: then its type counts, and the film goes on
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("an ordinary picture that is not ours", trial.frame(change(aPPS) {
            $0["pps_pic_parameter_set_id"] = 3
            $0["tiles_enabled_flag"] = 1
            $0["entropy_coding_sync_enabled_flag"] = 1
            $0.add(after: "entropy_coding_sync_enabled_flag", [.ue("num_tile_columns_minus1", 1), .ue("num_tile_rows_minus1", 0), .f("uniform_spacing_flag", 1), .f("loop_filter_across_tiles_enabled_flag", 0)])
        }, change(aP(1, [1], type: 0)) { $0["slice_pic_parameter_set_id"] = 3 }), "notOurTool entropy_coding_sync_enabled_flag")
        expect("the film goes on", trial.frame(aP(2, [2])), "decode")
        // What is named by its lower bits only may be an older one that the film let go of in the lost picture
        trial = Trial(longSPS)
        _ = trial.frame(anIDR)
        _ = trial.frame(aLongP(1, [1], []))
        _ = trial.frame(aLongP(2, [1, 2], []))
        lose(&trial)
        expect("a long-term one named by its lower bits, behind a loss", trial.frame(aLongP(4, [], [(1, true, nil)])), "missingReference list_entry_l0")
        // Behind a lost base picture a frame that is refused may bring sets, and those count: a key picture without any behind it decodes. So the kext may not leave it out (lostUseless())
        trial = Trial()
        _ = trial.frame(anIDR)
        lose(&trial, base: true)
        expect("sets with a picture that is refused", trial.frame(aPPS, aP(2)), "noKeyPictureYet nal_unit_type")
        expect("a key picture without sets behind them", trial.frame(anIDR), "decode")
        trial = Trial()
        _ = trial.frame(anIDR)
        lose(&trial, base: true)
        expect("sets alone", trial.frame(aSPS, aPPS), "noPicture")
        expect("a key picture behind those", trial.frame(anIDR), "decode")
        // A broken picture, then the end of the sequence in the same frame: what is missing before it is no concern of the next CRA's leading pictures
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("a broken unit behind the end", trial.frame(aP(1), Unit(36, []), change(aPPS) { $0.fields.removeLast(3) }).hasPrefix("decode") ? "decode" : "refused", "refused")
        expect("a CRA behind that end", trial.frame(aPPS, aCRA(9)), "decode")
        expect("its leading picture is skipped", trial.frame(aP(8, [1], type: 9)), "skip")
        // Behind the end of the sequence in the same frame a picture that nobody reads: the next CRA's leading pictures miss it, whatever the frame was refused for
        let unread: [(String, [[UInt8]])] = [("a second picture", [aP(1).bytes, [36 << 1, 1], anIDR.bytes]), ("a broken set and a key picture", [aP(1).bytes, [36 << 1, 1], [34 << 1, 1, 0xc1], anIDR.bytes]),
                              ("one without a header", [aP(1).bytes, [36 << 1, 1], [0x80 | 35 << 1, 1, 0xaf]]), ("a broken picture before it", [change(aP(1)) { $0["slice_qp_delta"] = 90 }.bytes, [36 << 1, 1], anIDR.bytes])]
        for (name, units) in unread {
            trial = Trial()
            _ = trial.frame(anIDR)
            expect("behind the end: \(name)", trial.frame(packed(units)).hasPrefix("decode") ? "decode" : "refused", "refused")
            expect("a CRA behind \(name)", trial.frame(aSPS, aPPS, aCRA(9)), "decode")
            expect("its leading picture, behind \(name)", trial.frame(aP(8, [1], type: 9)), "missingReference nal_unit_type")
        }
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("a length that is none behind the end", trial.frame(packed([aP(1).bytes, [UInt8](arrayLiteral: 72, 1)]) + ([0, 0, 0, 1, 35 << 1, 1] as [UInt8])), "badLength nalUnitLength")
        expect("a CRA behind that length", trial.frame(aCRA(9)), "decode")
        expect("its leading picture, behind that length", trial.frame(aP(8, [1], type: 9)), "missingReference nal_unit_type")
        // After a jump nobody expects the leading pictures, also if one of them is lost or broken
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("a jump", trial.frame(aCRA(20), entered: true), "decode")
        lose(&trial)
        expect("a leading picture behind a lost one, after a jump", trial.frame(aP(18, [1], type: 9)), "skip")
        // A picture is lost behind a CRA that was reached rightly: the leading ones that miss something end with an error, and so do all behind them
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        _ = trial.frame(aCRA(10))
        lose(&trial)
        expect("a leading picture that misses one", trial.frame(aP(8, [1], type: 9)), "missingReference list_entry_l0")
        expect("the next leading one, which misses none", trial.frame(aP(9, [], type: 8)), "missingReference nal_unit_type")
        // The beginning of something behind the end of the sequence, too short even for its length
        for rest in 1...5 {
            trial = Trial()
            _ = trial.frame(anIDR)
            expect("a rest of \(rest) bytes behind the end", trial.frame(packed([aP(1).bytes, [UInt8](arrayLiteral: 72, 1)]) + [UInt8](repeating: 0, count: rest)), "badLength nalUnitLength")
            expect("a CRA behind a rest", trial.frame(aCRA(9)), "decode")
            expect("its leading picture, behind a rest", trial.frame(aP(8, [1], type: 9)), "missingReference nal_unit_type")
        }
        // Two pictures in a frame, and no end between them: the second one is lost, and nothing may be made from what lay before it
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(aP(1))
        expect("a key picture behind a picture", trial.frame(aP(2), anIDR).hasPrefix("decode") ? "decode" : "refused", "refused")
        expect("what is made from that key picture", trial.frame(aP(1)), "noKeyPictureYet nal_unit_type")
        expect("the next key picture", trial.frame(anIDR), "decode")
        trial = Trial()
        _ = trial.frame(aCRA(0, type: 16))
        _ = trial.frame(aP(1))
        expect("a key picture behind one that is skipped", trial.frame(aP(255, [1], type: 9), anIDR), "secondPicture first_slice_segment_in_pic_flag")
        expect("what is made from that one", trial.frame(aP(1)), "noKeyPictureYet nal_unit_type")
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("an ordinary picture behind a picture", trial.frame(aP(1), aP(2, [1], type: 0)).hasPrefix("decode") ? "decode" : "refused", "refused")
        expect("what is made from neither", trial.frame(aP(3, [3])), "decode")
        // Two pictures fit what a broken header asks for: whom its set lets go of, nobody has done. So the next one that asks by the lower bits only may not find an old one
        trial = Trial(longSPS)
        _ = trial.frame(anIDR)
        for (poc, before) in [(2, [2]), (3, [1, 3])] { _ = trial.frame(aLongP(poc, before, [])) }
        for poc in [120, 240] { expect("picture \(poc) keeps the two", trial.frame(aLongP(poc, poc == 120 ? [] : [120], poc == 120 ? [(2, true, nil), (3, true, nil)] : [(2, true, nil), (3, true, nil)])).prefix(6) == "decode" ? "decode" : "no", "decode") }
        expect("258 keeps them", trial.frame(aLongP(258, [18], [(2, true, 1), (3, true, 0)])), "decode")
        expect("one that asks for 2 or 258", trial.frame(aLongP(259, [], [(2, true, nil)])), "ambiguousReference poc_lsb_lt")
        expect("the next, which means 259 by 3", trial.frame(aLongP(260, [], [(3, true, nil)])) == "decode" ? "decode" : "refused", "refused")
        // Parameter sets that were in it
        trial = Trial()
        _ = trial.frame(anIDR)
        lose(&trial, base: true, sps: true)
        expect("a lost sequence set", trial.frame(anIDR), "noSuchSet pps_seq_parameter_set_id")
        trial = Trial()
        _ = trial.frame(anIDR)
        lose(&trial, base: true, pps: true)
        expect("a lost picture set", trial.frame(anIDR), "noSuchSet slice_pic_parameter_set_id")
    }

    /// The walk over the rest of a refused frame looks at Most.units units and no more. If data lies behind them, nobody knows what it is: then no set from before counts, and the
    /// sequence may have ended. Three ways lead there: a unit that is refused, the 2049th unit, and a frame above 2^28 bytes
    func testMoreUnitsThanAreLookedAt() {
        let other = change(aPPS) { $0["init_qp_minus26"] = 9 }.bytes, noSPS = "noSuchSet pps_seq_parameter_set_id", noPPS = "noSuchSet slice_pic_parameter_set_id"
        let idle = Unit(38, [.u("x", 8, 255)]).bytes, broken = change(aP(1)) { $0["slice_qp_delta"] = 90 }.bytes
        func idles(_ count: Int) -> [[UInt8]] { .init(repeating: idle, count: count) }
        /// With `sets` one came within a frame that was not known: so sets change in this film, and an older one may not be taken for one that nobody read
        func begun(sets: Bool = true) -> Trial {
            var trial = Trial()
            expect("before the frame", sets ? trial.frame(change(aVPS) { $0["vps_video_parameter_set_id"] = 7 }, change(aSPS) { $0["sps_seq_parameter_set_id"] = 7 },
                                                        change(aPPS) { $0["pps_pic_parameter_set_id"] = 7 }, anIDR) : trial.frame(anIDR), "decode")
            return trial
        }
        func video(_ trial: Trial) -> String { trial.picture.vps.vps_base_layer_internal_flag ? " with its video set" : " without a video set" }
        /// After a frame whose rest ended within the bound, with a picture set as its last unit: only that kind is lost
        func oneKind(_ name: String, _ trial: inout Trial) {
            expect(name + ": key picture", trial.frame(anIDR), noPPS)
            expect(name + ": only its kind is lost", trial.frame(aPPS, anIDR) + video(trial), "decode with its video set")
        }
        /// After a frame with a picture set behind the bound: the old one is not taken for it, and no other set either
        func allKinds(_ name: String, _ trial: inout Trial) {
            expect(name + ": key picture, not with the old set", trial.frame(anIDR), noPPS)
            expect(name + ": no sequence set either", trial.frame(aPPS, anIDR), noSPS)
            expect(name + ": and no video set", trial.frame(aSPS, aPPS, anIDR) + video(trial), "decode without a video set")
        }

        // A slice that is refused: with it, 2048 units are looked at
        var trial = begun()
        expect("a refused slice, a set as the 2048th unit", trial.frame(packed([broken] + idles(2046) + [other])), "outOfRange slice_qp_delta")
        oneKind("the 2048th unit", &trial)
        trial = begun()
        expect("a refused slice, a set as the 2049th unit", trial.frame(packed([broken] + idles(2047) + [other])), "outOfRange slice_qp_delta")
        allKinds("the 2049th unit", &trial)
        trial = begun()
        expect("a refused slice, 2047 units of filling, a set and a second slice", trial.frame(packed([broken] + idles(2047) + [other, next(aP(1), 7).bytes])), "outOfRange slice_qp_delta")
        allKinds("a set between filling and a second slice", &trial)
        trial = begun()
        expect("a refused slice, a set far behind", trial.frame(packed([broken] + idles(3000) + [other] + idles(50))), "outOfRange slice_qp_delta")
        allKinds("far behind", &trial)
        // Nothing behind the bound: nothing is lost
        trial = begun(sets: false)
        expect("a refused slice and 2047 units of filling", trial.frame(packed([broken] + idles(2047))), "outOfRange slice_qp_delta")
        expect("the sets are still there", trial.frame(anIDR) + video(trial), "decode with its video set")
        expect("five bytes behind the bound, which are no unit", trial.frame(packed([broken] + idles(2047)) + [0, 0, 0, 1, 38 << 1]), "outOfRange slice_qp_delta")
        expect("the sets are still there after them", trial.frame(anIDR) + video(trial), "decode with its video set")
        trial = begun()
        expect("six bytes behind the bound, which may be one", trial.frame(packed([broken] + idles(2047)) + [0, 0, 0, 2, 38 << 1, 1]), "outOfRange slice_qp_delta")
        allKinds("one unit of filling behind the bound", &trial)
        // The same in a film whose sets came in the record alone, or once more in its first frame: they would never come again, so they stay
        for first in [[anIDR], [aVPS, aSPS, aPPS, anIDR]] {
            for (name, rest) in [("3000 units", packed(idles(3000))), ("9000 zeros", [UInt8](repeating: 0, count: 9000)), ("100 zeros", .init(repeating: 0, count: 100)), ("one zero", [0])] {
                trial = Trial()
                expect("the first frame, \(first.count) units", trial.frame(packed(first.map(\.bytes))), "decode")
                expect("a P with \(name) behind it", trial.frame(packed([broken]) + rest).hasPrefix("outOfRange") ? "refused" : "taken", "refused")
                expect("P after \(name)", trial.frame(aP(2, [2])), "noKeyPictureYet nal_unit_type")
                expect("key picture after \(name)", trial.frame(anIDR) + video(trial), "decode with its video set")
            }
        }
        // The sequence may have ended there. Without that, a CRA amid the film goes on with it
        trial = begun()
        expect("a refused slice within the bound", trial.frame(packed([aP(1).bytes, change(next(aP(1), 9)) { $0["slice_qp_delta"] = 90 }.bytes] + idles(2047))), "outOfRange slice_qp_delta")
        expect("a CRA after it", trial.frame(aCRA(9)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode false")
        // Of a picture whose first slice was read: one of which nothing is known makes a new beginning by itself, and then nobody sees what the bound does
        expect("a refused slice and more than the bound", trial.frame(packed([aP(10).bytes, change(next(aP(10), 9)) { $0["slice_qp_delta"] = 90 }.bytes] + idles(2048))), "outOfRange slice_qp_delta")
        expect("a CRA after that begins a sequence", trial.frame(aVPS, aSPS, aPPS, aCRA(11)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode true")

        // The 2049th unit of a frame is refused, and from it on 2048 are looked at: up to the 4096th
        trial = begun()
        expect("4096 units, a set as the last", trial.frame(packed([anIDR.bytes] + idles(4094) + [other])), "tooMany")
        oneKind("the 4096th unit", &trial)
        trial = begun()
        expect("4097 units, a set as the last", trial.frame(packed([anIDR.bytes] + idles(4095) + [other])), "tooMany")
        allKinds("the 4097th unit", &trial)

        // A frame above 2^28 bytes is refused before its first unit, and 2048 are looked at from there. The first one is filling of 2^28 bytes
        var long = [UInt8](repeating: 255, count: 4 + 1 << 28)
        long.reserveCapacity(long.count + 1 << 16)
        for (place, byte) in [0x10, 0, 0, 0, 38 << 1, 1].enumerated() { long[place] = UInt8(byte) }
        let first = packed(idles(2046) + [other]), second = packed(idles(2047) + [other])
        long += first
        trial = begun()
        expect("a frame above 2^28 bytes, a set as its 2048th unit", trial.frame(long), "tooLong")
        oneKind("the 2048th unit of a long frame", &trial)
        long.removeLast(first.count)
        long += second
        trial = begun()
        expect("a frame above 2^28 bytes, a set as its 2049th unit", trial.frame(long), "tooLong")
        allKinds("the 2049th unit of a long frame", &trial)
    }

    /// Two pictures in one frame that is broken as well: nobody reads the second one, and what is made from it may not be made from an older picture. The film goes on with the next key picture
    func testTwoPicturesInOneFrame() {
        let layered = change(aSPS) {
            $0["sps_max_sub_layers_minus1"] = 1
            $0.add(after: "general_level_idc", [.f("a", 0), .f("b", 0), .u("reserved", 14, 0)])
            $0.add(after: "sps_max_latency_increase_plus1", [.ue("buffering.1", 4), .ue("reorder.1", 0), .ue("latency.1", 0)])
        }
        func bytes(_ units: [UInt8]...) -> [UInt8] { packed(units) }
        let base = "noKeyPictureYet nal_unit_type", brokenPPS: [UInt8] = change(aPPS) { $0["pps_cb_qp_offset"] = 13 }.bytes, message = Unit(39, [.u("x", 8, 5)]).bytes
        let p1 = aP(1), broken = change(p1) { $0["slice_qp_delta"] = 90 }.bytes, nine = next(aP(9, [9]), 7).bytes, small = aP(1, [1], type: 0)
        /// After IDR and the frame, a P that was made from the IDR and says so: it is good, and nobody may know that. Then a key picture with its sets
        func ends(_ name: String, _ frame: [UInt8], sps: Unit = aSPS) {
            var trial = Trial(sps)
            expect("before " + name, trial.frame(anIDR), "decode")
            let said = trial.frame(frame)
            expect(name + ": the frame", said == "decode" || said == "skip" ? said : "refused", "refused")
            expect(name + ": a P with its sets", trial.frame(aPPS, aP(2, [2])), base)
            expect(name + ": a key picture", trial.frame(aVPS, sps, aPPS, anIDR), "decode")
            expect(name + ": and on", trial.frame(aP(1)), "decode")
        }
        ends("a key picture without its first slice", bytes(p1.bytes, next(anIDR, 7).bytes))
        ends("a key picture of two bytes", bytes(p1.bytes, [19 << 1, 1]))
        ends("a unit without a byte, and a message", bytes(p1.bytes, [], message))
        ends("a unit of one byte, and a message", bytes(p1.bytes, [1 << 1], message))
        ends("a key picture behind a broken set", bytes(p1.bytes, brokenPPS, anIDR.bytes))
        ends("a P without its first slice behind a broken slice", bytes(broken, nine))
        ends("the same behind one that is broken later", bytes(p1.bytes, change(next(p1, 5)) { $0["slice_qp_delta"] = 90 }.bytes, nine))
        ends("the same, as the first thing that does not fit", bytes(p1.bytes, nine))
        ends("a P of no temporal layer", bytes(p1.bytes, [1 << 1, 0] + aP(9, [9]).bytes.dropFirst(2)))
        ends("a unit with the forbidden bit", bytes(p1.bytes, [0x80 | 39 << 1, 1, 5]))
        ends("a key picture behind one of type 0 without its first slice", bytes(next(small, 7).bytes, anIDR.bytes))
        ends("a P of the lower layer in a frame of the upper", bytes(change(aP(1, [1])) { $0.TemporalId = 1 }.bytes, nine), sps: layered)
        // The frame's own picture is refused only because of an earlier loss: its slices are believed, and another's still counts
        ends("the same, where the upper one misses its reference", bytes(change(aP(3, [2])) { $0.TemporalId = 1 }.bytes, nine), sps: layered)

        // Behind a picture that is skipped
        for (name, second) in [("a key picture", anIDR.bytes), ("one without its first slice", next(anIDR, 7).bytes), ("one of two bytes", [19 << 1, 1]), ("a P without its first slice", nine)] as [(String, [UInt8])] {
            var trial = Trial()
            expect("a CRA before a skipped picture and \(name)", trial.frame(aCRA(8)), "decode")
            expect("a skipped picture and \(name)", trial.frame(bytes(aP(6, [8], type: 8).bytes, second)), "secondPicture first_slice_segment_in_pic_flag")
            expect("P behind a skipped picture and \(name)", trial.frame(aP(9, [1])), base)
        }
        var trial = Trial()
        _ = trial.frame(aCRA(8))
        let skipped = aP(6, [8], type: 8)
        expect("a skipped picture of three slices", trial.frame(skipped, next(skipped, 5), next(skipped, 9)), "skip")
        expect("P behind a skipped picture of three slices", trial.frame(aP(9, [1])), "decode")

        // Nothing is left of a key picture but what stood before it, or what it reads as now
        for (name, frame) in [("a delimiter", [Unit(35, [.u("t", 3, 7)])]), ("nothing", []), ("a set", [change(aPPS) { $0["pps_pic_parameter_set_id"] = 7 }]), ("a reserved unit", [Unit(41, [.f("x", 1)])])] as [(String, [Unit])] {
            trial = Trial()
            _ = trial.frame(anIDR)
            expect("a frame of \(name)", trial.frame(packed(frame.map(\.bytes))), "noPicture")
            expect("P after a frame of \(name)", trial.frame(aP(1)), base)
            expect("key picture after a frame of \(name)", trial.frame(anIDR), "decode")
        }
        // More slices of the frame's own picture, which say so, cost nothing more: only what is made from that picture is refused
        for (name, last) in [("broken", change(next(aP(2, [2]), 9)) { $0["slice_qp_delta"] = 90 }.bytes), ("cut", Array(next(aP(2, [2]), 9).bytes.dropLast(3)))] {
            trial = Trial()
            _ = trial.frame(anIDR)
            let frame = packed([aP(2, [2]).bytes, next(aP(2, [2]), 5).bytes, next(aP(2, [2]), 9).bytes])
            expect("a P whose last slice is \(name)", trial.frame(name == "cut" ? Array(frame.dropLast(3)) : packed([aP(2, [2]).bytes, next(aP(2, [2]), 5).bytes, last, next(aP(2, [2]), 12).bytes])).hasPrefix("decode") ? "taken" : "refused", "refused")
            expect("what is made from it, last slice \(name)", trial.tried(aP(4, [2])), "missingReference list_entry_l0")
            expect("what is not, last slice \(name)", trial.frame(aP(4, [4])), "decode")
        }
        // The same with a dependent segment, and with tiles, whose places are not in the order of the rows: the P that misses its reference takes no other with it
        let dependent = change(aPPS) { $0["dependent_slice_segments_enabled_flag"] = 1 }, two = change(aPPS) {
            $0["tiles_enabled_flag"] = 1
            $0.add(after: "entropy_coding_sync_enabled_flag", [.ue("num_tile_columns_minus1", 1), .ue("num_tile_rows_minus1", 0), .f("uniform_spacing_flag", 1), .f("loop_filter_across_tiles_enabled_flag", 0)])
        }
        func points(_ unit: Unit, _ more: [Field] = []) -> Unit { var unit = unit; unit.fields += [.ue("num_entry_point_offsets", more.isEmpty ? 0 : 1)] + more; return unit }
        for (name, pps, key, frame) in [("a dependent segment", dependent, anIDR, { () -> [Unit] in
            var last = aP(3, [1])
            last["first_slice_segment_in_pic_flag"] = 0
            last.add(after: "slice_pic_parameter_set_id", [.f("dependent_slice_segment_flag", 1), .u("slice_segment_address", 5, 9)])
            let k = last.fields.firstIndex { $0.name == "slice_segment_address" }!
            last.fields = Array(last.fields[...k])
            return [aP(3, [1]), last]
        }()), ("tiles", two, points(anIDR, [.ue("offset_len_minus1", 7), .u("entry_point_offset_minus1", 8, 1)]), [points(aP(3, [1])), points(next(aP(3, [1]), 16, 7)), points(next(aP(3, [1]), 8, 7))])] {
            trial = Trial(name == "tiles" ? change(aSPS) {
                $0["pic_width_in_luma_samples"] = 1024
                $0["pic_height_in_luma_samples"] = 512
            } : aSPS, pps)
            expect("key picture before \(name)", trial.frame(key), "decode")
            expect("a P that misses its reference, with \(name)", trial.frame(packed(frame.map(\.bytes))), "missingReference list_entry_l0")
            expect("no key picture is needed behind it, with \(name)", "\(trial.film.needsKeyPicture)", "false")
        }
        // Slices that do not say so are another picture's: another order count, a place that is not behind the last one, another set
        let five = next(aP(2, [2]), 5)
        for (name, other) in [("another order count", next(aP(9, [9]), 12)), ("a place before", next(aP(2, [2]), 3)), ("the same place", five), ("another set", change(next(aP(2, [2]), 12)) { $0["slice_pic_parameter_set_id"] = 7 })] {
            for (why, own) in [("a broken slice", [aP(2, [2]).bytes, five.bytes, change(next(aP(2, [2]), 9)) { $0["slice_qp_delta"] = 90 }.bytes]), ("an earlier loss", [aP(2, [1]).bytes, next(aP(2, [1]), 5).bytes])] {
                trial = Trial()
                _ = trial.frame(anIDR)
                _ = trial.frame(packed(own + [(why == "an earlier loss" && name == "the same place" ? next(aP(2, [1]), 5) : other).bytes]))
                expect("after \(why) and a slice with \(name)", trial.frame(aP(4, [4])), base)
            }
        }

        // What the film goes on behind: pictures that no other's numbers are counted from, and frames that are only missing something
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("a picture with a broken slice, and more", trial.frame(small, change(next(small, 3)) { $0["slice_qp_delta"] = 90 }, next(small, 5), next(small, 9)), "outOfRange slice_qp_delta")
        expect("the film goes on behind it", trial.frame(aP(2, [2])), "decode")
        expect("a P of three slices that misses its reference", trial.frame(aP(4, [1]), next(aP(4, [1]), 5), next(aP(4, [1]), 9)), "missingReference list_entry_l0")
        expect("no key picture is needed behind that", "\(trial.film.needsKeyPicture)", "false")
        // An undamaged film that a program enters amid it: the P before the CRA have three slices, and no picture is missing for its leading ones
        trial = Trial()
        expect("entered at a P of three slices", trial.frame(aP(4), next(aP(4), 5), next(aP(4), 9)), base)
        expect("the CRA behind it", trial.frame(aCRA(8)), "decode")
        expect("its leading picture", trial.frame(aP(6, [8], type: 8)), "skip")

        // A cut: behind it the sequence can have ended, and nobody sees it. A CRA begins anew then, and what its leading pictures miss is an error; any other picture says that it did not end
        func cutP() -> [UInt8] { Array(packed([aP(8, [8]).bytes, next(aP(8, [8]), 9).bytes]).dropLast(2)) }
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(cutP())
        expect("a CRA behind a cut", trial.frame(aCRA(12)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode true")
        expect("its leading picture", trial.frame(aP(10, [10], type: 9)), "missingReference nal_unit_type")
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(cutP())
        expect("a P behind a cut", trial.frame(aP(9, [9])), "decode")
        expect("a CRA behind that", trial.frame(aCRA(12)) + " \(trial.picture.context.NoRaslOutputFlag)", "decode false")

        // Something that nobody can read, and then sets: it can have been one, too. The very ones that are known are no loss
        let noHeader: [UInt8] = [0x80 | 35 << 1, 1, 0x50], eight = change(aPPS) { $0["init_qp_minus26"] = 8 }
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(bytes([33 << 1], eight.bytes, anIDR.bytes))
        expect("a sequence set of one byte, then a picture set", trial.frame(eight, anIDR), "noSuchSet pps_seq_parameter_set_id")
        trial = Trial()
        expect("an unreadable unit before the known sets", trial.frame(bytes(noHeader, aVPS.bytes, aSPS.bytes, aPPS.bytes + [0, 0], anIDR.bytes)), "outOfRange forbidden_zero_bit")
        expect("they are still there", trial.frame(anIDR), "decode")
        trial = Trial()
        _ = trial.frame(eight, anIDR)
        _ = trial.frame(Array(packed([Unit(39, [.u("x", 8, 5), .u("y", 8, 5)]).bytes]).dropLast(1)))
        expect("a cut message before any slice", trial.frame(anIDR), "noSuchSet slice_pic_parameter_set_id")

        // A unit that nobody can read among known sets: the kind that is missing beside them was that one, and the picture may have needed it
        for (name, header) in [("no temporal layer", [0, 0]), ("the forbidden bit", [0xff, 1])] as [(String, [UInt8])] {
            for (kind, units, want) in [("sequence", [aVPS.bytes, header + [0x50], aPPS.bytes], "noSuchSet pps_seq_parameter_set_id"), ("picture", [aVPS.bytes, aSPS.bytes, header + [0x50]], "noSuchSet slice_pic_parameter_set_id"),
                                        ("picture, without a video", [aSPS.bytes, header + [0x50]], "decode"), ("video", [header + [0x50], aSPS.bytes, aPPS.bytes], "decode"),
                                        ("sequence, with a picture set alone", [header + [0x50], aPPS.bytes], "decode"), ("no", [aVPS.bytes, aSPS.bytes, aPPS.bytes, header + [0x50]], "decode")] {
                trial = Trial()
                _ = trial.frame(anIDR)
                expect("\(name) where the \(kind) set was", trial.frame(packed(units + [anIDR.bytes])).hasPrefix("outOfRange") ? "refused" : "taken", "refused")
                expect("a key picture behind it: \(kind), \(name)", trial.tried(anIDR), want)
                expect("sets come in frames then: \(kind), \(name)", "\(trial.film.setsInFrames)", want == "decode" ? "0" : kind == "sequence" ? "2" : "4")
                expect("with all sets: \(kind), \(name)", trial.frame(aVPS, aSPS, aPPS, anIDR), "decode")
            }
        }

        // Whatever the broken unit says it is: here a slice. And not in a film's first frame, which has the record's sets once more
        let wide = change(aSPS) { $0["pic_width_in_luma_samples"] = 832 }.bytes
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("a sequence set that says it is a slice", trial.frame(packed([aVPS.bytes, [2] + wide.dropFirst(), aPPS.bytes, anIDR.bytes])).hasPrefix("decode") ? "taken" : "refused", "refused")
        expect("a key picture behind it: not with the old one", trial.frame(anIDR), "noSuchSet pps_seq_parameter_set_id")
        trial = Trial()
        expect("a unit without a layer among the first frame's sets", trial.frame(packed([aVPS.bytes, [0, 0, 0x50], aPPS.bytes, anIDR.bytes])), "outOfRange nuh_temporal_id_plus1")
        expect("the film goes on with the record's sets", trial.frame(anIDR), "decode")
        // Kinds of sets that never came within a frame stay, whatever nobody could read: they would never come again
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(change(aPPS) { $0["init_qp_minus26"] = 1 }, aP(1))
        trial.film.lostUnknown()
        expect("the picture sets are gone", trial.tried(anIDR), "noSuchSet slice_pic_parameter_set_id")
        expect("and the others are not", trial.frame(aPPS, anIDR) + " \(trial.picture.vps.vps_base_layer_internal_flag)", "decode true")
        // Only the sets of that very frame count
        trial = Trial()
        expect("a video set and a key picture", trial.frame(aVPS, anIDR), "decode")
        expect("a unit without a layer in the next frame", trial.frame(packed([aP(1).bytes, [0, 0, 0x50]])).hasPrefix("outOfRange") ? "refused" : "taken", "refused")
        expect("a key picture behind it finds its sets", trial.frame(anIDR), "decode")

        // A frame without a picture where only a key picture can come: that one is lost, and the next one's leading pictures miss it
        trial = Trial()
        expect("a key picture and the end", trial.frame(anIDR, Unit(36, [])), "decode")
        expect("a CRA of a reserved type", trial.frame(aCRA(8, type: 22)), "noPicture")
        expect("the next CRA", trial.frame(aCRA(16)), "decode")
        expect("its leading picture, which misses the first", trial.frame(aP(14, [6], type: 9)), "missingReference nal_unit_type")
        // An end has nothing behind its header. One that has was perhaps a key picture, and another end is none
        for (name, end, want) in [("a CRA that says it is an end", aCRA(8, type: 36), "missingReference nal_unit_type"), ("one more end", Unit(37, []), "skip"), ("an end with zeros", Unit(37, []), "skip"), ("a stop bit and more", Unit(37, []), "missingReference nal_unit_type")] {
            trial = Trial()
            _ = trial.frame(anIDR, Unit(36, []))
            expect(name, trial.frame(name == "one more end" ? packed([[37 << 1, 1]]) : name == "an end with zeros" ? packed([[37 << 1, 1, 0, 0]]) : name == "a stop bit and more" ? packed([[37 << 1, 1, 0x80, 0x80]]) : packed([end.bytes])), "noPicture")
            expect("the CRA behind \(name)", trial.frame(aCRA(16)), "decode")
            expect("its leading picture, behind \(name)", trial.frame(aP(14, [6], type: 9)), want)
        }
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("a jump to a frame without a picture", trial.frame(packed([message]), entered: true), "noPicture")
        expect("the CRA behind that", trial.frame(aCRA(16)), "decode")
        expect("its leading picture, which nobody expects", trial.frame(aP(14, [6], type: 9)), "skip")

        // A film may begin with its sets alone, but not with anything else
        for (name, first, want) in [("its sets", [aVPS.bytes, aSPS.bytes, aPPS.bytes], "skip"), ("a reserved type", [aCRA(8, type: 22).bytes], "missingReference nal_unit_type")] {
            trial = Trial()
            expect("a film that begins with \(name)", trial.frame(packed(first)), "noPicture")
            expect("the CRA behind \(name), at the beginning", trial.frame(aCRA(16)), "decode")
            expect("its leading picture, behind \(name)", trial.frame(aP(14, [6], type: 9)), want)
        }

        // An end by itself is no picture that is lost, also where only a key picture can come
        trial = Trial()
        _ = trial.frame(anIDR)
        expect("an end by itself", trial.frame(Unit(36, [])), "noPicture")
        expect("a CRA behind it", trial.frame(aCRA(12)), "decode")
        expect("its leading picture is skipped", trial.frame(aP(10, [10], type: 9)), "skip")

        // Sets: forgotten behind something that nobody can read, if any came within the frames, and else not, as they would never come again
        trial = Trial()
        _ = trial.frame(anIDR)
        _ = trial.frame(p1.bytes.isEmpty ? [] : packed([p1.bytes]) + [0, 0, 0])
        expect("sets in the record alone", trial.frame(anIDR), "decode")
        _ = trial.frame(aPPS, aP(1))
        expect("the known set again is no other", "\(trial.film.setsInFrames)", "0")
        _ = trial.frame(change(aPPS) { $0["pps_pic_parameter_set_id"] = 7 }, aP(2))
        expect("another one is", "\(trial.film.setsInFrames)", "4")
        _ = trial.frame(packed([aP(3).bytes]) + [0, 0, 0])
        expect("sets that came in a frame", trial.tried(anIDR), "noSuchSet slice_pic_parameter_set_id")
        expect("the sequence set stays, as none ever came in a frame", trial.tried(aPPS, anIDR), "decode")
        expect("both", trial.frame(aSPS, aPPS, anIDR), "decode")
        trial.film.lostUnknown()
        expect("sets, after a frame that nobody read", trial.frame(anIDR), "noSuchSet slice_pic_parameter_set_id")
        trial = Trial()
        _ = trial.frame(anIDR)
        trial.film.lostUnknown()
        expect("sets in the record, after a frame that nobody read", trial.frame(anIDR), "decode")
    }

    /// Rules that no other test here looks at. They were found by putting mistakes into the parser on purpose
    func testSingleRules() {
        let layered = change(aSPS) {
            $0["sps_max_sub_layers_minus1"] = 1
            $0.add(after: "general_level_idc", [.f("a", 0), .f("b", 0), .u("reserved", 14, 0)])
            $0.add(after: "sps_max_latency_increase_plus1", [.ue("buffering.1", 4), .ue("reorder.1", 0), .ue("latency.1", 0)])
        }
        let base = "noKeyPictureYet nal_unit_type", brokenPPS = change(aPPS) { $0["pps_cb_qp_offset"] = 13 }, message = Unit(39, [.u("x", 8, 5), .u("y", 8, 5)])
        let otherVPS = change(aVPS) { $0["vps_max_latency_increase_plus1"] = 1 }, p2 = aP(2, [2]), brokenP = change(next(aP(2, [2]), 5)) { $0["slice_qp_delta"] = 90 }
        func begun(_ sps: Unit = aSPS, _ pps: Unit = aPPS) -> Trial {
            var trial = Trial(sps, pps)
            expect("the key picture before it", trial.frame(anIDR), "decode")
            return trial
        }
        func refused(_ name: String, _ trial: inout Trial, _ frame: [UInt8], entered: Bool = false) {
            let said = trial.frame(frame, entered: entered)
            expect(name, said == "decode" || said == "skip" ? said : "refused", "refused")
        }
        func needs(_ trial: Trial) -> String { "\(trial.film.needsKeyPicture)" }

        // A unit of one byte whose bits would be those of another layer
        var trial = begun()
        refused("a unit of one byte, 1", &trial, packed([aP(1).bytes, [1], message.bytes]))
        expect("a P behind it", trial.frame(p2), base)
        // A set behind a refusal, and one whose header is broken: its kind is lost, in a film whose sets came in the record alone, too
        trial = begun()
        refused("another video set behind a broken slice", &trial, packed([change(aP(1)) { $0["slice_qp_delta"] = 90 }.bytes, otherVPS.bytes, aSPS.bytes, aPPS.bytes]))
        expect("only that kind changes in this film", "\(trial.film.setsInFrames)", "1")
        expect("no video set is there then", trial.frame(anIDR) + " \(trial.picture.vps.vps_base_layer_internal_flag)", "decode false")
        for (type, want) in [(32, "decode false"), (33, "noSuchSet pps_seq_parameter_set_id"), (34, "noSuchSet slice_pic_parameter_set_id")] {
            trial = begun()
            refused("a set of type \(type) and no temporal layer", &trial, packed([aP(1).bytes, [UInt8(type << 1), 0, 0x50]]))
            let said = trial.frame(anIDR)
            expect("a key picture behind it, \(type)", said == "decode" ? said + " \(trial.picture.vps.vps_base_layer_internal_flag)" : said, want)
        }
        // A video set within a frame, whether it can be read or not
        for (name, set) in [("another", otherVPS), ("a broken", change(aVPS) { $0.fields.removeLast(3) })] {
            trial = begun()
            expect("\(name) video set in a frame", trial.frame(set, anIDR), "decode")
            expect("\(name) video set says that those come in frames", "\(trial.film.setsInFrames)", "1")
        }

        // Behind a picture that is skipped: one of the same type, and one of another temporal layer
        let skipped = aP(6, [8], type: 8)
        trial = Trial()
        _ = trial.frame(aCRA(8))
        expect("two skipped pictures of one type", trial.frame(skipped, skipped), "secondPicture first_slice_segment_in_pic_flag")
        trial = Trial(layered)
        expect("a CRA with two layers", trial.frame(aCRA(8)), "decode")
        expect("a skipped picture and a slice of the upper layer", trial.frame(skipped, change(next(skipped, 5)) { $0.TemporalId = 1 }), "secondPicture first_slice_segment_in_pic_flag")

        // The last slice is refused only at the frame's end: nothing is behind that, and it is no other picture's
        let two = change(aPPS) {
            $0["tiles_enabled_flag"] = 1
            $0.add(after: "entropy_coding_sync_enabled_flag", [.ue("num_tile_columns_minus1", 1), .ue("num_tile_rows_minus1", 0), .f("uniform_spacing_flag", 1), .f("loop_filter_across_tiles_enabled_flag", 0)])
        }
        let one: [Field] = [.ue("num_entry_point_offsets", 1), .ue("offset_len_minus1", 7), .u("entry_point_offset_minus1", 8, 1)]
        trial = Trial(change(aSPS) {
            $0["pic_width_in_luma_samples"] = 1024
            $0["pic_height_in_luma_samples"] = 512
        }, two)
        expect("a key picture of two tiles", trial.frame(change(anIDR) { $0.fields += one }), "decode")
        expect("a last slice with an offset too many", trial.frame(change(aP(1)) { $0.fields += [.ue("num_entry_point_offsets", 0)] }, change(next(aP(1), 8, 7)) { $0.fields += one }), "wrongEntryPoints num_entry_point_offsets")
        expect("no key picture is needed behind it", needs(trial), "false")

        // Whose slice it is, in a frame that is refused
        trial = begun(layered)
        refused("a broken P, and a slice of a P of the upper layer", &trial, packed([p2.bytes, brokenP.bytes, change(next(aP(3, [1]), 7)) { $0.TemporalId = 1 }.bytes]))
        expect("a P of the upper layer is no base", trial.frame(aP(4, [4])), "decode")
        trial = begun()
        refused("a P that is broken before its number", &trial, packed([change(aP(2)) { $0["slice_type"] = 9 }.bytes, next(aP(256, [100]), 9).bytes]))
        expect("a P behind that", trial.frame(aP(3, [3])), base)
        // Refused before its sets were looked up: of its second slice nothing can be asked, as there is no picture yet to count blocks in
        trial = begun()
        refused("a key picture of an upper layer, in two slices", &trial, packed([change(anIDR) { $0.TemporalId = 1 }.bytes, change(next(anIDR, 9)) { $0.TemporalId = 1 }.bytes]))
        expect("a P behind that key picture", trial.frame(aP(3, [3])), base)
        trial = begun()
        for (poc, distance) in [(100, 100), (200, 100)] { _ = trial.frame(aP(poc, [distance])) }
        let turned = aP(256, [56])
        refused("a P with the lower bits 0, and a slice that is broken before them", &trial,
                packed([turned.bytes, change(next(turned, 5)) { $0["slice_qp_delta"] = 90 }.bytes, change(next(turned, 12)) { $0["slice_type"] = 9 }.bytes]))
        expect("that slice does not say whose it is", needs(trial), "true")
        trial = begun()
        refused("a broken set behind two slices, and a slice between those", &trial, packed([p2.bytes, next(p2, 14).bytes, brokenPPS.bytes, next(p2, 7).bytes]))
        expect("a place between them is another picture's", needs(trial), "true")
        trial = begun()
        refused("a broken set behind two slices, and a slice behind those", &trial, packed([p2.bytes, next(p2, 14).bytes, brokenPPS.bytes, next(p2, 20).bytes]))
        expect("a place behind them is not", needs(trial), "false")
        let dependent = change(aPPS) { $0["dependent_slice_segments_enabled_flag"] = 1 }
        var segment = next(p2, 9)
        segment.add(after: "slice_pic_parameter_set_id", [.f("dependent_slice_segment_flag", 1)])
        let k = segment.fields.firstIndex { $0.name == "slice_segment_address" }!
        segment.fields = Array(segment.fields[...k])
        trial = begun(aSPS, dependent)
        expect("a P with a dependent segment", trial.frame(p2, segment), "decode")
        trial = begun(aSPS, dependent)
        refused("a broken set, and a dependent segment", &trial, packed([p2.bytes, brokenPPS.bytes, segment.bytes]))
        expect("in a broken frame it does not say whose it is", needs(trial), "true")

        // What is cut
        trial = begun()
        refused("a cut message behind a P", &trial, Array(packed([p2.bytes, message.bytes]).dropLast(1)))
        expect("the next P", trial.frame(aP(4, [4])), "decode")
        // After a jump, amid the film: a cut slice is the refused picture's as a whole one is, and the P behind it says that no sequence ended there
        trial = begun()
        refused("a jump to a P whose second slice is cut", &trial, Array(packed([aP(4).bytes, next(aP(4), 5).bytes]).dropLast(2)), entered: true)
        expect("another P", trial.frame(aP(5)), base)
        expect("the CRA behind them", trial.frame(aCRA(8)), "decode")
        expect("its leading picture is skipped", trial.frame(skipped), "skip")
        // Without that P nobody knows what was behind the cut
        trial = begun()
        refused("a jump to a P with a cut message", &trial, Array(packed([aP(4).bytes, message.bytes]).dropLast(1)), entered: true)
        expect("the CRA behind the message", trial.frame(aCRA(8)), "decode")
        expect("its leading picture may miss something", trial.frame(skipped), "missingReference nal_unit_type")
    }

    /// More single rules. With `remembers` the parser goes on by itself between the frames, as it does while a helper lives
    func testMoreSingleRules() {
        let noHeader: [UInt8] = [0, 0, 0x50], otherVPS = change(aVPS) { $0["vps_max_latency_increase_plus1"] = 1 }, other = change(aPPS) { $0["init_qp_minus26"] = 9 }, noSPS = "noSuchSet pps_seq_parameter_set_id"
        func begun() -> Trial {
            var trial = Trial()
            expect("the key picture before it", trial.frame(anIDR), "decode")
            return trial
        }
        // Where a jump led to a picture that is no key picture, nothing is lost, also if it reads as one
        var trial = begun()
        expect("a jump to a key picture that says type 0", trial.frame(packed([[0, 1] + anIDR.bytes.dropFirst(2)]), entered: true), "noKeyPictureYet nal_unit_type")
        expect("the CRA behind it", trial.frame(aCRA(16)), "decode")
        expect("its leading picture", trial.frame(aP(14, [6], type: 9)), "skip")
        // Another sequence set came with the frame before
        trial = begun()
        expect("a P, and another sequence set behind it", trial.frame(aP(1), change(aSPS) { $0["sps_max_latency_increase_plus1"] = 1 }), "decode")
        expect("a picture of type 0 with that one", trial.frame(aP(2, [1], type: 0)), "setChanged sps_seq_parameter_set_id")
        expect("a P behind it, with the first one again", trial.frame(aSPS, aP(3, [2])), "noKeyPictureYet nal_unit_type")
        // It reads as a CRA, but as one that is made from another picture: there are none
        trial = begun()
        let from = change(aP(20, [1])) {
            $0["slice_type"] = 2
            $0.drop("num_ref_idx_active_override_flag", "five_minus_max_num_merge_cand")
            $0.add(after: "first_slice_segment_in_pic_flag", [.f("no_output_of_prior_pics_flag", 0)])
        }
        expect("such a CRA by itself", trial.tried(change(from) { $0.type = 21 }), "outOfRange used_by_curr_pic_flag")
        let said = trial.frame(packed([[0, 1] + change(from) { $0.type = 21 }.bytes.dropFirst(2)]))
        expect("the same that says type 0", said == "decode" || said == "skip" ? said : "refused", "refused")
        expect("the film goes on", trial.frame(aP(2, [2])), "decode")
        // What was in one frame counts for no other
        trial = Trial()
        trial.remembers = true
        expect("a key picture and the end", trial.frame(anIDR, Unit(36, [])), "decode")
        expect("a frame without a picture", trial.frame(aCRA(8, type: 22)), "noPicture")
        expect("the CRA behind that frame", trial.frame(aCRA(16)), "decode")
        expect("its leading picture may miss something", trial.frame(aP(14, [6], type: 9)), "missingReference nal_unit_type")
        trial = begun()
        trial.remembers = true
        expect("a video set and a P", trial.frame(aVPS, aP(1)), "decode")
        expect("a unit without a layer in the next frame", trial.frame(packed([aP(2).bytes, noHeader])), "outOfRange nuh_temporal_id_plus1")
        expect("a key picture finds its sets", trial.frame(anIDR), "decode")
        // A kind that is missing beside a video set: in a frame that is refused for an earlier loss only if something in it cannot be read
        let missing = aP(3, [1])
        trial = begun()
        expect("a P that misses its reference, without a sequence set", trial.frame(aVPS, aPPS, missing), "missingReference list_entry_l0")
        expect("nothing is lost with it", trial.frame(anIDR), "decode")
        trial = begun()
        expect("the same, and something that cannot be read", trial.frame(packed([aVPS.bytes, aPPS.bytes, missing.bytes, noHeader])), "missingReference list_entry_l0")
        expect("the sequence set is lost", trial.frame(anIDR), noSPS)
        trial = begun()
        expect("the sets behind what cannot be read", trial.frame(packed([noHeader, aVPS.bytes, aPPS.bytes, anIDR.bytes])), "outOfRange nuh_temporal_id_plus1")
        expect("the sequence set is lost here, too", trial.frame(anIDR), noSPS)
        // Sets come in the order of their types: a cut one hides those behind it, and what cannot be read hides those before
        trial = begun()
        expect("a picture set that is cut", trial.frame(Array(packed([other.bytes]).dropLast(1))), "badLength nalUnitLength")
        expect("only its kind is lost", trial.frame(aPPS, anIDR), "decode")
        trial = begun()
        expect("a new video set behind what cannot be read", trial.frame(packed([noHeader, otherVPS.bytes, aSPS.bytes, aPPS.bytes, anIDR.bytes])), "outOfRange nuh_temporal_id_plus1")
        expect("the others are there", trial.frame(anIDR), "decode")
        trial = begun()
        expect("a new video set", trial.frame(otherVPS, anIDR) + " \(trial.picture.vps.vps_base_layer_internal_flag)", "decode true")
        trial.film.lostUnknown()
        expect("only the video set is lost behind a frame that nobody read", trial.frame(anIDR) + " \(trial.picture.vps.vps_base_layer_internal_flag)", "decode false")
    }
}
