//
//  PictureFlip.hpp
//  BroadcomBCM2712Display
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  Two pictures in turn under the mode that the firmware has set up, so that nothing tears: one is shown while the other is drawn. Of the BCM2712 only the picture unit (hvs) is told something,
//  and there only which list to read. The lists are copies of the firmware's own with another address in them; the firmware's stay as they are, and release() goes back to them.
//
//  With two monitors the firmware has both ports on, each at its own pace and with a list of its own. Every port that shows our picture gets our lists.
//
//  adopt() believes nothing: each port that is on must read one picture, not scaled, whose address and row are the ones that the loader told the kernel. If not, no port is changed, and the driver goes
//  on with one picture. But for one case: a port whose one picture lies in quite other memory does not concern us. It keeps the firmware's list, and the other port gets ours. On a Pi with a D0 chip
//  HDMI 1's list names another address, with a black picture.
//
//  Nor does a port without a monitor concern us. The firmware has it on all the same, with a list that ends with its first word: isEmpty(). That is no reason to leave the other port alone.
//
//  A list does not end where its picture ends. What follows is the next head: with bit 31 the end, with bit 30 one more picture, with neither an empty place, and bits 24 to 29 say how many words on the next
//  one is. The firmware's 0x20000000 is such an empty place, not an end. If it were taken for one, port 1's list would run on into ours, both ports would move one counter, and no
//  picture would be right. So every port's list is followed to its end first, and nothing of ours may lie where one passes.
//
//  When the other picture is free. The unit takes a new list at the beginning of a picture. Its register +0x118 has the line that it reads in the low 12 bits: up to the height, where it stays until the next
//  picture begins (from our own recording). So: when the line has gone back, at every port. If the list was given behind the last
//  line, one more time, as nobody knows how late the unit still takes one.
//
//  The pointer as a layer of its own (wantPointer()): each list has a second group for it. A move of the pointer is then one more list with the same picture, so lists and pictures
//  go apart: a list is free when no port reads it, a picture when no list that names it is read. Without it list n has picture n, for good.
//
//  Nothing here depends on the kernel, so the unit tests run it on the Mac.
//

#ifndef PictureFlip_hpp
#define PictureFlip_hpp

#include <stdint.h>
#include "PictureList.hpp"
#include "PointerList.hpp"

namespace Display {

/// Registers: uint32_t read(uint32_t offset); void write(uint32_t offset, uint32_t value); void barrier(), after which the unit sees what was written to memory before
template <typename Registers>
class PictureFlip
{
public:
    enum class Refusal : uint32_t { none, noPort, listOutside, notOnePicture, scaled, anotherPicture, anotherSize, anotherForm, taken, runsThrough, endless, isRead, samePlace };
    static constexpr const char *text(Refusal why)
    {
        switch (why) {
        case Refusal::none: return "none";
        case Refusal::noPort: return "no port shows a picture";
        case Refusal::listOutside: return "the firmware's list is not in the list memory";
        case Refusal::notOnePicture: return "the firmware's list is not one picture";
        case Refusal::scaled: return "the firmware scales its picture";
        case Refusal::anotherPicture: return "the firmware's list shows other memory";
        case Refusal::anotherSize: return "the firmware's list has another size";
        case Refusal::anotherForm: return "the firmware's picture has another form than the one we know";
        case Refusal::taken: return "the list memory did not keep what was written";
        case Refusal::runsThrough: return "a list of the firmware's runs through the place of ours";
        case Refusal::isRead: return "somebody reads our lists before they are shown";
        case Refusal::samePlace: return "both ports keep their rows at one place of the unit's buffer";
        case Refusal::endless: return "a list of the firmware's goes on in a way that we do not know";
        }
        return "?";
    }

    static constexpr uint32_t kPorts = 2;
    /// The list memory. How long it is, nobody has told us: the device tree's range, 0x1a000 bytes, is not all memory. A write at word 0x2c00 ends in an error of the bus, which stops
    /// the kernel. What is there for certain is what the firmware uses itself: there its lists lie at words 0x160 to 0x180 (port 1) and 0x2a0 to 0x2c0 (port 0), so all up to 0x2c0.
    /// kMemoryWords is only a limit for what we believe of the firmware's
    static constexpr uint32_t kMemory = 0x4000, kMemoryWords = 0x400, kBytes = kMemory + 4 * kMemoryWords;
    /// Ours lie between those two. On a Pi with a D0 chip all words from 0x1a0 to 0x28f keep what is written. Whatever the firmware has there goes in steps of 32 words, so each of ours, ten words long,
    /// begins in the middle of such a step: behind a head, which is not touched, and well before the next one
    static constexpr uint32_t kOurs = 0x1b0, kStep = 0x20, kLast = 0x2c0, kEach = 0x28, kFewest = 8, kPictures = 3, kWords = PictureList::kWords;
    static_assert(kOurs >= 0x1a0 && kOurs + kStep * (kPictures * kPorts - 1) + kWords <= 0x290 && kOurs % kStep + kWords < kStep);
    static constexpr uint32_t ours(uint32_t port, uint32_t n) { return kOurs + kStep * (kPictures * port + n); }
    /// With the pointer's group a list is longer. It begins eight words earlier, so that it ends before the next head as well
    static constexpr uint32_t kEarlier = 8, kMostWords = kWords + PointerList::kWords, kNone = ~0u;
    static_assert(kOurs - kEarlier >= 0x1a0 && (kOurs - kEarlier) % kStep != 0 && (kOurs - kEarlier) % kStep + kMostWords < kStep);
    uint32_t place(uint32_t port, uint32_t n) const { return ours(port, n) - _earlier; }
    /// Whether any of `count` words from `at` on is one of ours
    bool meetsOurs(uint32_t at, uint32_t count) const
    {
        for (uint32_t i = 0; i < kPictures * kPorts; i++) {
            if (at < kOurs - _earlier + kStep * i + _words && kOurs - _earlier + kStep * i < at + count) {
                return true;
            }
        }
        return false;
    }

    explicit PictureFlip(Registers &registers) : _registers(registers) {}

    /// To be called before the first adopt(), adoptAlone() or begin()
    void wantPointer()
    {
        _earlier = kEarlier;
        _words = kMostWords;
    }
    /// Whether show() takes any picture and a pointer: it was wanted, and there are three lists
    bool hasPointer() const { return _earlier != 0 && _pictures == kPictures && isAdopted(); }
    /// The pointer that goes with every picture given to show(n) from now on, and with the same one if that is given again. Width 0: none. False if there can be none of this kind, or if a picture of the firmware's
    /// lies where its rows would be: then none is shown, and somebody has to draw it into the picture
    bool point(const PointerLayer &pointer)
    {
        _pointer = {};
        if (!hasPointer() || (pointer.width != 0 && (!PointerList::isPossible(pointer) || !hasRoom()))) {
            return false;
        }
        _pointer = pointer;
        return true;
    }
    /// To be asked now and then: whether a picture has its rows where the pointer that is shown has them: one that somebody else has given the other port since. Then it has to be given anew, after point()
    bool isPointerMisplaced() const
    {
        bool isShown = false;
        for (uint32_t p = 0; hasPointer() && p < kPorts; p++) {
            isShown = isShown || (_ports[p].isGiven && _lists[p][_ports[p].latest][kWords - 1] != PictureList::kEnd);
        }
        return isShown && !hasRoom();
    }
    /// Whether a list that is read, or is about to be, names a pointer at this address
    bool isPointed(uint64_t address)
    {
        bool isRead = false;
        for (uint32_t n = 0; n < kPictures; n++) {
            isRead = isRead || (_images[n] == address && !isListFree(n));
        }
        return isRead;
    }

    /// address: the first picture's, which is the firmware's own; second: the other's. ports: a bit for each that may be looked at; the others are nobody's concern
    Refusal adopt(uint64_t address, uint64_t second, uint32_t width, uint32_t height, uint32_t rowBytes, uint64_t third = 0, uint32_t ports = 3)
    {
        uint32_t lists[kPorts][kEach], ends[kPorts] = {};
        _height = height;
        _elsewhere = 0;
        _pictures = third != 0 ? 3 : 2;
        for (uint32_t p = 0; p < kPorts; p++) {                             // all of them before anything is written
            const uint32_t control = _registers.read(at(p, 0x100));
            if ((control & kOn) == 0) {
                continue;
            }
            if ((ports >> p & 1) == 0 || isEmpty(p)) {
                if (const Refusal why = follow(p); why != Refusal::none) {
                    return why;
                }
                continue;
            }
            uint32_t end = 0;
            if (const Refusal why = take(p, lists[p], end); why != Refusal::none) {
                return why;
            }
            if (addressIn(lists[p]) != address) {
                if (!isElsewhere(lists[p], address, static_cast<uint64_t>(height) * rowBytes)) {
                    return Refusal::anotherPicture;
                }
                _elsewhere |= 1u << p;
                continue;
            }
            if (!isOfSize(lists[p], width, height) || (lists[p][7] & 0xffff) != rowBytes) {
                return Refusal::anotherSize;
            }
            ends[p] = end;
            if ((control & 0x1fff1fff) != ((width - 1) << 16 | (height - 1))) {
                return Refusal::anotherSize;
            }
        }
        if (ends[0] == 0 && ends[1] == 0) {
            return _elsewhere != 0 ? Refusal::anotherPicture : Refusal::noPort;
        }
        for (uint32_t p = 0; p < kPorts; p++) {
            for (uint32_t n = 0; ends[p] != 0 && n < _pictures; n++) {
                if (!put(place(p, n), lists[p], n == 0 ? address : n == 1 ? second : third)) {
                    return Refusal::taken;
                }
            }
        }
        own(0, address, rowBytes);
        own(1, second, rowBytes);
        own(2, third, rowBytes);
        for (uint32_t p = 0; p < kPorts; p++) {
            _ports[p].isOurs = ends[p] != 0;
            keep(p, _ports[p].firmwares);
        }
        return Refusal::none;
    }

    /// The size that a port shows
    uint32_t width(uint32_t port) const { return (_registers.read(at(port, 0x100)) >> 16 & 0x1fff) + 1; }
    uint32_t height(uint32_t port) const { return (_registers.read(at(port, 0x100)) & 0x1fff) + 1; }
    bool isOn(uint32_t port) const { return (_registers.read(at(port, 0x100)) & kOn) != 0; }
    /// On, and without a picture: its list ends with its first word. So the firmware leaves a port without a monitor, at 640 x 480, on a Pi with a C1 chip and on one with a D0
    bool isEmpty(uint32_t port) const
    {
        const uint32_t begin = _registers.read(at(port, 0x110));
        return isOn(port) && begin <= kMemoryWords - kFewest && _registers.read(word(begin)) >> 31 != 0;
    }

    /// One port alone, with three pictures of ours in the place of whatever it shows. It must be one picture, not scaled, of the port's size, and in the form of the firmware's at port 0, which we know.
    /// Nothing changes on the screen before show(0)
    Refusal adoptAlone(uint32_t port, const uint64_t (&addresses)[kPictures], uint32_t rowBytes)
    {
        const uint32_t width = this->width(port), height = this->height(port);
        if (!isOn(port)) {
            return Refusal::noPort;
        }
        for (uint64_t address : addresses) {
            if (!PictureList::isPossible(address, width, height, rowBytes)) {
                return Refusal::anotherSize;
            }
        }
        uint32_t list[kEach], end = 0;
        if (const Refusal why = take(port, list, end); why != Refusal::none) {
            return why;
        }
        if (!isOfSize(list, width, height)) {
            return Refusal::anotherSize;
        }
        if ((list[0] & 0xffffff) != kForm) {
            return Refusal::anotherForm;
        }
        if (const Refusal why = follow(kPorts - 1 - port); why != Refusal::none) {
            return why;
        }
        list[7] = (list[7] & ~0xffffu) | rowBytes;
        for (uint32_t n = 0; n < kPictures; n++) {
            if (!put(place(port, n), list, addresses[n])) {
                return Refusal::taken;
            }
            own(n, addresses[n], rowBytes);
        }
        _height = height;
        _pictures = kPictures;
        _elsewhere = 0;
        _ports[port].isOurs = true;
        keep(port, _ports[port].firmwares);
        return Refusal::none;
    }

    /// Right after adopt(): our picture at the ports that it left alone, too, with the lists of the port that shows it. Only if such a port shows one picture of the same size in the same form, unmoved: then
    /// nothing changes there but where its list begins. Whether it runs is asked before, with line().
    ///
    /// Two ports are never in step. With two pictures the first one would have to wait for the second, and lose up to a quarter of its pictures: so not
    /// without a third. Gives the ports that joined, as ports() does; the others stay as they are
    uint32_t join()
    {
        uint32_t joined = 0;
        for (uint32_t p = 0; _pictures == kPictures && p < kPorts; p++) {
            const uint32_t q = kPorts - 1 - p;
            Port &port = _ports[p], &other = _ports[q];
            if ((_elsewhere >> p & 1) == 0 || !other.isOurs || ((_registers.read(at(p, 0x100)) ^ _registers.read(at(q, 0x100))) & (kOn | 0x1fff1fff)) != 0) {
                continue;
            }
            bool isAlike = true;
            constexpr uint32_t kSame[] = { 0, 1, 3 };                       // form and length, place, size
            for (uint32_t i : kSame) {
                isAlike = isAlike && _registers.read(word(port.firmwares + i)) == _registers.read(word(other.firmwares + i));
            }
            for (uint32_t n = 0; isAlike && n < kPictures; n++) {
                uint32_t list[kWords];
                for (uint32_t i = 0; i < kWords; i++) {
                    list[i] = _registers.read(word(place(q, n) + i));
                }
                const uint64_t address = static_cast<uint64_t>(list[5] & 0xff) << 32 | list[6];
                list[5] = _registers.read(word(port.firmwares + 5));        // the other's picture, at this port's own place
                isAlike = put(place(p, n), list, address);
            }
            if (isAlike) {
                port.isOurs = port.isJoined = true;
                _elsewhere &= ~(1u << p);
                joined |= 1u << p;
                give(p, place(p, 0));                                        // the picture that the other port shows, too
            }
        }
        _registers.barrier();
        return joined;
    }
    /// Ports that joined and have not begun a picture since show(): they get the firmware's list back, and nobody waits for them any more. False if there was none
    bool leave()
    {
        bool any = false;
        for (uint32_t p = 0; p < kPorts; p++) {
            if (_ports[p].isJoined && waits(_ports[p])) {
                _registers.write(at(p, 0x110), _ports[p].firmwares);
                _ports[p] = {};
                _elsewhere |= 1u << p;
                any = true;
            }
        }
        _registers.barrier();
        return any;
    }
    /// The line that a port reads now
    uint32_t line(uint32_t port) const { return _registers.read(at(port, 0x118)) & 0xfff; }

    /// Two lists of our own, or three if there is a third picture, for a port whose mode is ours, too, in place of what was there. Nobody reads them yet: the port is off, and is switched on with list 0
    Refusal begin(uint32_t port, uint64_t address, uint64_t second, uint32_t width, uint32_t height, uint32_t rowBytes, uint64_t third = 0)
    {
        release();
        const uint64_t addresses[kPictures] = { address, second, third };
        const uint32_t count = third != 0 ? 3 : 2;
        for (uint32_t n = 0; n < count; n++) {
            if (!PictureList::isPossible(addresses[n], width, height, rowBytes)) {
                return Refusal::anotherSize;
            }
        }
        if (const Refusal why = follow(kPorts - 1 - port); why == Refusal::runsThrough) {       // since adopt() somebody may have given it another list
            clear();
            return why;
        }
        uint32_t rows = 0;
        if (!placeFor(port, width, rows)) {
            return Refusal::samePlace;
        }
        for (uint32_t n = 0; n < count; n++) {
            PictureList list = PictureList::of(addresses[n], width, height, rowBytes, PictureList::kXRGB8);
            list.words[5] |= rows;
            if (!put(place(port, n), list.words, addresses[n])) {
                return Refusal::taken;
            }
            own(n, addresses[n], rowBytes);
        }
        _height = height;
        _pictures = count;
        _ports[port].firmwares = place(port, 0);
        _ports[port].isOurs = true;
        return Refusal::none;
    }
    /// After begin(), when the port has been switched on with list 0: watch() looks at it from now on. The first picture may come much later, and must not take the port for right as it is by then
    void runs(uint32_t port) { keep(port, place(port, 0)); }

    /// The head at which a port's list ends, as follow() has found it: its place, or beyond kLast if it goes on there, where nothing is read any more
    uint32_t end(uint32_t port) const { return _ends[port]; }

    /// What the unit notes in a list while it reads it: the row, from its fifth word. In one that nobody reads the word stays as we wrote it
    uint32_t notes(uint32_t begin) const { return _registers.read(word(begin + 4)); }
    /// To be called between adopt() and the first show(): whether anybody reads our lists that nobody should. Not by our idea of what a list is, but by what the unit notes in them within 50 ms, a picture's time
    /// even at 24 Hz. isNoted: whether it has noted something in the firmware's list meanwhile; if not, the answer says nothing. sleep() takes a millisecond
    template <typename Sleep>
    Refusal prove(bool &isNoted, Sleep &&sleep)
    {
        uint32_t before[kPorts] = {};
        for (uint32_t p = 0; p < kPorts; p++) {
            before[p] = _ports[p].isOurs ? notes(_ports[p].firmwares) : 0;
        }
        isNoted = false;
        for (uint32_t milliseconds = 0; milliseconds < 50; milliseconds++) {
            sleep();
            for (uint32_t p = 0; p < kPorts; p++) {
                isNoted = isNoted || (_ports[p].isOurs && notes(_ports[p].firmwares) != before[p]);
            }
        }
        return isQuiet(0) && isQuiet(1) ? Refusal::none : Refusal::isRead;
    }
    bool isQuiet(uint32_t port) const
    {
        bool isQuiet = true;
        for (uint32_t n = 0; _ports[port].isOurs && n < _pictures; n++) {
            isQuiet = isQuiet && notes(place(port, n)) == PictureList::kNotes;
        }
        return isQuiet;
    }
    /// How far the row in the list that is shown and the line of the port are apart, the most so far: some lines, as the unit reads ahead. With a second reader it would be hundreds
    uint32_t apart() const { return _apart; }

    /// Picture n from the next picture on. What was drawn must have been written before. With hasPointer() it may be the one that is shown: then only the pointer moves, and nothing else is written than one list. There
    /// is one if isFree() or hasFreeList() has just said so; at a port that stands, where nobody waits any more, it is any but the last
    void show(uint32_t n)
    {
        if (!hasPointer()) {
            showList(n);
        } else if (!show(_pages[n], _rowBytes, _pointer)) {
            give(((_ports[0].isOurs ? _ports[0] : _ports[1]).latest + 1) % kPictures, _pages[n], _rowBytes, _pointer);
        }
    }
    /// With hasPointer(): any picture of the size and form of ours, and a pointer that point() has said yes to. False, and nothing has happened: no list is free
    bool show(uint64_t address, uint32_t rowBytes, const PointerLayer &pointer)
    {
        uint32_t n = 0;
        for (; n < kPictures && !isListFree(n); n++) { }
        if (n == kPictures) {
            return false;
        }
        give(n, address, rowBytes, pointer);
        return true;
    }
    /// Somebody else's picture, of the size that is lit and in the form of ours, with the pointer of point(). It stays as it is until isRead() says no. False, and nothing has happened: it can't be, or no list is free
    bool showOther(uint64_t address, uint32_t width, uint32_t height, uint32_t rowBytes)
    {
        return hasPointer() && PictureList::isPossible(address, width, height, rowBytes) && show(address, rowBytes, _pointer);
    }
    /// Before a page that was drawn earlier is given after all: other pictures and moves of the pointer may have taken all lists since. Not for ever, as a port may stand. sleep() takes a millisecond
    template <typename Sleep>
    void waitForList(Sleep &&sleep)
    {
        for (uint32_t milliseconds = 0; hasPointer() && !hasFreeList() && milliseconds < 200; milliseconds++) {
            sleep();
        }
    }
    /// The ports are left as they are from now on, and nobody gives them anything any more: they keep picture n, which is drawn in, without a pointer. Not if somebody has given one of them another list: such a port reads
    /// ours until it has begun its next picture, and then none of them any more. A port that is off reads nothing; it gets picture n for whoever switches it on
    void leaveWith(uint32_t n)
    {
        if (!hasPointer()) {                                                // no picture but our own was ever shown
            return;
        }
        bool hasOurs = true;
        for (uint32_t p = 0; p < kPorts; p++) {
            hasOurs = hasOurs && (!_ports[p].isOurs || _registers.read(at(p, 0x110)) == _ports[p].begin);
        }
        if (hasOurs) {
            _pointer = {};
            show(n);
        }
        const uint64_t now = _registers.microseconds();
        for (uint32_t p = 0; p < kPorts; p++) {
            Port &port = _ports[p];
            if (!port.isOurs) {
                continue;
            }
            if (!isOn(p)) {
                port.isTheirs = true;
                port.turns[0] = port.turns[1] = port.turns[2] = 0;
            } else if (_registers.read(at(p, 0x110)) != port.begin) {
                note(port, line(p), now);
                port.isTheirs = true;
                port.turns[port.latest] = port.line >= _height || port.line == 0 ? 2 : 1;       // as in showList()
                port.since[port.latest] = now;
            }
        }
    }
    bool hasFreeList() { return isListFree(0) || isListFree(1) || isListFree(2); }
    /// Whether a port reads the picture at this address, or is about to
    bool isRead(uint64_t address)
    {
        bool isRead = false;
        for (uint32_t n = 0; n < _pictures; n++) {
            isRead = isRead || (_addresses[n] == address && !isListFree(n));
        }
        return isRead;
    }
    /// Whether picture n can be drawn in, and shown afterwards: no port reads it any more, or is about to. To be asked every millisecond or so: a port that has begun a picture is seen by its line, which has gone
    /// back, or by the time that has passed
    bool isFree(uint32_t n) { return hasPointer() ? !isRead(_pages[n]) && hasFreeList() : isListFree(n); }
    /// The same for all but the one that was given to show() last
    bool isShown()
    {
        const uint64_t now = _registers.microseconds();
        bool all = true;
        for (uint32_t p = 0; p < kPorts; p++) {
            look(p, now);
            all = all && !waits(_ports[p]);
        }
        return all;
    }
    /// Back to the firmware's lists
    void release()
    {
        for (uint32_t p = 0; p < kPorts; p++) {
            if (_ports[p].isOurs) {
                _registers.write(at(p, 0x110), _ports[p].firmwares);
            }
            _ports[p] = {};
        }
        _registers.barrier();
    }
    /// What somebody else has changed since we gave our lists. Whoever plugs in a monitor may set the firmware to work, and what it does with the lists then nobody has told us
    enum class Change : uint32_t { none, portIsOther, listTaken, listWritten, runsThrough, samePlace, twoReaders };
    static constexpr const char *text(Change change)
    {
        switch (change) {
        case Change::none: return "none";
        case Change::portIsOther: return "the port is off or has another size";
        case Change::listTaken: return "somebody has given the port another list";
        case Change::listWritten: return "somebody has written in our lists";
        case Change::runsThrough: return "the other port's list runs through ours now";
        case Change::samePlace: return "the other port keeps its rows where ours does now";
        case Change::twoReaders: return "somebody else reads our list, too";
        }
        return "?";
    }
    /// To be asked while pictures are shown, and also while one stands. Only reads. Then letGo()
    Change watch()
    {
        const uint64_t now = _registers.microseconds();
        for (uint32_t p = 0; p < kPorts; p++) {                             // the rows, also of a picture that stands
            look(p, now);
            compare(p);
        }
        for (uint32_t p = 0; p < kPorts; p++) {
            const Port &port = _ports[p];
            if (!port.isOurs || port.begin == 0) {                          // 0: after begin(), before runs()
                continue;
            }
            if ((_registers.read(at(p, 0x100)) & kShape) != port.shape) {
                return Change::portIsOther;
            }
            if (_registers.read(at(p, 0x110)) != port.begin) {
                return Change::listTaken;
            }
            for (uint32_t n = 0; n < _pictures; n++) {
                const uint32_t words = _lists[p][n][kWords - 1] == PictureList::kEnd ? kWords : kMostWords;
                for (uint32_t i = 0; i < words; i++) {
                    if (i != 4 && i != kWords + 3 && _registers.read(word(place(p, n) + i)) != _lists[p][n][i]) {       // the fifth of each group is the unit's
                        return Change::listWritten;
                    }
                }
            }
        }
        for (uint32_t p = 0; isAdopted() && p < kPorts; p++) {
            if (!_ports[p].isOurs && follow(p) == Refusal::runsThrough) {
                return Change::runsThrough;
            }
            const uint32_t q = kPorts - 1 - p, *mine = _lists[q][0];
            if (Place theirs; _ports[q].isOurs && placeAt(p, theirs) && theirs.meets(Place::of(mine[5], mine[3]))) {
                return Change::samePlace;
            }
        }
        return _strangers >= 3 ? Change::twoReaders : Change::none;
    }
    /// After letGo() or release(), when every port has begun a picture since: our lists end at their first word, so that nobody who comes by later shows an old picture of ours. Not where somebody else has written
    void clear()
    {
        for (uint32_t p = 0; p < kPorts; p++) {
            for (uint32_t n = 0; n < kPictures; n++) {
                uint32_t &head = _lists[p][n][0];
                if (head != 0 && !_ports[p].isOurs && _registers.read(word(place(p, n))) == head) {
                    _registers.write(word(place(p, n)), PictureList::kEnd);
                }
                head = _ports[p].isOurs ? head : 0;
            }
        }
        _registers.barrier();
    }
    /// Back to the firmware's lists after a change. A port that somebody has given another list since is left as it is: it is theirs now
    void letGo()
    {
        for (uint32_t p = 0; p < kPorts; p++) {
            if (_ports[p].isOurs && _registers.read(at(p, 0x110)) == _ports[p].begin) {
                _registers.write(at(p, 0x110), _ports[p].firmwares);
            }
            _ports[p] = {};
        }
        _strangers = 0;
        _registers.barrier();
    }
    /// How many pictures there are, two or three
    uint32_t pictures() const { return _pictures; }
    /// Our own picture n, which list n has at first
    void own(uint32_t n, uint64_t address, uint32_t rowBytes)
    {
        _pages[n] = _addresses[n] = address;
        _images[n] = 0;
        _rowBytes = rowBytes;
        _pointer = {};
    }
    bool isAdopted() const { return _ports[0].isOurs || _ports[1].isOurs; }
    /// Bit 0 for port 0, bit 1 for port 1
    uint32_t ports() const { return (_ports[0].isOurs ? 1 : 0) | (_ports[1].isOurs ? 2 : 0); }
    /// How many pictures a port was given when its own had already ended: the only ones for which it could still have read the old list. Never begun anew
    uint32_t late() const { return _late; }
    /// The same for the ports that adopt() left alone, as their picture is in other memory
    uint32_t elsewhere() const { return _elsewhere; }

private:
    void showList(uint32_t n)
    {
        const uint64_t now = _registers.microseconds();
        for (uint32_t p = 0; p < kPorts; p++) {
            look(p, now);
            compare(p);
        }
        _registers.barrier();
        for (uint32_t p = 0; p < kPorts; p++) {
            if (_ports[p].isOurs) {
                give(p, place(p, n));
            }
        }
        _registers.barrier();
        const uint64_t given = _registers.microseconds();                   // only now: held up before that, the thread would count time in which the old one was still the latest
        for (uint32_t p = 0; p < kPorts; p++) {
            Port &port = _ports[p];
            port.isGiven = port.isOurs;
            if (port.isOurs && port.latest != n) {
                note(port, line(p), given);
                const bool hasEnded = port.line >= _height || port.line == 0;
                port.turns[port.latest] = hasEnded ? 2 : 1;
                _late += hasEnded ? 1 : 0;
                port.since[port.latest] = given;
                port.turns[n] = 0;
                port.latest = n;
            }
        }
    }
    bool isListFree(uint32_t n)
    {
        const uint64_t now = _registers.microseconds();
        bool isFree = true;
        for (uint32_t p = 0; p < kPorts; p++) {
            look(p, now);
            isFree = isFree && (!_ports[p].isOurs || ((_ports[p].latest != n || _ports[p].isTheirs) && _ports[p].turns[n] == 0));
        }
        return isFree;
    }
    void give(uint32_t n, uint64_t address, uint32_t rowBytes, const PointerLayer &pointer)
    {
        for (uint32_t p = 0; p < kPorts; p++) {
            if (_ports[p].isOurs) {
                fill(p, n, address, rowBytes, pointer);
            }
        }
        _addresses[n] = address;
        _images[n] = pointer.width != 0 ? pointer.address : 0;
        showList(n);
    }

    static constexpr uint32_t kOn = 1u << 31, kShape = kOn | 0x1fff1fff;    ///< The second: on, and the size
    static constexpr uint32_t kFar = 64;                                    ///< Rows between the unit's note and the line: with one reader about 8
    static constexpr uint32_t kForm = 0xcc000 | PictureList::kXRGB8;        ///< Of a list's first word: the firmware's at port 0 on a Pi with a D0 chip, and PictureList's

    /// The unit keeps the rows that it reads in a buffer of its own, which all ports share. Where, a list says in the upper three bytes of word 5: the start in the upper half, counted in 128 bytes, and in the
    /// byte below it a number, in steps of four. A picture takes one row and one more of these. In every list that Linux gives to a port while the other one runs, too, both are others than the
    /// other port's (from our own recording); the firmware has 0 at port 0 and another at port 1. With 0 at both, port 0 shows its picture 99 rows too low
    struct Place {
        uint32_t start = 0, number = 0, units = 0;
        static constexpr Place of(uint32_t word, uint32_t size) { return { word >> 16, word >> 8 & 0xff, unitsFor((size & 0x1fff) + 1) }; }
        static constexpr uint32_t unitsFor(uint32_t width) { return (4 * width + 127) / 128 + 1; }
        constexpr bool meets(const Place &other) const { return number == other.number || (start < other.start + other.units && other.start < start + units); }
    };
    /// Where they are, in the buffer: a place of its own for each picture of our own modes and for each pointer, so that nothing meets whatever two ports do at the same moment, and neither has to ask the other. A row of 4096 dots
    /// takes 129. The buffer goes to 364 in our own recording (a picture of 3840 from 243 on), and to 470 on a Pi with a D0 chip, where the firmware has port 1's picture of 1920 from 409 on, with the number 32: that
    /// one meets none of ours. All four numbers are in the recording. A copy of the firmware's list keeps the firmware's place: placeFor() and hasRoom() are there for that one
    static constexpr uint32_t kPictureStart[kPorts] = { 0, 129 }, kPointerStart[kPorts] = { 262, 279 }, kPictureNumber[kPorts] = { 0, 4 }, kPointerNumber[kPorts] = { 8, 12 }, kSeen = 364;
    static constexpr uint32_t kWidest = (4 * 4096 + 127) / 128 + 1, kWidestPointer = (4 * PointerList::kMost + 127) / 128 + 1;     ///< What the widest of each takes there
    static_assert(kPictureStart[0] + kWidest <= kPictureStart[1] && kPictureStart[1] + kWidest <= kPointerStart[0] && kPointerStart[0] + kWidestPointer <= kPointerStart[1] && kPointerStart[1] + kWidestPointer <= kSeen);
    static_assert(kPictureNumber[0] < kPictureNumber[1] && kPictureNumber[1] < kPointerNumber[0] && kPointerNumber[0] < kPointerNumber[1]);
    static constexpr uint32_t pointerRows(uint32_t p) { return kPointerStart[p] << 16 | kPointerNumber[p] << 8; }

    struct Port {
        uint32_t firmwares = 0, line = 0;               ///< Where the firmware's list begins; the line as read last
        uint32_t latest = 0, turns[kPictures] = {};     ///< The picture given last; how often the line has to go back yet, until each of the others is read no more
        uint64_t since[kPictures] = {};                 ///< Since when it is not the latest, in microseconds; or since when the port moves again
        uint64_t moved = 0;                             ///< When the line was first seen where it is
        bool stands = false;                            ///< It has been there for longer than any port that runs
        uint32_t shape = 0, begin = 0;                  ///< What watch() must find: the port's control, and the list that it was given last
        bool isOurs = false, isJoined = false, isGiven = false; ///< isGiven: show() has been here
        bool isTheirs = false;                          ///< leaveWith(): the list given last is not read any more either, but for its turns
    };
    Registers &_registers;
    Port _ports[kPorts];
    uint32_t _height = 0, _elsewhere = 0, _pictures = 2, _apart = 0, _ends[kPorts] = {}, _strangers = 0, _late = 0;
    uint32_t _lists[kPorts][kPictures][kMostWords] = {};    ///< As put() and fill() have written them
    uint64_t _addresses[kPictures] = {}, _images[kPictures] = {};       ///< The picture in each, and the pointer
    uint64_t _pages[kPictures] = {};                    ///< Our own pictures, by their numbers. Without a pointer list n has picture n for good
    PointerLayer _pointer;
    uint32_t _rowBytes = 0;                             ///< Of our own pictures
    uint32_t _earlier = 0, _words = kWords;

    static constexpr uint32_t at(uint32_t port, uint32_t offset) { return offset + 0x40 * port; }
    static constexpr uint32_t word(uint32_t index) { return kMemory + 4 * index; }

    /// The place of the list that a port has now. False if the port is off, or has no list of one picture as it is
    bool placeAt(uint32_t p, Place &place) const
    {
        const uint32_t begin = _registers.read(at(p, 0x110));
        if ((_registers.read(at(p, 0x100)) & kOn) == 0 || begin > kMemoryWords - kFewest) {
            return false;
        }
        const uint32_t head = _registers.read(word(begin));
        if (head >> 30 != 1 || (head & 1 << 15) == 0 || (head >> 24 & 0x3f) < kFewest) {
            return false;
        }
        place = Place::of(_registers.read(word(begin + 5)), _registers.read(word(begin + 3)));
        return true;
    }
    /// The place for a mode of our own, as word 5 has it. The other port's start or number only if the firmware's picture at the other port, or a copy of it, has this one's: that port has the firmware's mode then, or took what is
    /// this one's for the same reason. False if both are taken
    bool placeFor(uint32_t p, uint32_t width, uint32_t &rows) const
    {
        Place other;
        const bool isOther = placeAt(kPorts - 1 - p, other);
        for (uint32_t i = 0; i < kPorts * kPorts; i++) {
            rows = kPictureStart[p ^ i / kPorts] << 16 | kPictureNumber[p ^ i % kPorts] << 8;
            if (!isOther || !other.meets(Place::of(rows, width - 1))) {
                return true;
            }
        }
        return false;
    }
    /// Whether nothing lies where the pointers of our ports have their rows. No picture of our own modes ever does; one of the firmware's may
    bool hasRoom() const
    {
        bool hasRoom = true;
        for (uint32_t p = 0; p < kPorts; p++) {
            Place picture;
            const bool isThere = placeAt(p, picture);
            for (uint32_t q = 0; q < kPorts; q++) {
                hasRoom = hasRoom && !(isThere && _ports[q].isOurs && picture.meets(Place::of(pointerRows(q), PointerList::kMost - 1)));
            }
        }
        return hasRoom;
    }

    /// The port as it is now, and the list that it has
    void keep(uint32_t p, uint32_t begin)
    {
        _ports[p].shape = _registers.read(at(p, 0x100)) & kShape;
        _ports[p].begin = begin;
    }
    void give(uint32_t p, uint32_t begin)
    {
        if (_ports[p].begin == 0) {
            _ports[p].shape = _registers.read(at(p, 0x100)) & kShape;
        }
        _ports[p].begin = begin;
        _registers.write(at(p, 0x110), begin);
    }
    static bool waits(const Port &port) { return (port.turns[0] | port.turns[1] | port.turns[2]) != 0; }
    /// What has happened at a port since it was looked at last. After a pause the line says nothing, as it may have gone back more than once; then the time does: no mode has a picture that takes longer than
    /// kLongest. But only if the line moves at all. A port that stands reads the picture where it stood, and goes on with it when it moves again: so the time counts from then. A stand that begins and ends
    /// between two looks is not seen; watch() looks four times a second
    void look(uint32_t p, uint64_t now)
    {
        constexpr uint64_t kLongest = 45'000;                               // 1/23 of a second, in microseconds
        Port &port = _ports[p];
        if (!waits(port)) {
            return;
        }
        const uint32_t line = this->line(p), before = port.line;
        note(port, line, now);
        for (uint32_t n = 0; n < kPictures; n++) {
            if (port.turns[n] != 0) {
                port.turns[n] = line != before && now - port.since[n] >= port.turns[n] * kLongest ? 0 : port.turns[n] - (line < before ? 1 : 0);
            }
        }
    }
    /// Where the line is. Behind the last one it stays until the next picture, less than kStands in every mode that a monitor has
    static void note(Port &port, uint32_t line, uint64_t now)
    {
        constexpr uint64_t kStands = 5'000;                                 // microseconds
        if (line == port.line && waits(port)) {
            port.stands = now - port.moved >= kStands;
            return;
        }
        for (uint64_t &since : port.since) {
            since = port.stands ? now : since;
        }
        port.stands = false;
        port.moved = now;
        port.line = line;
    }

    /// In the middle of a picture, and only if the port shows the list given last for certain
    void compare(uint32_t p)
    {
        const Port &port = _ports[p];
        if (!port.isGiven || waits(port)) {
            return;
        }
        const uint32_t before = line(p), note = notes(place(p, port.latest)), row = note & 0xfff, after = line(p);
        if ((note & 0x7ffff000) == 0 && before >= 64 && after >= before && after - before < 4 && after + 64 < _height) {
            const uint32_t apart = row > after ? row - after : row < before ? before - row : 0;
            _apart = apart > _apart ? apart : _apart;
            _strangers = apart > kFar ? _strangers + 1 : 0;
        }
    }

    /// A port's list to its end, as the unit goes through it. isOne: there must be no second picture anywhere in it. Only its heads are read, and none behind the last word of which we know that it is there: ours lie before that, and a list only goes forward
    Refusal follow(uint32_t p, bool isOne = false)
    {
        if ((_registers.read(at(p, 0x100)) & kOn) == 0) {
            return Refusal::none;
        }
        uint32_t at = _registers.read(PictureFlip::at(p, 0x110)), pictures = 0;
        for (uint32_t i = 0; i < kPictures * kPorts; i++) {
            if (at == kOurs + kStep * i || at == kOurs - kEarlier + kStep * i) {        // one of ours, with our end
                return Refusal::none;
            }
        }
        if (at > kMemoryWords - kFewest) {
            return Refusal::listOutside;
        }
        for (bool isFirst = true;; isFirst = false) {
            _ends[p] = at;
            if (!isFirst && at > kLast) {
                return Refusal::none;
            }
            const uint32_t head = _registers.read(word(at)), count = head >> 24 & 0x3f;
            const bool isEnd = head >> 31 != 0, isPicture = !isEnd && (head >> 30 & 1) != 0;
            if (meetsOurs(at, isPicture ? count : 1)) {
                return Refusal::runsThrough;
            }
            if (isEnd) {
                return Refusal::none;
            }
            if (count == 0) {
                return Refusal::endless;
            }
            pictures += isPicture ? 1 : 0;
            if (isOne && pictures > 1) {
                return Refusal::notOnePicture;
            }
            at += count;
        }
    }

    /// Whether a list's picture has nothing in common with ours, of `size` bytes. Not if it could be ours under another name: the processors of the firmware see one piece of memory at several places, which
    /// differ in the bits from 30 on
    static bool isElsewhere(const uint32_t (&list)[kEach], uint64_t address, uint64_t size)
    {
        constexpr uint32_t kPlace = 0x3fffffff;
        const uint64_t theirs = list[6] & kPlace, ours = address & kPlace;
        return theirs + size <= ours || ours + size <= theirs;
    }

    /// The firmware's list at a port: all its words, and in `end` how many there are before the one that ends it. No word is read that the list does not have: the unit itself reads all of these
    Refusal take(uint32_t p, uint32_t (&list)[kEach], uint32_t &end)
    {
        const uint32_t begin = _registers.read(at(p, 0x110));
        if (begin > kMemoryWords - kFewest || meetsOurs(begin, 1)) {
            return Refusal::listOutside;
        }
        list[0] = _registers.read(word(begin));
        const uint32_t count = list[0] >> 24 & 0x3f;                        // to the next picture, which must not be one: bit 30 is a picture's
        if (list[0] >> 30 != 1 || count < kFewest || count >= kEach) {
            return Refusal::notOnePicture;
        }
        if (begin + count >= kMemoryWords || meetsOurs(begin, count + 1)) {
            return Refusal::listOutside;
        }
        for (uint32_t i = 1; i <= count; i++) {
            list[i] = _registers.read(word(begin + i));
        }
        if ((list[0] & 1 << 15) == 0) {
            return Refusal::scaled;
        }
        if (const Refusal why = follow(p, true); why != Refusal::none) {
            return why;
        }
        const Place mine = Place::of(list[5], list[3]);
        if (Place theirs; placeAt(kPorts - 1 - p, theirs) && mine.meets(theirs)) {
            return Refusal::samePlace;
        }
        _ports[p].firmwares = begin;
        end = count;
        return Refusal::none;
    }
    static uint64_t addressIn(const uint32_t (&list)[kEach]) { return static_cast<uint64_t>(list[5] & 0xff) << 32 | list[6]; }
    static bool isOfSize(const uint32_t (&list)[kEach], uint32_t width, uint32_t height) { return list[1] == 0 && list[3] == ((height - 1) << 16 | (width - 1)); }

    /// List n anew, which nobody reads: another picture in the same place, and the pointer, if a dot of it is on the picture
    void fill(uint32_t p, uint32_t n, uint64_t address, uint32_t rowBytes, const PointerLayer &pointer)
    {
        uint32_t (&list)[kMostWords] = _lists[p][n];
        list[5] = (list[5] & ~0xffu) | static_cast<uint32_t>(address >> 32);
        list[6] = static_cast<uint32_t>(address);
        list[7] = rowBytes;
        list[kWords - 1] = PictureList::kEnd;
        if (PointerList over = PointerList::of(pointer, (list[3] & 0x1fff) + 1, (list[3] >> 16) + 1); over.isThere) {
            over.words[5] |= pointerRows(p);
            for (uint32_t i = 0; i < PointerList::kWords; i++) {
                list[kWords - 1 + i] = over.words[i];
            }
            list[kMostWords - 1] = PictureList::kEnd;
        }
        const uint32_t words = list[kWords - 1] == PictureList::kEnd ? kWords : kMostWords, begin = place(p, n);
        for (uint32_t i = 0; i < words; i++) {
            _registers.write(word(begin + i), list[i]);
        }
    }

    /// A list with the form, place on the screen and in the unit's buffer, size and row of another one, in the shape that Linux gives it (own recording): nine words, and one that ends it
    bool put(uint32_t begin, const uint32_t *like, uint64_t address)
    {
        const uint32_t list[] = { (like[0] & 0xffffff) | 1u << 30 | (kWords - 1) << 24, like[1], like[2], like[3], PictureList::kNotes, (like[5] & ~0xffu) | static_cast<uint32_t>(address >> 32), static_cast<uint32_t>(address), like[7],
            PictureList::kEnd, PictureList::kEnd };
        static_assert(sizeof(list) == 4 * kWords);
        for (uint32_t i = 0; i < kWords; i++) {
            const uint32_t which = (begin + _earlier - kOurs) / kStep;
            _lists[which / kPictures][which % kPictures][i] = list[i];
            _registers.write(word(begin + i), list[i]);
        }
        _registers.barrier();
        for (uint32_t i = 0; i < kWords; i++) {
            if (_registers.read(word(begin + i)) != list[i]) {
                return false;
            }
        }
        return true;
    }
};

} // namespace Display

#endif /* PictureFlip_hpp */
