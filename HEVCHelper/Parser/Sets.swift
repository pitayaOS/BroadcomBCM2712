//
//  Sets.swift
//  The parameter sets of H.265 (V9, 09/2023): 7.3.2.1 to 7.3.2.3, 7.3.3, 7.3.4, 7.3.7 and annex E. The names of the elements are the standard's. What is only for a screen or a
//  network, above all the numbers for the hypothetical reference decoder, is read, as other elements come behind it, but not kept.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

struct ProfileTierLevel {
    var general_profile_space = 0
    var general_tier_flag = false
    var general_profile_idc = 0
    var general_profile_compatibility_flags = 0     // flag j is bit 31 - j, in the order in which they come
    var general_level_idc = 0

    /// Whether the film says that a decoder of this profile can play it
    func says(_ profile: Int) -> Bool { general_profile_idc == profile || general_profile_compatibility_flags >> (31 - profile) & 1 == 1 }
}

struct VPS {
    var vps_video_parameter_set_id = 0
    var vps_base_layer_internal_flag = false, vps_base_layer_available_flag = false
    var vps_max_layers_minus1 = 0
    var vps_max_sub_layers_minus1 = 0
    var vps_temporal_id_nesting_flag = false
}

/// One candidate for the short-term references, 7.4.8: S0 are the pictures before the current one, nearest first, S1 those after it
struct ShortTermSet {
    var NumNegativePics = 0, NumPositivePics = 0
    var DeltaPocS0: [16 of Int32] = .init(repeating: 0), DeltaPocS1: [16 of Int32] = .init(repeating: 0)
    var UsedByCurrPicS0: [16 of Bool] = .init(repeating: false), UsedByCurrPicS1: [16 of Bool] = .init(repeating: false)

    var NumDeltaPocs: Int { NumNegativePics + NumPositivePics }

    mutating func addNegative(_ delta: Int, _ used: Bool) throws(Refusal) {
        guard NumDeltaPocs < 16 else { throw Refusal(.outOfRange, .num_negative_pics, NumDeltaPocs + 1) }
        DeltaPocS0[NumNegativePics] = Int32(delta)
        UsedByCurrPicS0[NumNegativePics] = used
        NumNegativePics += 1
    }

    mutating func addPositive(_ delta: Int, _ used: Bool) throws(Refusal) {
        guard NumDeltaPocs < 16 else { throw Refusal(.outOfRange, .num_positive_pics, NumDeltaPocs + 1) }
        DeltaPocS1[NumPositivePics] = Int32(delta)
        UsedByCurrPicS1[NumPositivePics] = used
        NumPositivePics += 1
    }
}

/// ScalingList[sizeId][matrixId][i], in the order of the standard's scan (6.5.3), and as `dc` ScalingFactor[sizeId][matrixId][0][0] for the two large sizes.
/// Of the largest size, 4:2:0 has only the matrices 0 and 3; the others keep what they have at the start
struct ScalingLists {
    var ScalingList: [4 of [6 of [64 of UInt8]]] = .init(repeating: .init(repeating: .init(repeating: 16)))
    var dc: [4 of [6 of UInt8]] = .init(repeating: .init(repeating: 16))

    /// The default lists, tables 7-5 and 7-6
    static let standard: ScalingLists = {
        var lists = ScalingLists()
        for sizeId in 1..<4 { for matrixId in 0..<6 { lists.setDefault(sizeId, matrixId) } }
        return lists
    }()

    private static let intra: [64 of UInt8] = [
        16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 16, 17, 16, 17, 18, 17, 18, 18, 17, 18, 21, 19, 20, 21, 20, 19, 21, 24, 22, 22, 24,
        24, 22, 22, 24, 25, 25, 27, 30, 27, 25, 25, 29, 31, 35, 35, 31, 29, 36, 41, 44, 41, 36, 47, 54, 54, 47, 65, 70, 65, 88, 88, 115]
    private static let inter: [64 of UInt8] = [
        16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 17, 17, 17, 17, 18, 18, 18, 18, 18, 18, 20, 20, 20, 20, 20, 20, 20, 24, 24, 24, 24,
        24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 28, 28, 28, 28, 28, 28, 33, 33, 33, 33, 33, 41, 41, 41, 41, 54, 54, 54, 71, 71, 91]

    private mutating func setDefault(_ sizeId: Int, _ matrixId: Int) {
        ScalingList[sizeId][matrixId] = sizeId == 0 ? .init(repeating: 16) : matrixId < 3 ? Self.intra : Self.inter
        dc[sizeId][matrixId] = 16
    }

    /// scaling_list_data(), with prediction and defaults filled in
    init(_ r: inout Bits) throws(Refusal) {
        for sizeId in 0..<4 {
            let step = sizeId == 3 ? 3 : 1
            for matrixId in stride(from: 0, to: 6, by: step) {
                if try !r.flag(.scaling_list_pred_mode_flag) {
                    let delta = try r.ue(.scaling_list_pred_matrix_id_delta, 0...matrixId / step)
                    if delta == 0 {
                        setDefault(sizeId, matrixId)
                    } else {
                        ScalingList[sizeId][matrixId] = ScalingList[sizeId][matrixId - delta * step]
                        dc[sizeId][matrixId] = dc[sizeId][matrixId - delta * step]
                    }
                    continue
                }
                var nextCoef = 8
                if sizeId > 1 {
                    nextCoef = try r.se(.scaling_list_dc_coef_minus8, -7...247) + 8
                    dc[sizeId][matrixId] = UInt8(nextCoef)
                }
                for i in 0..<min(64, 1 << (4 + sizeId << 1)) {
                    nextCoef = (nextCoef + (try r.se(.scaling_list_delta_coef, -128...127)) + 256) % 256
                    guard nextCoef > 0 else { throw Refusal(.outOfRange, .scaling_list_delta_coef) }
                    ScalingList[sizeId][matrixId][i] = UInt8(nextCoef)
                }
            }
        }
    }

    init() {}
}

/// The parts of the VUI (E.2.1) that are kept: what a program may want to know
struct VUI {
    var video_full_range_flag = false
    var colour_primaries = 2, transfer_characteristics = 2, matrix_coeffs = 2       // 2: not specified
    var chroma_sample_loc_type_top_field = 0, chroma_sample_loc_type_bottom_field = 0
    var field_seq_flag = false
}

struct SPS {
    var sps_video_parameter_set_id = 0
    var sps_max_sub_layers_minus1 = 0
    var sps_temporal_id_nesting_flag = false
    var profile = ProfileTierLevel()
    var sps_seq_parameter_set_id = 0
    var chroma_format_idc = 0
    var separate_colour_plane_flag = false
    var pic_width_in_luma_samples = 0, pic_height_in_luma_samples = 0
    var conf_win_left_offset = 0, conf_win_right_offset = 0, conf_win_top_offset = 0, conf_win_bottom_offset = 0
    var bit_depth_luma_minus8 = 0, bit_depth_chroma_minus8 = 0
    var log2_max_pic_order_cnt_lsb_minus4 = 0
    var sps_max_dec_pic_buffering_minus1: [7 of Int] = .init(repeating: 0)
    var sps_max_num_reorder_pics: [7 of Int] = .init(repeating: 0)
    var sps_max_latency_increase_plus1: [7 of Int] = .init(repeating: 0)
    var log2_min_luma_coding_block_size_minus3 = 0, log2_diff_max_min_luma_coding_block_size = 0
    var log2_min_luma_transform_block_size_minus2 = 0, log2_diff_max_min_luma_transform_block_size = 0
    var max_transform_hierarchy_depth_inter = 0, max_transform_hierarchy_depth_intra = 0
    var scaling_list_enabled_flag = false, sps_scaling_list_data_present_flag = false
    var scaling = ScalingLists.standard                                             // the default lists count if the set brings none
    var amp_enabled_flag = false
    var sample_adaptive_offset_enabled_flag = false
    var pcm_enabled_flag = false
    var pcm_sample_bit_depth_luma_minus1 = 0, pcm_sample_bit_depth_chroma_minus1 = 0
    var log2_min_pcm_luma_coding_block_size_minus3 = 0, log2_diff_max_min_pcm_luma_coding_block_size = 0
    var pcm_loop_filter_disabled_flag = false
    var st_ref_pic_set: [ShortTermSet] = []                                         // num_short_term_ref_pic_sets of them, at most 64
    var long_term_ref_pics_present_flag = false
    var num_long_term_ref_pics_sps = 0
    var lt_ref_pic_poc_lsb_sps: [32 of Int] = .init(repeating: 0)
    var used_by_curr_pic_lt_sps_flag: [32 of Bool] = .init(repeating: false)
    var sps_temporal_mvp_enabled_flag = false
    var strong_intra_smoothing_enabled_flag = false
    var vui = VUI()
    var range_extension = 0                                                         // its nine flags, the first is the highest bit. A film where this is not 0 is refused (Film.isOurs())
    var sps_scc_extension_flag = false                                              // likewise, if true

    var CtbLog2SizeY: Int { log2_min_luma_coding_block_size_minus3 + 3 + log2_diff_max_min_luma_coding_block_size }
    var PicWidthInCtbsY: Int { (pic_width_in_luma_samples - 1) >> CtbLog2SizeY + 1 }
    var PicHeightInCtbsY: Int { (pic_height_in_luma_samples - 1) >> CtbLog2SizeY + 1 }
    var PicSizeInCtbsY: Int { PicWidthInCtbsY * PicHeightInCtbsY }
    var QpBdOffsetY: Int { 6 * bit_depth_luma_minus8 }
    var MaxPicOrderCntLsb: Int { 1 << (log2_max_pic_order_cnt_lsb_minus4 + 4) }
}

struct PPS {
    var pps_pic_parameter_set_id = 0, pps_seq_parameter_set_id = 0
    var dependent_slice_segments_enabled_flag = false
    var output_flag_present_flag = false
    var num_extra_slice_header_bits = 0
    var sign_data_hiding_enabled_flag = false
    var cabac_init_present_flag = false
    var num_ref_idx_l0_default_active_minus1 = 0, num_ref_idx_l1_default_active_minus1 = 0
    var init_qp_minus26 = 0
    var constrained_intra_pred_flag = false
    var transform_skip_enabled_flag = false
    var cu_qp_delta_enabled_flag = false
    var diff_cu_qp_delta_depth = 0
    var pps_cb_qp_offset = 0, pps_cr_qp_offset = 0
    var pps_slice_chroma_qp_offsets_present_flag = false
    var weighted_pred_flag = false, weighted_bipred_flag = false
    var transquant_bypass_enabled_flag = false
    var tiles_enabled_flag = false
    var entropy_coding_sync_enabled_flag = false
    var num_tile_columns_minus1 = 0, num_tile_rows_minus1 = 0
    var uniform_spacing_flag = true
    var column_width_minus1: [20 of Int] = .init(repeating: 0)
    var row_height_minus1: [22 of Int] = .init(repeating: 0)
    var loop_filter_across_tiles_enabled_flag = true
    var pps_loop_filter_across_slices_enabled_flag = false
    var deblocking_filter_override_enabled_flag = false
    var pps_deblocking_filter_disabled_flag = false
    var pps_beta_offset_div2 = 0, pps_tc_offset_div2 = 0
    var pps_scaling_list_data_present_flag = false
    var scaling = ScalingLists()
    var lists_modification_present_flag = false
    var log2_parallel_merge_level_minus2 = 0
    var slice_segment_header_extension_present_flag = false
    var log2_max_transform_skip_block_size_minus2 = 0
    var cross_component_prediction_enabled_flag = false
    var chroma_qp_offset_list_enabled_flag = false
    var log2_sao_offset_scale_luma = 0, log2_sao_offset_scale_chroma = 0
    var pps_scc_extension_flag = false
}

// MARK: - 7.3.3

extension ProfileTierLevel {
    init(_ r: inout Bits, maxNumSubLayersMinus1: Int) throws(Refusal) {
        general_profile_space = try r.u(.general_profile_space, 2)
        general_tier_flag = try r.flag(.general_tier_flag)
        general_profile_idc = try r.u(.general_profile_idc, 5)
        general_profile_compatibility_flags = try r.u(.general_profile_compatibility_flag, 32)
        try Self.constraints(&r)
        general_level_idc = try r.u(.general_level_idc, 8)
        guard maxNumSubLayersMinus1 > 0 else { return }

        var profiles = 0, levels = 0                                                // flag i is bit i
        for i in 0..<maxNumSubLayersMinus1 {
            profiles |= try r.u(.sub_layer_profile_present_flag, 1) << i
            levels |= try r.u(.sub_layer_level_present_flag, 1) << i
        }
        for _ in maxNumSubLayersMinus1..<8 { _ = try r.u(.reserved_zero_2bits, 2) }
        for i in 0..<maxNumSubLayersMinus1 {
            if profiles >> i & 1 == 1 {
                _ = try r.u(.sub_layer_profile_space, 2)
                _ = try r.u(.sub_layer_tier_flag, 1)
                _ = try r.u(.sub_layer_profile_idc, 5)
                _ = try r.u(.sub_layer_profile_compatibility_flag, 32)
                try Self.constraints(&r)
            }
            if levels >> i & 1 == 1 { _ = try r.u(.sub_layer_level_idc, 8) }
        }
    }

    /// Four flags, and 44 bits whose meaning depends on the profile. Not kept: for the profiles that we take, the sequence parameter set itself says all that is needed
    private static func constraints(_ r: inout Bits) throws(Refusal) {
        _ = try r.flag(.general_progressive_source_flag)
        _ = try r.flag(.general_interlaced_source_flag)
        _ = try r.flag(.general_non_packed_constraint_flag)
        _ = try r.flag(.general_frame_only_constraint_flag)
        _ = try r.u(.general_reserved_zero_43bits, 32)
        _ = try r.u(.general_reserved_zero_43bits, 11)
        _ = try r.flag(.general_inbld_flag)
    }
}

// MARK: - 7.3.2.1

extension VPS {
    init(_ r: inout Bits) throws(Refusal) {
        vps_video_parameter_set_id = try r.u(.vps_video_parameter_set_id, 4)
        vps_base_layer_internal_flag = try r.flag(.vps_base_layer_internal_flag)
        vps_base_layer_available_flag = try r.flag(.vps_base_layer_available_flag)
        vps_max_layers_minus1 = try r.u(.vps_max_layers_minus1, 6)
        vps_max_sub_layers_minus1 = try r.u(.vps_max_sub_layers_minus1, 3, 0...6)
        vps_temporal_id_nesting_flag = try r.flag(.vps_temporal_id_nesting_flag)
        _ = try r.u(.vps_reserved_0xffff_16bits, 16)
        _ = try ProfileTierLevel(&r, maxNumSubLayersMinus1: vps_max_sub_layers_minus1)
        let all = try r.flag(.vps_sub_layer_ordering_info_present_flag)
        for _ in (all ? 0 : vps_max_sub_layers_minus1)...vps_max_sub_layers_minus1 {
            _ = try r.ue(.vps_max_dec_pic_buffering_minus1, 0...15)
            _ = try r.ue(.vps_max_num_reorder_pics, 0...15)
            _ = try r.ue(.vps_max_latency_increase_plus1, 0...0xffff_fffe)
        }
        let vps_max_layer_id = try r.u(.vps_max_layer_id, 6)
        let vps_num_layer_sets_minus1 = try r.ue(.vps_num_layer_sets_minus1, 0...1023)
        for _ in 0..<vps_num_layer_sets_minus1 * (vps_max_layer_id + 1) { _ = try r.flag(.layer_id_included_flag) }
        if try r.flag(.vps_timing_info_present_flag) {
            _ = try r.u(.vps_num_units_in_tick, 32)
            _ = try r.u(.vps_time_scale, 32)
            if try r.flag(.vps_poc_proportional_to_timing_flag) { _ = try r.ue(.vps_num_ticks_poc_diff_one_minus1, 0...0xffff_fffe) }
            var common = Common()
            for i in 0..<(try r.ue(.vps_num_hrd_parameters, 0...vps_num_layer_sets_minus1 + 1)) {
                _ = try r.ue(.hrd_layer_set_idx, 0...vps_num_layer_sets_minus1)
                let present = try i == 0 ? true : r.flag(.cprms_present_flag)
                try common.hrd_parameters(&r, present, vps_max_sub_layers_minus1)
            }
        }
        if try !r.flag(.vps_extension_flag) { try r.expectEnd() }                   // an extension is for other layers, so nothing behind this flag is read
    }
}

// MARK: - E.2.2 and E.2.3

/// hrd_parameters(). What one leaves to the next, which may come without the common part
private struct Common {
    var nal = false, vcl = false, subPic = false

    mutating func hrd_parameters(_ r: inout Bits, _ commonInfPresentFlag: Bool, _ maxNumSubLayersMinus1: Int) throws(Refusal) {
        if commonInfPresentFlag {
            nal = try r.flag(.nal_hrd_parameters_present_flag)
            vcl = try r.flag(.vcl_hrd_parameters_present_flag)
            if nal || vcl {
                subPic = try r.flag(.sub_pic_hrd_params_present_flag)
                if subPic {
                    _ = try r.u(.tick_divisor_minus2, 8)
                    _ = try r.u(.du_cpb_removal_delay_increment_length_minus1, 5)
                    _ = try r.flag(.sub_pic_cpb_params_in_pic_timing_sei_flag)
                    _ = try r.u(.dpb_output_delay_du_length_minus1, 5)
                }
                _ = try r.u(.bit_rate_scale, 4)
                _ = try r.u(.cpb_size_scale, 4)
                if subPic { _ = try r.u(.cpb_size_du_scale, 4) }
                _ = try r.u(.initial_cpb_removal_delay_length_minus1, 5)
                _ = try r.u(.au_cpb_removal_delay_length_minus1, 5)
                _ = try r.u(.dpb_output_delay_length_minus1, 5)
            }
        }
        for _ in 0...maxNumSubLayersMinus1 {
            let general = try r.flag(.fixed_pic_rate_general_flag)
            let within = try general ? true : r.flag(.fixed_pic_rate_within_cvs_flag)
            var lowDelay = false
            if within { _ = try r.ue(.elemental_duration_in_tc_minus1, 0...2047) } else { lowDelay = try r.flag(.low_delay_hrd_flag) }
            let cpb_cnt_minus1 = try lowDelay ? 0 : r.ue(.cpb_cnt_minus1, 0...31)
            for _ in 0..<(nal ? 1 : 0) + (vcl ? 1 : 0) {
                for _ in 0...cpb_cnt_minus1 {
                    _ = try r.ue(.bit_rate_value_minus1, 0...0xffff_fffe)
                    _ = try r.ue(.cpb_size_value_minus1, 0...0xffff_fffe)
                    if subPic {
                        _ = try r.ue(.cpb_size_du_value_minus1, 0...0xffff_fffe)
                        _ = try r.ue(.bit_rate_du_value_minus1, 0...0xffff_fffe)
                    }
                    _ = try r.flag(.cbr_flag)
                }
            }
        }
    }
}

// MARK: - E.2.1

extension VUI {
    init(_ r: inout Bits, _ sps_max_sub_layers_minus1: Int) throws(Refusal) {
        let any = 0...0xffff_fffe
        if try r.flag(.aspect_ratio_info_present_flag), try r.u(.aspect_ratio_idc, 8) == 255 {
            _ = try r.u(.sar_width, 16)
            _ = try r.u(.sar_height, 16)
        }
        if try r.flag(.overscan_info_present_flag) { _ = try r.flag(.overscan_appropriate_flag) }
        if try r.flag(.video_signal_type_present_flag) {
            _ = try r.u(.video_format, 3)
            video_full_range_flag = try r.flag(.video_full_range_flag)
            if try r.flag(.colour_description_present_flag) {
                colour_primaries = try r.u(.colour_primaries, 8)
                transfer_characteristics = try r.u(.transfer_characteristics, 8)
                matrix_coeffs = try r.u(.matrix_coeffs, 8)
            }
        }
        if try r.flag(.chroma_loc_info_present_flag) {
            chroma_sample_loc_type_top_field = try r.ue(.chroma_sample_loc_type_top_field, 0...5)
            chroma_sample_loc_type_bottom_field = try r.ue(.chroma_sample_loc_type_bottom_field, 0...5)
        }
        _ = try r.flag(.neutral_chroma_indication_flag)
        field_seq_flag = try r.flag(.field_seq_flag)
        _ = try r.flag(.frame_field_info_present_flag)
        if try r.flag(.default_display_window_flag) {
            _ = try r.ue(.def_disp_win_left_offset, any)
            _ = try r.ue(.def_disp_win_right_offset, any)
            _ = try r.ue(.def_disp_win_top_offset, any)
            _ = try r.ue(.def_disp_win_bottom_offset, any)
        }
        if try r.flag(.vui_timing_info_present_flag) {
            _ = try r.u(.vui_num_units_in_tick, 32)
            _ = try r.u(.vui_time_scale, 32)
            if try r.flag(.vui_poc_proportional_to_timing_flag) { _ = try r.ue(.vui_num_ticks_poc_diff_one_minus1, any) }
            if try r.flag(.vui_hrd_parameters_present_flag) {
                var common = Common()
                try common.hrd_parameters(&r, true, sps_max_sub_layers_minus1)
            }
        }
        if try r.flag(.bitstream_restriction_flag) {
            _ = try r.flag(.tiles_fixed_structure_flag)
            _ = try r.flag(.motion_vectors_over_pic_boundaries_flag)
            _ = try r.flag(.restricted_ref_pic_lists_flag)
            _ = try r.ue(.min_spatial_segmentation_idc, 0...4095)
            _ = try r.ue(.max_bytes_per_pic_denom, 0...16)
            _ = try r.ue(.max_bits_per_min_cu_denom, 0...16)
            _ = try r.ue(.log2_max_mv_length_horizontal, 0...15)
            _ = try r.ue(.log2_max_mv_length_vertical, 0...15)
        }
    }
}

// MARK: - 7.3.7

extension ShortTermSet {
    /// st_ref_pic_set(stRpsIdx). stRpsIdx is known.count: in the sequence parameter set `known` has the candidates before this one, in a slice all of them.
    /// `most`: how many pictures it may name
    init(_ r: inout Bits, known: [ShortTermSet], inSlice: Bool, most: Int) throws(Refusal) {
        guard try known.isEmpty ? false : r.flag(.inter_ref_pic_set_prediction_flag) else {
            let num_negative_pics = try r.ue(.num_negative_pics, 0...most)
            let num_positive_pics = try r.ue(.num_positive_pics, 0...most - num_negative_pics)
            var delta = 0
            for _ in 0..<num_negative_pics {
                delta -= try r.ue(.delta_poc_s0_minus1, 0...0x7fff) + 1
                try addNegative(delta, r.flag(.used_by_curr_pic_s0_flag))
            }
            delta = 0
            for _ in 0..<num_positive_pics {
                delta += try r.ue(.delta_poc_s1_minus1, 0...0x7fff) + 1
                try addPositive(delta, r.flag(.used_by_curr_pic_s1_flag))
            }
            return
        }
        let delta_idx_minus1 = try inSlice ? r.ue(.delta_idx_minus1, 0...known.count - 1) : 0
        let source = known[known.count - 1 - delta_idx_minus1]
        let delta_rps_sign = try r.u(.delta_rps_sign, 1)
        let deltaRps = (1 - 2 * delta_rps_sign) * (try r.ue(.abs_delta_rps_minus1, 0...0x7fff) + 1)
        var used: [17 of Bool] = .init(repeating: false), use_delta: [17 of Bool] = .init(repeating: true)
        for j in 0...source.NumDeltaPocs {
            used[j] = try r.flag(.used_by_curr_pic_flag)
            if !used[j] { use_delta[j] = try r.flag(.use_delta_flag) }
        }

        // The set is made from `source`: (7-61) and (7-62)
        let negative = source.NumNegativePics, all = source.NumDeltaPocs
        for j in (0..<source.NumPositivePics).reversed() {
            let dPoc = Int(source.DeltaPocS1[j]) + deltaRps
            if dPoc < 0 && use_delta[negative + j] { try addNegative(dPoc, used[negative + j]) }
        }
        if deltaRps < 0 && use_delta[all] { try addNegative(deltaRps, used[all]) }
        for j in 0..<negative {
            let dPoc = Int(source.DeltaPocS0[j]) + deltaRps
            if dPoc < 0 && use_delta[j] { try addNegative(dPoc, used[j]) }
        }
        for j in (0..<negative).reversed() {
            let dPoc = Int(source.DeltaPocS0[j]) + deltaRps
            if dPoc > 0 && use_delta[j] { try addPositive(dPoc, used[j]) }
        }
        if deltaRps > 0 && use_delta[all] { try addPositive(deltaRps, used[all]) }
        for j in 0..<source.NumPositivePics {
            let dPoc = Int(source.DeltaPocS1[j]) + deltaRps
            if dPoc > 0 && use_delta[negative + j] { try addPositive(dPoc, used[negative + j]) }
        }
    }
}

// MARK: - 7.3.2.2

extension SPS {
    init(_ r: inout Bits) throws(Refusal) {
        sps_video_parameter_set_id = try r.u(.sps_video_parameter_set_id, 4)
        sps_max_sub_layers_minus1 = try r.u(.sps_max_sub_layers_minus1, 3, 0...6)
        sps_temporal_id_nesting_flag = try r.flag(.sps_temporal_id_nesting_flag)
        profile = try ProfileTierLevel(&r, maxNumSubLayersMinus1: sps_max_sub_layers_minus1)
        sps_seq_parameter_set_id = try r.ue(.sps_seq_parameter_set_id, 0...15)
        chroma_format_idc = try r.ue(.chroma_format_idc, 0...3)
        if chroma_format_idc == 3 { separate_colour_plane_flag = try r.flag(.separate_colour_plane_flag) }
        pic_width_in_luma_samples = try r.ue(.pic_width_in_luma_samples, 1...65536)
        pic_height_in_luma_samples = try r.ue(.pic_height_in_luma_samples, 1...65536)
        if try r.flag(.conformance_window_flag) {
            // In units of colour samples. Something of the picture has to be left
            let SubWidthC = chroma_format_idc == 1 || chroma_format_idc == 2 ? 2 : 1, SubHeightC = chroma_format_idc == 1 ? 2 : 1
            let across = (pic_width_in_luma_samples - 1) / SubWidthC, down = (pic_height_in_luma_samples - 1) / SubHeightC
            conf_win_left_offset = try r.ue(.conf_win_left_offset, 0...across)
            conf_win_right_offset = try r.ue(.conf_win_right_offset, 0...across - conf_win_left_offset)
            conf_win_top_offset = try r.ue(.conf_win_top_offset, 0...down)
            conf_win_bottom_offset = try r.ue(.conf_win_bottom_offset, 0...down - conf_win_top_offset)
        }
        bit_depth_luma_minus8 = try r.ue(.bit_depth_luma_minus8, 0...8)
        bit_depth_chroma_minus8 = try r.ue(.bit_depth_chroma_minus8, 0...8)
        log2_max_pic_order_cnt_lsb_minus4 = try r.ue(.log2_max_pic_order_cnt_lsb_minus4, 0...12)
        let last = sps_max_sub_layers_minus1
        let first = try r.flag(.sps_sub_layer_ordering_info_present_flag) ? 0 : last
        for i in first...last {
            sps_max_dec_pic_buffering_minus1[i] = try r.ue(.sps_max_dec_pic_buffering_minus1, (i > first ? sps_max_dec_pic_buffering_minus1[i - 1] : 0)...15)
            let least = i > first ? sps_max_num_reorder_pics[i - 1] : 0
            sps_max_num_reorder_pics[i] = try r.ue(.sps_max_num_reorder_pics, least...sps_max_dec_pic_buffering_minus1[i])
            sps_max_latency_increase_plus1[i] = try r.ue(.sps_max_latency_increase_plus1, 0...0xffff_fffe)
        }
        for i in 0..<first {
            sps_max_dec_pic_buffering_minus1[i] = sps_max_dec_pic_buffering_minus1[last]
            sps_max_num_reorder_pics[i] = sps_max_num_reorder_pics[last]
            sps_max_latency_increase_plus1[i] = sps_max_latency_increase_plus1[last]
        }

        // Sizes of blocks. The largest coding block has 16, 32 or 64 samples in every profile (A.3)
        log2_min_luma_coding_block_size_minus3 = try r.ue(.log2_min_luma_coding_block_size_minus3, 0...3)
        let MinCbLog2SizeY = log2_min_luma_coding_block_size_minus3 + 3
        log2_diff_max_min_luma_coding_block_size = try r.ue(.log2_diff_max_min_luma_coding_block_size, max(0, 4 - MinCbLog2SizeY)...6 - MinCbLog2SizeY)
        for (element, size) in [(Element.pic_width_in_luma_samples, pic_width_in_luma_samples), (.pic_height_in_luma_samples, pic_height_in_luma_samples)] {
            guard size & (1 << MinCbLog2SizeY - 1) == 0 else { throw Refusal(.outOfRange, element, size) }
        }
        log2_min_luma_transform_block_size_minus2 = try r.ue(.log2_min_luma_transform_block_size_minus2, 0...min(3, MinCbLog2SizeY - 3))
        let MinTbLog2SizeY = log2_min_luma_transform_block_size_minus2 + 2
        log2_diff_max_min_luma_transform_block_size = try r.ue(.log2_diff_max_min_luma_transform_block_size, 0...min(CtbLog2SizeY, 5) - MinTbLog2SizeY)
        max_transform_hierarchy_depth_inter = try r.ue(.max_transform_hierarchy_depth_inter, 0...CtbLog2SizeY - MinTbLog2SizeY)
        max_transform_hierarchy_depth_intra = try r.ue(.max_transform_hierarchy_depth_intra, 0...CtbLog2SizeY - MinTbLog2SizeY)

        scaling_list_enabled_flag = try r.flag(.scaling_list_enabled_flag)
        if scaling_list_enabled_flag {
            sps_scaling_list_data_present_flag = try r.flag(.sps_scaling_list_data_present_flag)
            if sps_scaling_list_data_present_flag { scaling = try ScalingLists(&r) }
        }
        amp_enabled_flag = try r.flag(.amp_enabled_flag)
        sample_adaptive_offset_enabled_flag = try r.flag(.sample_adaptive_offset_enabled_flag)
        pcm_enabled_flag = try r.flag(.pcm_enabled_flag)
        if pcm_enabled_flag {
            pcm_sample_bit_depth_luma_minus1 = try r.u(.pcm_sample_bit_depth_luma_minus1, 4, 0...7 + bit_depth_luma_minus8)
            pcm_sample_bit_depth_chroma_minus1 = try r.u(.pcm_sample_bit_depth_chroma_minus1, 4, 0...(chroma_format_idc == 0 ? 15 : 7 + bit_depth_chroma_minus8))
            let least = min(MinCbLog2SizeY, 5), most = min(CtbLog2SizeY, 5)
            log2_min_pcm_luma_coding_block_size_minus3 = try r.ue(.log2_min_pcm_luma_coding_block_size_minus3, least - 3...most - 3)
            log2_diff_max_min_pcm_luma_coding_block_size = try r.ue(.log2_diff_max_min_pcm_luma_coding_block_size, 0...most - 3 - log2_min_pcm_luma_coding_block_size_minus3)
            pcm_loop_filter_disabled_flag = try r.flag(.pcm_loop_filter_disabled_flag)
        }

        for _ in 0..<(try r.ue(.num_short_term_ref_pic_sets, 0...Most.candidates)) {
            st_ref_pic_set.append(try ShortTermSet(&r, known: st_ref_pic_set, inSlice: false, most: sps_max_dec_pic_buffering_minus1[last]))
        }
        long_term_ref_pics_present_flag = try r.flag(.long_term_ref_pics_present_flag)
        if long_term_ref_pics_present_flag {
            num_long_term_ref_pics_sps = try r.ue(.num_long_term_ref_pics_sps, 0...Most.longTermCandidates)
            for i in 0..<num_long_term_ref_pics_sps {
                lt_ref_pic_poc_lsb_sps[i] = try r.u(.lt_ref_pic_poc_lsb_sps, log2_max_pic_order_cnt_lsb_minus4 + 4)
                used_by_curr_pic_lt_sps_flag[i] = try r.flag(.used_by_curr_pic_lt_sps_flag)
            }
        }
        sps_temporal_mvp_enabled_flag = try r.flag(.sps_temporal_mvp_enabled_flag)
        strong_intra_smoothing_enabled_flag = try r.flag(.strong_intra_smoothing_enabled_flag)
        if try r.flag(.vui_parameters_present_flag) { vui = try VUI(&r, last) }

        if try !r.flag(.sps_extension_present_flag) {
            try r.expectEnd()
            return
        }
        let range = try r.flag(.sps_range_extension_flag), multilayer = try r.flag(.sps_multilayer_extension_flag), threeD = try r.flag(.sps_3d_extension_flag)
        sps_scc_extension_flag = try r.flag(.sps_scc_extension_flag)
        let rest = try r.u(.sps_extension_4bits, 4)
        if range {
            for element in [Element.transform_skip_rotation_enabled_flag, .transform_skip_context_enabled_flag, .implicit_rdpcm_enabled_flag, .explicit_rdpcm_enabled_flag,
                            .extended_precision_processing_flag, .intra_smoothing_disabled_flag, .high_precision_offsets_enabled_flag, .persistent_rice_adaptation_enabled_flag,
                            .cabac_bypass_alignment_enabled_flag] {
                range_extension = range_extension << 1 | (try r.u(element, 1))
            }
        }
        // Extensions for other layers, and those of later versions of the standard, are not read. A film with the extension for screen contents is refused anyway
        if !multilayer && !threeD && !sps_scc_extension_flag && rest == 0 { try r.expectEnd() }
    }
}

// MARK: - 7.3.2.3

extension PPS {
    init(_ r: inout Bits) throws(Refusal) {
        pps_pic_parameter_set_id = try r.ue(.pps_pic_parameter_set_id, 0...63)
        pps_seq_parameter_set_id = try r.ue(.pps_seq_parameter_set_id, 0...15)
        dependent_slice_segments_enabled_flag = try r.flag(.dependent_slice_segments_enabled_flag)
        output_flag_present_flag = try r.flag(.output_flag_present_flag)
        num_extra_slice_header_bits = try r.u(.num_extra_slice_header_bits, 3)
        sign_data_hiding_enabled_flag = try r.flag(.sign_data_hiding_enabled_flag)
        cabac_init_present_flag = try r.flag(.cabac_init_present_flag)
        num_ref_idx_l0_default_active_minus1 = try r.ue(.num_ref_idx_l0_default_active_minus1, 0...14)
        num_ref_idx_l1_default_active_minus1 = try r.ue(.num_ref_idx_l1_default_active_minus1, 0...14)
        init_qp_minus26 = try r.se(.init_qp_minus26, -(26 + 48)...25)
        constrained_intra_pred_flag = try r.flag(.constrained_intra_pred_flag)
        transform_skip_enabled_flag = try r.flag(.transform_skip_enabled_flag)
        cu_qp_delta_enabled_flag = try r.flag(.cu_qp_delta_enabled_flag)
        if cu_qp_delta_enabled_flag { diff_cu_qp_delta_depth = try r.ue(.diff_cu_qp_delta_depth, 0...3) }
        pps_cb_qp_offset = try r.se(.pps_cb_qp_offset, -12...12)
        pps_cr_qp_offset = try r.se(.pps_cr_qp_offset, -12...12)
        pps_slice_chroma_qp_offsets_present_flag = try r.flag(.pps_slice_chroma_qp_offsets_present_flag)
        weighted_pred_flag = try r.flag(.weighted_pred_flag)
        weighted_bipred_flag = try r.flag(.weighted_bipred_flag)
        transquant_bypass_enabled_flag = try r.flag(.transquant_bypass_enabled_flag)
        tiles_enabled_flag = try r.flag(.tiles_enabled_flag)
        entropy_coding_sync_enabled_flag = try r.flag(.entropy_coding_sync_enabled_flag)
        if tiles_enabled_flag {
            num_tile_columns_minus1 = try r.ue(.num_tile_columns_minus1, 0...Most.tileColumns - 1)
            num_tile_rows_minus1 = try r.ue(.num_tile_rows_minus1, 0...Most.tileRows - 1)
            guard num_tile_columns_minus1 + num_tile_rows_minus1 > 0 else { throw Refusal(.outOfRange, .num_tile_rows_minus1) }
            uniform_spacing_flag = try r.flag(.uniform_spacing_flag)
            if !uniform_spacing_flag {
                for i in 0..<num_tile_columns_minus1 { column_width_minus1[i] = try r.ue(.column_width_minus1, 0...4095) }
                for i in 0..<num_tile_rows_minus1 { row_height_minus1[i] = try r.ue(.row_height_minus1, 0...4095) }
            }
            loop_filter_across_tiles_enabled_flag = try r.flag(.loop_filter_across_tiles_enabled_flag)
        }
        pps_loop_filter_across_slices_enabled_flag = try r.flag(.pps_loop_filter_across_slices_enabled_flag)
        if try r.flag(.deblocking_filter_control_present_flag) {
            deblocking_filter_override_enabled_flag = try r.flag(.deblocking_filter_override_enabled_flag)
            pps_deblocking_filter_disabled_flag = try r.flag(.pps_deblocking_filter_disabled_flag)
            if !pps_deblocking_filter_disabled_flag {
                pps_beta_offset_div2 = try r.se(.pps_beta_offset_div2, -6...6)
                pps_tc_offset_div2 = try r.se(.pps_tc_offset_div2, -6...6)
            }
        }
        pps_scaling_list_data_present_flag = try r.flag(.pps_scaling_list_data_present_flag)
        if pps_scaling_list_data_present_flag { scaling = try ScalingLists(&r) }
        lists_modification_present_flag = try r.flag(.lists_modification_present_flag)
        log2_parallel_merge_level_minus2 = try r.ue(.log2_parallel_merge_level_minus2, 0...4)
        slice_segment_header_extension_present_flag = try r.flag(.slice_segment_header_extension_present_flag)

        if try !r.flag(.pps_extension_present_flag) {
            try r.expectEnd()
            return
        }
        let range = try r.flag(.pps_range_extension_flag), multilayer = try r.flag(.pps_multilayer_extension_flag), threeD = try r.flag(.pps_3d_extension_flag)
        pps_scc_extension_flag = try r.flag(.pps_scc_extension_flag)
        let rest = try r.u(.pps_extension_4bits, 4)
        if range {
            if transform_skip_enabled_flag { log2_max_transform_skip_block_size_minus2 = try r.ue(.log2_max_transform_skip_block_size_minus2, 0...3) }
            cross_component_prediction_enabled_flag = try r.flag(.cross_component_prediction_enabled_flag)
            chroma_qp_offset_list_enabled_flag = try r.flag(.chroma_qp_offset_list_enabled_flag)
            if chroma_qp_offset_list_enabled_flag {
                _ = try r.ue(.diff_cu_chroma_qp_offset_depth, 0...3)
                for _ in 0...(try r.ue(.chroma_qp_offset_list_len_minus1, 0...5)) {
                    _ = try r.se(.cb_qp_offset_list, -12...12)
                    _ = try r.se(.cr_qp_offset_list, -12...12)
                }
            }
            log2_sao_offset_scale_luma = try r.ue(.log2_sao_offset_scale_luma, 0...6)
            log2_sao_offset_scale_chroma = try r.ue(.log2_sao_offset_scale_chroma, 0...6)
        }
        if !multilayer && !threeD && !pps_scc_extension_flag && rest == 0 { try r.expectEnd() }
    }
}
