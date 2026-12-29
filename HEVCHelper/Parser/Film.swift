//
//  Film.swift
//  What is known of one film between its frames, and the way through a frame. A value: it can be copied, and save() makes plain numbers of it, for the kext to keep (Saved.swift).
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  In: the film's record (hvcC), and each frame as VideoToolbox hands it over: units (NAL units) with their lengths in front. Out: Picture, or a Refusal.
//
//  Some words that the comments here use:
//      key picture         an IRAP picture of H.265: IDR, BLA or CRA. Decoding can begin at one
//      set                 a parameter set: a video (VPS), sequence (SPS) or picture (PPS) parameter set. The kind is which of these three
//      number              of a picture: its picture order count (PicOrderCntVal). Later pictures ask for their references by it
//      jump, entered       the program went to another place of the film, and goes on at a key picture there
//      lost                a frame, a picture or a set that the parser did not get, or refused
//      ours                a film that this driver takes (Limits.swift)
//
//  Many of the rules for broken and lost frames are not the standard's, which says nothing of them, but our own. Their aim: rather no picture than one that is made from a wrong
//  reference, as nobody would notice that.
//

/// A parameter set, with its unit as it came. The unit is what is saved: whoever takes the state back reads it again, with all checks
struct Kept<Value> {
    var value: Value
    var unit: [UInt8]
}

/// A picture that later ones may refer to
struct Decoded {
    var PicOrderCntVal = 0
    var id: UInt32 = 0
    var longTerm = false
    var old = false                                 // it comes before the last key picture, and that one did not begin a sequence
}

enum Outcome: Int32 {
    case decode = 0
    /// A leading picture whose references lie before the point where the film was entered. The standard does not show it either (NoRaslOutputFlag). No error.
    /// If the caller did not say that the film was entered, such a picture is noticed by a reference that is not there
    case skip
}

/// What still counts of lost frames: those that never came to the parser, as the helper died of them or before them, and those that it refused
struct Losses: OptionSet {
    let rawValue: Int
    static let since = Losses(rawValue: 1)          // a picture was lost after the last key picture
    static let before = Losses(rawValue: 2)         // one was lost between the key picture before the last one and the last one, whose leading pictures may miss it
    static let sets = Losses(rawValue: 4)           // the reference picture sets of lost pictures were not seen: pictures may still be here that the film has let go of
    static let cut = Losses(rawValue: 8)            // the frame before ended amid a unit, so the end of the sequence may have come behind it. If the next picture is no key picture, it did not
    static let all = 15
}

struct Film {
    var lengthSize = 4                              // bytes of the length in front of each unit
    var vps: [Kept<VPS>?] = .init(repeating: nil, count: 16)
    var sps: [Kept<SPS>?] = .init(repeating: nil, count: 16)
    var pps: [Kept<PPS>?] = .init(repeating: nil, count: 64)

    var active: [UInt8] = []                        // the unit of the sequence parameter set that counts for the current sequence
    var begins = true                               // the next key picture is the first one, or follows the end of a sequence
    var needsKeyPicture = true                      // nothing can be decoded before a key picture comes
    var skipsRASL = true                            // NoRaslOutputFlag of the last key picture: its RASL pictures (types 8 and 9) are skipped
    var decodesRASL = false                         // a RASL picture of the last key picture was decoded from a picture before that one: so nobody jumped there. Never together with skipsRASL
    var leansBack = false                           // the picture that is being read has a reference before the last key picture
    var prevPicOrderCntVal = 0                      // the number of prevTid0Pic, 8.3.1
    var wentBack = false                            // of the frame that is being read: the parameter of frame()
    var endsHere = false                            // of the same frame: the end of a sequence was in it
    var kinds = 0                                   // of the same frame: the kinds of the sets that were seen in it, as in setsInFrames
    var amid = false                                // of the same frame: a sequence had begun before it. The film's first frame often has the record's sets once more
    var losses: Losses = []                         // what was lost, not jumped over, and still counts
    var setsInFrames = 0                            // the kinds of which a frame had a new set, or one that nobody could read: those change in this film, so they come again.
                                                    // 1: video, 2: sequence, 4: picture
    var trailing = 2                                // how many trailing pictures came since the last CRA or BLA, up to 2; 2 after an IDR. Leading pictures come before them (7.4.2.2; with fields, one trailing picture may come first)
    var pictures: [Decoded] = []                    // those that later ones may refer to, at most 16

    var reader = Bits()

    // MARK: Start

    /// The film's record (hvcC), ISO/IEC 14496-15, 8.3.3.1.2: 22 bytes, of which only the size of the lengths matters here, as the parameter sets say the rest. Then the number of
    /// arrays. Each array has a type, a number of units, and for each unit two bytes of length. Refuses a film that is not ours. Gives the sequence parameter set of the film's start
    mutating func start(_ record: Span<UInt8>) throws(Refusal) -> SPS {
        self = Film()
        guard record.count >= 23 && record.count <= Most.recordBytes else { throw Refusal(.badRecord, .none, record.count) }
        guard record[0] == 1 else { throw Refusal(.badRecord, .configurationVersion, Int(record[0])) }
        lengthSize = Int(record[21] & 3) + 1
        guard lengthSize != 3 else { throw Refusal(.badRecord, .lengthSizeMinusOne, 2) }
        var at = 23, units = 0, sets = 0
        for _ in 0..<record[22] {
            guard at + 3 <= record.count else { throw Refusal(.badRecord, .numOfArrays, Int(record[22])) }
            let numNalus = Int(record[at + 1]) << 8 | Int(record[at + 2])
            at += 3
            for _ in 0..<numNalus {
                guard at + 2 <= record.count else { throw Refusal(.badRecord, .numNalus, numNalus) }
                let length = Int(record[at]) << 8 | Int(record[at + 1])
                at += 2
                guard length >= 2 && length <= record.count - at else { throw Refusal(.badLength, .nalUnitLength, length) }
                units += 1
                guard units <= Most.units else { throw Refusal(.tooMany, .numNalus, units) }
                let unit = record.extracting(at..<at + length)
                if let header = try Self.header(unit), header.type >= 32 && header.type <= 34 {
                    sets += 1
                    guard sets <= Most.sets else { throw Refusal(.tooMany, .numNalus, sets) }
                    try keep(unit, header.type)
                }
                at += length
            }
        }
        // Every set in the record has to be ours: which of them the film uses is known only later, and then macOS can no longer choose another decoder
        for case let set? in sps { try Self.isOurs(set.value) }
        var first: SPS?
        for case let set? in pps {
            guard let sps = sps[set.value.pps_seq_parameter_set_id]?.value else { throw Refusal(.noSuchSet, .pps_seq_parameter_set_id, set.value.pps_seq_parameter_set_id) }
            _ = try Self.isOurs(sps, set.value)
            if first == nil { first = sps }
        }
        guard let first else { throw Refusal(.noSuchSet, .pps_pic_parameter_set_id) }
        return first
    }

    /// The unit's header, 7.3.1.2. Nil for units of other layers, which a decoder of Main has to ignore
    private static func header(_ unit: Span<UInt8>) throws(Refusal) -> (type: Int, TemporalId: Int)? {
        let first = Int(unit[0]), second = Int(unit[1])
        guard first & 0x80 == 0 else { throw Refusal(.outOfRange, .forbidden_zero_bit, 1) }
        guard first & 1 == 0 && second >> 3 == 0 else { return nil }
        guard second & 7 > 0 else { throw Refusal(.outOfRange, .nuh_temporal_id_plus1) }
        return (first >> 1, second & 7 - 1)
    }

    /// Whether a unit that says it is the end of a sequence is one: it has nothing behind its header, or a stop bit, and perhaps zeros. One that has more was perhaps a slice
    private static func isEnd(_ unit: Span<UInt8>) -> Bool {
        guard unit.count <= 64 else { return false }
        for i in 2..<unit.count where unit[i] != 0 && !(i == 2 && unit[i] == 0x80) { return false }
        return true
    }

    /// Reads a parameter set and keeps it in place of the one with the same number. True if that one was the same, byte for byte
    @discardableResult
    mutating func keep(_ unit: Span<UInt8>, _ type: Int) throws(Refusal) -> Bool {
        var length = unit.count
        while length > 2 && unit[length - 1] == 0 { length -= 1 }                   // some programs write zeros behind a set
        guard length <= Most.setBytes else { throw Refusal(.tooLong, .none, length) }
        reader.open(unit.extracting(0..<length), most: length)
        try reader.endAtStopBit()
        _ = try reader.u(.nal_unit_header, 16)
        var bytes: [UInt8] = []
        bytes.reserveCapacity(length)
        for i in 0..<length { bytes.append(unit[i]) }
        let known: [UInt8]?
        switch type {
        case 32:
            let set = try VPS(&reader)
            known = vps[set.vps_video_parameter_set_id]?.unit
            vps[set.vps_video_parameter_set_id] = Kept(value: set, unit: bytes)
        case 33:
            let set = try SPS(&reader)
            known = sps[set.sps_seq_parameter_set_id]?.unit
            sps[set.sps_seq_parameter_set_id] = Kept(value: set, unit: bytes)
        default:
            let set = try PPS(&reader)
            known = pps[set.pps_pic_parameter_set_id]?.unit
            pps[set.pps_pic_parameter_set_id] = Kept(value: set, unit: bytes)
        }
        return known == bytes
    }

    // MARK: Ours or not

    /// Refuses a sequence that is not ours: A.3.2, A.3.3 and A.4, and our own limits
    static func isOurs(_ sps: SPS) throws(Refusal) {
        let profile = sps.profile
        guard profile.general_profile_space == 0 else { throw Refusal(.notOurProfile, .general_profile_space, profile.general_profile_space) }
        // 1: Main, 2: Main 10, 3: Main Still Picture, which is Main with one picture
        guard profile.says(1) || profile.says(2) || profile.says(3) else { throw Refusal(.notOurProfile, .general_profile_idc, profile.general_profile_idc) }
        guard sps.chroma_format_idc == 1 else { throw Refusal(.notOurChroma, .chroma_format_idc, sps.chroma_format_idc) }
        guard Ours.depths.contains(sps.bit_depth_luma_minus8 + 8) else { throw Refusal(.notOurDepth, .bit_depth_luma_minus8, sps.bit_depth_luma_minus8) }
        guard sps.bit_depth_chroma_minus8 == sps.bit_depth_luma_minus8 else { throw Refusal(.notOurDepth, .bit_depth_chroma_minus8, sps.bit_depth_chroma_minus8) }
        guard sps.range_extension == 0 else { throw Refusal(.notOurTool, .sps_range_extension_flag, sps.range_extension) }
        guard !sps.sps_scc_extension_flag else { throw Refusal(.notOurTool, .sps_scc_extension_flag, 1) }

        let width = sps.pic_width_in_luma_samples, height = sps.pic_height_in_luma_samples, samples = width * height
        guard width <= Ours.width else { throw Refusal(.notOurSize, .pic_width_in_luma_samples, width) }
        guard height <= Ours.height else { throw Refusal(.notOurSize, .pic_height_in_luma_samples, height) }
        guard profile.general_level_idc <= Ours.level, let level = Level.limits(profile.general_level_idc) else {
            throw Refusal(.notOurLevel, .general_level_idc, profile.general_level_idc)
        }
        guard samples <= level.MaxLumaPs else { throw Refusal(.beyondItsLevel, .pic_height_in_luma_samples, height) }
        guard width * width <= 8 * level.MaxLumaPs else { throw Refusal(.beyondItsLevel, .pic_width_in_luma_samples, width) }
        guard height * height <= 8 * level.MaxLumaPs else { throw Refusal(.beyondItsLevel, .pic_height_in_luma_samples, height) }
        guard sps.CtbLog2SizeY > 4 || level.idc < 150 else { throw Refusal(.beyondItsLevel, .log2_diff_max_min_luma_coding_block_size, sps.CtbLog2SizeY) }
        let buffering = sps.sps_max_dec_pic_buffering_minus1[sps.sps_max_sub_layers_minus1]
        guard buffering < level.MaxDpbSize(samples) else { throw Refusal(.beyondItsLevel, .sps_max_dec_pic_buffering_minus1, buffering) }
    }

    /// The two sets together: first what the standard demands of the picture parameter set for this sequence, then what this driver takes
    static func isOurs(_ sps: SPS, _ pps: PPS) throws(Refusal) -> Tiles {
        try isOurs(sps)
        guard pps.init_qp_minus26 >= -(26 + sps.QpBdOffsetY) else { throw Refusal(.outOfRange, .init_qp_minus26, pps.init_qp_minus26) }
        guard pps.diff_cu_qp_delta_depth <= sps.log2_diff_max_min_luma_coding_block_size else { throw Refusal(.outOfRange, .diff_cu_qp_delta_depth, pps.diff_cu_qp_delta_depth) }
        guard pps.log2_parallel_merge_level_minus2 <= sps.CtbLog2SizeY - 2 else {
            throw Refusal(.outOfRange, .log2_parallel_merge_level_minus2, pps.log2_parallel_merge_level_minus2)
        }
        guard sps.scaling_list_enabled_flag || !pps.pps_scaling_list_data_present_flag else { throw Refusal(.outOfRange, .pps_scaling_list_data_present_flag, 1) }
        guard pps.log2_sao_offset_scale_luma == 0 else { throw Refusal(.outOfRange, .log2_sao_offset_scale_luma, pps.log2_sao_offset_scale_luma) }        // has to be 0 up to 10 bits
        guard pps.log2_sao_offset_scale_chroma == 0 else { throw Refusal(.outOfRange, .log2_sao_offset_scale_chroma, pps.log2_sao_offset_scale_chroma) }
        guard !pps.cross_component_prediction_enabled_flag else { throw Refusal(.outOfRange, .cross_component_prediction_enabled_flag, 1) }                 // only in 4:4:4
        let tiles = try Tiles(sps, pps)

        guard pps.log2_max_transform_skip_block_size_minus2 == 0 else {
            throw Refusal(.notOurTool, .log2_max_transform_skip_block_size_minus2, pps.log2_max_transform_skip_block_size_minus2)
        }
        guard !pps.chroma_qp_offset_list_enabled_flag else { throw Refusal(.notOurTool, .chroma_qp_offset_list_enabled_flag, 1) }
        guard !pps.pps_scc_extension_flag else { throw Refusal(.notOurTool, .pps_scc_extension_flag, 1) }
        guard pps.tiles_enabled_flag else { return tiles }
        guard !pps.entropy_coding_sync_enabled_flag else { throw Refusal(.notOurTool, .entropy_coding_sync_enabled_flag, 1) }
        for i in 0..<tiles.columns {
            let samples = (tiles.colBd[i + 1] - tiles.colBd[i]) << sps.CtbLog2SizeY
            guard samples >= 256 else { throw Refusal(.notOurTool, .column_width_minus1, samples) }
        }
        for j in 0..<tiles.rows {
            let samples = (tiles.rowBd[j + 1] - tiles.rowBd[j]) << sps.CtbLog2SizeY
            guard samples >= 64 else { throw Refusal(.notOurTool, .row_height_minus1, samples) }
        }
        let level = Level.limits(sps.profile.general_level_idc)
        guard tiles.columns <= level?.MaxTileCols ?? 0 else { throw Refusal(.beyondItsLevel, .num_tile_columns_minus1, tiles.columns - 1) }
        guard tiles.rows <= level?.MaxTileRows ?? 0 else { throw Refusal(.beyondItsLevel, .num_tile_rows_minus1, tiles.rows - 1) }
        return tiles
    }

    // MARK: A frame

    /// Reads one frame.
    /// - `id`: the caller's number for this frame. It comes back wherever a later picture refers to this one.
    /// - `entered`: the film was entered here, after a jump, and nothing from before counts (HandleCraAsBlaFlag).
    /// - `wentBack`: the caller was not told of a jump, but the frame's time to be decoded lies before the last one's. If the frame is a CRA picture, the film counts as entered there. For any
    ///   other picture it means nothing.
    ///
    /// After a refusal the film goes on with the next frame, and the picture counts as lost. If a sequence or picture set was lost with it, pictures are refused (noSuchSet) until sets of
    /// that kind have come again. For a lost video set nothing is refused: the pictures have VPS() then.
    mutating func frame(_ data: Span<UInt8>, id: UInt32, entered: Bool = false, wentBack: Bool = false, into picture: inout Picture) throws(Refusal) -> Outcome {
        self.wentBack = wentBack
        leansBack = false
        endsHere = false
        kinds = 0
        amid = !active.isEmpty
        if entered {
            losses = []
            begins = true
            needsKeyPicture = true
        }
        picture.clear()
        picture.id = id
        var place = 0, own = -1
        do throws(Refusal) {
            let outcome = try read(data, from: &place, own: &own, &picture)
            if outcome == .decode { finish(picture, whole: true) }
            return outcome
        } catch {
            // Is this a new loss? Not if the picture is refused only because of an earlier one, or because no key picture came since a jump. A frame without any slice is one: it had a
            // picture when it was made, as nobody makes a frame without. But there are frames where that is no loss: the end of a sequence may come by itself, a film may begin with its
            // sets alone, and where a jump led to nothing is missed
            let doubtful = !picture.known && picture.sliceSeen && isDoubtful(data, at: own, error)
            if picture.known || doubtful || (error.fault.kind != .lost && !(error.fault == .noPicture && (endsHere || entered || (!amid && kinds != 0)))) {
                finish(picture, whole: false, doubtful: doubtful)
            }
            // Refused before its picture's number was known, but not because it is broken: for an earlier loss, or as it is not ours. Then what its slices say of themselves is believed
            let believed = !picture.known && (error.fault.kind != .broken || error.fault == .noSuchSet)
            passOver(data, from: place, first: own, believed: believed, sound: error.fault.kind != .broken, ended: picture.known && begins, picture)
            throw error
        }
    }

    /// Frames were lost before the next one, and nobody read them. The parameters say what was in them (BroadcomBCM2712HEVC/Lost.h). No older picture may be taken for a lost one:
    /// - `base`: a key picture was lost, after which all numbers may start anew, or one that the numbers of later pictures are counted from. A number can then be wrong by
    ///   MaxPicOrderCntLsb, and where that is small an older picture can have the very number that is asked for. In a model of ours, made-up films with 16 and 32 that had lost one or two such
    ///   pictures, that came about in 17 of 40,000. So nothing from before counts, and nothing is decoded until the next key picture.
    /// - `picture`, any other one: the numbers stay right, so a picture that needs the lost one does not find it. But where only the lower bits of a number are given, an older picture can
    ///   have them, which the film had let go of in the lost one (begin()).
    /// - The rest: sets of these kinds were lost. All of the kind are forgotten.
    mutating func lost(picture: Bool, base: Bool, vps noVPS: Bool, sps noSPS: Bool, pps noPPS: Bool) {
        if noVPS { vps = .init(repeating: nil, count: vps.count) }
        if noSPS { sps = .init(repeating: nil, count: sps.count) }
        if noPPS { pps = .init(repeating: nil, count: pps.count) }
        if base {
            needsKeyPicture = true
            begins = true
            pictures.removeAll(keepingCapacity: true)
            losses = .since
        } else if picture {
            losses.formUnion([.since, .sets])
        }
    }

    /// What the next pictures have to know of this one. `whole`: it was read without an error. `doubtful`: see isDoubtful()
    private mutating func finish(_ picture: Picture, whole: Bool, doubtful: Bool = false) {
        if picture.known {
            let context = picture.context
            if context.IRAP { needsKeyPicture = false }
            // prevTid0Pic: not a leading picture, nor one that no other of its temporal layer refers to
            if context.TemporalId == 0 && !(context.nal_unit_type < 16 && (context.nal_unit_type % 2 == 0 || context.nal_unit_type >= 6)) {
                prevPicOrderCntVal = picture.PicOrderCntVal
            }
            if whole { pictures.append(Decoded(PicOrderCntVal: picture.PicOrderCntVal, id: picture.id)) } else if !begins { losses.insert(.since) }        // with `begins`, the end of the sequence came behind it, and nothing misses it
        } else if !whole {
            // Refused before its number was known: as if nobody had read it, see lost(). After a key picture, one that the numbers of later ones are counted from, or something of which
            // nobody knows what it was, older pictures could be taken for newer ones
            let context = picture.context
            guard doubtful || context.IRAP || !picture.sliceSeen || (context.TemporalId == 0 && context.nal_unit_type < 6 && context.nal_unit_type % 2 == 1) else {
                losses.formUnion([.since, .sets])
                return
            }
            needsKeyPicture = true
            begins = true
            pictures.removeAll(keepingCapacity: true)
            losses = .since
        }
    }

    /// Whether the type in the first slice of a refused picture may be what is broken, so that it can have been a key picture. The other types are all read alike, so a wrong type among them
    /// makes no difference. But a key picture whose type says that it is none is read wrongly, and read as a key picture it is right: that is tried here. It is also doubtful if its temporal
    /// layer does not exist or its type cannot come there, and if it brings another sequence set, as that shows that a key picture is missing
    private mutating func isDoubtful(_ data: Span<UInt8>, at place: Int, _ error: Refusal) -> Bool {
        guard error.fault.kind == .broken || error.fault == .missingReference else { return false }
        if error.fault == .setChanged || error.fault == .outOfRange && (error.element == .nuh_temporal_id_plus1 || error.element == .nal_unit_type) { return true }
        if error.fault != .missingReference && kinds & 3 != 0 { return true }       // a frame with a video or sequence set has a key picture
        var length = 0
        for i in 0..<lengthSize { length = length << 8 | Int(data[place + i]) }
        let unit = data.extracting(place + lengthSize..<place + lengthSize + length)
        // Refused before its slice was read: if the slice reads well as the type that it says, that is what it is
        if error.fault == .missingReference && readsWell(unit, as: Int(unit[0] >> 1), Int(unit[1] & 7) - 1) { return false }
        return readsWell(unit, as: 19, 0) || readsWell(unit, as: 21, 0)
    }
    /// Whether the header of this slice can be read without an error as one of this type
    private mutating func readsWell(_ unit: Span<UInt8>, as type: Int, _ TemporalId: Int) -> Bool {
        var context = SliceContext(), PicOrderCntVal = 0, set = ReferenceSet(), entryPoints: [Int] = []
        context.nal_unit_type = type
        context.TemporalId = TemporalId
        context.prevPicOrderCntVal = prevPicOrderCntVal
        reader.open(unit, most: Most.headerBytes)
        guard (try? reader.u(.nal_unit_header, 16)) != nil, var slice = try? SliceSegment(&reader, type: type), let pps = pps[slice.slice_pic_parameter_set_id]?.value,
              let sps = sps[pps.pps_seq_parameter_set_id]?.value, TemporalId <= sps.sps_max_sub_layers_minus1,
              (try? slice.read(&reader, sps, pps, context, before: nil, PicOrderCntVal: &PicOrderCntVal, set: &set, entryPoints: &entryPoints)) != nil else { return false }
        return !context.IRAP || set.NumPicTotalCurr == 0
    }

    /// Whether a slice belongs to another picture than the one that its frame began with, as far as its first bits say: all slices of a picture have one type and one temporal layer (7.4.2.2),
    /// and only one of them is the first. A slice without any bits says nothing, so it counts as one of another picture
    private static func another(_ unit: Span<UInt8>, _ type: Int, _ TemporalId: Int, than one: SliceContext) -> Bool {
        unit.count <= 2 || unit[2] >> 7 == 1 || type != one.nal_unit_type || TemporalId != one.TemporalId
    }
    /// Whether a slice of a refused frame, which may be broken or cut itself, says that it is one more of the frame's own picture. Besides what another() looks at, it has to have the same
    /// picture set, a place behind the last one (`behind`, in the tile scan), and the same lower bits of the picture's number. What comes behind those may be broken. A dependent segment does not
    /// have the lower bits, so it counts only in a frame that is `sound`, that is refused although it is not broken
    private mutating func own(_ unit: Span<UInt8>, _ type: Int, _ TemporalId: Int, _ picture: Picture, sound: Bool, behind: inout Int) -> Bool {
        guard picture.known && !Self.another(unit, type, TemporalId, than: picture.context) else { return false }
        reader.open(unit, most: Most.headerBytes)
        guard (try? reader.u(.nal_unit_header, 16)) != nil, var slice = try? SliceSegment(&reader, type: type),
              slice.slice_pic_parameter_set_id == picture.pps.pps_pic_parameter_set_id else { return false }
        var PicOrderCntVal = 0, set = ReferenceSet(), entryPoints: [Int] = []
        slice.slice_pic_order_cnt_lsb = -1                                          // no number has this value: it stays if the element is not reached
        _ = try? slice.read(&reader, picture.sps, picture.pps, picture.context, before: picture.slices.first, PicOrderCntVal: &PicOrderCntVal, set: &set, entryPoints: &entryPoints)
        let bits = type == 19 || type == 20 ? -1 : picture.PicOrderCntVal & (picture.sps.MaxPicOrderCntLsb - 1)
        guard slice.dependent_slice_segment_flag ? sound : slice.slice_pic_order_cnt_lsb == bits, slice.slice_segment_address < picture.sps.PicSizeInCtbsY else { return false }
        let place = picture.tiles.find(slice.slice_segment_address).CtbAddrInTs
        guard place > behind else { return false }
        behind = place
        return true
    }
    /// Whether this very set is kept already, byte for byte: then nothing is lost with it
    private func isKept(_ unit: Span<UInt8>, _ type: Int) -> Bool {
        var length = unit.count
        while length > 2 && unit[length - 1] == 0 { length -= 1 }
        func same(_ kept: [UInt8]?) -> Bool {
            guard let kept, kept.count == length else { return false }
            for i in 0..<length where kept[i] != unit[i] { return false }
            return true
        }
        return type == 32 ? vps.contains { same($0?.unit) } : type == 33 ? sps.contains { same($0?.unit) } : pps.contains { same($0?.unit) }
    }

    /// Something was in a frame that nobody can read. It can have been a key picture, the end of a sequence, or a set. The kept sets are forgotten only if frames of this film brought new ones,
    /// each kind by itself (setsInFrames): most films have theirs only in the record, and they would never come again. `ended`: the end of a sequence came before it. After that only a key picture
    /// can follow, and that one begins anew anyway
    mutating func lostUnknown(ended: Bool = false) {
        if ended { losses.insert(.since) } else { lost(picture: true, base: true, vps: false, sps: false, pps: false) }
        lost(picture: false, base: false, vps: setsInFrames & 1 != 0, sps: setsInFrames & 2 != 0, pps: setsInFrames & 4 != 0)
    }

    /// Something in the frame was broken, and there are sets in it. Our assumption: a frame with a video set has all three kinds, and one with a video and a sequence set has a picture set too.
    /// So if a kind is missing there, it was the broken unit, whatever that says it is, and it may have differed from the one that is kept. Not in the film's first frame: that has the record's sets
    private mutating func lostKinds() {
        let noSPS = kinds & 1 != 0 && kinds & 2 == 0, noPPS = kinds & 3 == 3 && kinds & 4 == 0
        guard amid && (noSPS || noPPS) else { return }
        setsInFrames |= (noSPS ? 2 : 0) | (noPPS ? 4 : 0)
        lost(picture: false, base: false, vps: false, sps: noSPS, pps: noPPS)
    }

    /// What a refused frame still means for those after it. This looks at its units, from the refused one on:
    /// - The end of a sequence counts.
    /// - A set is lost. Decoding with an older one in its place could be done with a wrong size or wrong tools, and nobody would know. So all sets of that kind are forgotten, whatever their
    ///   number, as in a broken set the number can be wrong too.
    /// - A second picture can be in the frame. Nobody reads it, so it is lost, just like one that is lost with its frame (Lost.h).
    ///
    /// `first` is where the first slice of the frame's own picture begins. Each other slice counts as one of another picture, unless it says that it is of this one (own()). If the frame was refused
    /// before the number of its picture was known, own() cannot tell: then, if the slices are `believed`, only those count that another() finds, and otherwise every one.
    /// At most Most.units units are looked at, counted from where this begins
    private mutating func passOver(_ data: Span<UInt8>, from start: Int, first mine: Int, believed: Bool, sound: Bool, ended behind: Bool, _ picture: Picture) {
        var last = picture.slices.last.map { picture.tiles.find($0.slice_segment_address).CtbAddrInTs } ?? 0
        var blind = false                                                           // a unit before this one could not be read
        defer { if blind || !sound { lostKinds() } }
        var at = start, ended = behind                                              // `ended`: the end of the sequence came in this frame. If something behind that is lost, only the leading pictures of the next key picture miss it
        for _ in 0..<Most.units {
            guard at < data.count else { return }
            guard at + lengthSize + 2 <= data.count else { return lostUnknown(ended: ended) }       // less than a unit is left
            let place = at
            var length = 0
            for i in 0..<lengthSize { length = length << 8 | Int(data[at + i]) }
            at += lengthSize
            let first = data[at], second = data[at + 1], cut = length > data.count - at
            if length < 2 || first >> 7 != 0 || (first & 1 == 0 && second == 0) {
                // Not a valid header. If it names a set all the same, that kind is forgotten in any case
                if length >= 2 && first & 1 == 0 && second >> 3 == 0 { lost(picture: false, base: false, vps: first >> 1 & 63 == 32, sps: first >> 1 & 63 == 33, pps: first >> 1 & 63 == 34) }
                lostUnknown(ended: ended)
                blind = true
            } else if first & 1 == 0 && second >> 3 == 0 {                          // the rest belongs to other layers
                let type = Int(first >> 1 & 63), TemporalId = Int(second & 7) - 1
                switch type {
                case 32...34:
                    kinds |= 1 << (type - 32)
                    if !cut && isKept(data.extracting(at..<at + length), type) { break }
                    // Sets come in the order of their types. So behind one that is cut there were perhaps others of its type and of those after it. And a unit before it that could not be read
                    // can have been a set of its type or of one before it
                    let bit = 1 << (type - 32)
                    setsInFrames |= bit | (cut ? 8 - bit : 0) | (blind ? 2 * bit - 1 : 0)
                    lost(picture: false, base: false, vps: type == 32, sps: type == 33, pps: type == 34)
                    if cut || blind { lostUnknown(ended: ended) }                   // sets come before the picture: that is lost too, and perhaps more sets
                case 36, 37:
                    begins = true
                    losses = []
                    ended = true
                case 0...9, 16...21:
                    if ended {
                        losses.insert(.since)
                    } else if place != mine {
                        let unit = data.extracting(at..<(cut ? data.count : at + length))
                        if believed ? !Self.another(unit, type, TemporalId, than: picture.context) : own(unit, type, TemporalId, picture, sound: sound, behind: &last) { break }
                        lost(picture: true, base: type >= 16 || (type < 6 && type % 2 == 1 && TemporalId == 0), vps: false, sps: false, pps: false)
                    }
                default: if cut && (ended || !picture.sliceSeen) { lostUnknown(ended: ended) }      // it comes before the picture, so there can have been sets behind it
                }
            }
            if cut && !ended { losses.insert(.cut) }
            at += length
        }
        // Most.units were looked at, and there is more. Nobody knows what that is: a set in it would be lost and an older one taken for it, and the sequence may end there. So nothing from
        // before counts
        guard at < data.count else { return }
        lostUnknown(ended: ended)                                                   // if the sequence ended before that, `begins` is set already
    }

    /// All units of a frame, one after the other. `place` is where the unit begins that is being read, with its length: after a refusal, the refused one.
    /// `own` is where the first slice of the frame's picture begins, from the moment on that it is read
    private mutating func read(_ data: Span<UInt8>, from place: inout Int, own: inout Int, _ picture: inout Picture) throws(Refusal) -> Outcome {
        guard data.count <= Most.frameBytes else { throw Refusal(.tooLong, .none, data.count) }
        var at = 0, units = 0, sets = 0, endOfSequence = false, skipped = false
        while at < data.count {
            place = at
            guard at + lengthSize <= data.count else { throw Refusal(.badLength, .nalUnitLength, data.count - at) }
            var length = 0
            for i in 0..<lengthSize { length = length << 8 | Int(data[at + i]) }
            at += lengthSize
            guard length >= 2 && length <= data.count - at else { throw Refusal(.badLength, .nalUnitLength, length) }
            units += 1
            guard units <= Most.units else { throw Refusal(.tooMany, .none, units) }
            let unit = data.extracting(at..<at + length)
            if let (type, TemporalId) = try Self.header(unit) {
                switch type {
                case 0...9, 16...21:
                    guard !endOfSequence else { throw Refusal(.secondPicture) }
                    // The sets and ends in a skipped frame count all the same. But a second picture in it is lost, so that is an error
                    if skipped && Self.another(unit, type, TemporalId, than: picture.context) { throw Refusal(.secondPicture, .first_slice_segment_in_pic_flag) }
                    if own < 0 { own = place }
                    if !skipped { skipped = try slice(unit, type, TemporalId, at, &picture) == .skip }
                case 32...34:
                    sets += 1
                    kinds |= 1 << (type - 32)
                    guard sets <= Most.sets else { throw Refusal(.tooMany, .none, sets) }
                    if type == 32 {
                        // Nothing here needs a video set, and a decoder of Main can ignore what it says (7.4.3.1, NOTE 1). So if one is too long for the parser, or cannot be
                        // read, the frame and the sets behind it are read all the same. But no older one may stand for it. Its number can be what is broken, so all are forgotten
                        do throws(Refusal) { if try !keep(unit, type) { setsInFrames |= 1 } } catch {
                            vps = .init(repeating: nil, count: vps.count)
                            setsInFrames |= 1
                        }
                    } else if try !keep(unit, type) {
                        setsInFrames |= 1 << (type - 32)
                    }
                case 36, 37:
                    // It ends the sequence of the picture before it. If that is this frame's own picture, no other slice may come
                    if picture.sliceSeen { endOfSequence = true }
                    if Self.isEnd(unit) { endsHere = true }
                    begins = true
                    losses = []                                                     // what was lost before it does not matter for the next sequence
                default: break                                                      // messages (SEI), filler data and the like, and reserved types, which a decoder has to ignore
                }
            }
            at += length
        }
        place = at
        guard !skipped else { return .skip }
        guard let last = picture.slices.last else { throw Refusal(.noPicture) }
        try checkEnd(of: last, next: nil, sliceEnds: true, picture)
        if leansBack && (picture.context.nal_unit_type == 8 || picture.context.nal_unit_type == 9) { decodesRASL = true }
        return .decode
    }

    /// One slice segment. `offset`: where its unit begins in the frame, behind the length
    private mutating func slice(_ unit: Span<UInt8>, _ type: Int, _ TemporalId: Int, _ offset: Int, _ picture: inout Picture) throws(Refusal) -> Outcome {
        let first = !picture.sliceSeen
        if first {
            picture.sliceSeen = true
            picture.context.nal_unit_type = type
            picture.context.TemporalId = TemporalId
            if picture.context.IRAP {
                guard TemporalId == 0 else { throw Refusal(.outOfRange, .nuh_temporal_id_plus1, TemporalId + 1) }
                if wentBack && type == 21 {
                    begins = true
                    losses = []
                } else if losses.remove(.cut) != nil && type == 21 {                // its leading pictures may miss what was lost before it, and older ones could be taken for that
                    begins = true
                    losses = .since
                }
            } else {
                losses.remove(.cut)
                // Without a key picture nothing is known of the references. The leading pictures of a key picture where the film was entered: 8.1.3, NOTE of 8.3.3.1
                guard !needsKeyPicture && !begins else { throw Refusal(.noKeyPictureYet, .nal_unit_type, type) }
                if skipsRASL && (type == 8 || type == 9) {
                    // It is not read any further, so nobody would see if this type is wrong and it is a key picture. But behind an IDR or two trailing pictures this type cannot come (7.4.2.2)
                    guard trailing < 2 else { throw Refusal(.outOfRange, .nal_unit_type, type) }
                    // There was no jump. It is skipped because something before the CRA is lost, and the caller has to know that: so an error
                    guard !losses.contains(.before) else { throw Refusal(.missingReference, .nal_unit_type, type) }
                    return .skip
                }
            }
        } else {
            guard type == picture.context.nal_unit_type else { throw Refusal(.differs, .nal_unit_type, type) }
            guard TemporalId == picture.context.TemporalId else { throw Refusal(.differs, .nuh_temporal_id_plus1, TemporalId + 1) }
        }
        guard picture.slices.count < Most.slices else { throw Refusal(.tooMany, .slice_segment_address, picture.slices.count + 1) }

        // Only as many bytes as the header can need: with more, the copy would take most of the time for a frame of many slices
        let long = first || picture.pps.tiles_enabled_flag || picture.pps.entropy_coding_sync_enabled_flag || picture.pps.slice_segment_header_extension_present_flag
        reader.open(unit, most: long ? Most.headerBytes : Most.plainHeaderBytes)
        _ = try reader.u(.nal_unit_header, 16)
        var slice = try SliceSegment(&reader, type: type)
        guard slice.first_slice_segment_in_pic_flag == first else { throw Refusal(first ? .firstSliceMissing : .secondPicture, .first_slice_segment_in_pic_flag) }
        if first {
            try activate(slice.slice_pic_parameter_set_id, &picture)
        } else {
            guard slice.slice_pic_parameter_set_id == picture.pps.pps_pic_parameter_set_id else {
                throw Refusal(.differs, .slice_pic_parameter_set_id, slice.slice_pic_parameter_set_id)
            }
        }
        var PicOrderCntVal = 0, set = ReferenceSet()
        try slice.read(&reader, picture.sps, picture.pps, picture.context, before: picture.slices.last, PicOrderCntVal: &PicOrderCntVal, set: &set, entryPoints: &picture.entryPoints)
        slice.unit_offset = offset
        slice.NumBytesInNalUnit = unit.count
        let header = reader.rawByte
        slice.slice_segment_data_offset = offset + header
        guard header < unit.count else { throw Refusal(.tooShort, .slice_segment_data) }
        if slice.num_entry_point_offsets > 0 {
            let last = picture.entryPoints[picture.entryPoints.count - 1]
            guard last < unit.count - header else { throw Refusal(.wrongEntryPoints, .entry_point_offset_minus1, last) }
        }

        let before = pictures
        if first {
            try begin(slice, PicOrderCntVal, set, &picture)
        } else {
            guard let one = picture.slices.first, let last = picture.slices.last else { throw Refusal(.firstSliceMissing) }
            guard picture.tiles.find(slice.slice_segment_address).CtbAddrInTs > picture.tiles.find(last.slice_segment_address).CtbAddrInTs else {
                throw Refusal(.wrongOrder, .slice_segment_address, slice.slice_segment_address)
            }
            guard slice.no_output_of_prior_pics_flag == one.no_output_of_prior_pics_flag else { throw Refusal(.differs, .no_output_of_prior_pics_flag) }
            if !slice.dependent_slice_segment_flag {
                guard slice.pic_output_flag == one.pic_output_flag else { throw Refusal(.differs, .pic_output_flag) }
                guard slice.slice_pic_order_cnt_lsb == one.slice_pic_order_cnt_lsb else { throw Refusal(.differs, .slice_pic_order_cnt_lsb, slice.slice_pic_order_cnt_lsb) }
                guard slice.slice_temporal_mvp_enabled_flag == one.slice_temporal_mvp_enabled_flag else { throw Refusal(.differs, .slice_temporal_mvp_enabled_flag) }
                guard Self.same(set, picture.asked) else { throw Refusal(.differs, .short_term_ref_pic_set_idx, slice.short_term_ref_pic_set_idx) }
                try Self.sameWay(slice, one)
            }
            try checkEnd(of: last, next: slice.slice_segment_address, sliceEnds: !slice.dependent_slice_segment_flag, picture)
        }
        if slice.slice_type != 2 && !slice.dependent_slice_segment_flag {
            do throws(Refusal) {
                try useReferences(&slice, &picture)
            } catch {
                // A leading picture misses a reference, which was there when the film was made. So the film was entered at the CRA before it, and nobody said so: this picture and the other
                // leading ones are skipped. But if one of them was decoded from a picture before the CRA, there was no jump, and a picture was lost: then this one is an error, and the
                // others are looked at one by one. If a picture is known to be lost, it can be either: then the others are not decoded, but each one is an error
                guard error.fault == .missingReference && (type == 8 || type == 9) && !decodesRASL else { throw error }
                skipsRASL = true
                guard losses.isDisjoint(with: [.since, .before]) else {
                    losses.insert(.before)
                    throw error
                }
                if first { pictures = before }                                      // as with every skipped picture: its reference picture set lets go of nothing
                return .skip
            }
        }
        picture.slices.append(slice)
        return .decode
    }

    /// Looks up the parameter sets of this picture, 7.4.2.4.2
    private mutating func activate(_ slice_pic_parameter_set_id: Int, _ picture: inout Picture) throws(Refusal) {
        guard let pps = pps[slice_pic_parameter_set_id] else { throw Refusal(.noSuchSet, .slice_pic_parameter_set_id, slice_pic_parameter_set_id) }
        guard let sps = sps[pps.value.pps_seq_parameter_set_id] else { throw Refusal(.noSuchSet, .pps_seq_parameter_set_id, pps.value.pps_seq_parameter_set_id) }
        let context = picture.context
        guard context.TemporalId <= sps.value.sps_max_sub_layers_minus1 else { throw Refusal(.outOfRange, .nuh_temporal_id_plus1, context.TemporalId + 1) }
        // IDR and BLA always begin a sequence. A CRA does so only at the start, after a jump, or after the end of a sequence (8.1.3)
        picture.context.NoRaslOutputFlag = context.IRAP && (begins || needsKeyPicture || context.nal_unit_type != 21)
        picture.context.prevPicOrderCntVal = prevPicOrderCntVal
        guard picture.context.NoRaslOutputFlag || sps.unit == active else { throw Refusal(.setChanged, .sps_seq_parameter_set_id, sps.value.sps_seq_parameter_set_id) }
        picture.tiles = try Self.isOurs(sps.value, pps.value)
        picture.sps = sps.value
        picture.pps = pps.value
        picture.vps = vps[sps.value.sps_video_parameter_set_id]?.value ?? VPS()
        if picture.context.NoRaslOutputFlag { active = sps.unit }
    }

    /// The picture's number is known now. Its references are looked up, and all other pictures are let go of: 8.3.2
    private mutating func begin(_ slice: SliceSegment, _ PicOrderCntVal: Int, _ set: ReferenceSet, _ picture: inout Picture) throws(Refusal) {
        let context = picture.context
        if context.IRAP {
            skipsRASL = context.NoRaslOutputFlag
            decodesRASL = false
            begins = false
            if context.NoRaslOutputFlag {
                pictures.removeAll(keepingCapacity: true)
                losses = context.nal_unit_type == 21 && losses.contains(.since) ? .before : []
            } else {
                losses.remove(.before)
                if losses.remove(.since) != nil { losses.insert(.before) }
            }
            for i in pictures.indices { pictures[i].old = true }
            trailing = context.IDR ? 2 : 0
        } else if context.nal_unit_type < 6 {
            trailing = min(2, trailing + 1)
        }
        picture.known = true
        picture.PicOrderCntVal = PicOrderCntVal
        picture.PicOutputFlag = slice.pic_output_flag
        picture.asked = set
        picture.references = set
        if context.IRAP && set.NumPicTotalCurr > 0 {
            pictures.removeAll(keepingCapacity: true)
            throw Refusal(.outOfRange, .used_by_curr_pic_flag, set.NumPicTotalCurr)
        }

        let mask = picture.sps.MaxPicOrderCntLsb - 1
        var held: [Decoded] = []
        for i in 0..<set.count {
            let wanted = set.entries[i]
            var found: Int?
            if !wanted.whole && losses.contains(.sets) { continue }                  // only the lower bits are given, and it may be a lost one: it counts as missing
            // A long-term picture never becomes a short-term one again
            for (n, one) in pictures.enumerated() where wanted.PicOrderCntVal == (wanted.whole ? one.PicOrderCntVal : one.PicOrderCntVal & mask) && (wanted.longTerm || !one.longTerm) {
                guard found == nil else {
                    losses.insert(.sets)                                            // the pictures that this set does not name were not let go of
                    throw Refusal(.ambiguousReference, .poc_lsb_lt, wanted.PicOrderCntVal)
                }
                found = n
            }
            guard let found else { continue }
            var one = pictures.remove(at: found)
            one.longTerm = wanted.longTerm
            held.append(one)
            picture.references.entries[i].PicOrderCntVal = one.PicOrderCntVal
            picture.references.entries[i].id = one.id
            picture.references.entries[i].missing = false
        }
        pictures = held
        losses.remove(.sets)                                                        // whatever this picture's set does not name is gone now
        for one in held where one.longTerm {
            let distance = abs(PicOrderCntVal - one.PicOrderCntVal)
            guard distance < 1 << 24 else { throw Refusal(.outOfRange, .delta_poc_msb_cycle_lt, distance) }
        }
        guard !held.contains(where: { $0.PicOrderCntVal == PicOrderCntVal }) else { throw Refusal(.doubleReference, .slice_pic_order_cnt_lsb, PicOrderCntVal) }
    }

    /// NoBackwardPredFlag (8.3.5) and ColPic, and that every picture in the slice's lists is there. One that is missing, but in no list, does no harm
    private mutating func useReferences(_ slice: inout SliceSegment, _ picture: inout Picture) throws(Refusal) {
        for X in 0..<2 {
            for i in 0..<slice.num_ref_idx_active[X] {
                let one = picture.references.entries[Int(slice.RefPicList[X][i])]
                guard !one.missing else { throw Refusal(.missingReference, X == 0 ? .list_entry_l0 : .list_entry_l1, one.PicOrderCntVal) }
                if one.PicOrderCntVal > picture.PicOrderCntVal { slice.NoBackwardPredFlag = false }
                if !leansBack { leansBack = pictures.contains { $0.id == one.id && $0.old } }
            }
        }
        guard slice.slice_temporal_mvp_enabled_flag else { return }
        guard picture.ColPic < 0 || picture.ColPic == slice.ColPic else { throw Refusal(.differs, .collocated_ref_idx, slice.collocated_ref_idx) }
        picture.ColPic = slice.ColPic
    }

    /// All slices of a picture also have to code the same reference picture set in the same way, 7.4.7.1 and 7.4.8. Where the set is written in the header, only its length is compared: so
    /// short_term_ref_pic_set_bits is one number for the whole picture. Two ways of the same length are not told apart, but both give the same numbers
    private static func sameWay(_ a: SliceSegment, _ b: SliceSegment) throws(Refusal) {
        guard a.short_term_ref_pic_set_sps_flag == b.short_term_ref_pic_set_sps_flag else { throw Refusal(.differs, .short_term_ref_pic_set_sps_flag) }
        guard a.short_term_ref_pic_set_idx == b.short_term_ref_pic_set_idx else { throw Refusal(.differs, .short_term_ref_pic_set_idx, a.short_term_ref_pic_set_idx) }
        guard a.short_term_ref_pic_set_bits == b.short_term_ref_pic_set_bits else { throw Refusal(.differs, .inter_ref_pic_set_prediction_flag, a.short_term_ref_pic_set_bits) }
        guard a.num_long_term_sps == b.num_long_term_sps else { throw Refusal(.differs, .num_long_term_sps, a.num_long_term_sps) }
    }

    /// Whether two slices ask for the same references
    private static func same(_ a: ReferenceSet, _ b: ReferenceSet) -> Bool {
        guard a.NumPocStCurrBefore == b.NumPocStCurrBefore && a.NumPocStCurrAfter == b.NumPocStCurrAfter && a.NumPocLtCurr == b.NumPocLtCurr
                && a.NumPocStFoll == b.NumPocStFoll && a.NumPocLtFoll == b.NumPocLtFoll else { return false }
        for i in 0..<a.count where a.entries[i].PicOrderCntVal != b.entries[i].PicOrderCntVal || a.entries[i].whole != b.entries[i].whole { return false }
        return true
    }

    /// Now it is known where the segment ends, so its place and its number of entry points can be checked: 6.3.1, and num_entry_point_offsets in 7.4.7.1. `next` is the address of the segment
    /// behind it; without one, the picture ends there
    private func checkEnd(of slice: SliceSegment, next: Int?, sliceEnds: Bool, _ picture: Picture) throws(Refusal) {
        guard picture.pps.tiles_enabled_flag || picture.pps.entropy_coding_sync_enabled_flag else { return }
        // 6.3.1 holds for a slice together with its dependent segments, and also for each segment by itself
        if sliceEnds { _ = try subsets(from: slice.SliceAddrRs, to: next, picture) }
        let parts = try subsets(from: slice.slice_segment_address, to: next, picture)
        guard slice.num_entry_point_offsets == parts - 1 else { throw Refusal(.wrongEntryPoints, .num_entry_point_offsets, slice.num_entry_point_offsets) }
    }

    /// Over how many tiles, or rows of blocks, this goes. Either all of it is within one, or it begins where one begins. With tiles it then also has to end where one ends
    private func subsets(from start: Int, to next: Int?, _ picture: Picture) throws(Refusal) -> Int {
        if picture.pps.tiles_enabled_flag {
            let first = picture.tiles.find(start)
            let end = next.map { picture.tiles.find($0) } ?? (TileId: picture.tiles.columns * picture.tiles.rows, CtbAddrInTs: 0, first: true)
            let count = end.TileId - first.TileId + (end.first ? 0 : 1)
            guard count == 1 || first.first && end.first else { throw Refusal(.wrongOrder, .slice_segment_address, next ?? start) }
            return count
        }
        let width = picture.sps.PicWidthInCtbsY
        let count = ((next ?? picture.sps.PicSizeInCtbsY) - 1) / width - start / width + 1
        guard count == 1 || start % width == 0 else { throw Refusal(.wrongOrder, .slice_segment_address, next ?? start) }
        return count
    }
}
