//
//  ParameterSetTests.swift
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The film's parameter sets, one rule or limit at a time. What has to come out is from the text of H.265, or is our own decision (HEVCHelper/Parser/Limits.swift).
//

import XCTest

final class ParameterSetTests: XCTestCase {
    func testSequenceParameterSets() {
        let run = { (unit: Unit) in start(unit) }
        limits("sps_max_sub_layers_minus1", aSPS, 0...0, below: false, above: false, run)
        expect("7 temporal layers", start(change(aSPS) { $0["sps_max_sub_layers_minus1"] = 7 }), "outOfRange sps_max_sub_layers_minus1")
        limits("sps_seq_parameter_set_id", aSPS, 0...0, below: false, above: false, run)
        expect("set 16", start(change(aSPS) { $0["sps_seq_parameter_set_id"] = 16 }), "outOfRange sps_seq_parameter_set_id")
        expect("format 4", start(change(aSPS) { $0["chroma_format_idc"] = 4 }), "outOfRange chroma_format_idc")
        expect("width 0", start(change(aSPS) { $0["pic_width_in_luma_samples"] = 0 }), "outOfRange pic_width_in_luma_samples")
        expect("height 0", start(change(aSPS) { $0["pic_height_in_luma_samples"] = 0 }), "outOfRange pic_height_in_luma_samples")
        expect("width not of blocks", start(change(aSPS) { $0["pic_width_in_luma_samples"] = 412 }), "outOfRange pic_width_in_luma_samples")
        expect("height not of blocks", start(change(aSPS) { $0["pic_height_in_luma_samples"] = 236 }), "outOfRange pic_height_in_luma_samples")
        expect("width beyond all", start(change(aSPS) { $0["pic_width_in_luma_samples"] = 65544 }), "outOfRange pic_width_in_luma_samples")
        let window = change(aSPS) {
            $0["conformance_window_flag"] = 1
            $0.add(after: "conformance_window_flag", [.ue("conf_win_left_offset", 0), .ue("conf_win_right_offset", 0), .ue("conf_win_top_offset", 0), .ue("conf_win_bottom_offset", 0)])
        }
        limits("conf_win_left_offset", window, 0...207, below: false, run)
        limits("conf_win_right_offset", change(window) { $0["conf_win_left_offset"] = 7 }, 0...200, below: false, run)
        limits("conf_win_top_offset", window, 0...119, below: false, run)
        limits("conf_win_bottom_offset", change(window) { $0["conf_win_top_offset"] = 9 }, 0...110, below: false, run)
        expect("depth 17", start(change(aSPS) { $0["bit_depth_luma_minus8"] = 9 }), "outOfRange bit_depth_luma_minus8")
        expect("depth 17 of the colours", start(change(aSPS) { $0["bit_depth_chroma_minus8"] = 9 }), "outOfRange bit_depth_chroma_minus8")
        limits("log2_max_pic_order_cnt_lsb_minus4", aSPS, 0...12, below: false, run)
        limits("sps_max_num_reorder_pics", aSPS, 0...4, below: false, run)
        expect("17 pictures", start(change(aSPS) { $0["sps_max_dec_pic_buffering_minus1"] = 16 }), "outOfRange sps_max_dec_pic_buffering_minus1")
        limits("sps_max_latency_increase_plus1", aSPS, 0...0xffff_fffe, below: false, above: false, run)

        // Two layers: the second may not need less than the first
        let layers = change(aSPS) {
            $0["sps_max_sub_layers_minus1"] = 1
            $0.add(after: "general_level_idc", [.f("a", 0), .f("b", 0), .u("reserved", 14, 0)])
            $0.add(after: "sps_max_latency_increase_plus1", [.ue("sps_max_dec_pic_buffering_minus1.1", 4), .ue("sps_max_num_reorder_pics.1", 0), .ue("sps_max_latency_increase_plus1.1", 0)])
        }
        limits("sps_max_dec_pic_buffering_minus1.1", layers, 4...15, run)
        limits("sps_max_num_reorder_pics.1", change(layers) { $0["sps_max_num_reorder_pics"] = 2 }, 2...4, run)

        limits("log2_min_luma_coding_block_size_minus3", change(aSPS) {
            $0["pic_width_in_luma_samples"] = 448
            $0["pic_height_in_luma_samples"] = 256
            $0["log2_diff_max_min_luma_coding_block_size"] = 0
            $0["log2_diff_max_min_luma_transform_block_size"] = 2
        }, 1...3, below: false, run)
        expect("blocks of 8", start(change(aSPS) { $0["log2_diff_max_min_luma_coding_block_size"] = 0 }), "outOfRange log2_diff_max_min_luma_coding_block_size")
        limits("log2_diff_max_min_luma_coding_block_size", change(aSPS) { $0["log2_diff_max_min_luma_transform_block_size"] = 2 }, 1...3, run)
        expect("transform not below the block", start(change(aSPS) { $0["log2_min_luma_transform_block_size_minus2"] = 1 }), "outOfRange log2_min_luma_transform_block_size_minus2")
        limits("log2_diff_max_min_luma_transform_block_size", aSPS, 0...3, below: false, run)
        expect("transform above the block", start(change(aSPS) { $0["log2_diff_max_min_luma_coding_block_size"] = 1 }), "outOfRange log2_diff_max_min_luma_transform_block_size")
        limits("max_transform_hierarchy_depth_inter", aSPS, 0...4, below: false, run)
        limits("max_transform_hierarchy_depth_intra", aSPS, 0...4, below: false, run)

        let pcm = change(aSPS) {
            $0["pcm_enabled_flag"] = 1
            $0.add(after: "pcm_enabled_flag", [.u("pcm_sample_bit_depth_luma_minus1", 4, 7), .u("pcm_sample_bit_depth_chroma_minus1", 4, 7), .ue("log2_min_pcm_luma_coding_block_size_minus3", 0),
                                              .ue("log2_diff_max_min_pcm_luma_coding_block_size", 0), .f("pcm_loop_filter_disabled_flag", 0)])
        }
        limits("pcm_sample_bit_depth_luma_minus1", pcm, 0...7, below: false, run)
        limits("pcm_sample_bit_depth_chroma_minus1", pcm, 0...7, below: false, run)
        limits("log2_min_pcm_luma_coding_block_size_minus3", pcm, 0...2, below: false, run)
        limits("log2_diff_max_min_pcm_luma_coding_block_size", pcm, 0...2, below: false, run)
        expect("PCM below the smallest block", start(change(pcm) {
            $0["pic_width_in_luma_samples"] = 448
            $0["pic_height_in_luma_samples"] = 256
            $0["log2_min_luma_coding_block_size_minus3"] = 1
            $0["log2_diff_max_min_luma_coding_block_size"] = 2
        }), "outOfRange log2_min_pcm_luma_coding_block_size_minus3")

        // Candidate sets
        func sets(_ count: Int, _ fields: [Field]) -> Unit {
            change(aSPS) {
                $0["num_short_term_ref_pic_sets"] = count
                $0.add(after: "num_short_term_ref_pic_sets", fields)
            }
        }
        let empty: [Field] = [.ue("n", 0), .ue("p", 0)], emptyLater: [Field] = [.f("inter", 0)] + empty
        expect("64 sets", start(sets(64, empty + (1..<64).flatMap { _ in emptyLater })), "ours")
        expect("65 sets", start(sets(65, empty + (1..<65).flatMap { _ in emptyLater })), "outOfRange num_short_term_ref_pic_sets")
        let four: [Field] = [.ue("num_negative_pics", 4), .ue("num_positive_pics", 0)] + (0..<4).flatMap { [Field.ue("d.\($0)", 0), .f("u", 1)] }
        expect("4 before", start(sets(1, four)), "ours")
        expect("5 before", start(sets(1, [.ue("num_negative_pics", 5)])), "outOfRange num_negative_pics")
        expect("4 before and 1 after", start(sets(1, change(Unit(0, four)) { $0["num_positive_pics"] = 1 }.fields)), "outOfRange num_positive_pics")
        expect("distance 32768", start(sets(1, [.ue("n", 1), .ue("p", 0), .ue("d", 32767), .f("u", 1)])), "ours")
        expect("distance 32769", start(sets(1, [.ue("n", 1), .ue("p", 0), .ue("d", 32768), .f("u", 1)])), "outOfRange delta_poc_s0_minus1")
        expect("distance 32769 after", start(sets(1, [.ue("n", 0), .ue("p", 1), .ue("d", 32768), .f("u", 1)])), "outOfRange delta_poc_s1_minus1")
        expect("predicted distance 32769", start(sets(2, empty + [.f("inter", 1), .f("sign", 0), .ue("abs", 32768)])), "outOfRange abs_delta_rps_minus1")
        // 16 pictures in the source, and one more from the prediction: 17
        let wide = change(aSPS) { $0["sps_max_dec_pic_buffering_minus1"] = 15 }
        func seventeen(_ sign: Int, _ one: Int) -> Unit {
            change(wide) {
                $0["num_short_term_ref_pic_sets"] = 3
                let fifteen: [Field] = [.ue("n", sign == 1 ? 15 : 0), .ue("p", sign == 1 ? 0 : 15)] + (0..<15).flatMap { _ in [Field.ue("d", 0), .f("u", 1)] }
                let more: [Field] = [.f("inter", 1), .f("sign", sign), .ue("abs", 0)] + (0..<16).map { _ in Field.f("used", 1) }
                let again: [Field] = [.f("inter", 1), .f("sign", sign), .ue("abs", 0)] + (0..<16).map { _ in Field.f("used", 1) } + [.f("used", one)] + (one == 0 ? [.f("use_delta", 0)] : [])
                $0.add(after: "num_short_term_ref_pic_sets", fifteen + more + again)
            }
        }
        expect("16 by prediction", start(seventeen(1, 0)), "ours")
        expect("17 by prediction", start(seventeen(1, 1)), "outOfRange num_negative_pics")
        expect("17 after by prediction", start(seventeen(0, 1)), "outOfRange num_positive_pics")

        let long = change(aSPS) {
            $0["long_term_ref_pics_present_flag"] = 1
            $0.add(after: "long_term_ref_pics_present_flag", [.ue("num_long_term_ref_pics_sps", 0)])
        }
        expect("32 long-term candidates", start(change(long) {
            $0["num_long_term_ref_pics_sps"] = 32
            $0.add(after: "num_long_term_ref_pics_sps", (0..<32).map { .u("lt", 9, $0) })
        }), "ours")
        expect("33 long-term candidates", start(change(long) { $0["num_long_term_ref_pics_sps"] = 33 }), "outOfRange num_long_term_ref_pics_sps")

        // Extensions: what is for others is not looked at, whatever it is
        func extended(_ flags: Int, _ more: [Field] = []) -> Unit {
            change(aSPS) {
                $0["sps_extension_present_flag"] = 1
                $0.add(after: "sps_extension_present_flag", [.u("flags", 8, flags)] + more)
            }
        }
        expect("extension without any", start(extended(0)), "ours")
        expect("range extension with nothing", start(extended(0x80, [.u("nine", 9, 0)])), "ours")
        for bit in 0..<9 { expect("range tool \(bit)", start(extended(0x80, [.u("nine", 9, 1 << bit)])), "notOurTool sps_range_extension_flag") }
        expect("multilayer", start(extended(0x40, [.f("vert", 1)])), "ours")
        expect("three dimensions", start(extended(0x20, [.u("what", 9, 0x155)])), "ours")
        expect("screen contents", start(extended(0x10, [.u("what", 9, 0)])), "notOurTool sps_scc_extension_flag")
        expect("extension of the future", start(extended(0x01, [.u("what", 9, 0x155)])), "ours")
        expect("rubbish behind", start(extended(0, [.f("rubbish", 1)])), "badEnd")
        expect("rubbish behind without extension", start(change(aSPS) { $0.fields.append(.f("rubbish", 0)) }), "badEnd")

        // Scaling lists
        let scaled = change(aSPS) {
            $0["scaling_list_enabled_flag"] = 1
            $0.add(after: "scaling_list_enabled_flag", [.f("sps_scaling_list_data_present_flag", 1)] + (0..<20).flatMap { [Field.f("mode.\($0)", 0), .ue("delta.\($0)", 0)] })
        }
        expect("20 default lists", start(scaled), "ours")
        expect("list from before the first", start(change(scaled) { $0["delta.0"] = 1 }), "outOfRange scaling_list_pred_matrix_id_delta")
        expect("list from the first", start(change(scaled) { $0["delta.11"] = 5 }), "ours")
        expect("list from another size", start(change(scaled) { $0["delta.11"] = 6 }), "outOfRange scaling_list_pred_matrix_id_delta")
        expect("the second of the largest from the first", start(change(scaled) { $0["delta.19"] = 1 }), "ours")
        expect("the second of the largest from none", start(change(scaled) { $0["delta.19"] = 2 }), "outOfRange scaling_list_pred_matrix_id_delta")
        func coded(_ list: Int, _ dc: Int?, _ first: Int) -> Unit {
            change(scaled) {
                $0["mode.\(list)"] = 1
                let count = list < 6 ? 16 : 64
                $0.replace("delta.\(list)", (dc.map { [Field.se("dc", $0)] } ?? []) + [.se("c", first)] + (1..<count).map { _ in .se("c", 0) })
            }
        }
        expect("factor 0", start(coded(0, nil, -8)), "outOfRange scaling_list_delta_coef")
        expect("factor 1", start(coded(0, nil, -7)), "ours")
        expect("factor 0 by going round", start(coded(12, 247, 1)), "outOfRange scaling_list_delta_coef")
        expect("difference -128", start(coded(12, 247, -128)), "ours")
        expect("difference -129", start(coded(12, 247, -129)), "outOfRange scaling_list_delta_coef")
        expect("difference 127", start(coded(12, 0, 127)), "ours")
        expect("difference 128", start(coded(12, 0, 128)), "outOfRange scaling_list_delta_coef")
        expect("DC 1", start(coded(12, -7, 0)), "ours")
        expect("DC 0", start(coded(12, -8, 1)), "outOfRange scaling_list_dc_coef_minus8")
        expect("DC 256", start(coded(12, 248, 1)), "outOfRange scaling_list_dc_coef_minus8")

        // The VUI's elements with a range
        func vui(_ fields: [Field]) -> Unit {
            change(aSPS) {
                $0["vui_parameters_present_flag"] = 1
                $0.add(after: "vui_parameters_present_flag", fields)
            }
        }
        let quiet: [Field] = [.f("aspect", 0), .f("overscan", 0), .f("video", 0), .f("chroma", 0), .f("neutral", 0), .f("field", 0), .f("frame", 0), .f("window", 0), .f("timing", 0), .f("rest", 0)]
        expect("VUI with nothing", start(vui(quiet)), "ours")
        let place = vui(change(Unit(0, quiet)) {
            $0["chroma"] = 1
            $0.add(after: "chroma", [.ue("chroma_sample_loc_type_top_field", 0), .ue("chroma_sample_loc_type_bottom_field", 0)])
        }.fields)
        limits("chroma_sample_loc_type_top_field", place, 0...5, below: false, run)
        limits("chroma_sample_loc_type_bottom_field", place, 0...5, below: false, run)
        let rest = vui(change(Unit(0, quiet)) {
            $0["rest"] = 1
            $0.add(after: "rest", [.u("three", 3, 0), .ue("min_spatial_segmentation_idc", 0), .ue("max_bytes_per_pic_denom", 0), .ue("max_bits_per_min_cu_denom", 0),
                                   .ue("log2_max_mv_length_horizontal", 0), .ue("log2_max_mv_length_vertical", 0)])
        }.fields)
        limits("min_spatial_segmentation_idc", rest, 0...4095, below: false, run)
        limits("max_bytes_per_pic_denom", rest, 0...16, below: false, run)
        limits("max_bits_per_min_cu_denom", rest, 0...16, below: false, run)
        limits("log2_max_mv_length_horizontal", rest, 0...15, below: false, run)
        limits("log2_max_mv_length_vertical", rest, 0...15, below: false, run)
    }

    func testPictureParameterSets() {
        let run = { (unit: Unit) in start(aSPS, unit) }
        expect("set 63", start(aSPS, change(aPPS) { $0["pps_pic_parameter_set_id"] = 63 }), "ours")
        expect("set 64", start(aSPS, change(aPPS) { $0["pps_pic_parameter_set_id"] = 64 }), "outOfRange pps_pic_parameter_set_id")
        expect("sequence set that is not there", start(aSPS, change(aPPS) { $0["pps_seq_parameter_set_id"] = 15 }), "noSuchSet pps_seq_parameter_set_id")
        expect("sequence set 16", start(aSPS, change(aPPS) { $0["pps_seq_parameter_set_id"] = 16 }), "outOfRange pps_seq_parameter_set_id")
        limits("num_ref_idx_l0_default_active_minus1", aPPS, 0...14, below: false, run)
        limits("num_ref_idx_l1_default_active_minus1", aPPS, 0...14, below: false, run)
        limits("init_qp_minus26", aPPS, -26...25, run)
        let ten = change(aSPS) {
            $0["general_profile_idc"] = 2
            $0["bit_depth_luma_minus8"] = 2
            $0["bit_depth_chroma_minus8"] = 2
        }
        limits("init_qp_minus26", aPPS, -38...25) { start(ten, $0) }
        limits("pps_cb_qp_offset", aPPS, -12...12, run)
        limits("pps_cr_qp_offset", aPPS, -12...12, run)
        let delta = change(aPPS) {
            $0["cu_qp_delta_enabled_flag"] = 1
            $0.add(after: "cu_qp_delta_enabled_flag", [.ue("diff_cu_qp_delta_depth", 0)])
        }
        limits("diff_cu_qp_delta_depth", delta, 0...3, below: false, run)
        limits("diff_cu_qp_delta_depth", delta, 0...1, below: false) {
            start(change(aSPS) {
                $0["log2_diff_max_min_luma_coding_block_size"] = 1
                $0["log2_diff_max_min_luma_transform_block_size"] = 2
            }, $0)
        }
        limits("log2_parallel_merge_level_minus2", aPPS, 0...4, below: false, run)
        limits("log2_parallel_merge_level_minus2", aPPS, 0...2, below: false) {
            start(change(aSPS) {
                $0["log2_diff_max_min_luma_coding_block_size"] = 1
                $0["log2_diff_max_min_luma_transform_block_size"] = 2
            }, $0)
        }
        let deblocking = change(aPPS) {
            $0["deblocking_filter_control_present_flag"] = 1
            $0.add(after: "deblocking_filter_control_present_flag", [.f("override", 0), .f("off", 0), .se("pps_beta_offset_div2", 0), .se("pps_tc_offset_div2", 0)])
        }
        limits("pps_beta_offset_div2", deblocking, -6...6, run)
        limits("pps_tc_offset_div2", deblocking, -6...6, run)
        let lists = change(aPPS) {
            $0["pps_scaling_list_data_present_flag"] = 1
            $0.add(after: "pps_scaling_list_data_present_flag", (0..<20).flatMap { _ in [Field.f("mode", 0), .ue("delta", 0)] })
        }
        expect("lists where the sequence has none", start(aSPS, lists), "outOfRange pps_scaling_list_data_present_flag")
        expect("lists of the picture", start(change(aSPS) {
            $0["scaling_list_enabled_flag"] = 1
            $0.add(after: "scaling_list_enabled_flag", [.f("present", 0)])
        }, lists), "ours")

        // Tiles, in a picture of 1024 x 512 with blocks of 64: 16 x 8
        let wide = change(aSPS) {
            $0["pic_width_in_luma_samples"] = 1024
            $0["pic_height_in_luma_samples"] = 512
        }
        func tiled(_ columns: Int, _ rows: Int, _ sizes: [Field]? = nil) -> Unit {
            change(aPPS) {
                $0["tiles_enabled_flag"] = 1
                $0.add(after: "entropy_coding_sync_enabled_flag", [.ue("num_tile_columns_minus1", columns - 1), .ue("num_tile_rows_minus1", rows - 1), .f("uniform_spacing_flag", sizes == nil ? 1 : 0)]
                       + (sizes ?? []) + [.f("across", 1)])
            }
        }
        expect("4 x 5 tiles", start(wide, tiled(4, 5)), "ours")
        expect("5 tiles of 204", start(wide, tiled(5, 1)), "notOurTool column_width_minus1")
        expect("one tile", start(wide, tiled(1, 1)), "outOfRange num_tile_rows_minus1")
        expect("21 columns", start(wide, tiled(21, 1)), "outOfRange num_tile_columns_minus1")
        expect("23 rows", start(wide, tiled(1, 23)), "outOfRange num_tile_rows_minus1")
        expect("17 columns of 16 blocks", start(wide, tiled(17, 1)), "outOfRange num_tile_columns_minus1")
        expect("9 rows of 8 blocks", start(wide, tiled(1, 9)), "outOfRange num_tile_rows_minus1")
        expect("6 rows where the level has 5", start(wide, tiled(1, 6)), "beyondItsLevel num_tile_rows_minus1")
        expect("12 and 4 blocks", start(wide, tiled(2, 1, [.ue("w", 11)])), "ours")
        expect("13 and 3 blocks", start(wide, tiled(2, 1, [.ue("w", 12)])), "notOurTool column_width_minus1")
        expect("16 and no block", start(wide, tiled(2, 1, [.ue("w", 15)])), "outOfRange column_width_minus1")
        expect("7 and 1 rows", start(wide, tiled(1, 2, [.ue("h", 6)])), "ours")
        expect("8 and no row", start(wide, tiled(1, 2, [.ue("h", 7)])), "outOfRange row_height_minus1")
        let small = change(wide) {                      // blocks of 16: a tile could be 16 high
            $0["log2_diff_max_min_luma_coding_block_size"] = 1
            $0["log2_diff_max_min_luma_transform_block_size"] = 2
        }
        expect("rows of 64", start(small, tiled(1, 2, [.ue("h", 3)])), "ours")
        expect("rows of 48", start(small, tiled(1, 2, [.ue("h", 2)])), "notOurTool row_height_minus1")
        expect("tiles and wavefront", start(wide, change(tiled(2, 1)) { $0["entropy_coding_sync_enabled_flag"] = 1 }), "notOurTool entropy_coding_sync_enabled_flag")
        let level5 = change(aSPS) {
            $0["general_level_idc"] = 153
            $0["pic_width_in_luma_samples"] = 4096
            $0["pic_height_in_luma_samples"] = 2160
        }
        expect("10 columns in level 5.1", start(level5, tiled(10, 1)), "ours")
        expect("11 columns in level 5.1", start(level5, tiled(11, 1)), "beyondItsLevel num_tile_columns_minus1")
        expect("16 x 22 tiles in level 6.2", start(change(level5) { $0["general_level_idc"] = 186 }, tiled(16, 22)), "ours")

        func extended(_ flags: Int, _ more: [Field] = []) -> Unit {
            change(aPPS) {
                $0["pps_extension_present_flag"] = 1
                $0.add(after: "pps_extension_present_flag", [.u("flags", 8, flags)] + more)
            }
        }
        let range: [Field] = [.f("cross", 0), .f("list", 0), .ue("luma", 0), .ue("chroma", 0)]
        func ranged(_ edit: (inout Unit) -> Void) -> Unit { extended(0x80, change(Unit(0, range), edit).fields) }
        expect("range extension with nothing", start(aSPS, ranged { _ in }), "ours")
        expect("prediction of colours", start(aSPS, ranged { $0["cross"] = 1 }), "outOfRange cross_component_prediction_enabled_flag")
        expect("offsets of colours", start(aSPS, ranged { $0.replace("list", [.f("list", 1), .ue("depth", 0), .ue("length", 0), .se("cb", 0), .se("cr", 0)]) }),
               "notOurTool chroma_qp_offset_list_enabled_flag")
        expect("7 offsets of colours", start(aSPS, ranged { $0.replace("list", [.f("list", 1), .ue("depth", 0), .ue("length", 6)]) }), "outOfRange chroma_qp_offset_list_len_minus1")
        expect("scaled offsets", start(aSPS, ranged { $0["luma"] = 1 }), "outOfRange log2_sao_offset_scale_luma")
        expect("scaled offsets of colours", start(aSPS, ranged { $0["chroma"] = 1 }), "outOfRange log2_sao_offset_scale_chroma")
        expect("large blocks without transform", start(aSPS, change(extended(0x80, [.ue("log2", 1)] + range)) { $0["transform_skip_enabled_flag"] = 1 }),
               "notOurTool log2_max_transform_skip_block_size_minus2")
        expect("screen contents", start(aSPS, extended(0x10, [.f("what", 0)])), "notOurTool pps_scc_extension_flag")
        expect("extension for others", start(aSPS, extended(0x61, [.u("what", 9, 0x155)])), "ours")
        expect("rubbish behind", start(aSPS, extended(0, [.f("rubbish", 1)])), "badEnd")
    }

    func testVideoParameterSets() {
        let run = { (unit: Unit) in start(aSPS, aPPS, unit) }
        expect("7 temporal layers", run(change(aVPS) { $0["vps_max_sub_layers_minus1"] = 7 }), "outOfRange vps_max_sub_layers_minus1")
        limits("vps_max_dec_pic_buffering_minus1", aVPS, 0...15, below: false, run)
        limits("vps_max_num_reorder_pics", aVPS, 0...15, below: false, run)
        let layers = change(aVPS) {
            $0["vps_max_layer_id"] = 62
            $0["vps_num_layer_sets_minus1"] = 1023
            $0.add(after: "vps_num_layer_sets_minus1", (0..<1023 * 63 / 32).map { _ in .u("included", 32, 0xffff_ffff) } + [.u("included", 1023 * 63 % 32, 1)])
        }
        expect("the largest possible set is too long for us", run(layers), "tooLong")
        expect("1025 sets of layers", run(change(aVPS) { $0["vps_num_layer_sets_minus1"] = 1024 }), "outOfRange vps_num_layer_sets_minus1")
        expect("more layers than bits", run(change(aVPS) {
            $0["vps_max_layer_id"] = 62
            $0["vps_num_layer_sets_minus1"] = 1023
        }), "tooShort layer_id_included_flag")
        expect("an extension is not read", run(change(aVPS) {
            $0["vps_extension_flag"] = 1
            $0.add(after: "vps_extension_flag", [.u("what", 32, 0x1234_5678)])
        }), "ours")
        expect("rubbish behind", run(change(aVPS) { $0.fields.append(.f("rubbish", 1)) }), "badEnd")

        // HRD parameters: the second says that the common part is the first one's, which has NAL, two of them, and parts of pictures
        let hrd = change(aVPS) {
            $0["vps_timing_info_present_flag"] = 1
            $0.add(after: "vps_timing_info_present_flag", [
                .u("tick", 32, 1), .u("scale", 32, 60), .f("proportional", 0), .ue("vps_num_hrd_parameters", 1), .ue("hrd_layer_set_idx", 0),
                .f("nal", 1), .f("vcl", 1), .f("sub", 1), .u("sub", 19, 0), .u("scales", 8, 0), .u("du", 4, 0), .u("lengths", 15, 0),
                .f("general", 0), .f("within", 1), .ue("elemental_duration_in_tc_minus1", 0), .ue("cpb_cnt_minus1", 0),
                .ue("a", 0), .ue("b", 0), .ue("c", 0), .ue("d", 0), .f("cbr", 0), .ue("a", 0), .ue("b", 0), .ue("c", 0), .ue("d", 0), .f("cbr", 0)])
        }
        expect("HRD parameters", run(hrd), "ours")
        limits("elemental_duration_in_tc_minus1", hrd, 0...2047, below: false, run)
        expect("33 buffers", run(change(hrd) { $0["cpb_cnt_minus1"] = 32 }), "outOfRange cpb_cnt_minus1")
        expect("more HRD parameters than layer sets", run(change(hrd) { $0["vps_num_hrd_parameters"] = 2 }), "outOfRange vps_num_hrd_parameters")
        expect("HRD parameters of a set that is not there", run(change(hrd) { $0["hrd_layer_set_idx"] = 1 }), "outOfRange hrd_layer_set_idx")
        expect("the common part of the one before", run(change(hrd) {
            $0["vps_num_layer_sets_minus1"] = 1
            $0.add(after: "vps_num_layer_sets_minus1", [.f("included", 1)])
            $0["vps_num_hrd_parameters"] = 2
            $0.fields.insert(contentsOf: [.ue("set", 1), .f("cprms", 0), .f("general", 1), .ue("elemental", 0), .ue("count", 0),
                                          .ue("a", 1), .ue("b", 2), .ue("c", 3), .ue("d", 4), .f("cbr", 1), .ue("a", 5), .ue("b", 6), .ue("c", 7), .ue("d", 8), .f("cbr", 1)], at: $0.fields.count - 1)
        }), "ours")
    }

    func testWhatTheDriverTakes() {
        func sized(_ width: Int, _ height: Int, _ level: Int, _ buffering: Int = 0) -> String {
            start(change(aSPS) {
                $0["pic_width_in_luma_samples"] = width
                $0["pic_height_in_luma_samples"] = height
                $0["general_level_idc"] = level
                $0["sps_max_dec_pic_buffering_minus1"] = buffering
            })
        }
        expect("the largest", sized(4096, 2160, 153), "ours")
        expect("wider", sized(4104, 2160, 186), "notOurSize pic_width_in_luma_samples")
        expect("higher", sized(4096, 2168, 186), "notOurSize pic_height_in_luma_samples")
        expect("high, not wide", sized(2160, 4096, 153), "notOurSize pic_height_in_luma_samples")
        expect("level 6.2", sized(416, 240, 186), "ours")
        expect("level 6.3", sized(416, 240, 189), "notOurLevel general_level_idc")
        expect("level 8.5", sized(416, 240, 255), "notOurLevel general_level_idc")
        expect("level 0", sized(176, 144, 0), "ours")
        for (level, most) in [(30, 36864), (60, 122880), (63, 245760), (90, 552960), (93, 983040), (120, 2228224), (123, 2228224), (150, 8912896)] {
            // As square as it can be, in steps of 8
            var width = 8
            while (width + 8) * (width + 8) <= most { width += 8 }
            let height = most / width / 8 * 8
            expect("level \(level), \(width) x \(height)", sized(width, min(height, 2160), level), "ours")
            if height < 2160 { expect("level \(level), \(width) x \(height + 8)", sized(width, height + 8, level), "beyondItsLevel pic_height_in_luma_samples") }
        }
        expect("1280 x 768 in level 3.1", sized(1280, 768, 93), "ours")
        expect("1288 x 768 in level 3.1", sized(1288, 768, 93), "beyondItsLevel pic_height_in_luma_samples")
        expect("2800 wide in level 3.1", sized(2800, 64, 93), "ours")
        expect("2808 wide in level 3.1", sized(2808, 64, 93), "beyondItsLevel pic_width_in_luma_samples")
        expect("1400 high in level 3", sized(64, 2104, 90), "beyondItsLevel pic_height_in_luma_samples")
        for (width, height, most) in [(1920, 1088, 6), (1664, 1000, 8), (1280, 720, 12), (720, 576, 16)] {
            expect("\(most) pictures of \(width) x \(height) in level 4.1", sized(width, height, 123, most - 1), "ours")
            if most < 16 { expect("\(most + 1) pictures of \(width) x \(height) in level 4.1", sized(width, height, 123, most), "beyondItsLevel sps_max_dec_pic_buffering_minus1") }
        }
        // Exactly at the borders: a quarter, a half and three quarters of what level 4.1 allows
        for (width, height, most) in [(1088, 512, 16), (1088, 520, 12), (1088, 1024, 12), (1088, 1032, 8), (1632, 1024, 8), (1632, 1032, 6)] {
            expect("\(most) of \(width) x \(height)", sized(width, height, 123, most - 1), "ours")
            if most < 16 { expect("\(most + 1) of \(width) x \(height)", sized(width, height, 123, most), "beyondItsLevel sps_max_dec_pic_buffering_minus1") }
        }
        func with(_ values: [String: Int]) -> String { start(change(aSPS) { for (name, value) in values { $0[name] = value } }) }
        let small = ["log2_diff_max_min_luma_coding_block_size": 1, "log2_diff_max_min_luma_transform_block_size": 2]
        expect("blocks of 16 in level 4.1", with(small), "ours")
        expect("blocks of 16 in level 5", with(small.merging(["general_level_idc": 150]) { $1 }), "beyondItsLevel log2_diff_max_min_luma_coding_block_size")
        expect("Main 10", with(["general_profile_idc": 2, "compatibility": 0x2000_0000, "bit_depth_luma_minus8": 2, "bit_depth_chroma_minus8": 2]), "ours")
        expect("still picture", with(["general_profile_idc": 3, "compatibility": 0x7000_0000]), "ours")
        expect("range extensions", with(["general_profile_idc": 4, "compatibility": 0x0800_0000]), "notOurProfile general_profile_idc")
        expect("another profile that is Main too", with(["general_profile_idc": 6, "compatibility": 0x4200_0000]), "ours")
        expect("another profile space", with(["general_profile_space": 1]), "notOurProfile general_profile_space")
        expect("grey", with(["chroma_format_idc": 0]), "notOurChroma chroma_format_idc")
        expect("4:2:2", with(["chroma_format_idc": 2]), "notOurChroma chroma_format_idc")
        expect("4:4:4", start(change(aSPS) {
            $0["chroma_format_idc"] = 3
            $0.add(after: "chroma_format_idc", [.f("separate", 1)])
        }), "notOurChroma chroma_format_idc")
        expect("9 bit", with(["bit_depth_luma_minus8": 1, "bit_depth_chroma_minus8": 1]), "notOurDepth bit_depth_luma_minus8")
        expect("12 bit", with(["bit_depth_luma_minus8": 4, "bit_depth_chroma_minus8": 4]), "notOurDepth bit_depth_luma_minus8")
        expect("8 and 10 bit", with(["bit_depth_chroma_minus8": 2]), "notOurDepth bit_depth_chroma_minus8")
        // Whatever the record has must be ours, also what no other set names
        var trial = Trial(empty: ())
        expect("a second sequence set", trial.begin([aVPS, aSPS, change(aSPS) {
            $0["sps_seq_parameter_set_id"] = 3
            $0["chroma_format_idc"] = 2
        }, aPPS]), "notOurChroma chroma_format_idc")
    }

    func testBitsAndTheEndsOfSets() {
        var reader = Bits()
        func read(_ bytes: [UInt8], _ body: (inout Bits) throws(Refusal) -> Int) -> String {
            reader.open(bytes.span, most: 4096)
            do { return "\(try body(&reader))" } catch { return short(error) }
        }
        let largest = 0...0xffff_fffe
        expect("ue 0", read([0x80]) { r throws(Refusal) in try r.ue(.none, largest) }, "0")
        expect("ue of 63 bits", read([0, 0, 3, 0, 1, 0xff, 0xff, 0xff, 0xfe]) { r throws(Refusal) in try r.ue(.none, largest) }, "4294967294")
        expect("ue of 65 bits", read([0, 0, 3, 0, 0, 0x80, 0, 0, 3, 0, 0x80]) { r throws(Refusal) in try r.ue(.none, largest) }, "badCode")
        expect("only zeros", read([0, 0, 3, 0, 0, 3, 0, 0, 3]) { r throws(Refusal) in try r.ue(.none, largest) }, "tooShort")
        expect("ue behind the end", read([0x01, 0x40].dropLast()) { r throws(Refusal) in try r.ue(.none, largest) }, "tooShort")
        for (code, value) in [(0x80, 0), (0x40, 1), (0x60, -1), (0x20, 2), (0x28, -2), (0x30, 3), (0x38, -3)] {
            expect("se \(code)", read([UInt8(code)]) { r throws(Refusal) in try r.se(.none, -9...9) }, "\(value)")
        }
        expect("u of 32 bits at an odd place", read([0x7f, 0xff, 0xff, 0xff, 0x80]) { r throws(Refusal) in
            _ = try r.u(.none, 1)
            return try r.u(.none, 32)
        }, "4294967295")
        expect("u up to the last bit", read([0xab]) { r throws(Refusal) in try r.u(.none, 8) }, "171")
        expect("u beyond the last bit", read([0xab]) { r throws(Refusal) in try r.u(.none, 9) }, "tooShort")
        expect("without the third byte", read([0, 0, 3, 1]) { r throws(Refusal) in try r.u(.none, 24) }, "1")
        expect("two of them", read([0, 0, 3, 0, 0, 3, 7]) { r throws(Refusal) in
            _ = try r.u(.none, 32)
            return try r.u(.none, 8) + 1000 * r.rawByte
        }, "7007")
        expect("the byte behind one", read([0, 0, 3, 1]) { r throws(Refusal) in
            _ = try r.u(.none, 16)
            return r.rawByte
        }, "3")
        expect("a 3 that belongs there", read([0, 3, 0, 3]) { r throws(Refusal) in try r.u(.none, 32) }, "196611")
        expect("aligned: a whole byte", read([0xff, 0x80, 0x12]) { r throws(Refusal) in
            _ = try r.u(.none, 8)
            try r.align()
            return r.rawByte
        }, "2")
        expect("not aligned", read([0xf0, 0x80]) { r throws(Refusal) in
            _ = try r.u(.none, 4)
            try r.align()
            return 0
        }, "badEnd alignment_bit_equal_to_one")
        expect("not only zeros behind", read([0xfa, 0x80]) { r throws(Refusal) in
            _ = try r.u(.none, 4)
            try r.align()
            return 0
        }, "badEnd alignment_bit_equal_to_one")
        for (x, y) in [(1, 0), (2, 1), (3, 2), (4, 2), (5, 3), (64, 6), (65, 7)] { expect("ceilLog2 \(x)", ceilLog2(x), y) }

        // A set as bytes
        func start(_ bytes: [UInt8]) -> String {
            var trial = Trial(empty: ())
            return trial.begin(filmRecord([aVPS.bytes, bytes, aPPS.bytes]))
        }
        expect("zeros behind a set", start(aSPS.bytes + [0, 0, 0, 0]), "ours")
        expect("a start code in a set", start(aSPS.bytes + [0, 0, 1, 0x80]), "startCode")
        expect("three zeros in a set", start(aSPS.bytes + [0, 0, 0, 0x80]), "startCode")
        expect("a bit behind the end", start(aSPS.bytes + [0x80]), "badEnd")
        expect("nothing but zeros", start([33 << 1, 1, 0, 0, 0]), "tooShort")
        expect("nothing at all", start([33 << 1, 1]), "tooShort")
        for length in 3..<aSPS.bytes.count {
            let got = start(Array(aSPS.bytes[0..<length]))
            expect("cut after \(length)", got.hasPrefix("tooShort") ? "tooShort" : got, "tooShort")
        }
        let long = change(aSPS) {
            $0["sps_extension_present_flag"] = 1
            $0.add(after: "sps_extension_present_flag", [.u("flags", 8, 1)])
        }
        let filling = [UInt8](repeating: 0x55, count: 4096 - long.bytes.count)
        expect("4096 bytes", start(long.bytes + filling), "ours")
        expect("4097 bytes", start(long.bytes + filling + [0x55]), "tooLong")
    }

    func testRecords() {
        let sets = [aVPS.bytes, aSPS.bytes, aPPS.bytes], good = filmRecord(sets)
        func begin(_ bytes: [UInt8]) -> String {
            var trial = Trial(empty: ())
            return trial.begin(bytes)
        }
        func edit(_ change: (inout [UInt8]) -> Void) -> String {
            var bytes = good
            change(&bytes)
            return begin(bytes)
        }
        expect("record", begin(good), "ours")
        expect("nothing", begin([]), "badRecord")
        expect("22 bytes", begin(Array(good[0..<22])), "badRecord")
        expect("version 0", edit { $0[0] = 0 }, "badRecord configurationVersion")
        expect("version 2", edit { $0[0] = 2 }, "badRecord configurationVersion")
        for size in [1, 2, 4] {
            var trial = Trial(empty: ())
            expect("lengths of \(size)", trial.begin([aVPS, aSPS, aPPS], lengthSize: size), "ours")
            expect("lengths of \(size), frame", trial.frame(anIDR), "decode")
            expect("lengths of \(size), place", trial.slice.unit_offset, size)
        }
        expect("lengths of 3", edit { $0[21] = 0xfe }, "badRecord lengthSizeMinusOne")
        expect("no arrays", begin(Array(good[0..<22]) + [0]), "noSuchSet pps_pic_parameter_set_id")
        expect("more arrays than there are", edit { $0[22] = 4 }, "badRecord numOfArrays")
        expect("more units than there are", begin(good.dropLast(0).enumerated().map { $0.offset == 25 ? 9 : $0.element }), "badLength nalUnitLength")
        expect("a unit beyond the end", edit { $0[$0.count - aPPS.bytes.count - 1] += 1 }, "badLength nalUnitLength")
        expect("a unit of 1 byte", begin(filmRecord([[64]])), "badLength nalUnitLength")
        for length in 23..<good.count {
            let got = begin(Array(good[0..<length]))
            expect("record cut after \(length)", got.hasPrefix("bad") || got.hasPrefix("noSuch") || got.hasPrefix("tooShort") ? "bad" : got, "bad")
        }
        expect("something behind the record", begin(good + [1, 2, 3]), "ours")
        expect("messages in the record", begin(filmRecord(sets + [[39 << 1, 1, 5, 0, 0x80]])), "ours")
        expect("a set of another layer", begin(filmRecord(sets + [[33 << 1, 9, 0xff]])), "ours")
        expect("layer 32", begin(filmRecord(sets + [[33 << 1 | 1, 1, 0xff]])), "ours")
        expect("a unit with the forbidden bit", begin(filmRecord(sets + [[0x80 | 33 << 1, 1, 0xff]])), "outOfRange forbidden_zero_bit")
        expect("a unit of layer minus 1", begin(filmRecord(sets + [[33 << 1, 0, 0xff]])), "outOfRange nuh_temporal_id_plus1")
        // Three units in one array, as most programs write them for picture sets
        var together = Array(good[0..<22]) + [1, 0xa0, 0, 3]
        for unit in sets { together += [0, UInt8(unit.count)] + unit }
        expect("all in one array", begin(together), "ours")
        var trial = Trial(empty: ())
        expect("no video set", trial.begin([aSPS, aPPS]), "ours")
        expect("a frame without a video set", trial.frame(anIDR), "decode")
        expect("no sequence set", trial.begin([aVPS, aPPS]), "noSuchSet pps_seq_parameter_set_id")
        expect("no picture set", trial.begin([aVPS, aSPS]), "noSuchSet pps_pic_parameter_set_id")
        let many = Array(good[0..<22]) + [1, 0xa7, 0x08, 0x01] + (0..<2049).flatMap { _ in [UInt8(0), 2, 78, 1] }
        expect("2049 units", begin(many), "tooMany numNalus")
        func with(_ count: Int) -> [UInt8] { Array(good[0..<22]) + [1, 0xa0, 0, UInt8(count + 2)] + ([[UInt8]](repeating: aVPS.bytes, count: count) + sets[1...]).flatMap { [0, UInt8($0.count)] + $0 } }
        expect("96 sets", begin(with(94)), "ours")
        expect("97 sets", begin(with(95)), "tooMany numNalus")
    }
}
