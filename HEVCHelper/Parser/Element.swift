//
//  Element.swift
//  The names of the syntax elements, as H.265 has them. A refusal says with one of them what was wrong. Our tests compared what the parser reads with HM, the standard's
//  reference decoder, element by element, by these names.
//  An element's number is its place in this list. The numbers are only for logs: kElements in BroadcomBCM2712HEVC/Layout.h has the same names in the same order.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

enum Element: Int32, CaseIterable {
    // The hvcC record (ISO/IEC 14496-15) and the unit
    case none, configurationVersion, lengthSizeMinusOne, numOfArrays, numNalus, nalUnitLength, nal_unit_header, forbidden_zero_bit, nal_unit_type, nuh_temporal_id_plus1
    // Parameter sets
    case num_negative_pics, num_positive_pics, scaling_list_pred_mode_flag, scaling_list_pred_matrix_id_delta, scaling_list_dc_coef_minus8, scaling_list_delta_coef,
         general_profile_space, general_tier_flag, general_profile_idc, general_profile_compatibility_flag, general_level_idc, sub_layer_profile_present_flag,
         sub_layer_level_present_flag, reserved_zero_2bits, sub_layer_profile_space, sub_layer_tier_flag, sub_layer_profile_idc, sub_layer_profile_compatibility_flag,
         sub_layer_level_idc, general_progressive_source_flag, general_interlaced_source_flag, general_non_packed_constraint_flag, general_frame_only_constraint_flag,
         general_reserved_zero_43bits, general_inbld_flag, vps_video_parameter_set_id, vps_base_layer_internal_flag, vps_base_layer_available_flag,
         vps_max_layers_minus1, vps_max_sub_layers_minus1, vps_temporal_id_nesting_flag, vps_reserved_0xffff_16bits, vps_sub_layer_ordering_info_present_flag,
         vps_max_dec_pic_buffering_minus1, vps_max_num_reorder_pics, vps_max_latency_increase_plus1, vps_max_layer_id, vps_num_layer_sets_minus1, layer_id_included_flag,
         vps_timing_info_present_flag, vps_num_units_in_tick, vps_time_scale, vps_poc_proportional_to_timing_flag, vps_num_ticks_poc_diff_one_minus1,
         vps_num_hrd_parameters, hrd_layer_set_idx, cprms_present_flag, vps_extension_flag, nal_hrd_parameters_present_flag, vcl_hrd_parameters_present_flag,
         sub_pic_hrd_params_present_flag, tick_divisor_minus2, du_cpb_removal_delay_increment_length_minus1, sub_pic_cpb_params_in_pic_timing_sei_flag,
         dpb_output_delay_du_length_minus1, bit_rate_scale, cpb_size_scale, cpb_size_du_scale, initial_cpb_removal_delay_length_minus1,
         au_cpb_removal_delay_length_minus1, dpb_output_delay_length_minus1, fixed_pic_rate_general_flag, fixed_pic_rate_within_cvs_flag,
         elemental_duration_in_tc_minus1, low_delay_hrd_flag, cpb_cnt_minus1, bit_rate_value_minus1, cpb_size_value_minus1, cpb_size_du_value_minus1,
         bit_rate_du_value_minus1, cbr_flag, aspect_ratio_info_present_flag, aspect_ratio_idc, sar_width, sar_height, overscan_info_present_flag,
         overscan_appropriate_flag, video_signal_type_present_flag, video_format, video_full_range_flag, colour_description_present_flag, colour_primaries,
         transfer_characteristics, matrix_coeffs, chroma_loc_info_present_flag, chroma_sample_loc_type_top_field, chroma_sample_loc_type_bottom_field,
         neutral_chroma_indication_flag, field_seq_flag, frame_field_info_present_flag, default_display_window_flag, def_disp_win_left_offset, def_disp_win_right_offset,
         def_disp_win_top_offset, def_disp_win_bottom_offset, vui_timing_info_present_flag, vui_num_units_in_tick, vui_time_scale, vui_poc_proportional_to_timing_flag,
         vui_num_ticks_poc_diff_one_minus1, vui_hrd_parameters_present_flag, bitstream_restriction_flag, tiles_fixed_structure_flag,
         motion_vectors_over_pic_boundaries_flag, restricted_ref_pic_lists_flag, min_spatial_segmentation_idc, max_bytes_per_pic_denom, max_bits_per_min_cu_denom,
         log2_max_mv_length_horizontal, log2_max_mv_length_vertical, inter_ref_pic_set_prediction_flag, delta_poc_s0_minus1, used_by_curr_pic_s0_flag,
         delta_poc_s1_minus1, used_by_curr_pic_s1_flag, delta_idx_minus1, delta_rps_sign, abs_delta_rps_minus1, used_by_curr_pic_flag, use_delta_flag,
         sps_video_parameter_set_id, sps_max_sub_layers_minus1, sps_temporal_id_nesting_flag, sps_seq_parameter_set_id, chroma_format_idc, separate_colour_plane_flag,
         pic_width_in_luma_samples, pic_height_in_luma_samples, conformance_window_flag, conf_win_left_offset, conf_win_right_offset, conf_win_top_offset,
         conf_win_bottom_offset, bit_depth_luma_minus8, bit_depth_chroma_minus8, log2_max_pic_order_cnt_lsb_minus4, sps_sub_layer_ordering_info_present_flag,
         sps_max_dec_pic_buffering_minus1, sps_max_num_reorder_pics, sps_max_latency_increase_plus1, log2_min_luma_coding_block_size_minus3,
         log2_diff_max_min_luma_coding_block_size, log2_min_luma_transform_block_size_minus2, log2_diff_max_min_luma_transform_block_size,
         max_transform_hierarchy_depth_inter, max_transform_hierarchy_depth_intra, scaling_list_enabled_flag, sps_scaling_list_data_present_flag, amp_enabled_flag,
         sample_adaptive_offset_enabled_flag, pcm_enabled_flag, pcm_sample_bit_depth_luma_minus1, pcm_sample_bit_depth_chroma_minus1,
         log2_min_pcm_luma_coding_block_size_minus3, log2_diff_max_min_pcm_luma_coding_block_size, pcm_loop_filter_disabled_flag, num_short_term_ref_pic_sets,
         long_term_ref_pics_present_flag, num_long_term_ref_pics_sps, lt_ref_pic_poc_lsb_sps, used_by_curr_pic_lt_sps_flag, sps_temporal_mvp_enabled_flag,
         strong_intra_smoothing_enabled_flag, vui_parameters_present_flag, sps_extension_present_flag, sps_range_extension_flag, sps_multilayer_extension_flag,
         sps_3d_extension_flag, sps_scc_extension_flag, sps_extension_4bits, transform_skip_rotation_enabled_flag, transform_skip_context_enabled_flag, implicit_rdpcm_enabled_flag,
         explicit_rdpcm_enabled_flag, extended_precision_processing_flag, intra_smoothing_disabled_flag, high_precision_offsets_enabled_flag,
         persistent_rice_adaptation_enabled_flag, cabac_bypass_alignment_enabled_flag, pps_pic_parameter_set_id, pps_seq_parameter_set_id,
         dependent_slice_segments_enabled_flag, output_flag_present_flag, num_extra_slice_header_bits, sign_data_hiding_enabled_flag, cabac_init_present_flag,
         num_ref_idx_l0_default_active_minus1, num_ref_idx_l1_default_active_minus1, init_qp_minus26, constrained_intra_pred_flag, transform_skip_enabled_flag,
         cu_qp_delta_enabled_flag, diff_cu_qp_delta_depth, pps_cb_qp_offset, pps_cr_qp_offset, pps_slice_chroma_qp_offsets_present_flag, weighted_pred_flag,
         weighted_bipred_flag, transquant_bypass_enabled_flag, tiles_enabled_flag, entropy_coding_sync_enabled_flag, num_tile_columns_minus1, num_tile_rows_minus1,
         uniform_spacing_flag, column_width_minus1, row_height_minus1, loop_filter_across_tiles_enabled_flag, pps_loop_filter_across_slices_enabled_flag,
         deblocking_filter_control_present_flag, deblocking_filter_override_enabled_flag, pps_deblocking_filter_disabled_flag, pps_beta_offset_div2, pps_tc_offset_div2,
         pps_scaling_list_data_present_flag, lists_modification_present_flag, log2_parallel_merge_level_minus2, slice_segment_header_extension_present_flag,
         pps_extension_present_flag, pps_range_extension_flag, pps_multilayer_extension_flag, pps_3d_extension_flag, pps_scc_extension_flag, pps_extension_4bits,
         log2_max_transform_skip_block_size_minus2, cross_component_prediction_enabled_flag, chroma_qp_offset_list_enabled_flag, diff_cu_chroma_qp_offset_depth,
         chroma_qp_offset_list_len_minus1, cb_qp_offset_list, cr_qp_offset_list, log2_sao_offset_scale_luma, log2_sao_offset_scale_chroma
    // Slices
    case slice_pic_order_cnt_lsb, first_slice_segment_in_pic_flag, no_output_of_prior_pics_flag, slice_pic_parameter_set_id, dependent_slice_segment_flag,
         slice_segment_address, num_entry_point_offsets, offset_len_minus1, entry_point_offset_minus1, slice_segment_header_extension_length,
         slice_segment_header_extension_data_byte, slice_reserved_flag, slice_type, pic_output_flag, slice_temporal_mvp_enabled_flag, slice_sao_luma_flag,
         slice_sao_chroma_flag, slice_qp_delta, slice_cb_qp_offset, slice_cr_qp_offset, deblocking_filter_override_flag, slice_deblocking_filter_disabled_flag,
         slice_beta_offset_div2, slice_tc_offset_div2, slice_loop_filter_across_slices_enabled_flag, short_term_ref_pic_set_sps_flag, short_term_ref_pic_set_idx,
         num_long_term_sps, num_long_term_pics, lt_idx_sps, poc_lsb_lt, used_by_curr_pic_lt_flag, delta_poc_msb_present_flag, delta_poc_msb_cycle_lt,
         num_ref_idx_active_override_flag, num_ref_idx_l0_active_minus1, num_ref_idx_l1_active_minus1, ref_pic_list_modification_flag_l0,
         ref_pic_list_modification_flag_l1, list_entry_l0, list_entry_l1, mvd_l1_zero_flag, cabac_init_flag, collocated_from_l0_flag, collocated_ref_idx,
         five_minus_max_num_merge_cand, luma_log2_weight_denom, delta_chroma_log2_weight_denom, luma_weight_l0_flag, luma_weight_l1_flag, chroma_weight_l0_flag,
         chroma_weight_l1_flag, delta_luma_weight_l0, delta_luma_weight_l1, luma_offset_l0, luma_offset_l1, delta_chroma_weight_l0, delta_chroma_weight_l1,
         delta_chroma_offset_l0, delta_chroma_offset_l1
    // The end of a slice's header, and what comes behind it
    case alignment_bit_equal_to_one
    case slice_segment_data
}
