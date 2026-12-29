//
//  Make.swift
//  HEVCTests
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Makes HEVC's units, records and frames, without any film: a unit is a list of elements with their names, of which a test changes, adds or drops some. The pictures' data is no picture,
//  only a few bytes: the parser reads the headers and not what stands behind them.
//

struct Field {
    enum Kind { case u(Int), ue, se }
    var name: String, kind: Kind, value: Int

    static func u(_ name: String, _ bits: Int, _ value: Int) -> Field { Field(name: name, kind: .u(bits), value: value) }
    static func f(_ name: String, _ value: Int) -> Field { .u(name, 1, value) }
    static func ue(_ name: String, _ value: Int) -> Field { Field(name: name, kind: .ue, value: value) }
    static func se(_ name: String, _ value: Int) -> Field { Field(name: name, kind: .se, value: value) }
}

struct Unit {
    var type: Int, TemporalId = 0, layer = 0
    var fields: [Field]
    var data: [UInt8] = []                          // of a slice, after the header

    init(_ type: Int, _ fields: [Field], data: [UInt8] = []) {
        self.type = type
        self.fields = fields
        self.data = data
    }

    private func place(_ name: String) -> Int {
        guard let i = fields.firstIndex(where: { $0.name == name }) else { fatalError("no \(name) in the test's unit") }
        return i
    }
    subscript(_ name: String) -> Int {
        get { fields[place(name)].value }
        set { fields[place(name)].value = newValue }
    }
    mutating func add(after name: String, _ more: [Field]) { fields.insert(contentsOf: more, at: place(name) + 1) }
    mutating func drop(_ names: String...) { for name in names { fields.remove(at: place(name)) } }
    mutating func replace(_ name: String, _ more: [Field]) {
        let i = place(name)
        fields.replaceSubrange(i...i, with: more)
    }

    /// Without the emulation prevention
    var plain: [UInt8] {
        var bits: [UInt8] = []
        func put(_ count: Int, _ value: Int) { for i in (0..<count).reversed() { bits.append(UInt8(value >> i & 1)) } }
        func code(_ value: Int) {
            let length = Int.bitWidth - (value + 1).leadingZeroBitCount
            put(2 * length - 1, value + 1)
        }
        for field in fields {
            switch field.kind {
            case .u(let count): put(count, field.value)
            case .ue: code(field.value)
            case .se: code(field.value > 0 ? 2 * field.value - 1 : -2 * field.value)
            }
        }
        bits.append(1)
        while bits.count % 8 != 0 { bits.append(0) }
        var bytes = [UInt8(type << 1 | layer >> 5), UInt8(layer & 31) << 3 | UInt8(TemporalId + 1)]
        for i in stride(from: 0, to: bits.count, by: 8) { bytes.append(bits[i..<i + 8].reduce(0) { $0 << 1 | $1 }) }
        return bytes + data
    }

    var bytes: [UInt8] { escaped(plain) }
}

func escaped(_ plain: [UInt8]) -> [UInt8] {
    var out: [UInt8] = [], zeros = 0
    for byte in plain {
        if zeros >= 2 && byte <= 3 {
            out.append(3)
            zeros = 0
        }
        out.append(byte)
        zeros = byte == 0 ? zeros + 1 : 0
    }
    return out
}

private let profile: [Field] = [
    .u("general_profile_space", 2, 0), .f("general_tier_flag", 0), .u("general_profile_idc", 5, 1), .u("compatibility", 32, 0x6000_0000), .u("constraints", 4, 0),
    .u("43a", 32, 0), .u("43b", 11, 0), .f("inbld", 0), .u("general_level_idc", 8, 123)]

let aVPS = Unit(32, [
    .u("vps_video_parameter_set_id", 4, 0), .f("vps_base_layer_internal_flag", 1), .f("vps_base_layer_available_flag", 1), .u("vps_max_layers_minus1", 6, 0),
    .u("vps_max_sub_layers_minus1", 3, 0), .f("vps_temporal_id_nesting_flag", 1), .u("vps_reserved_0xffff_16bits", 16, 0xffff)] + profile + [
    .f("vps_sub_layer_ordering_info_present_flag", 1), .ue("vps_max_dec_pic_buffering_minus1", 4), .ue("vps_max_num_reorder_pics", 0), .ue("vps_max_latency_increase_plus1", 0),
    .u("vps_max_layer_id", 6, 0), .ue("vps_num_layer_sets_minus1", 0), .f("vps_timing_info_present_flag", 0), .f("vps_extension_flag", 0)])

/// 416 x 240, blocks of 64, 7 x 4 of them; order counts of 8 bits; 5 pictures in the buffer
let aSPS = Unit(33, [
    .u("sps_video_parameter_set_id", 4, 0), .u("sps_max_sub_layers_minus1", 3, 0), .f("sps_temporal_id_nesting_flag", 1)] + profile + [
    .ue("sps_seq_parameter_set_id", 0), .ue("chroma_format_idc", 1), .ue("pic_width_in_luma_samples", 416), .ue("pic_height_in_luma_samples", 240),
    .f("conformance_window_flag", 0), .ue("bit_depth_luma_minus8", 0), .ue("bit_depth_chroma_minus8", 0), .ue("log2_max_pic_order_cnt_lsb_minus4", 4),
    .f("sps_sub_layer_ordering_info_present_flag", 1), .ue("sps_max_dec_pic_buffering_minus1", 4), .ue("sps_max_num_reorder_pics", 0), .ue("sps_max_latency_increase_plus1", 0),
    .ue("log2_min_luma_coding_block_size_minus3", 0), .ue("log2_diff_max_min_luma_coding_block_size", 3), .ue("log2_min_luma_transform_block_size_minus2", 0),
    .ue("log2_diff_max_min_luma_transform_block_size", 3), .ue("max_transform_hierarchy_depth_inter", 0), .ue("max_transform_hierarchy_depth_intra", 0),
    .f("scaling_list_enabled_flag", 0), .f("amp_enabled_flag", 0), .f("sample_adaptive_offset_enabled_flag", 0), .f("pcm_enabled_flag", 0),
    .ue("num_short_term_ref_pic_sets", 0), .f("long_term_ref_pics_present_flag", 0), .f("sps_temporal_mvp_enabled_flag", 0), .f("strong_intra_smoothing_enabled_flag", 0),
    .f("vui_parameters_present_flag", 0), .f("sps_extension_present_flag", 0)])

let aPPS = Unit(34, [
    .ue("pps_pic_parameter_set_id", 0), .ue("pps_seq_parameter_set_id", 0), .f("dependent_slice_segments_enabled_flag", 0), .f("output_flag_present_flag", 0),
    .u("num_extra_slice_header_bits", 3, 0), .f("sign_data_hiding_enabled_flag", 0), .f("cabac_init_present_flag", 0), .ue("num_ref_idx_l0_default_active_minus1", 0),
    .ue("num_ref_idx_l1_default_active_minus1", 0), .se("init_qp_minus26", 0), .f("constrained_intra_pred_flag", 0), .f("transform_skip_enabled_flag", 0),
    .f("cu_qp_delta_enabled_flag", 0), .se("pps_cb_qp_offset", 0), .se("pps_cr_qp_offset", 0), .f("pps_slice_chroma_qp_offsets_present_flag", 0),
    .f("weighted_pred_flag", 0), .f("weighted_bipred_flag", 0), .f("transquant_bypass_enabled_flag", 0), .f("tiles_enabled_flag", 0), .f("entropy_coding_sync_enabled_flag", 0),
    .f("pps_loop_filter_across_slices_enabled_flag", 0), .f("deblocking_filter_control_present_flag", 0), .f("pps_scaling_list_data_present_flag", 0),
    .f("lists_modification_present_flag", 0), .ue("log2_parallel_merge_level_minus2", 0), .f("slice_segment_header_extension_present_flag", 0), .f("pps_extension_present_flag", 0)])

let someData: [UInt8] = [0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x11, 0x22]

let anIDR = Unit(19, [
    .f("first_slice_segment_in_pic_flag", 1), .f("no_output_of_prior_pics_flag", 0), .ue("slice_pic_parameter_set_id", 0), .ue("slice_type", 2), .se("slice_qp_delta", 0)],
    data: someData)

/// A picture that refers to those `before`, as distances, each one used
func aP(_ poc: Int, _ before: [Int] = [1], type: Int = 1, lsbBits: Int = 8) -> Unit {
    var fields: [Field] = [
        .f("first_slice_segment_in_pic_flag", 1), .ue("slice_pic_parameter_set_id", 0), .ue("slice_type", before.isEmpty ? 2 : 1),
        .u("slice_pic_order_cnt_lsb", lsbBits, poc & (1 << lsbBits - 1)), .f("short_term_ref_pic_set_sps_flag", 0), .ue("num_negative_pics", before.count), .ue("num_positive_pics", 0)]
    var last = 0
    for (i, distance) in before.enumerated() {
        fields += [.ue("delta_poc_s0_minus1.\(i)", distance - last - 1), .f("used_by_curr_pic_s0_flag.\(i)", 1)]
        last = distance
    }
    if !before.isEmpty { fields += [.f("num_ref_idx_active_override_flag", 0), .ue("five_minus_max_num_merge_cand", 0)] }
    return Unit(type, fields + [.se("slice_qp_delta", 0)], data: someData)
}

func aCRA(_ poc: Int, type: Int = 21) -> Unit {
    var unit = aP(poc, [], type: type)
    unit.add(after: "first_slice_segment_in_pic_flag", [.f("no_output_of_prior_pics_flag", 0)])
    return unit
}

/// Another slice of the same picture
func next(_ unit: Unit, _ address: Int, _ bits: Int = 5) -> Unit {
    var unit = unit
    unit["first_slice_segment_in_pic_flag"] = 0
    unit.add(after: "slice_pic_parameter_set_id", [.u("slice_segment_address", bits, address)])
    return unit
}

func type(_ unit: [UInt8]) -> Int { Int(unit[0] >> 1) }

/// The record of a film's start (hvcC, ISO/IEC 14496-15), each unit in an array of its own, so that they keep their order
func filmRecord(_ units: [[UInt8]], lengthSize: Int = 4) -> [UInt8] {
    var bytes: [UInt8] = [1] + [UInt8](repeating: 0, count: 20) + [UInt8(0xfc | (lengthSize - 1)), UInt8(units.count)]
    for unit in units { bytes += [UInt8(0x80 | type(unit)), 0, 1, UInt8(unit.count >> 8), UInt8(unit.count & 255)] + unit }
    return bytes
}

/// A frame as VideoToolbox hands it over: each unit behind its length
func packed(_ units: [[UInt8]], lengthSize: Int = 4) -> [UInt8] {
    var bytes: [UInt8] = []
    for unit in units {
        for i in (0..<lengthSize).reversed() { bytes.append(UInt8(unit.count >> (8 * i) & 255)) }
        bytes += unit
    }
    return bytes
}
