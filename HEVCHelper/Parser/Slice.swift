//
//  Slice.swift
//  The header of a slice segment, H.265 (V9, 09/2023), 7.3.6, and what follows from it for the picture: its order count (8.3.1), its set of references (8.3.2), its lists (8.3.4).
//  Only films that this driver takes come here: 4:2:0, without the range extension and the one for screen contents. What the standard has for others is left out.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

/// One picture of the reference picture set
struct Reference {
    var PicOrderCntVal = 0                          // if `whole` is false, only its lower bits
    var whole = true
    var longTerm = false
    var missing = true
    var id: UInt32 = 0                              // the kext's number for the frame with this picture; 0 if it is missing
}

/// The reference picture set, 8.3.2. Its five lists, one behind the other: StCurrBefore, StCurrAfter, LtCurr, StFoll, LtFoll. This picture may use only the first three; the others are
/// kept for later ones.
struct ReferenceSet {
    var entries: [16 of Reference] = .init(repeating: Reference())
    var NumPocStCurrBefore = 0, NumPocStCurrAfter = 0, NumPocLtCurr = 0, NumPocStFoll = 0, NumPocLtFoll = 0

    var NumPicTotalCurr: Int { NumPocStCurrBefore + NumPocStCurrAfter + NumPocLtCurr }
    var count: Int { NumPicTotalCurr + NumPocStFoll + NumPocLtFoll }
}

struct SliceSegment {
    var first_slice_segment_in_pic_flag = false
    var no_output_of_prior_pics_flag = false
    var slice_pic_parameter_set_id = 0
    var dependent_slice_segment_flag = false
    var slice_segment_address = 0

    // From here to slice_loop_filter_across_slices_enabled_flag, a dependent segment has the values of the slice that it belongs to
    var SliceAddrRs = 0
    var slice_type = 2                              // 0: B, 1: P, 2: I
    var pic_output_flag = true
    var slice_pic_order_cnt_lsb = 0
    var short_term_ref_pic_set_sps_flag = false
    var short_term_ref_pic_set_idx = 0
    var short_term_ref_pic_set_bits = 0             // length of st_ref_pic_set() in this header
    var num_long_term_sps = 0, num_long_term_pics = 0
    var slice_temporal_mvp_enabled_flag = false
    var slice_sao_luma_flag = false, slice_sao_chroma_flag = false
    var num_ref_idx_active_override_flag = false
    var num_ref_idx_active: [2 of Int] = .init(repeating: 0)                        // num_ref_idx_l0_active_minus1 + 1 and the same for l1. 0 for a list that the slice does not have
    var ref_pic_list_modification_flag: [2 of Bool] = .init(repeating: false)
    var list_entry: [2 of [15 of UInt8]] = .init(repeating: .init(repeating: 0))
    var RefPicList: [2 of [15 of UInt8]] = .init(repeating: .init(repeating: 0))    // places in ReferenceSet.entries
    var mvd_l1_zero_flag = false
    var cabac_init_flag = false
    var collocated_from_l0_flag = true
    var collocated_ref_idx = 0
    var ColPic = -1                                 // place in ReferenceSet.entries of the picture for collocated_ref_idx; -1: none
    var NoBackwardPredFlag = true                   // set in Film.swift, when the order counts of all references are known
    var pred_weight_table = false                   // whether the header has one. If not, the weights below are 1 and the rest 0
    var luma_log2_weight_denom = 0, ChromaLog2WeightDenom = 0
    var luma_weight_flag: [2 of [15 of Bool]] = .init(repeating: .init(repeating: false))
    var chroma_weight_flag: [2 of [15 of Bool]] = .init(repeating: .init(repeating: false))
    var LumaWeight: [2 of [15 of Int16]] = .init(repeating: .init(repeating: 1))
    var luma_offset: [2 of [15 of Int16]] = .init(repeating: .init(repeating: 0))
    var ChromaWeight: [2 of [15 of [2 of Int16]]] = .init(repeating: .init(repeating: .init(repeating: 1)))
    var ChromaOffset: [2 of [15 of [2 of Int16]]] = .init(repeating: .init(repeating: .init(repeating: 0)))
    var MaxNumMergeCand = 0
    var slice_qp_delta = 0
    var SliceQpY = 0
    var slice_cb_qp_offset = 0, slice_cr_qp_offset = 0
    var deblocking_filter_override_flag = false
    var slice_deblocking_filter_disabled_flag = false
    var slice_beta_offset_div2 = 0, slice_tc_offset_div2 = 0
    var slice_loop_filter_across_slices_enabled_flag = false

    var num_entry_point_offsets = 0
    var offset_len_minus1 = 0
    var first_entry_point = 0                       // where those of this segment begin in Picture.entryPoints
    var slice_segment_header_extension_length = 0

    // Places, in bytes of the frame as it came, so with the length fields and the emulation prevention bytes
    var unit_offset = 0                             // where the unit's header begins
    var NumBytesInNalUnit = 0
    var slice_segment_data_offset = 0               // where the coded data begins, always with a whole byte
    var slice_segment_header_bits = 0               // length of the unit's header and the segment's, up to the data, without emulation prevention bytes
}

/// What a slice has to know of its picture and of the film
struct SliceContext {
    var nal_unit_type = 0
    var TemporalId = 0
    var NoRaslOutputFlag = false
    var prevPicOrderCntVal = 0                      // the order count of prevTid0Pic, 8.3.1

    var IDR: Bool { nal_unit_type == 19 || nal_unit_type == 20 }
    var IRAP: Bool { nal_unit_type >= 16 && nal_unit_type <= 23 }

    /// The picture order count, 8.3.1
    func PicOrderCntVal(_ slice_pic_order_cnt_lsb: Int, _ MaxPicOrderCntLsb: Int) throws(Refusal) -> Int {
        if IRAP && NoRaslOutputFlag { return slice_pic_order_cnt_lsb }
        let prevPicOrderCntLsb = prevPicOrderCntVal & (MaxPicOrderCntLsb - 1)
        var PicOrderCntMsb = prevPicOrderCntVal - prevPicOrderCntLsb
        if slice_pic_order_cnt_lsb < prevPicOrderCntLsb && prevPicOrderCntLsb - slice_pic_order_cnt_lsb >= MaxPicOrderCntLsb / 2 {
            PicOrderCntMsb += MaxPicOrderCntLsb
        } else if slice_pic_order_cnt_lsb > prevPicOrderCntLsb && slice_pic_order_cnt_lsb - prevPicOrderCntLsb > MaxPicOrderCntLsb / 2 {
            PicOrderCntMsb -= MaxPicOrderCntLsb
        }
        return try inRange(PicOrderCntMsb + slice_pic_order_cnt_lsb)
    }
}

private func inRange(_ PicOrderCntVal: Int) throws(Refusal) -> Int {
    guard Int32(exactly: PicOrderCntVal) != nil else { throw Refusal(.outOfRange, .slice_pic_order_cnt_lsb, PicOrderCntVal) }
    return PicOrderCntVal
}

extension SliceSegment {
    /// The first elements: those that can be read before it is known which parameter sets count
    init(_ r: inout Bits, type: Int) throws(Refusal) {
        first_slice_segment_in_pic_flag = try r.flag(.first_slice_segment_in_pic_flag)
        if type >= 16 && type <= 23 { no_output_of_prior_pics_flag = try r.flag(.no_output_of_prior_pics_flag) }
        slice_pic_parameter_set_id = try r.ue(.slice_pic_parameter_set_id, 0...63)
    }

    /// The other elements. `before` is the segment before this one in the picture. `PicOrderCntVal` and `set` are written only for a slice, not for a dependent segment.
    /// This segment's entry points are added to `entryPoints`
    mutating func read(_ r: inout Bits, _ sps: SPS, _ pps: PPS, _ context: SliceContext, before: SliceSegment?,
                       PicOrderCntVal: inout Int, set: inout ReferenceSet, entryPoints: inout [Int]) throws(Refusal) {
        if !first_slice_segment_in_pic_flag {
            if pps.dependent_slice_segments_enabled_flag { dependent_slice_segment_flag = try r.flag(.dependent_slice_segment_flag) }
            slice_segment_address = try r.u(.slice_segment_address, ceilLog2(sps.PicSizeInCtbsY), 0...sps.PicSizeInCtbsY - 1)
        }
        if dependent_slice_segment_flag {
            guard let slice = before else { throw Refusal(.firstSliceMissing, .dependent_slice_segment_flag) }
            let own = self
            self = slice
            first_slice_segment_in_pic_flag = false
            no_output_of_prior_pics_flag = own.no_output_of_prior_pics_flag
            slice_pic_parameter_set_id = own.slice_pic_parameter_set_id
            dependent_slice_segment_flag = true
            slice_segment_address = own.slice_segment_address
            num_entry_point_offsets = 0
            offset_len_minus1 = 0
            slice_segment_header_extension_length = 0
        } else {
            SliceAddrRs = slice_segment_address
            try readSlice(&r, sps, pps, context, &PicOrderCntVal, &set)
        }

        first_entry_point = entryPoints.count
        if pps.tiles_enabled_flag || pps.entropy_coding_sync_enabled_flag {
            let most = pps.tiles_enabled_flag ? (pps.num_tile_columns_minus1 + 1) * (pps.num_tile_rows_minus1 + 1) - 1 : sps.PicHeightInCtbsY - 1
            num_entry_point_offsets = try r.ue(.num_entry_point_offsets, 0...most)
            if num_entry_point_offsets > 0 {
                guard entryPoints.count + num_entry_point_offsets <= Most.entryPoints else { throw Refusal(.wrongEntryPoints, .num_entry_point_offsets, num_entry_point_offsets) }
                offset_len_minus1 = try r.ue(.offset_len_minus1, 0...31)
                var firstByte = 0                                                   // (7-55)
                for _ in 0..<num_entry_point_offsets {
                    firstByte += try r.u(.entry_point_offset_minus1, offset_len_minus1 + 1) + 1
                    entryPoints.append(firstByte)
                }
            }
        }
        if pps.slice_segment_header_extension_present_flag {
            slice_segment_header_extension_length = try r.ue(.slice_segment_header_extension_length, 0...256)
            for _ in 0..<slice_segment_header_extension_length { _ = try r.u(.slice_segment_header_extension_data_byte, 8) }
        }
        try r.align()
        slice_segment_header_bits = r.at
    }

    /// The part that a dependent segment does not have
    private mutating func readSlice(_ r: inout Bits, _ sps: SPS, _ pps: PPS, _ context: SliceContext,
                                    _ PicOrderCntVal: inout Int, _ set: inout ReferenceSet) throws(Refusal) {
        for _ in 0..<pps.num_extra_slice_header_bits { _ = try r.flag(.slice_reserved_flag) }
        slice_type = try r.ue(.slice_type, 0...2)
        guard slice_type == 2 || !context.IRAP && sps.sps_max_dec_pic_buffering_minus1[context.TemporalId] > 0 else { throw Refusal(.outOfRange, .slice_type, slice_type) }
        if pps.output_flag_present_flag { pic_output_flag = try r.flag(.pic_output_flag) }
        set = ReferenceSet()
        if context.IDR {
            PicOrderCntVal = 0
        } else {
            slice_pic_order_cnt_lsb = try r.u(.slice_pic_order_cnt_lsb, sps.log2_max_pic_order_cnt_lsb_minus4 + 4)
            PicOrderCntVal = try context.PicOrderCntVal(slice_pic_order_cnt_lsb, sps.MaxPicOrderCntLsb)
            try readReferences(&r, sps, context, PicOrderCntVal, &set)
            if sps.sps_temporal_mvp_enabled_flag { slice_temporal_mvp_enabled_flag = try r.flag(.slice_temporal_mvp_enabled_flag) }
        }
        if sps.sample_adaptive_offset_enabled_flag {
            slice_sao_luma_flag = try r.flag(.slice_sao_luma_flag)
            slice_sao_chroma_flag = try r.flag(.slice_sao_chroma_flag)
        }
        if slice_type != 2 { try readInter(&r, pps, set) }

        slice_qp_delta = try r.se(.slice_qp_delta, -200...200)
        SliceQpY = 26 + pps.init_qp_minus26 + slice_qp_delta
        guard SliceQpY >= -sps.QpBdOffsetY && SliceQpY <= 51 else { throw Refusal(.outOfRange, .slice_qp_delta, slice_qp_delta) }
        if pps.pps_slice_chroma_qp_offsets_present_flag {
            slice_cb_qp_offset = try r.se(.slice_cb_qp_offset, max(-12, -12 - pps.pps_cb_qp_offset)...min(12, 12 - pps.pps_cb_qp_offset))
            slice_cr_qp_offset = try r.se(.slice_cr_qp_offset, max(-12, -12 - pps.pps_cr_qp_offset)...min(12, 12 - pps.pps_cr_qp_offset))
        }
        slice_deblocking_filter_disabled_flag = pps.pps_deblocking_filter_disabled_flag
        slice_beta_offset_div2 = pps.pps_beta_offset_div2
        slice_tc_offset_div2 = pps.pps_tc_offset_div2
        if pps.deblocking_filter_override_enabled_flag { deblocking_filter_override_flag = try r.flag(.deblocking_filter_override_flag) }
        if deblocking_filter_override_flag {
            slice_deblocking_filter_disabled_flag = try r.flag(.slice_deblocking_filter_disabled_flag)
            if !slice_deblocking_filter_disabled_flag {
                slice_beta_offset_div2 = try r.se(.slice_beta_offset_div2, -6...6)
                slice_tc_offset_div2 = try r.se(.slice_tc_offset_div2, -6...6)
            }
        }
        slice_loop_filter_across_slices_enabled_flag = pps.pps_loop_filter_across_slices_enabled_flag
        if pps.pps_loop_filter_across_slices_enabled_flag && (slice_sao_luma_flag || slice_sao_chroma_flag || !slice_deblocking_filter_disabled_flag) {
            slice_loop_filter_across_slices_enabled_flag = try r.flag(.slice_loop_filter_across_slices_enabled_flag)
        }
    }

    /// The reference picture set as the header has it: (7-52) and (8-5). Which of these pictures are there is looked up later (Film.begin())
    private mutating func readReferences(_ r: inout Bits, _ sps: SPS, _ context: SliceContext, _ PicOrderCntVal: Int, _ set: inout ReferenceSet) throws(Refusal) {
        let known = sps.st_ref_pic_set.count
        let short: ShortTermSet
        short_term_ref_pic_set_sps_flag = try r.flag(.short_term_ref_pic_set_sps_flag)
        if short_term_ref_pic_set_sps_flag {
            guard known > 0 else { throw Refusal(.outOfRange, .short_term_ref_pic_set_sps_flag, 1) }
            short_term_ref_pic_set_idx = try r.u(.short_term_ref_pic_set_idx, ceilLog2(known), 0...known - 1)
            short = sps.st_ref_pic_set[short_term_ref_pic_set_idx]
        } else {
            let start = r.at
            short = try ShortTermSet(&r, known: sps.st_ref_pic_set, inSlice: true, most: sps.sps_max_dec_pic_buffering_minus1[sps.sps_max_sub_layers_minus1])
            short_term_ref_pic_set_bits = r.at - start
        }
        // All of them and the current picture must have room in the decoded picture buffer. That also keeps every list below within its 16 places
        let room = sps.sps_max_dec_pic_buffering_minus1[sps.sps_max_sub_layers_minus1]
        guard short.NumDeltaPocs <= room else { throw Refusal(.outOfRange, .short_term_ref_pic_set_idx, short.NumDeltaPocs) }

        var long: [16 of Reference] = .init(repeating: Reference()), longUsed: [16 of Bool] = .init(repeating: false), longs = 0
        if sps.long_term_ref_pics_present_flag {
            let left = max(0, sps.sps_max_dec_pic_buffering_minus1[context.TemporalId] - short.NumDeltaPocs)
            if sps.num_long_term_ref_pics_sps > 0 { num_long_term_sps = try r.ue(.num_long_term_sps, 0...min(left, sps.num_long_term_ref_pics_sps)) }
            num_long_term_pics = try r.ue(.num_long_term_pics, 0...left - num_long_term_sps)
            longs = num_long_term_sps + num_long_term_pics
            var DeltaPocMsbCycleLt = 0
            for i in 0..<longs {
                if i < num_long_term_sps {
                    let lt_idx_sps = try r.u(.lt_idx_sps, ceilLog2(sps.num_long_term_ref_pics_sps), 0...sps.num_long_term_ref_pics_sps - 1)
                    long[i].PicOrderCntVal = sps.lt_ref_pic_poc_lsb_sps[lt_idx_sps]
                    longUsed[i] = sps.used_by_curr_pic_lt_sps_flag[lt_idx_sps]
                } else {
                    long[i].PicOrderCntVal = try r.u(.poc_lsb_lt, sps.log2_max_pic_order_cnt_lsb_minus4 + 4)
                    longUsed[i] = try r.flag(.used_by_curr_pic_lt_flag)
                }
                long[i].longTerm = true
                long[i].whole = try r.flag(.delta_poc_msb_present_flag)
                if i == 0 || i == num_long_term_sps { DeltaPocMsbCycleLt = 0 }
                if long[i].whole {
                    DeltaPocMsbCycleLt += try r.ue(.delta_poc_msb_cycle_lt, 0...1 << (28 - sps.log2_max_pic_order_cnt_lsb_minus4))
                    long[i].PicOrderCntVal = try inRange(long[i].PicOrderCntVal + PicOrderCntVal - DeltaPocMsbCycleLt * sps.MaxPicOrderCntLsb - slice_pic_order_cnt_lsb)
                }
            }
        }

        var places = 0
        func add(_ entry: Reference) {
            set.entries[places] = entry
            places += 1
        }
        func addShort(used: Bool, before: Bool) throws(Refusal) -> Int {
            let start = places
            for i in 0..<(before ? short.NumNegativePics : short.NumPositivePics) where (before ? short.UsedByCurrPicS0[i] : short.UsedByCurrPicS1[i]) == used {
                add(Reference(PicOrderCntVal: try inRange(PicOrderCntVal + Int(before ? short.DeltaPocS0[i] : short.DeltaPocS1[i]))))
            }
            return places - start
        }
        func addLong(used: Bool) -> Int {
            let start = places
            for i in 0..<longs where longUsed[i] == used { add(long[i]) }
            return places - start
        }
        set.NumPocStCurrBefore = try addShort(used: true, before: true)
        set.NumPocStCurrAfter = try addShort(used: true, before: false)
        set.NumPocLtCurr = addLong(used: true)
        set.NumPocStFoll = try addShort(used: false, before: true) + addShort(used: false, before: false)
        set.NumPocLtFoll = addLong(used: false)

        // No picture may be in it twice, nor the current one
        let mask = sps.MaxPicOrderCntLsb - 1
        for i in 0..<set.count where set.entries[i].longTerm {
            let one = set.entries[i]
            guard !one.whole || one.PicOrderCntVal != PicOrderCntVal else { throw Refusal(.doubleReference, .delta_poc_msb_cycle_lt, PicOrderCntVal) }
            for j in 0..<set.count where j != i {
                let other = set.entries[j].PicOrderCntVal
                guard one.PicOrderCntVal != (one.whole ? other : other & mask) else { throw Refusal(.doubleReference, .poc_lsb_lt, other) }
            }
        }
    }

    /// The elements that only P and B slices have
    private mutating func readInter(_ r: inout Bits, _ pps: PPS, _ set: ReferenceSet) throws(Refusal) {
        let B = slice_type == 0, lists = B ? 2 : 1
        let total = set.NumPicTotalCurr
        guard total > 0 && total <= 8 else { throw Refusal(.outOfRange, .slice_type, total) }      // the limit of 8 is from A.4.1 e)
        num_ref_idx_active[0] = pps.num_ref_idx_l0_default_active_minus1 + 1
        if B { num_ref_idx_active[1] = pps.num_ref_idx_l1_default_active_minus1 + 1 }
        num_ref_idx_active_override_flag = try r.flag(.num_ref_idx_active_override_flag)
        if num_ref_idx_active_override_flag {
            num_ref_idx_active[0] = try r.ue(.num_ref_idx_l0_active_minus1, 0...14) + 1
            if B { num_ref_idx_active[1] = try r.ue(.num_ref_idx_l1_active_minus1, 0...14) + 1 }
        }

        // 7.3.6.2 and 8.3.4. The standard's temporary list repeats the three lists of the set until it is long enough. For list 1 the pictures before and after change places
        for X in 0..<lists {
            if pps.lists_modification_present_flag && total > 1 {
                ref_pic_list_modification_flag[X] = try r.flag(X == 0 ? .ref_pic_list_modification_flag_l0 : .ref_pic_list_modification_flag_l1)
            }
            for i in 0..<num_ref_idx_active[X] {
                var place = i % total
                if ref_pic_list_modification_flag[X] {
                    place = try r.u(X == 0 ? .list_entry_l0 : .list_entry_l1, ceilLog2(total), 0...total - 1)
                    list_entry[X][i] = UInt8(place)
                }
                let short = set.NumPocStCurrBefore + set.NumPocStCurrAfter
                if X == 1 && place < short { place = (place + set.NumPocStCurrBefore) % short }
                RefPicList[X][i] = UInt8(place)
            }
        }

        if B { mvd_l1_zero_flag = try r.flag(.mvd_l1_zero_flag) }
        if pps.cabac_init_present_flag { cabac_init_flag = try r.flag(.cabac_init_flag) }
        if slice_temporal_mvp_enabled_flag {
            if B { collocated_from_l0_flag = try r.flag(.collocated_from_l0_flag) }
            let X = collocated_from_l0_flag ? 0 : 1
            if num_ref_idx_active[X] > 1 { collocated_ref_idx = try r.ue(.collocated_ref_idx, 0...num_ref_idx_active[X] - 1) }
            ColPic = Int(RefPicList[X][collocated_ref_idx])
        }
        if B ? pps.weighted_bipred_flag : pps.weighted_pred_flag { try readWeights(&r, lists) }
        MaxNumMergeCand = 5 - (try r.ue(.five_minus_max_num_merge_cand, 0...4))
    }

    /// pred_weight_table(), 7.3.6.3. The offsets are for 8 bits, whatever the depth, as films with high_precision_offsets_enabled_flag are refused. No reference has the order count of the
    /// current picture, so the flags are there for each one
    private mutating func readWeights(_ r: inout Bits, _ lists: Int) throws(Refusal) {
        pred_weight_table = true
        luma_log2_weight_denom = try r.ue(.luma_log2_weight_denom, 0...7)
        ChromaLog2WeightDenom = luma_log2_weight_denom + (try r.se(.delta_chroma_log2_weight_denom, -luma_log2_weight_denom...7 - luma_log2_weight_denom))
        var sum = 0
        for X in 0..<lists {
            for i in 0..<num_ref_idx_active[X] { luma_weight_flag[X][i] = try r.flag(X == 0 ? .luma_weight_l0_flag : .luma_weight_l1_flag) }
            for i in 0..<num_ref_idx_active[X] { chroma_weight_flag[X][i] = try r.flag(X == 0 ? .chroma_weight_l0_flag : .chroma_weight_l1_flag) }
            for i in 0..<num_ref_idx_active[X] {
                LumaWeight[X][i] = Int16(1 << luma_log2_weight_denom)
                if luma_weight_flag[X][i] {
                    sum += 1
                    LumaWeight[X][i] += Int16(try r.se(X == 0 ? .delta_luma_weight_l0 : .delta_luma_weight_l1, -128...127))
                    luma_offset[X][i] = Int16(try r.se(X == 0 ? .luma_offset_l0 : .luma_offset_l1, -128...127))
                }
                for j in 0..<2 {
                    ChromaWeight[X][i][j] = Int16(1 << ChromaLog2WeightDenom)
                    guard chroma_weight_flag[X][i] else { continue }
                    sum += 1
                    let weight = 1 << ChromaLog2WeightDenom + (try r.se(X == 0 ? .delta_chroma_weight_l0 : .delta_chroma_weight_l1, -128...127))
                    let delta = try r.se(X == 0 ? .delta_chroma_offset_l0 : .delta_chroma_offset_l1, -512...511)
                    ChromaWeight[X][i][j] = Int16(weight)
                    ChromaOffset[X][i][j] = Int16(max(-128, min(127, 128 + delta - (128 * weight) >> ChromaLog2WeightDenom)))         // (7-58)
                }
            }
        }
        guard sum <= 24 else { throw Refusal(.outOfRange, .luma_weight_l0_flag, sum) }
    }
}
