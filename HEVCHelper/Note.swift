//
//  Note.swift
//  When the decoder begins, and when it is left alone: the note on the disk.
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  A decoder that stops the Pi must not stop it at every start. No register of it is touched before macOS is up and this helper has come (Wire.h, kWireBegin). Before the helper asks the
//  kext to begin it writes a word to the disk, and another when that went well. So a start that finds the first word knows that the last one ended in between, by the watchdog or because
//  the power went: it leaves the decoder alone. The start after it tries once more. If that one ends the same way, the decoder stays off until a helper of another version comes, or
//  somebody takes the note away (Tools/HEVC/install.sh).
//

enum Word: String {
    case good               // the last time went well
    case first              // it began, and nobody has said how it ended
    case left               // this start leaves it alone, the next one tries again
    case second             // the same as first, the second time
    case off                // two starts ended while it began
}

struct Note: Equatable {
    var word: Word
    var start: String       // which start of macOS wrote it

    init(_ word: Word, _ start: String) { (self.word, self.start) = (word, start) }
    /// Another version's note, half a note and none at all are the same: nothing is known against this one
    init?(_ text: String) {
        let words = text.split(whereSeparator: { $0 == " " || $0 == "\n" })
        guard words.count == 3 || words.count == 2, words[0] == "\(kWireVersion)", let word = Word(rawValue: String(words[1])) else { return nil }
        self.init(word, words.count == 3 ? String(words[2]) : "")
    }
    var text: String { "\(kWireVersion) \(word.rawValue) \(start)\n" }
}

enum Step: Equatable {
    case begin(Word)                        // write this, then begin
    case leave(Word?, Int)                  // write this, and tell the kext this reason
}

/// `start`: this one's name; `first`: no helper has asked the kext before in it. A note of this start is from a helper that was killed, and the Pi goes on. Both `start` and `first` have to
/// say so: a helper may have been killed before it could write that the last start ended badly, and two starts could have the same name, if the kernel's random numbers began alike
func step(_ note: Note?, start: String, first: Bool) -> Step {
    let old = first || note?.start != start
    return switch note?.word {
    case nil, .good: .begin(.first)
    case .first: old ? .leave(.left, Int(kWireEnded)) : .begin(.first)
    case .left: old ? .begin(.second) : .leave(nil, Int(kWireEnded))
    case .second: old ? .leave(.off, Int(kWireOff)) : .begin(.second)
    case .off: .leave(nil, Int(kWireOff))
    }
}

/// The decoder's first picture for the kext: what the parser says of it. Nil if the parser does not take it, which is a mistake of this source
func firstPicture() -> [Int32]? {
    var film = Film(), picture = Picture()
    do throws(Refusal) {
        _ = try film.start(FirstPicture.record.span)
        guard try film.frame(FirstPicture.frame.span, id: 0, entered: false, wentBack: false, into: &picture) == .decode else { return nil }
    } catch { return nil }
    var words = Words()
    picture.write(to: &words)
    return words.words
}

/// As root, before anything of a film is here. Does the decoder work, or is it left alone in this start?
func begin(_ channel: borrowing Channel) -> Bool {
    guard let kext = channel.begun() else { return true }                   // a kext up to 1.0.0d2, which begins by itself
    let note = readNote()
    guard kext.state == kWireNotBegun else {
        // The helper that began was killed before it could say how it ended. This Pi is still here
        if note?.word == .first || note?.word == .second { _ = write(Note(.good, start())) }
        return kext.state == kWireWorks
    }
    switch step(note, start: start(), first: kext.earlier == 0) {
    case .leave(let word, let why):
        if let word { _ = write(Note(word, start())) }
        channel.leave(why)
        return false
    case .begin(let word):
        guard let numbers = firstPicture() else {
            channel.leave(Int(kWireNoTrial))
            return false
        }
        stay(true)                                                          // macOS may be told to end just now: some ms more, and the note is right
        defer { stay(false) }
        guard write(Note(word, start())) else {
            channel.leave(Int(kWireNoNote))
            return false
        }
        // No answer: the watchdog runs and cannot be stopped, so this start ends here, and the note says it
        guard let works = channel.begin(numbers, FirstPicture.frame, FirstPicture.sum) else { return false }
        _ = write(Note(.good, start()))                                     // also if the decoder did not work: this Pi is still here
        return works
    }
}
