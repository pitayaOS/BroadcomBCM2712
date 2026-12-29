//
//  Picture.swift
//  All that one frame's headers say, as the kext needs it to set up the decoder, and how it becomes plain numbers: write() names each one once, in one order.
//  Where each number is in the answer is in BroadcomBCM2712HEVC/Layout.h, which was made with the same function. Who changes the order here has to change that file too.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

struct Picture {
    var id: UInt32 = 0                              // the kext's number for the frame
    var context = SliceContext()                    // nal_unit_type, TemporalId, NoRaslOutputFlag
    var PicOrderCntVal = 0
    var PicOutputFlag = false
    var references = ReferenceSet()
    var ColPic = -1                                 // the picture for collocated_ref_idx, as a place in `references`: the same in all slices that have one. -1: none
    var vps = VPS()                                 // VPS() if there was none: nothing here needs it
    var sps = SPS()
    var pps = PPS()
    var tiles = Tiles()
    var slices: [SliceSegment] = []                 // at most 600
    /// firstByte[k] of 7.4.7.1, k from 1 on: where each part of a segment's data begins, in bytes from the begin of the data, with the emulation prevention bytes. Those of all segments,
    /// one after the other. At most 440
    var entryPoints: [Int] = []

    // Only while the frame is read
    var asked = ReferenceSet()                      // the set as the header has it, before the pictures were looked up
    var sliceSeen = false                           // the type of the picture is known
    var known = false                               // and also its order count, and the references that are to be kept

    init() {
        slices.reserveCapacity(Most.slices)
        entryPoints.reserveCapacity(Most.entryPoints)
    }

    mutating func clear() {
        id = 0
        context = SliceContext()
        PicOrderCntVal = 0
        PicOutputFlag = false
        references = ReferenceSet()
        ColPic = -1
        tiles = Tiles()
        slices.removeAll(keepingCapacity: true)
        entryPoints.removeAll(keepingCapacity: true)
        asked = ReferenceSet()
        sliceSeen = false
        known = false
    }

    /// 7.4.5: the lists that count for this picture. Without any, every factor is 16 (8.6.4.2)
    var scaling: ScalingLists {
        !sps.scaling_list_enabled_flag ? ScalingLists() : pps.pps_scaling_list_data_present_flag ? pps.scaling : sps.scaling
    }
}

/// Takes the numbers with their names. Words, below, keeps only the numbers. Layout.h was made with another one, which notes the names and places
protocol Sink {
    mutating func put(_ name: StaticString, _ value: Int)
    mutating func list(_ name: StaticString, _ count: Int, _ value: (Int) -> Int)
}

extension Sink {
    mutating func put(_ name: StaticString, _ value: Bool) { put(name, value ? 1 : 0) }
}

/// Every number has 32 bits. Those that can need all of them have no sign: write() marks them with "all 32 bits", and Layout.h with "unsigned"
struct Words: Sink {
    var words: [Int32] = []

    mutating func put(_ name: StaticString, _ value: Int) { words.append(Int32(truncatingIfNeeded: value)) }
    mutating func list(_ name: StaticString, _ count: Int, _ value: (Int) -> Int) {
        for i in 0..<count { words.append(Int32(truncatingIfNeeded: value(i))) }
    }
}

extension Picture {
    /// The picture's part, of fixed length; then slice_segments times a slice's, of fixed length; then the entry points
    func write<S: Sink>(to s: inout S) {
        writeHead(to: &s)
        for slice in slices { slice.write(to: &s) }
        s.list("firstByte", entryPoints.count) { entryPoints[$0] }                                                  // all 32 bits
    }

    /// The picture's part
    func writeHead<S: Sink>(to s: inout S) {
        s.put("slice_segments", slices.count)
        s.put("entry_points", entryPoints.count)
        s.put("id", Int(id))                                                                                        // all 32 bits
        s.put("nal_unit_type", context.nal_unit_type)
        s.put("TemporalId", context.TemporalId)
        s.put("NoRaslOutputFlag", context.NoRaslOutputFlag)
        s.put("PicOrderCntVal", PicOrderCntVal)
        s.put("PicOutputFlag", PicOutputFlag)
        s.put("no_output_of_prior_pics_flag", slices.first?.no_output_of_prior_pics_flag ?? false)
        s.put("slice_temporal_mvp_enabled_flag", slices.first?.slice_temporal_mvp_enabled_flag ?? false)
        s.put("ColPic", ColPic)

        s.put("NumPocStCurrBefore", references.NumPocStCurrBefore)
        s.put("NumPocStCurrAfter", references.NumPocStCurrAfter)
        s.put("NumPocLtCurr", references.NumPocLtCurr)
        s.put("NumPocStFoll", references.NumPocStFoll)
        s.put("NumPocLtFoll", references.NumPocLtFoll)
        s.list("reference_PicOrderCntVal", Most.references) { references.entries[$0].PicOrderCntVal }
        s.list("reference_id", Most.references) { Int(references.entries[$0].id) }                                  // all 32 bits
        s.list("reference_longTerm", Most.references) { references.entries[$0].longTerm ? 1 : 0 }
        s.list("reference_missing", Most.references) { $0 < references.count && references.entries[$0].missing ? 1 : 0 }

        s.put("vps_video_parameter_set_id", vps.vps_video_parameter_set_id)
        s.put("vps_base_layer_internal_flag", vps.vps_base_layer_internal_flag)
        s.put("vps_base_layer_available_flag", vps.vps_base_layer_available_flag)
        s.put("vps_max_layers_minus1", vps.vps_max_layers_minus1)
        s.put("vps_max_sub_layers_minus1", vps.vps_max_sub_layers_minus1)
        s.put("vps_temporal_id_nesting_flag", vps.vps_temporal_id_nesting_flag)
        sps.write(to: &s)
        pps.write(to: &s)
        s.put("tile_columns", tiles.columns)
        s.put("tile_rows", tiles.rows)
        s.list("colBd", Most.tileColumns + 1) { tiles.colBd[$0] }
        s.list("rowBd", Most.tileRows + 1) { tiles.rowBd[$0] }
        let lists = scaling
        s.list("ScalingList", 4 * 6 * 64) { Int(lists.ScalingList[$0 / 384][$0 / 64 % 6][$0 % 64]) }
        s.list("scaling_list_dc_coef", 4 * 6) { Int(lists.dc[$0 / 6][$0 % 6]) }
    }
}

extension SPS {
    /// The candidate sets of references are left out: the picture's own set is in Picture
    func write<S: Sink>(to s: inout S) {
        s.put("sps_video_parameter_set_id", sps_video_parameter_set_id)
        s.put("sps_max_sub_layers_minus1", sps_max_sub_layers_minus1)
        s.put("sps_temporal_id_nesting_flag", sps_temporal_id_nesting_flag)
        s.put("general_profile_space", profile.general_profile_space)
        s.put("general_tier_flag", profile.general_tier_flag)
        s.put("general_profile_idc", profile.general_profile_idc)
        s.put("general_profile_compatibility_flags", profile.general_profile_compatibility_flags)                   // all 32 bits
        s.put("general_level_idc", profile.general_level_idc)
        s.put("sps_seq_parameter_set_id", sps_seq_parameter_set_id)
        s.put("chroma_format_idc", chroma_format_idc)
        s.put("separate_colour_plane_flag", separate_colour_plane_flag)
        s.put("pic_width_in_luma_samples", pic_width_in_luma_samples)
        s.put("pic_height_in_luma_samples", pic_height_in_luma_samples)
        s.put("conf_win_left_offset", conf_win_left_offset)
        s.put("conf_win_right_offset", conf_win_right_offset)
        s.put("conf_win_top_offset", conf_win_top_offset)
        s.put("conf_win_bottom_offset", conf_win_bottom_offset)
        s.put("bit_depth_luma_minus8", bit_depth_luma_minus8)
        s.put("bit_depth_chroma_minus8", bit_depth_chroma_minus8)
        s.put("log2_max_pic_order_cnt_lsb_minus4", log2_max_pic_order_cnt_lsb_minus4)
        s.list("sps_max_dec_pic_buffering_minus1", Most.subLayers) { sps_max_dec_pic_buffering_minus1[$0] }
        s.list("sps_max_num_reorder_pics", Most.subLayers) { sps_max_num_reorder_pics[$0] }
        s.list("sps_max_latency_increase_plus1", Most.subLayers) { sps_max_latency_increase_plus1[$0] }             // all 32 bits
        s.put("log2_min_luma_coding_block_size_minus3", log2_min_luma_coding_block_size_minus3)
        s.put("log2_diff_max_min_luma_coding_block_size", log2_diff_max_min_luma_coding_block_size)
        s.put("log2_min_luma_transform_block_size_minus2", log2_min_luma_transform_block_size_minus2)
        s.put("log2_diff_max_min_luma_transform_block_size", log2_diff_max_min_luma_transform_block_size)
        s.put("max_transform_hierarchy_depth_inter", max_transform_hierarchy_depth_inter)
        s.put("max_transform_hierarchy_depth_intra", max_transform_hierarchy_depth_intra)
        s.put("scaling_list_enabled_flag", scaling_list_enabled_flag)
        s.put("sps_scaling_list_data_present_flag", sps_scaling_list_data_present_flag)
        s.put("amp_enabled_flag", amp_enabled_flag)
        s.put("sample_adaptive_offset_enabled_flag", sample_adaptive_offset_enabled_flag)
        s.put("pcm_enabled_flag", pcm_enabled_flag)
        s.put("pcm_sample_bit_depth_luma_minus1", pcm_sample_bit_depth_luma_minus1)
        s.put("pcm_sample_bit_depth_chroma_minus1", pcm_sample_bit_depth_chroma_minus1)
        s.put("log2_min_pcm_luma_coding_block_size_minus3", log2_min_pcm_luma_coding_block_size_minus3)
        s.put("log2_diff_max_min_pcm_luma_coding_block_size", log2_diff_max_min_pcm_luma_coding_block_size)
        s.put("pcm_loop_filter_disabled_flag", pcm_loop_filter_disabled_flag)
        s.put("num_short_term_ref_pic_sets", st_ref_pic_set.count)
        s.put("long_term_ref_pics_present_flag", long_term_ref_pics_present_flag)
        s.put("num_long_term_ref_pics_sps", num_long_term_ref_pics_sps)
        s.list("lt_ref_pic_poc_lsb_sps", Most.longTermCandidates) { lt_ref_pic_poc_lsb_sps[$0] }
        s.list("used_by_curr_pic_lt_sps_flag", Most.longTermCandidates) { used_by_curr_pic_lt_sps_flag[$0] ? 1 : 0 }
        s.put("sps_temporal_mvp_enabled_flag", sps_temporal_mvp_enabled_flag)
        s.put("strong_intra_smoothing_enabled_flag", strong_intra_smoothing_enabled_flag)
        s.put("video_full_range_flag", vui.video_full_range_flag)
        s.put("colour_primaries", vui.colour_primaries)
        s.put("transfer_characteristics", vui.transfer_characteristics)
        s.put("matrix_coeffs", vui.matrix_coeffs)
        s.put("chroma_sample_loc_type_top_field", vui.chroma_sample_loc_type_top_field)
        s.put("chroma_sample_loc_type_bottom_field", vui.chroma_sample_loc_type_bottom_field)
        s.put("field_seq_flag", vui.field_seq_flag)
        s.put("CtbLog2SizeY", CtbLog2SizeY)
        s.put("PicWidthInCtbsY", PicWidthInCtbsY)
        s.put("PicHeightInCtbsY", PicHeightInCtbsY)
    }
}

extension PPS {
    func write<S: Sink>(to s: inout S) {
        s.put("pps_pic_parameter_set_id", pps_pic_parameter_set_id)
        s.put("pps_seq_parameter_set_id", pps_seq_parameter_set_id)
        s.put("dependent_slice_segments_enabled_flag", dependent_slice_segments_enabled_flag)
        s.put("output_flag_present_flag", output_flag_present_flag)
        s.put("num_extra_slice_header_bits", num_extra_slice_header_bits)
        s.put("sign_data_hiding_enabled_flag", sign_data_hiding_enabled_flag)
        s.put("cabac_init_present_flag", cabac_init_present_flag)
        s.put("num_ref_idx_l0_default_active_minus1", num_ref_idx_l0_default_active_minus1)
        s.put("num_ref_idx_l1_default_active_minus1", num_ref_idx_l1_default_active_minus1)
        s.put("init_qp_minus26", init_qp_minus26)
        s.put("constrained_intra_pred_flag", constrained_intra_pred_flag)
        s.put("transform_skip_enabled_flag", transform_skip_enabled_flag)
        s.put("cu_qp_delta_enabled_flag", cu_qp_delta_enabled_flag)
        s.put("diff_cu_qp_delta_depth", diff_cu_qp_delta_depth)
        s.put("pps_cb_qp_offset", pps_cb_qp_offset)
        s.put("pps_cr_qp_offset", pps_cr_qp_offset)
        s.put("pps_slice_chroma_qp_offsets_present_flag", pps_slice_chroma_qp_offsets_present_flag)
        s.put("weighted_pred_flag", weighted_pred_flag)
        s.put("weighted_bipred_flag", weighted_bipred_flag)
        s.put("transquant_bypass_enabled_flag", transquant_bypass_enabled_flag)
        s.put("tiles_enabled_flag", tiles_enabled_flag)
        s.put("entropy_coding_sync_enabled_flag", entropy_coding_sync_enabled_flag)
        s.put("uniform_spacing_flag", uniform_spacing_flag)
        s.put("loop_filter_across_tiles_enabled_flag", loop_filter_across_tiles_enabled_flag)
        s.put("pps_loop_filter_across_slices_enabled_flag", pps_loop_filter_across_slices_enabled_flag)
        s.put("deblocking_filter_override_enabled_flag", deblocking_filter_override_enabled_flag)
        s.put("pps_deblocking_filter_disabled_flag", pps_deblocking_filter_disabled_flag)
        s.put("pps_beta_offset_div2", pps_beta_offset_div2)
        s.put("pps_tc_offset_div2", pps_tc_offset_div2)
        s.put("pps_scaling_list_data_present_flag", pps_scaling_list_data_present_flag)
        s.put("lists_modification_present_flag", lists_modification_present_flag)
        s.put("log2_parallel_merge_level_minus2", log2_parallel_merge_level_minus2)
        s.put("slice_segment_header_extension_present_flag", slice_segment_header_extension_present_flag)
    }
}

extension SliceSegment {
    func write<S: Sink>(to s: inout S) {
        s.put("first_slice_segment_in_pic_flag", first_slice_segment_in_pic_flag)
        s.put("dependent_slice_segment_flag", dependent_slice_segment_flag)
        s.put("slice_segment_address", slice_segment_address)
        s.put("SliceAddrRs", SliceAddrRs)
        s.put("slice_type", slice_type)
        s.put("slice_pic_order_cnt_lsb", slice_pic_order_cnt_lsb)
        s.put("short_term_ref_pic_set_sps_flag", short_term_ref_pic_set_sps_flag)
        s.put("short_term_ref_pic_set_idx", short_term_ref_pic_set_idx)
        s.put("short_term_ref_pic_set_bits", short_term_ref_pic_set_bits)
        s.put("num_long_term_sps", num_long_term_sps)
        s.put("num_long_term_pics", num_long_term_pics)
        s.put("slice_sao_luma_flag", slice_sao_luma_flag)
        s.put("slice_sao_chroma_flag", slice_sao_chroma_flag)
        s.put("num_ref_idx_active_override_flag", num_ref_idx_active_override_flag)
        s.list("num_ref_idx_active", 2) { num_ref_idx_active[$0] }
        s.list("ref_pic_list_modification_flag", 2) { ref_pic_list_modification_flag[$0] ? 1 : 0 }
        s.list("list_entry", 2 * Most.active) { Int(list_entry[$0 / Most.active][$0 % Most.active]) }
        s.list("RefPicList", 2 * Most.active) { Int(RefPicList[$0 / Most.active][$0 % Most.active]) }
        s.put("mvd_l1_zero_flag", mvd_l1_zero_flag)
        s.put("cabac_init_flag", cabac_init_flag)
        s.put("collocated_from_l0_flag", collocated_from_l0_flag)
        s.put("collocated_ref_idx", collocated_ref_idx)
        s.put("NoBackwardPredFlag", NoBackwardPredFlag)
        s.put("pred_weight_table", pred_weight_table)
        s.put("luma_log2_weight_denom", luma_log2_weight_denom)
        s.put("ChromaLog2WeightDenom", ChromaLog2WeightDenom)
        s.list("luma_weight_flag", 2 * Most.active) { luma_weight_flag[$0 / Most.active][$0 % Most.active] ? 1 : 0 }
        s.list("chroma_weight_flag", 2 * Most.active) { chroma_weight_flag[$0 / Most.active][$0 % Most.active] ? 1 : 0 }
        s.list("LumaWeight", 2 * Most.active) { Int(LumaWeight[$0 / Most.active][$0 % Most.active]) }
        s.list("luma_offset", 2 * Most.active) { Int(luma_offset[$0 / Most.active][$0 % Most.active]) }
        s.list("ChromaWeight", 4 * Most.active) { Int(ChromaWeight[$0 / (2 * Most.active)][$0 / 2 % Most.active][$0 % 2]) }
        s.list("ChromaOffset", 4 * Most.active) { Int(ChromaOffset[$0 / (2 * Most.active)][$0 / 2 % Most.active][$0 % 2]) }
        s.put("MaxNumMergeCand", MaxNumMergeCand)
        s.put("slice_qp_delta", slice_qp_delta)
        s.put("SliceQpY", SliceQpY)
        s.put("slice_cb_qp_offset", slice_cb_qp_offset)
        s.put("slice_cr_qp_offset", slice_cr_qp_offset)
        s.put("deblocking_filter_override_flag", deblocking_filter_override_flag)
        s.put("slice_deblocking_filter_disabled_flag", slice_deblocking_filter_disabled_flag)
        s.put("slice_beta_offset_div2", slice_beta_offset_div2)
        s.put("slice_tc_offset_div2", slice_tc_offset_div2)
        s.put("slice_loop_filter_across_slices_enabled_flag", slice_loop_filter_across_slices_enabled_flag)
        s.put("num_entry_point_offsets", num_entry_point_offsets)
        s.put("offset_len_minus1", offset_len_minus1)
        s.put("first_entry_point", first_entry_point)
        s.put("slice_segment_header_extension_length", slice_segment_header_extension_length)
        s.put("unit_offset", unit_offset)
        s.put("NumBytesInNalUnit", NumBytesInNalUnit)
        s.put("slice_segment_data_offset", slice_segment_data_offset)
        s.put("slice_segment_header_bits", slice_segment_header_bits)
    }
}
