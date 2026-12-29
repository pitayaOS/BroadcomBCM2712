//
//  Refusal.swift
//  Why something is refused: what is wrong, at which element of the standard, and the value that was found. The kext gets the first as a number, whose names are in
//  BroadcomBCM2712HEVC/Layout.h.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//

struct Refusal: Error {
    var fault: Fault
    var element: Element = .none
    var value = 0

    init(_ fault: Fault, _ element: Element = .none, _ value: Int = 0) {
        self.fault = fault
        self.element = element
        self.value = value
    }
}

enum Fault: Int32, CaseIterable {
    // The data is broken
    case tooShort = 1                               // it ends within an element, or before one
    case outOfRange                                 // the element has a value that the standard forbids, by itself or together with others
    case badCode                                    // an Exp-Golomb code of more than 32 bits
    case badEnd                                     // after the last element there is not one bit 1 and then zeros
    case startCode                                  // 00 00 00, 00 00 01 or 00 00 02 within a parameter set
    case badLength                                  // the length of a unit is below 2, or goes beyond the data
    case badRecord                                  // the hvcC record contradicts itself, or is of an unknown version
    case tooLong                                    // more bytes than the parser takes (Most, Limits.swift)
    case tooMany                                    // more units, parameter sets or slices than the parser takes
    case noSuchSet                                  // a parameter set that is not there
    case differs                                    // not the same in all slices of the picture, where it has to be
    case setChanged                                 // another sequence parameter set in the middle of a sequence
    case noPicture                                  // a frame without a slice
    case secondPicture                              // a frame with two pictures
    case firstSliceMissing                          // the frame's first slice is not the first one of its picture
    case wrongOrder                                 // the slice does not lie behind the one before it
    case wrongEntryPoints                           // their number or their sum does not fit the slice
    case ambiguousReference                         // two older pictures fit what is asked for
    case doubleReference                            // one picture twice in the set of references, or the current one in it
    case badState                                   // the state that the kext handed back is not one that save() makes

    // The data may be right, but this picture cannot be decoded now
    case noKeyPictureYet = 100                      // it needs others, and no key picture came since the start, the jump or a loss
    case missingReference                           // value: its picture order count

    // Right, but not a film that this driver takes (Ours, Limits.swift)
    case notOurProfile = 200
    case notOurChroma
    case notOurDepth
    case notOurSize
    case notOurLevel
    case beyondItsLevel                             // more than the level allows that the film says
    case notOurTool

    enum Kind { case broken, lost, notOurs }
    var kind: Kind { rawValue < 100 ? .broken : rawValue < 200 ? .lost : .notOurs }
}
