// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// The SD card in the slot of a Raspberry Pi 5, behind the BCM2712's first SD host: finds it, reads and writes its blocks.
// It uses no kernel and no library: all that it needs is in `Hardware`, which the driver and the tests each have in their own way.

#ifndef SDHost_hpp
#define SDHost_hpp

#include "SDTypes.hpp"

namespace SD {

template <class Hardware>
class Host {
public:
    Hardware hardware;                                  ///< Set by the driver before identify()

    Found identify();
    const Card &card() const { return _card; }
    uint32_t capabilities(uint32_t i) const { return i < 2 ? _capabilities[i] : 0; }
    uint64_t addressLimit() const { return _reach; }
    uint64_t highestAddress() const { return _highest; }

    /// The modes that may be tried, for the next identify(); of only(). Default speed always may. Without this call: all of them.
    void allowModes(uint32_t modes) { _allowed = modes | only(Mode::defaultSpeed); }
    /// false: the pin for the card's power or the one for the lines' voltage was an input when identify() began. Then no cut would bring a card back from 1.8 V, so it stays at 3.3 V.
    bool drivesPins() const { return _pinsDrive; }
    uint32_t stepsDown() const { return _stepsDown; }       ///< since identify()
    const StepDown &lastStepDown() const { return _lastStepDown; }
    bool runsAt1V8() const { return isLow(); }
    /// To be called now and then while a transfer takes long: the host's card detect remembers that a card was out for a moment, the slot's switch does not. true: it says so
    bool watchSwitch();
    /// Modes that were tried and given up since identify() began, in their order
    static constexpr uint32_t kGivenUps = 12;           ///< There are no more
    uint32_t givenUps() const { return _givenUps; }
    const GivenUp &givenUp(uint32_t i) const { return _givenUp[i]; }
    uint32_t notes() const { return _notes; }               ///< One more with each of them, and never less until the next identify()
    /// The host gives CMD19 no end outside of its tuning, so the pattern could be no part of the proof
    bool skipsPattern() const { return _skipsPattern; }
    /// Not none: the card counts as gone. Nothing is read or written any more until the next identify().
    Loss loss() const { return _loss; }
    bool otherCard() const { return _loss == Loss::otherCard; }
    /// The card takes no more writes, by its own word or because they never end. writable() is empty then, also after allowWrites().
    bool takesNoWrites() const { return _noWrites; }
    /// How often the card was silent and came back, and for how long the last time, in milliseconds
    uint32_t returns() const { return _returns; }
    uint32_t lastSilence() const { return _lastSilence; }

    void allowWrites(Range range) { _writable = _noWrites || _loss != Loss::none ? Range() : range; }
    const Range &writable() const { return _writable; }

    Status begin(Request &request);
    void arm();
    bool interrupted(Status &result, uint32_t &status);
    bool end(Request &request, Status result);
    /// Milliseconds that the piece under way may still take
    uint32_t patience() const;

    /// Between two requests, now and then: whether the card is still there. Brings it back like begin().
    void check();
    /// No wait lasts longer than until `when`, by Hardware::now(), and no try begins after it. The only call that any thread may make at any time.
    void endBy(uint64_t when) { __atomic_store_n(&_end, when, __ATOMIC_RELEASE); }
    /// The system ends: leaves the card as a card is after power-on, at 3.3 V. Afterwards everything is refused. false: it stores something or is silent, and has kept
    /// its power and its voltage; or, with Loss::hostHangs, it is as it should be, but the host does not come out of its reset.
    /// `until`: when the time for it is over, by Hardware::now(); 0: a second from now. A card that says that it stores is asked for as long as that.
    bool leave(uint64_t until = 0);
    const Left &left() const { return _how; }
    // The machine sleeps. Host and card keep their power, and whether the card was out of the slot meanwhile only the card itself can say: by an answer at its address. The order of the
    // calls: sleepBy(), rests(), then the sleep, awake(), ask(). Until ask() has said ok the card gets no reset, no cut of its power, and no write.
    /// The machine is to sleep: nothing new begins, and no wait lasts longer than until `when`, by Hardware::now(). That holds until awake(). Any thread may call it, but not beside awake().
    void sleepBy(uint64_t when) { __atomic_store_n(&_downBy, when, __ATOMIC_RELEASE); }
    bool goesDown() const { return __atomic_load_n(&_downBy, __ATOMIC_ACQUIRE) != ~0ull; }
    /// Nothing is under way any more, or it was put off: from now on the card owes an answer. true: the time was over before all had come to its end.
    /// `missed`: the machine has slept already, and this comes too late. Then what remember() saw last counts.
    bool rests(bool missed = false);
    /// What the host shows now, when nothing is under way, is how it was left. To be called before anything that may hold up the caller for longer than the machine waits.
    void remember();
    /// The machine is awake. `slept`: for how many microseconds of Hardware::now() it was not; no limit counts them. `request`: one that is not over yet, if there is one. Of its time
    /// ask() takes nothing either, which has a limit of its own.
    void awake(uint64_t slept, Request *request = nullptr);
    /// Whether the card was out. ok: it was not, and all goes on. refused: it counts as gone, and loss() says why. busy: the next sleep or the end of the system came first, and the
    /// question is still open. Takes one command if all is well, and at most ten seconds, added up over as many sleeps as it takes.
    Status ask();
    bool owes() const { return _owed; }
    /// The last end() has neither ended the piece nor counted it as a failure, since the machine goes to sleep. It is done again after ask(). The host may not have confirmed yet that
    /// it is through with it: then the caller's memory stays as it is, and ask() or drop() lets go of it.
    bool isPutOff() const { return _putOff; }
    /// A request whose piece was put off ends without it: the host is stopped, whatever that takes, and its memory is free afterwards.
    void drop();

    /// For a machine whose sleep has taken the power from host and card: before the next piece both are set up anew, and it has to be the same card by its number. That does not say
    /// whether it was changed elsewhere meanwhile, so the driver does not use this.
    void forget()
    {
        _restart = _hostLost = _slept = true;
        _settled = _linesFree = false;
        _silentSince = _unanswered = 0;
    }
    /// Whether blocks were really read, in the mode that was chosen. false: the card answers, but nothing on it can be read
    bool readable() const { return _readable; }
    /// Loss::hostHangs only: nobody has confirmed that the host is done with Hardware's own buffer and table. They must never be given back.
    bool keepsBuffer() const { return _dead && _dma; }

    uint32_t blocks() const { return _piece.count; }
    bool direct() const { return _piece.direct; }
    /// What the card said when it last was Status::cardError. Before there was one: what it said at the end of the first transfer after identify().
    uint32_t cardStatus() const { return _said; }
    /// What the host had in 1Ch after the first good read of several blocks: it should be the card's answer to the host's own CMD12. keepsAnswer(): whether it looks like one. If
    /// not, no write will count. false from the first: there was no such read.
    bool stopAnswer(uint32_t &answer) const { answer = _stopAnswer; return _stopSeen; }
    bool keepsAnswer() const { return _stopSeen && state(_stopAnswer) >= transfer; }

private:
    // The host's registers, 32 bits each
    static constexpr uint32_t kBlocks = 0x04, kArgument = 0x08, kCommand = 0x0c, kAnswer = 0x10, kAnswerToStop = 0x1c, kDataPort = 0x20, kPresent = 0x24, kControl = 0x28,
        kClock = 0x2c, kStatus = 0x30, kStatusEnable = 0x34, kSignalEnable = 0x38, kControl2 = 0x3c, kCapabilities = 0x40, kTable = 0x58, kPinSelect = 0x444, kMaximum50MHz = 0x5ac;

    static constexpr uint32_t kFourLines = 1 << 1, kHighSpeed = 1 << 2, kShortTable = 2 << 3, kLongTable = 3 << 3, kPowerOn = 1 << 8, kVoltage33 = 0xe << 8; // kControl
    static constexpr uint32_t kInternalClock = 1, kClockStable = 2, kCardClock = 4, kLongestTimeout = 0xe << 16;                    // kClock
    static constexpr uint32_t kResetAll = 1u << 24, kResetLines = 6u << 24;                                                         // kClock: of the command and of the data
    static constexpr uint32_t kCommandDone = 1, kTransferDone = 2, kDataThere = 0x20, kRemoved = 0x80, kErrors = 0x07ff0000, kNoAnswer = 1u << 16, kDataTimeout = 1u << 20; // kStatus
    static constexpr uint32_t kLineErrors = 0x057f0000;     ///< Of these: no answer, checksum, end, index, too long, the host's own CMD12, tuning
    static constexpr uint32_t kStatuses = kErrors | 0x8000 | kTransferDone | kCommandDone;
    static constexpr uint32_t kCanTable = 1u << 19, kCanHighSpeed = 1u << 21, kCan64Bits = 1u << 28;                                // kCapabilities
    static constexpr uint32_t kCanSDR50 = 1 << 0, kCanSDR104 = 1 << 1, kCanDDR50 = 1 << 2, kTuneSDR50 = 1 << 13;                    // kCapabilities + 4
    static constexpr uint32_t k18Volts = 1 << 19, kTune = 1 << 22, kTuned = 1 << 23;                                                // kControl2; the mode in 18:16
    static constexpr uint32_t kTuneAgain = 1 << 3, kInserted = 1 << 16, kStable = 1 << 17;                                          // kPresent; levels of the lines in 23:20

    // kCommand: the kind of answer in bits 16 and up, how the data go in bits 0 and up
    static constexpr uint32_t kNone = 0, kR1 = 0x1a << 16, kR1Busy = 0x1b << 16, kR2 = 0x09 << 16, kR3 = 0x02 << 16;
    static constexpr uint32_t kData = 0x20 << 16, kByTable = 1 << 0, kCounted = 1 << 1, kStops = 1 << 2, kReads = 1 << 4, kSeveral = 1 << 5;

    // What the card says of itself in an R1
    static constexpr uint32_t kOutOfRange = 1u << 31, kProtected = 1u << 26, kLocked = 1u << 25, kOfTheOneBefore = 3u << 22, kReady = 1u << 8, kApplication = 1u << 5;
    static constexpr uint32_t kCardErrors = 0xfdf98008;
    static constexpr uint32_t kCanLow = 1u << 24;       ///< In its operating conditions: 1.8 V on the lines
    enum State : uint32_t { standby = 3, transfer = 4, sending = 5, receiving = 6, programming = 7, disconnected = 8 };
    static constexpr State state(uint32_t answer) { return State(answer >> 9 & 15); }

    static constexpr uint32_t kPowerPin = 1 << 4, k18VoltsPin = 1 << 3, kSwitchPin = 1 << 5;     ///< The last one is the slot's switch: an input, low if a card is in

    // Limits, in microseconds of Hardware::now()
    static constexpr uint32_t kRequestLimit = 19500000; ///< of a request, from its beginning or its last good piece on
    static constexpr uint32_t kSilentLimit = 10000000;  ///< of a card that gives no answer, from the first thing that it left without one
    static constexpr uint32_t kEmptyFor = 100000;       ///< So long the slot has to be empty after a sleep, with a card that does not answer, until that is believed
    static constexpr uint32_t kReturnLimit = 800000;    ///< and of what began within them
    static constexpr uint32_t kCutAfter = 1000000;      ///< So long a silent card is only asked. Then its power is cut, which costs a fast mode
    static constexpr uint32_t kStoreLimit = 2000000;    ///< So long after the last thing of a write a card that is silent may still store it
    static constexpr uint32_t kLostTime = 5000000;      ///< So much time lost with requests that failed, and none that went well, is too much; twice is the end
    static constexpr uint32_t kIdentifyLimit = 4600000; ///< of identify(),
    static constexpr uint32_t kRoundLimit = 1800000;    ///< and of one round in it, with a card that takes all of kReadyLimit to start
    static constexpr uint32_t kRoundTakes = 250000;     ///< of a round at 3.3 V beside the time without power and that in which the card starts
    static constexpr uint32_t kLeaveLimit = 1000000;    ///< of leave(), if nobody says another
    static constexpr uint32_t kAskLimit = 500000;       ///< of one time that it asks the card,
    static constexpr uint32_t kAskAtLeast = 50000;      ///< and of asking it at all if it comes too late
    static constexpr uint32_t kCutTakes = 150000;       ///< and of its power, off and on again
    static constexpr uint32_t kPowerAway = 300, kLongestAway = 1000, kShortestAway = 100;   ///< Milliseconds without power
    static constexpr uint32_t kLong = 5000000;          ///< So late in a request there is no time any more to try one slower mode after the other
    static constexpr uint32_t kStoring = 5000;          ///< So long a card holds the line after a command to stop only if it stores
    static constexpr uint32_t kCommandLimit = 20000;    ///< of a command and its answer
    static constexpr uint32_t kHostLimit = 100000;      ///< of what the host does by itself
    static constexpr uint32_t kReadyLimit = 1000000;    ///< of a card that starts
    static constexpr uint32_t kBusyLimit = 500000;      ///< of a card that is busy after a command

    static constexpr uint32_t kRestartLimit = 1500000;  ///< of a card that has to start again, with up to kPowerAway of it without power
    static constexpr uint32_t kBringTakes = 500000;     ///< So much of it at least, beside the time without power
    static constexpr uint32_t kProofLimit = 100000;     ///< of a read that proves a mode; 512 KiB take 21 ms in the slowest of them
    static constexpr uint32_t kTuneLimit = 50000;       ///< of one block for tuning; there are at most kTuneBlocks,
    static constexpr uint32_t kTuningLimit = 200000;    ///< and after this none is asked for any more

    static constexpr uint32_t kTuneBlocks = 40;
    static constexpr uint32_t kProofCommands = 200;
    static constexpr uint32_t kLargest = kBufferSize / kBlockSize;
    static constexpr uint32_t kEnough = 128;            ///< Blocks of a good piece that give its request new time. Else it could be stretched without end by single ones
    static constexpr uint32_t kCompared = 64;           ///< Blocks that a proof compares with what was read slowly
    /// Failures on the lines count kFailure each, and a good piece takes 1 away. From kTooMany on the mode is too fast.
    static constexpr uint32_t kFailure = 1000, kTooMany = 3000;

    static constexpr uint32_t kLongestEntry = 32768;    ///< of the DMA's table
    static_assert((kSegments + kBufferSize / kLongestEntry) * 12 <= kTableSize);

    struct Command {
        uint8_t index;
        uint32_t kind;
        uint32_t argument;
        uint32_t blocks = 0;                            ///< For kBlocks: how many, and their size. 0: no data
        uint32_t limit = kBusyLimit;                    ///< For now(): how long the data may take
    };
    /// The part of a request that is under way
    struct Piece {
        uint32_t count = 0;
        bool writes = false, direct = false, mapped = false, started = false, runs = false, arrived = false, armed = false;
    };

    // The host
    bool resetHost();
    bool startHost();
    bool setClock(uint32_t hz);
    bool freeLines();
    void setSlot();
    void stopForGood();
    void hangs();
    void renewPower(uint32_t off);
    void backToHigh();
    uint32_t away();
    bool isAsLeft();
    void takePicture(uint32_t (&picture)[7]);
    bool putRight();
    Status question();
    void letGo();
    // The card
    Found attempt(uint32_t powerOff, bool storing, bool mayBeFast, bool low);
    bool goLow();
    void cyclePower(uint32_t off, bool storing);
    bool readSwitch(uint32_t argument, uint8_t (&answer)[64]);
    void take(const uint32_t (&identity)[4]);
    Status stored();
    Status settle();
    uint32_t readBack(Request &request, uint32_t count);
    bool goodBlocks(Request &request, uint32_t count);
    // The modes at 1.8 V
    static constexpr uint32_t function(Mode mode) { return mode == Mode::SDR104 ? 3 : mode == Mode::SDR50 ? 2 : mode == Mode::DDR50 ? 4 : mode == Mode::defaultSpeed ? 0 : 1; }
    static constexpr uint32_t hertz(Mode mode) { return mode == Mode::SDR104 ? 208000000 : mode == Mode::SDR50 ? 100000000 : mode == Mode::defaultSpeed ? 25000000 : 50000000; }
    uint32_t hostModes() const;
    uint32_t lowModes() const;
    /// 25 MHz at 3.3 V: there is no slower one to go to
    bool isSlowest() const { return _mode == Mode::defaultSpeed && !isLow(); }
    bool isLow() const { return _control2 & k18Volts; }
    bool isTuned(Mode mode) const { return mode == Mode::SDR104 || (mode == Mode::SDR50 && _capabilities[1] & kTuneSDR50); }
    bool bestLow(Mode &mode) const;
    void slowHost();
    bool fastHost(Mode mode);
    bool tune(bool anew);
    void slowMode();
    void look();
    void note(Mode mode, Step step);
    bool tuneIsDue();
    bool change(Mode mode);
    Status findReadable(uint64_t &expected);
    bool proves(uint64_t expected);
    uint64_t sum(uint32_t length);
    void nowIn(Mode mode);
    bool stepDown(Step why = Step::use);
    bool highSpeed(uint64_t expected);
    void noteUnnoted(uint32_t modes, Step step);
    void noteUse(Mode mode);
    void noteFastest(Step step);
    Status restart();
    Status bringBack();
    Status makeReady();
    // The card that fails
    bool wasOut();
    bool isEmpty();
    bool isNew();
    bool switchSays(bool empty);
    Status lose(Loss loss);
    void takeNoWrites();
    void wentWell(bool write);
    void failed(bool write, uint64_t time);
    // Commands
    Status send(const Command &command);
    Status command(const Command &command, uint32_t *answer = nullptr);
    Status application(const Command &command, uint32_t *answer = nullptr);
    Status now(const Command &command);
    Status judge(uint32_t status);
    Status say(uint32_t answer) { _said = answer; _heard = true; _lineFailed |= answer >> 23 & 1; return Status::cardError; }      // bit 23: a wrong checksum
    uint32_t ofCard() const { return _card.address << 16; }
    // The DMA's table
    void addToTable(uint64_t address, uint32_t length);
    void closeTable();
    bool useCallersMemory(Request &request, uint64_t offset, uint32_t length);
    void useBuffer(uint32_t length);
    // Time
    /// Never less than 0: a moment that was kept as `now() | 1` may be 1 us ahead of the next look at the clock.
    static uint64_t passed(uint64_t from, uint64_t to) { return to > from ? to - from : 0; }
    bool over(uint64_t time) const
    {
        const uint64_t down = __atomic_load_n(&_downBy, __ATOMIC_ACQUIRE);
        return time >= _until || time >= __atomic_load_n(&_end, __ATOMIC_ACQUIRE) || time >= down || (_hasty && down != ~0ull);
    }
    void pause(uint32_t milliseconds) { hardware.sleep(milliseconds); }
    void rest(uint64_t waited);
    /// For as long as it lives no wait lasts longer than `limit` from now
    struct Within {
        Host &host;
        const uint64_t before;
        Within(Host &host, uint32_t limit) : host(host), before(host._until)
        {
            const uint64_t until = host.hardware.now() + limit;
            if (until < before) { host._until = until; }
        }
        ~Within() { host._until = before; }
        Within(const Within &) = delete;
    };
    /// For as long as it lives, what goes on here is broken off at once when the machine is to sleep, since it can be done again afterwards
    struct Hasty {
        Host &host;
        explicit Hasty(Host &host) : host(host) { host._hasty = true; }
        ~Hasty() { host._hasty = false; }
        Hasty(const Hasty &) = delete;
    };
    template <class Done> bool await(uint32_t limit, Done done);
    template <class Done> bool awaitReset(Done done);

    Card _card;
    Range _writable;
    Piece _piece;
    uint64_t _reach = 0, _highest = 0;
    uint32_t _capabilities[2] = {};
    uint32_t _said = 0;
    bool _heard = false;                                ///< _said holds something
    uint32_t _control = 0, _control2 = 0, _hz = 0;      ///< What the host is set to, for the case that all of it has to be reset
    uint32_t _allowed = kAllModes, _ruledOut = 0;      ///< Modes, by the driver and by their failures since identify()
    uint32_t _functions = 0;                            ///< that the card has, as in its answer to CMD6
    Mode _mode = Mode::defaultSpeed;
    bool _fullSpeed = true;                             ///< The host runs as _mode asks. false: at 25 MHz, for a card at 1.8 V that has to be recovered
    uint32_t _failures = 0;                             ///< On the lines, as kFailure says
    bool _lineFailed = false;                           ///< in this try
    uint32_t _hostStatus = 0;                           ///< of its last error
    uint64_t _tunedAt = 0;
    bool _restart = false;                              ///< The card has to start again at 3.3 V
    bool _forgotten = false;                            ///< Its power was cut, and it is not found again yet
    uint32_t _restarts = 0;                             ///< that did not find it, one after the other
    bool _restartSlowly = false, _restartHigh = false;  ///< Not in high speed; not at 1.8 V: it was tried and did not work
    uint32_t _stepsDown = 0;
    GivenUp _givenUp[kGivenUps], _seen;                        ///< _seen: what is known of the try that goes on now
    uint32_t _givenUps = 0, _notes = 0;
    bool _looked = false;                               ///< _seen has the registers of its first failure
    uint32_t _ranClock = 0, _ranControl2 = 0, _ranState = 0;    ///< 2Ch, 3Ch and 24h when slowHost() last ended a fast mode. 0: not since _mode was chosen
    bool _skipsPattern = false;
    StepDown _lastStepDown;
    uint32_t _entries = 0;                              ///< In the table
    uint64_t _until = 0, _end = ~0ull;                  ///< Until when this call may wait, and until when any may
    bool _linesFree = false;                            ///< false: the host has to forget a command or a transfer first
    bool _hostLost = false;                             ///< The host was reset as a whole and is not set up again
    bool _settled = false;                              ///< The card is known to wait for a command
    bool _atEnd = false;                                ///< The last transfer went up to the card's last block
    // Times by Hardware::now(); 0 is none
    uint64_t _unanswered = 0;                           ///< of the first command or transfer since the card's last good answer
    uint64_t _silentSince = 0;                          ///< The same, once the card is known to be silent, until it is back
    uint64_t _transferAt = 0;                           ///< of the last read or write
    uint64_t _writeAt = 0;                              ///< of the last thing of a write that the card was sent, or of its last sign that it was still storing one
    uint32_t _stops = 0;                                ///< Commands to stop that it was sent since then
    bool _mayStore = false;                             ///< since then the card has not said that it is done
    bool _silent = false;                               ///< The last settle() did not reach the card
    bool _wasBusy = false;                              ///< It found the card storing
    bool _detects = false, _sawRemoval = false;         ///< The host's card detect saw the card that was found; it has seen it go
    bool _pinDetects = false, _pinSawRemoval = false;   ///< The same for the pin of the slot's switch, which remembers nothing by itself
    Loss _loss = Loss::none;
    bool _slept = false;                                ///< Since the last begin(). The time of a request that was under way does not count
    bool _left = false, _noWrites = false;
    uint32_t _refusals = 0;                             ///< Tries of this request that the card refused as write-protected
    bool _refused = false;                              ///< It has refused all tries of a request like that, and no write went well since
    uint64_t _lostTime[2] = {};                         ///< with reads and with writes that failed, since the last good one of the same kind
    enum { nothing, reads, writes } _stuck = nothing;   ///< What was too much once
    uint32_t _returns = 0, _lastSilence = 0;
    uint32_t _maximum = 0;                              ///< kMaximum50MHz as an earlier system left it,
    bool _maximumKnown = false;                         ///< at the very first identify()
    bool _linesLow = false;                             ///< The board's pin has the lines at 1.8 V, or whoever was here before may have left it so. Only changed with the pin
    bool _toldNothing = false;                          ///< The card has its power anew, and was told nothing since
    bool _powerWasCut = false;                          ///< since identify() began
    uint64_t _startTook = 0;                            ///< So long the card needed the last time from its power to its being ready. 0: that is not known
    bool _wentLow = false;                              ///< Since then the card was told to go to 1.8 V
    bool _pinsDrive = true;                             ///< The pins for the card's power and the lines' voltage are outputs
    uint64_t _cutBy = ~0ull;                            ///< When the power has to be back, by the end of the system
    Left _how;                                          ///< How leave() has left the card
    bool _dma = false;                                  ///< The host was given a transfer, and has neither ended it nor confirmed a reset since
    bool _dead = false;                                 ///< It did not come out of a reset. For good, also for identify()
    // The sleep
    uint64_t _downBy = ~0ull;                           ///< Until when any call may wait, since the machine is to sleep. ~0: it is not
    bool _hasty = false;                                ///< See Hasty
    bool _owed = false;                                 ///< The machine has slept, or is about to, and the card has not answered at its address since
    bool _hostSeen = false;                             ///< since then the host was found as it was left
    uint32_t _picture[7] = {};                          ///< What it showed then, by remember()
    bool _pictured = false;
    uint64_t _owedSince = 0;                            ///< The first time that it was asked; or since when it was silent, if that began before the sleep
    Request *_open = nullptr;                           ///< What awake() was told of, until ask() is through
    bool _putOff = false;                               ///< See isPutOff()
    Request *_kept = nullptr;                           ///< Its memory is still mapped, since the host has not confirmed that it is through with it
    bool _resetting = false;                            ///< The host was told to forget its transfer and had not done so when the machine went to sleep
    bool _insists = false;                              ///< It has to stop now, sleep or not
    bool _stale = false;                                ///< It was tuned before the sleep, and nobody knows how long that was
    bool _identified = false;
    bool _clean = false;                                ///< The last settle() heard every answer, and no error in any of them
    uint64_t _progressAt = 0;                           ///< When this request's last block got through. 0: none has
    uint32_t _most = kLargest;                          ///< Blocks of a piece, for this request
    uint64_t _size = 0, _place = 0;                     ///< The card's blocks; and where some can be read
    bool _readable = false;
    uint32_t _stopAnswer = 0;
    bool _stopSeen = false;
};

// MARK: Time

/// A pause that gets longer the longer one has waited: short waits spin, long ones sleep.
template <class Hardware> void Host<Hardware>::rest(uint64_t waited)
{
    if (waited < 100) {
        hardware.delay(1);
    } else if (waited < 1000) {
        hardware.delay(10);
    } else {
        pause(waited < 392000 ? 1 + uint32_t(waited) / 8000 : 50);
    }
}

/// Asks `done` until it is so, at least once. false: not within `limit`, or the time of the whole call is over.
template <class Hardware> template <class Done> bool Host<Hardware>::await(uint32_t limit, Done done)
{
    for (const uint64_t start = hardware.now();;) {
        if (done()) { return true; }
        const uint64_t time = hardware.now();
        if (time - start >= limit || over(time)) { return done(); }        // it may have been held up since it looked
        rest(time - start);
    }
}

/// The host's own reset. Neither the request's time nor the end of the system cuts this short: until it is over, the DMA may go on.
template <class Hardware> template <class Done> bool Host<Hardware>::awaitReset(Done done)
{
    for (const uint64_t start = hardware.now();;) {
        if (done()) { return true; }
        const uint64_t waited = hardware.now() - start;
        if (waited >= kHostLimit) { return done(); }            // this thread may have been held up since it looked
        rest(waited);
    }
}

template <class Hardware> uint32_t Host<Hardware>::patience() const
{
    const uint64_t time = const_cast<Hardware &>(hardware).now(), end = __atomic_load_n(&_end, __ATOMIC_ACQUIRE), down = __atomic_load_n(&_downBy, __ATOMIC_ACQUIRE);
    const uint64_t last = down < end ? down : end, until = _until < last ? _until : last;
    const uint64_t left = until > time ? (until - time) / 1000 : 0;
    return left < kTransferTimeout ? uint32_t(left) : kTransferTimeout;
}

// MARK: The host

/// Everything in the host back to its start. Its lines are without power and clock then.
template <class Hardware> bool Host<Hardware>::resetHost()
{
    _hostLost = true;
    _sawRemoval |= (hardware.read(kStatus) & kRemoved) != 0;        // the reset forgets it
    hardware.write(kClock, (hardware.read(kClock) & 0x00ffffff) | kResetAll);
    if (!awaitReset([this] { return !(hardware.read(kClock) & kResetAll); })) {
        if (_dma) {
            stopForGood();
        } else if (_identified) {                               // it moves nothing, so the card keeps its power
            hardware.write(kClock, hardware.read(kClock) & 0x00ffffff & ~kCardClock);
            hangs();
        }
        return false;
    }
    _dma = false;
    setSlot();
    hardware.write(kSignalEnable, 0);
    hardware.write(kControl2, 0);
    hardware.write(kStatusEnable, kStatuses | kRemoved);
    return true;
}

/// What this host needs beside the standard's registers. After each reset, since a sleep may have taken it away.
template <class Hardware> void Host<Hardware>::setSlot()
{
    hardware.write(kPinSelect, (hardware.read(kPinSelect) & ~3u) | 2);
    if (hostModes() & _allowed) { hardware.write(kMaximum50MHz, (hardware.read(kMaximum50MHz) & ~1u) | 1u << 31); }     // no, it is to go faster
}

/// The card's power off for `off` milliseconds, and on again. Between them the lines go to 3.3 V, whatever they had: the only place that does it, and the only one that cuts.
template <class Hardware> void Host<Hardware>::renewPower(uint32_t off)
{
    hardware.changePins(kPowerPin, 0);
    pause(off);
    hardware.changePins(k18VoltsPin, 0);
    _linesLow = false;
    hardware.changePins(0, kPowerPin);
    _toldNothing = true;
    _mayStore = false;
}

/// For how long the card's power goes away when nobody looks afterwards whether that was enough: kPowerAway, or less if the time is up before, but never less than kShortestAway.
template <class Hardware> uint32_t Host<Hardware>::away()
{
    const uint64_t left = passed(hardware.now() + kCutTakes - kShortestAway * 1000, _cutBy) / 1000;
    return left >= kPowerAway ? kPowerAway : left > kShortestAway ? uint32_t(left) : kShortestAway;
}

/// The lines back to 3.3 V, whatever the host still does: without a clock, by the card's power, and that by the pins alone. The caller knows that the card stores nothing.
template <class Hardware> void Host<Hardware>::backToHigh()
{
    hardware.write(kClock, hardware.read(kClock) & 0x00ffffff & ~kCardClock);
    renewPower(away());
    _control2 = 0;
}

/// Nothing is begun on this host any more.
template <class Hardware> void Host<Hardware>::hangs()
{
    _dead = true;
    _loss = Loss::hostHangs;
    _card = {};
    _writable = {};
    _settled = _linesFree = _owed = false;
    _silentSince = _owedSince = 0;
}

/// The host does not come out of its reset amid a transfer, so nobody can say that its DMA is over. Then the data have to stay away: the host's DMA is switched off as far as it
/// still takes writes, its table says nothing any more, and the card loses its clock and its power, also if it is storing. The time without power is long enough for what the
/// host had already taken. Then the card has its power again, at 3.3 V and without a clock, for whoever comes next.
template <class Hardware> void Host<Hardware>::stopForGood()
{
    hardware.write(kSignalEnable, 0);
    hardware.write(kClock, hardware.read(kClock) & 0x00ffffff & ~(kCardClock | kInternalClock));
    hardware.write(kControl, 0);
    __builtin_memset(hardware.buffer() + kBufferSize, 0, kTableSize);
    hardware.flush(kBufferSize, kTableSize);
    backToHigh();
    hangs();
}

/// Voltage, lines and clock as they were chosen, after resetHost()
template <class Hardware> bool Host<Hardware>::startHost()
{
    hardware.write(kControl, _control & ~kPowerOn);
    hardware.write(kControl, _control);
    if (isLow()) {
        slowMode();
        hardware.write(kControl2, _control2);
        _hz = 25000000;             // it is not tuned any more
        _fullSpeed = false;
    }
    if (!setClock(_hz)) { return false; }
    _hostLost = false;
    _linesFree = true;
    return true;
}

/// The fastest clock that is not above `hz`
template <class Hardware> bool Host<Hardware>::setClock(uint32_t hz)
{
    const uint32_t mhz = _capabilities[0] >> 8 & 0xff, base = (mhz ? mhz : 200) * 1000000;
    const uint32_t n = hz >= base ? 0 : (base + 2 * hz - 1) / (2 * hz);     // the card gets base / 2n
    const uint32_t clock = kLongestTimeout | (n & 0xff) << 8 | (n >> 8 & 3) << 6 | kInternalClock;

    _hz = hz;
    hardware.write(kClock, hardware.read(kClock) & 0x00ffffff & ~kCardClock);
    hardware.write(kClock, clock);
    auto stable = [this] { return (hardware.read(kClock) & kClockStable) != 0; };
    // Around a sleep nothing cuts this short: a host that is left without a clock could not ask the card anything afterwards.
    if (!(!_owed && await(kHostLimit, stable)) && !((_owed || goesDown()) && awaitReset(stable))) { return false; }
    hardware.write(kClock, clock | kCardClock);
    _card.megahertz = base / 1000000 / (n ? 2 * n : 1);
    return true;
}

/// What a host that was without power does not show any more. Some bits are left out: those of a reset that may be under way, whether the clock is stable, and what the host may take back
/// by itself when it believes that the slot is empty, which is the card's power and the clock.
template <class Hardware> void Host<Hardware>::takePicture(uint32_t (&picture)[7])
{
    uint32_t levels = 0, inputs = 0;
    if constexpr (requires { hardware.readPins(levels, inputs); }) { hardware.readPins(levels, inputs); }
    const uint32_t now[] = { hardware.read(kControl) & 0xffff & ~kPowerOn, hardware.read(kClock) & 0x000fffff & ~(kInternalClock | kClockStable | kCardClock), hardware.read(kStatusEnable),
        hardware.read(kControl2) & (k18Volts | 7 << 16), hardware.read(kPinSelect) & 3, hardware.read(kMaximum50MHz) & (1u << 31 | 1), levels & (kPowerPin | k18VoltsPin) };
    for (uint32_t i = 0; i < 7; i++) { picture[i] = now[i]; }
}

template <class Hardware> void Host<Hardware>::remember()
{
    if (_loss != Loss::none || _left || _owed || !_card.sectors) { return; }
    takePicture(_picture);
    _pictured = true;
}

/// Whether the host shows what it showed when it was left. That may be something else than what was written to it.
template <class Hardware> bool Host<Hardware>::isAsLeft()
{
    if (_hostLost || !_pictured) { return false; }              // it was reset as a whole and not set up again, so there is nothing to tell it by
    uint32_t now[7];
    takePicture(now);
    bool same = true;
    for (uint32_t i = 0; i < 7; i++) { same &= now[i] == _picture[i]; }
    return same;
}

/// Gives the card its clock again, and the host's bit for its power, if the host has taken them back since it saw no card for a moment. false: its clock does not become stable.
template <class Hardware> bool Host<Hardware>::putRight()
{
    constexpr uint32_t runs = kInternalClock | kClockStable | kCardClock;
    if (hardware.read(kStatus) & kRemoved) {                    // some say that the slot is empty for as long as they remember a removal, and take back what they are given
        _sawRemoval = true;
        hardware.write(kStatus, kRemoved);
    }
    if (!(hardware.read(kControl) & kPowerOn)) { hardware.write(kControl, _control); }
    return (hardware.read(kClock) & runs) == runs || setClock(_hz);
}

/// The memory of a piece that was put off, once the host is through with it
template <class Hardware> void Host<Hardware>::letGo()
{
    if (_kept) { hardware.unmap(*_kept); }
    _kept = nullptr;
}

template <class Hardware> void Host<Hardware>::drop()
{
    _insists = true;
    if (_dma || _resetting || _kept) {
        freeLines();                                            // afterwards it has confirmed that, or it is stopForGood()'s
        if (_mayStore) { _writeAt = hardware.now() | 1; }       // until now it may have sent more of a write
    }
    _insists = false;
    letGo();
    _putOff = false;
}

/// Makes the host forget its command and its transfer, DMA included. false: it does not.
template <class Hardware> bool Host<Hardware>::freeLines()
{
    if (_dead) { return false; }
    look();
    if (!_hostLost) {
        hardware.write(kClock, (hardware.read(kClock) & 0x00ffffff) | kResetLines);
        _linesFree = awaitReset([this] { return !(hardware.read(kClock) & kResetLines); });
        if (_linesFree) {
            _dma = _resetting = false;
            return true;
        }
        // What is left would take the card's power if it did not work either. There is time for that after the sleep, and perhaps no need.
        if (goesDown() && !_insists) {
            _resetting = true;
            return false;
        }
    }
    _linesFree = _resetting = false;
    return resetHost() && startHost();
}

// MARK: Commands

/// The command and its answer. Not the data, nor the end of busy.
template <class Hardware> Status Host<Hardware>::send(const Command &command)
{
    if (!_linesFree && !freeLines()) { return Status::busy; }
    const bool usesData = command.blocks || command.kind == kR1Busy;
    if (!await(kHostLimit, [this, usesData] { return !(hardware.read(kPresent) & (usesData ? 3 : 1)); })) { return Status::busy; }

    // The only place from which a write gets to the card. These are the numbers that it gets.
    if (command.index == 25 && _owed) { return Status::refused; }               // nobody knows yet whose card that is
    if (command.index == 25 && !_writable.has(command.argument, command.blocks >> 16)) { return Status::refused; }

    hardware.write(kStatus, kStatuses);
    if (command.blocks) {
        const uint64_t table = hardware.address() + kBufferSize;
        hardware.write(kTable, uint32_t(table));
        hardware.write(kTable + 4, uint32_t(table >> 32));
        hardware.write(kBlocks, command.blocks);
    }
    hardware.write(kArgument, command.argument);
    _dma |= command.blocks != 0;
    const uint64_t time = hardware.now() | 1;
    if (command.index == 25) {
        _mayStore = true;
        _writeAt = time;
        _stops = 0;
    }
    _toldNothing = false;
    hardware.write(kCommand, uint32_t(command.index) << 24 | command.kind);    // this starts it
    if (command.blocks) { _transferAt = time; }

    uint32_t status = 0;
    if (!await(kCommandLimit, [this, &status] { return ((status = hardware.read(kStatus)) & (kCommandDone | kErrors)) != 0; })) {
        _lineFailed = true;
        _hostStatus = 0;
        _unanswered = _unanswered ? _unanswered : time;
        return Status::timeout;
    }
    if (status & kErrors) {
        _lineFailed |= (status & kLineErrors) != 0;
        _hostStatus = status;
        _unanswered = _unanswered ? _unanswered : time;
        return (status & kErrors) == kNoAnswer ? Status::noResponse : Status::error;
    }
    if (command.kind != kNone) { _unanswered = 0; }
    return Status::ok;
}

/// A command without data, to the end of busy. The host is ready for the next one, whatever comes out.
template <class Hardware> Status Host<Hardware>::command(const Command &command, uint32_t *answer)
{
    Status result = send(command);
    if (result == Status::ok && answer) { *answer = hardware.read(kAnswer); }
    if (result == Status::ok && command.kind == kR1Busy) {
        uint32_t status = 0;
        const bool ends = await(kBusyLimit, [this, &status] { return ((status = hardware.read(kStatus)) & (kTransferDone | kErrors)) != 0; });
        result = ends ? judge(status) : Status::busy;       // it has answered
    }
    if (result != Status::ok) {
        if (!_looked) {
            _seen.command = command.index;
            _seen.result = result;
        }
        freeLines();
    }
    return result;
}

/// A command that the card only understands after CMD55
template <class Hardware> Status Host<Hardware>::application(const Command &next, uint32_t *answer)
{
    uint32_t said = 0;
    const Status result = command({ 55, kR1, ofCard() }, &said);
    if (result != Status::ok) { return result; }
    // Without this the card would take the next one for another command of the same number.
    return said & kApplication ? command(next, answer) : Status::cardError;
}

/// What became of a transfer. The host may say that it took too long and that it is done: then it was done.
template <class Hardware> Status Host<Hardware>::judge(uint32_t status)
{
    if (status & kErrors) {
        _lineFailed |= (status & kLineErrors) != 0;
        _hostStatus = status;
        _linesFree = false;         // before the next command, also if the transfer counts as good
    }
    const uint32_t errors = status & kErrors & ~(status & kTransferDone ? kDataTimeout : 0);
    return errors ? Status::error : status & kTransferDone ? Status::ok : Status::timeout;
}

/// A command whose data go to the start of the buffer, waited for here. Only for identify().
template <class Hardware> Status Host<Hardware>::now(const Command &command)
{
    const uint32_t length = (command.blocks >> 16) * (command.blocks & 0xfff);
    useBuffer(length);
    uint32_t status = 0;
    Status result = send(command);
    if (result == Status::ok) {
        const uint32_t answer = hardware.read(kAnswer);
        const bool ends = await(command.limit, [this, &status] { return ((status = hardware.read(kStatus)) & (kTransferDone | kErrors)) != 0; });
        _lineFailed |= !ends;
        result = !ends ? Status::timeout : judge(status);
        if (result == Status::ok) {
            _dma = false;
            const bool atEnd = uint64_t(command.argument) + (command.blocks >> 16) == _size;               // there a card may say that it would have gone on past its end
            const uint32_t stop = command.kind & kStops ? hardware.read(kAnswerToStop) & ~(atEnd ? kOutOfRange : 0) : 0;
            if (answer & kCardErrors & ~kOfTheOneBefore) { result = say(answer); } else if (stop & kCardErrors) { result = say(stop); }
            if (result == Status::ok && command.kind & kStops && !_stopSeen) {
                _stopSeen = true;
                _stopAnswer = stop;
            }
        }
    }
    if (result != Status::ok && !_looked) {
        _seen.command = command.index;
        _seen.result = result;
    }
    if (result != Status::ok && result != Status::cardError) { freeLines(); }
    hardware.flush(0, length);
    return result;
}

// MARK: The DMA's table

template <class Hardware> void Host<Hardware>::addToTable(uint64_t address, uint32_t length)
{
    const uint32_t words = _capabilities[0] & kCan64Bits ? 3 : 2;
    while (length) {
        const uint32_t part = length < kLongestEntry ? length : kLongestEntry;
        const uint32_t entry[3] = { part << 16 | 0x21, uint32_t(address), uint32_t(address >> 32) };  // valid, and to be moved
        __builtin_memcpy(hardware.buffer() + kBufferSize + _entries++ * words * 4, entry, words * 4);
        address += part;
        length -= part;
    }
}

template <class Hardware> void Host<Hardware>::closeTable()
{
    const uint32_t size = _capabilities[0] & kCan64Bits ? 12 : 8;
    hardware.buffer()[kBufferSize + (_entries - 1) * size] |= 2;                // the last one
    hardware.flush(kBufferSize, _entries * size);
}

/// Has the DMA go straight to the caller's memory, if that is safe.
template <class Hardware> bool Host<Hardware>::useCallersMemory(Request &request, uint64_t offset, uint32_t length)
{
    Segment segments[kSegments];
    const uint32_t count = hardware.map(request, offset, length, segments, kSegments);
    if (count == 0) { return false; }

    bool good = count <= kSegments;
    uint64_t total = 0, highest = 0;
    for (uint32_t i = 0; good && i < count; i++) {
        const uint64_t from = segments[i].address, to = from + segments[i].length;
        // A line of the cache that is only in part the caller's would be written back over its neighbour's data, or over ours.
        good = to > from && (from | to) % kCacheLine == 0 && to <= _reach;
        total += segments[i].length;
        highest = to > highest ? to : highest;
    }
    if (!good || total != length) {
        hardware.unmap(request);
        return false;
    }
    _highest = highest > _highest ? highest : _highest;
    _entries = 0;
    for (uint32_t i = 0; i < count; i++) { addToTable(segments[i].address, segments[i].length); }
    closeTable();
    return true;
}

template <class Hardware> void Host<Hardware>::useBuffer(uint32_t length)
{
    hardware.flush(0, length);      // also before a read, or a line that the processor changed is written over the card's data later
    _entries = 0;
    addToTable(hardware.address(), length);
    closeTable();
}

// MARK: The card

template <class Hardware> Found Host<Hardware>::identify()
{
    if (_dead) { return Found::hostDoesNotReset; }
    const Hasty hasty(*this);
    // Of a card that was given up after a sleep nobody knows whether it was out. If not, it may still be storing a write of ours, and its power goes below.
    _until = ~0ull;
    for (const uint64_t done = _writeAt + kStoreLimit; _mayStore && (_loss == Loss::outAsleep || _loss == Loss::powerGone) && hardware.now() < done; pause(50)) {
        if (over(hardware.now())) { return Found::noCard; }
    }
    _writable = {};
    _piece = {};
    _atEnd = _heard = false;
    _said = 0;
    _ruledOut = _failures = _stepsDown = 0;
    _lastStepDown = {};
    _restart = _restartSlowly = _restartHigh = _forgotten = _mayStore = _silent = _sawRemoval = _detects = _pinDetects = _pinSawRemoval = _left = _noWrites = _refused = _slept = _readable = _identified = _stopSeen = false;
    _powerWasCut = _wentLow = _skipsPattern = false;
    _givenUps = _notes = 0;
    _cutBy = ~0ull;
    _place = 0;
    _restarts = _refusals = _returns = _lastSilence = 0;
    _loss = Loss::none;
    _unanswered = _silentSince = _writeAt = _lostTime[0] = _lostTime[1] = 0;
    _stuck = nothing;
    _owed = _putOff = _insists = _stale = _pictured = false;
    _open = nullptr;
    _owedSince = 0;
    _until = hardware.now() + kIdentifyLimit;
    hardware.write(kSignalEnable, 0);
    _capabilities[0] = hardware.read(kCapabilities);
    _capabilities[1] = hardware.read(kCapabilities + 4);
    _pinsDrive = true;
    uint32_t levels = 0, inputs = 0;
    if constexpr (requires { hardware.readPins(levels, inputs); }) {        // a Hardware without this call has no pins to doubt
        hardware.readPins(levels, inputs);
        _pinsDrive = !(inputs & (kPowerPin | k18VoltsPin));
    }
    if (!_maximumKnown) {
        _maximum = hardware.read(kMaximum50MHz);
        _maximumKnown = true;
    }
    setSlot();
    _linesLow = true;               // nobody knows, before the first cut of the power

    Found found = Found::noCard;
    // Two rounds that may go to 1.8 V if there is a reason to, and more for as long as each finds out that one more mode does not work; then those at 3.3 V. A card that works at
    // 3.3 V must not get lost for the sake of a faster mode: so after the first one, each round at 1.8 V needs time for two whole ones at 3.3 V behind it, by what this card has
    // needed so far; the first one leaves at least the time for one. And the last round for which there is time goes without high speed.
    const uint64_t lowEnd = _until - kRoundLimit;
    _startTook = 0;
    uint64_t beside = 0;            // what the last round took beside the time without power
    auto atHigh = [this, &beside](uint32_t off) { return off * 1000 + (_startTook ? _startTook + kRoundTakes : beside); };
    uint32_t slowRounds = 0, off = 100, ruledOut = 0;
    bool learns = true;
    for (uint32_t round = 0; slowRounds < 3; round++) {
        const uint64_t begun = hardware.now();
        const bool wanted = (round < 2 || learns) && lowModes(), low = wanted && (round == 0
            || (begun + off * 1000 + beside + atHigh(kPowerAway) + atHigh(100) <= _until && begun + off * 1000 + _startTook + kRoundTakes < lowEnd));
        if (wanted && !low) { noteUnnoted(lowModes(), Step::noTime); }
        const bool lasts = begun + atHigh(off) + atHigh(100) > _until;       // no other one fits behind it
        {
            const Within within(*this, low ? uint32_t(lowEnd - begun) : kIdentifyLimit);
            found = attempt(off, round == 0, slowRounds < 2 && (round == 0 || !lasts), low);
        }
        if (found == Found::card) {
            // The card detect only counts from now on if it sees the card that is there.
            _detects = (hardware.read(kPresent) & (kStable | kInserted)) == (kStable | kInserted);
            _pinDetects = switchSays(false);
            _restartHigh = !isLow();
            _identified = true;
            return found;
        }
        beside = passed(begun + off * 1000, hardware.now());
        learns = low && _ruledOut != ruledOut;
        ruledOut = _ruledOut;
        if (!low && found != Found::noCard) { slowRounds++; }       // one that did not even answer says nothing against high speed; for those the time is the end
        _card = {};
        if (_dead || goesDown()) { break; }
        // No answer is an empty slot, but not from a card that went to 1.8 V before, nor if the host says that a card is there: one that an earlier system has left at 1.8 V.
        // Then its power was not away for long enough. A host that never says so changes nothing.
        const bool stuck = found == Found::noCard && (_wentLow || (hardware.read(kPresent) & (kStable | kInserted)) == (kStable | kInserted));
        // A round at 1.8 V whose time was over says nothing of a card at 3.3 V, whatever it was waiting for.
        const bool cutShort = low && hardware.now() >= lowEnd && (found == Found::notReady || found == Found::noClock);
        const bool mayHelp = found == Found::noCard ? round == 0 || stuck : found == Found::noOperatingConditions || found == Found::stopsAnswering || cutShort;
        if (!mayHelp || (!low && over(hardware.now() + atHigh(100)))) { break; }
        // A card that is still at 1.8 V only comes back if its power was really gone; so the second time takes longer, and the next ones as long as there is time for.
        const uint64_t spare = passed(hardware.now() + kRoundLimit, _until) / 1000;
        // One that has answered at 3.3 V is not at 1.8 V.
        off = !low && found != Found::noCard ? 100 : !stuck || round == 0 ? kPowerAway : spare < kLongestAway - kPowerAway ? uint32_t(kPowerAway + spare) : kLongestAway;
    }
    // There is no card for us, but it must not stay at 1.8 V: whoever comes next speaks to it at 3.3.
    if (_linesLow) {
        if (!_powerWasCut) { pause(100); }                      // the write of an earlier system, as in cyclePower()
        backToHigh();
    }
    return found;
}

/// The card starts anew, at 3.3 V. Except in identify() the caller knows that the card stores nothing.
template <class Hardware> void Host<Hardware>::cyclePower(uint32_t off, bool storing)
{
    _powerWasCut = true;
    if (storing) { pause(100); }    // whoever was here before may have left the card storing a write
    _forgotten = true;
    _mayStore = false;
    renewPower(off);
    for (uint32_t i = 0; i < 5; i++) {
        hardware.write(kControl, _control & ~kPowerOn);
        hardware.write(kControl, _control);
        pause(i ? 10 : 40);
        if (hardware.read(kControl) & kPowerOn) { break; }      // the host takes it back while it sees no card
    }
    hardware.write(kStatus, kRemoved);      // what the reset of the host itself may have looked like
    _sawRemoval = false;
}

template <class Hardware> Found Host<Hardware>::attempt(uint32_t powerOff, bool storing, bool mayBeFast, bool low)
{
    _card = {};
    _settled = false;
    _control2 = 0;
    _mode = Mode::defaultSpeed;
    _fullSpeed = true;
    if (!resetHost()) { return Found::hostDoesNotReset; }
    _reach = !(_capabilities[0] & kCanTable) ? 0 : _capabilities[0] & kCan64Bits ? ~0ull : 1ull << 32;
    if (hardware.address() + kBufferSize + kTableSize > _reach) { return Found::noDMA; }

    _control = kVoltage33 | kPowerOn | (_capabilities[0] & kCan64Bits ? kLongTable : kShortTable);
    cyclePower(powerOff, storing);
    if (!setClock(400000)) { return Found::noClock; }
    _hostLost = false;
    _linesFree = true;
    pause(2);                       // the card wants 1 ms and 74 clocks before its first command

    // Is there a card, and one of SD 2.0 or later? It repeats the voltage and the pattern.
    uint32_t answer = 0;
    Status result = Status::noResponse;
    for (uint32_t i = 0; i < 3 && result != Status::ok; i++) {
        command({ 0, kNone, 0 });
        result = command({ 8, kR1, 0x1aa }, &answer);
        if (result == Status::ok && (answer & 0xfff) != 0x1aa) { result = Status::error; }
    }
    if (result != Status::ok) { return Found::noCard; }

    // 3.2 to 3.4 V; and we know cards of high capacity. Whether it also can do 1.8 V is only asked if there is a use for it.
    uint32_t misses = 0;
    const uint64_t begun = hardware.now();
    for (uint32_t waited = 0;; waited += 5000) {
        result = application({ 41, kR3, 1u << 30 | (low ? kCanLow : 0) | 3u << 20 }, &answer);
        if (result != Status::ok) {
            if (++misses == 3) { return Found::noOperatingConditions; }
        } else {
            misses = 0;
            if (answer >> 31) { break; }
        }
        if (waited >= kReadyLimit || over(hardware.now())) { return Found::notReady; }
        pause(5);
    }
    if (!(answer & 1u << 30)) { return Found::notReady; }
    const uint32_t conditions = answer;
    _startTook = passed(begun, hardware.now()) | 1;
    if (low) {
        _looked = false;
        _seen = {};
        if (!(conditions & kCanLow)) {
            noteFastest(Step::voltage);
            low = false;
        } else if (!goLow()) {
            noteFastest(Step::voltage);
            return Found::stopsAnswering;
        }
        _seen = {};
        _looked = false;
    }
    // From here on the card has to answer. If it does not at 1.8 V, that is the end of the fastest mode for which it was brought there.
    auto silent = [this, low] {
        if (low) { noteFastest(Step::start); }
        return Found::stopsAnswering;
    };

    uint32_t identity[4], data[4];
    if ((_seen.result = command({ 2, kR2, 0 })) != Status::ok) { return silent(); }
    for (uint32_t i = 0; i < 4; i++) { identity[i] = hardware.read(kAnswer + i * 4); }
    for (uint32_t i = 0; i < 3 && _card.address == 0; i++) {                    // 0 would address no card
        if ((_seen.result = command({ 3, kR1, 0 }, &answer)) != Status::ok) { return silent(); }
        _card.address = answer >> 16;
    }
    if (_card.address == 0) {
        _seen.command = 3;
        return silent();
    }
    if ((_seen.result = command({ 9, kR2, ofCard() })) != Status::ok) { return silent(); }
    for (uint32_t i = 0; i < 4; i++) { data[i] = hardware.read(kAnswer + i * 4); }
    // The host leaves out the checksum: bit n of the card's register is bit n - 8 here.
    if ((data[3] >> 22 & 3) != 1) { return Found::notReady; }                   // not the layout of a high capacity card
    const bool isProtected = data[0] >> 4 & 3;                                  // for now, or for good
    const bool switches = data[2] >> 22 & 1;                                    // it knows CMD6
    const uint64_t sectors = (uint64_t(data[1] >> 8 & 0x3fffff) + 1) * 1024;

    if ((_seen.result = command({ 7, kR1Busy, ofCard() }, &answer)) != Status::ok) { return silent(); }
    if (answer & kLocked) { return Found::notReady; }
    auto complains = [this, &answer](uint8_t command) {
        if (!(answer & kCardErrors & ~kOfTheOneBefore)) { return false; }
        _seen.command = command;
        _seen.result = Status::cardError;
        return true;
    };
    if (complains(7) || !setClock(25000000)) { return silent(); }
    if ((_seen.result = application({ 6, kR1, 2 }, &answer)) != Status::ok || complains(6)) { return silent(); }
    _control |= kFourLines;
    hardware.write(kControl, _control);

    // Some blocks that can be read. Without them no mode can prove itself, and the card stays at 25 MHz.
    _size = sectors;
    uint64_t expected = 0;
    const Status slowly = findReadable(expected);
    _readable = slowly == Status::ok;
    if (!_readable && (low || (mayBeFast && slowly != Status::cardError))) {
        _seen.result = slowly;
        if (low) { noteFastest(Step::before); }
        return Found::stopsAnswering;
    }

    if (low) {
        uint8_t said[64];
        if (!switches || !readSwitch(0x00fffff1, said)) { return silent(); }
        _functions = said[13];
        Mode mode;
        for (bool first = true;; first = false) {
            // SDR25 is no faster than high speed at 3.3 V, and that is what comes after DDR50. It is only for the case that high speed is held back.
            const bool any = bestLow(mode) && (mode != Mode::SDR25 || !(_allowed & only(Mode::highSpeed)));
            constexpr Mode order[] = { Mode::SDR104, Mode::SDR50, Mode::DDR50 };
            for (Mode each : order) {                                           // those that are passed over since the card does not have them
                if (any && each == mode) { break; }
                if (!(hostModes() & _allowed & ~_ruledOut & only(each)) || _functions >> function(each) & 1) { continue; }
                _seen = {};
                _seen.has = said[13];
                _looked = false;
                note(each, Step::offered);
            }
            if (!any) { return Found::stopsAnswering; }                         // then 3.3 V
            if (change(mode)) { break; }
            // Not this mode's fault: the one before has left card or host in a state in which even 25 MHz does not work. It gets a start of its own.
            if (_seen.step == Step::before && !first) { return Found::stopsAnswering; }
            note(mode, _seen.step);
            _ruledOut |= only(mode);
            slowHost();
            if (settle() != Status::ok) { return Found::stopsAnswering; }
        }
    } else if (_readable && mayBeFast && switches && _capabilities[0] & kCanHighSpeed && _allowed & ~_ruledOut & only(Mode::highSpeed)) {
        // Once may be chance; and a card that can still be spoken to after a failed proof needs no new start for the second try, nor for going on without high speed.
        for (uint32_t i = 0; i < 2 && !highSpeed(expected); i++) {
            const GivenUp first = _seen;
            const bool looked = _looked;
            if (_seen.step == Step::offered || (_seen.step == Step::answer && _seen.chosen != 0xff)) {      // it says so itself
                note(Mode::highSpeed, _seen.step);
                break;
            }
            uint8_t said[64];
            _control &= ~kHighSpeed;
            hardware.write(kClock, hardware.read(kClock) & 0x00ffffff & ~kCardClock);
            hardware.write(kControl, _control);
            const bool back = setClock(25000000) && settle() == Status::ok && readSwitch(0x80fffff0, said) && (said[16] & 15) == 0;
            _seen = first;
            _looked = looked;
            if (i || !back) { note(Mode::highSpeed, _seen.step); }
            if (!back) { return Found::stopsAnswering; }
            hardware.delay(10);
        }
    }

    if (settle() != Status::ok) { return Found::stopsAnswering; }
    if (!low && _mode != Mode::highSpeed) { nowIn(Mode::defaultSpeed); }
    _card.sectors = sectors;
    _card.operatingConditions = conditions;
    _card.writeProtected = isProtected;
    if (isProtected) { takeNoWrites(); }
    take(identity);
    _forgotten = false;
    return Found::card;
}

/// Brings a card at 3.3 V and 25 MHz to high speed and lets it prove itself. false: _seen says why, and nobody knows how the card runs now.
template <class Hardware> bool Host<Hardware>::highSpeed(uint64_t expected)
{
    uint8_t said[64];
    _seen = {};
    _seen.step = Step::answer;
    _looked = false;
    if (!readSwitch(0x00fffff1, said)) { return false; }                        // only asks
    _seen.has = said[13];
    if (!(said[13] & 2)) {
        _seen.step = Step::offered;
        return false;
    }
    _seen.chosen = said[16] & 15;
    if (_seen.chosen != 1) { return false; }
    _seen.chosen = 0xff;
    if (!readSwitch(0x80fffff1, said)) { return false; }
    _seen.chosen = said[16] & 15;
    if (_seen.chosen != 1) { return false; }
    hardware.delay(10);                                                         // the card takes 8 clocks to change
    if (!fastHost(Mode::highSpeed) || !proves(expected)) { return false; }
    nowIn(Mode::highSpeed);
    return true;
}

/// Asks the card for another speed, or whether it has one.
template <class Hardware> bool Host<Hardware>::readSwitch(uint32_t argument, uint8_t (&answer)[64])
{
    if (now({ 6, kR1 | kData | kByTable | kReads, argument, 1u << 16 | sizeof(answer) }) != Status::ok) { return false; }
    __builtin_memcpy(answer, hardware.buffer(), sizeof(answer));
    return true;
}

template <class Hardware> void Host<Hardware>::take(const uint32_t (&identity)[4])
{
    for (uint32_t i = 0; i < 15; i++) { _card.identity[i] = uint8_t(identity[(14 - i) / 4] >> (14 - i) % 4 * 8); }
    for (uint32_t i = 0; i < 5; i++) { _card.product[i] = char(_card.identity[3 + i]); }
    _card.revision = _card.identity[8];
}

/// Asks the card whether it has stored what it was sent, for as long as the request has time: a card that takes long is not broken, and what it has stored is not sent
/// again. Each error is only said once; so if one of the answers gets lost, the write does not count.
template <class Hardware> Status Host<Hardware>::stored()
{
    for (const uint64_t start = hardware.now();;) {
        uint32_t answer = 0;
        const Status result = command({ 13, kR1, ofCard() }, &answer);
        if (result != Status::ok) { return result; }
        if (answer & kCardErrors & ~(_atEnd ? kOutOfRange : 0)) { return say(answer); }
        if (state(answer) == transfer && answer & kReady) {
            _mayStore = false;
            return Status::ok;
        }
        if (state(answer) != transfer && state(answer) != programming) { return say(answer); }
        const uint64_t time = hardware.now();
        _writeAt = time | 1;
        if (over(time)) { return Status::timeout; }
        rest(time - start);
    }
}

/// After a failure: gets the card to where it waits for the next command. What it says of errors here belongs to the try that is lost anyway.
/// busy: it answers, but the time is over. Anything else but ok: it was not to be reached, and _silent says so.
template <class Hardware> Status Host<Hardware>::settle()
{
    _settled = _silent = _wasBusy = false;
    _clean = true;
    uint32_t misses = 0;
    for (const uint64_t start = hardware.now();;) {
        uint32_t answer = 0;
        Status result = command({ 13, kR1, ofCard() }, &answer);
        if (result == Status::ok) {
            _clean &= !(answer & kCardErrors & ~(_atEnd ? kOutOfRange : 0));
            _pinSawRemoval = false;                                             // it knows its address, so it was never out: only a contact that bounced
            if (state(answer) == transfer && answer & kReady) {
                _settled = true;
                _mayStore = false;
                return result;
            }
            if (state(answer) == sending || state(answer) == receiving) {
                uint32_t stopped = 0;
                const uint64_t told = hardware.now();
                result = command({ 12, kR1Busy, 0 }, &stopped);
                const bool held = result == Status::busy || (result == Status::ok && hardware.now() - told >= kStoring);    // it has answered, and while it holds the line it stores
                _wasBusy |= held;
                _clean &= !(stopped & kCardErrors & ~(_atEnd ? kOutOfRange : 0));
                // The command to stop belongs to the write; but a card that is told so again and again and does not obey stores nothing new by that.
                if (_mayStore && (held || _stops++ < 4)) { _writeAt = hardware.now() | 1; }
            } else if (state(answer) == standby || state(answer) == disconnected) {
                result = command({ 7, kR1Busy, ofCard() });
            } else if (state(answer) < standby) {
                _silent = true;
                return Status::noResponse;                                      // it has forgotten who it is
            } else {
                _wasBusy = true;
                _writeAt = hardware.now() | 1;
            }
            if (result == Status::busy && !_hostLost) { result = Status::ok; }  // the next answer says what it does
        }
        _clean &= result == Status::ok;
        if (result != Status::ok && (++misses == 4 || _hostLost || _resetting)) {
            _silent = !_hostLost && !_resetting;                                               // a host that hangs says nothing of the card
            return result;
        }
        const uint64_t time = hardware.now();
        if (over(time)) { return Status::busy; }
        rest(time - start);
    }
}

// MARK: A card that fails

/// Whether the pin of the slot's switch is an input and now says `empty`
template <class Hardware> bool Host<Hardware>::switchSays(bool empty)
{
    uint32_t levels = 0, inputs = 0;
    if constexpr (requires { hardware.readPins(levels, inputs); }) { hardware.readPins(levels, inputs); }
    return inputs & kSwitchPin && !!(levels & kSwitchPin) == empty;
}

/// true: the slot's switch says that the card is out, or has said so since the card last answered
template <class Hardware> bool Host<Hardware>::watchSwitch()
{
    return _pinSawRemoval |= _pinDetects && switchSays(true);
}

/// By the host's card detect, or by the slot's switch: the slot was empty. Each only counts if it saw this card when it was found. Only asked of a card that does not answer: one that
/// still knows its address was never out.
template <class Hardware> bool Host<Hardware>::wasOut()
{
    if (watchSwitch()) { return true; }
    if (!_detects) { return false; }
    const uint32_t present = hardware.read(kPresent);
    return _sawRemoval || hardware.read(kStatus) & kRemoved || (present & (kStable | kInserted)) == kStable;
}

/// Nothing is in the slot now, by one who saw this card when it was found and so is not stuck at "empty"
template <class Hardware> bool Host<Hardware>::isEmpty()
{
    return (_detects && (hardware.read(kPresent) & (kStable | kInserted)) == kStable) || (_pinDetects && switchSays(true));
}

/// Whether the card answers as one that has just got its power: to CMD8, which one that has its address does not take. That changes nothing in a card. It has to hear it slowly.
template <class Hardware> bool Host<Hardware>::isNew()
{
    auto at = [this](uint32_t hz, uint32_t control) {
        hardware.write(kClock, hardware.read(kClock) & 0x00ffffff & ~kCardClock);
        hardware.write(kControl, control);
        return setClock(hz);
    };
    uint32_t answer = 0;
    const bool is = at(400000, _control & ~kHighSpeed) && command({ 8, kR1, 0x1aa }, &answer) == Status::ok && (answer & 0xfff) == 0x1aa;
    at(25000000, _control);
    return is;
}

/// A write that did not end well, but the host complains of nothing except the time, the card was storing, and nobody has said an error: how many blocks from its beginning the
/// card has all the same. They are read back and compared with the caller's memory, byte by byte. That is the only way in which such a write counts. 0 at any doubt.
template <class Hardware> uint32_t Host<Hardware>::readBack(Request &request, uint32_t count)
{
    if constexpr (requires { uint32_t(hardware.compare(request, uint64_t(0), uint32_t(0))); }) {
        const uint64_t first = request.block + request.done;
        if (now({ 18, kR1 | kData | kByTable | kCounted | kStops | kReads | kSeveral, uint32_t(first), count << 16 | kBlockSize }) == Status::ok) {
            return hardware.compare(request, request.done * kBlockSize, count * kBlockSize) / kBlockSize;
        }
        settle();
    }
    return 0;
}

/// The card counts as gone. Its power stays: it may be storing. Its address stays too, for the question in leave().
template <class Hardware> Status Host<Hardware>::lose(Loss loss)
{
    const uint32_t address = _card.address;
    _loss = loss;
    _card = {};
    _card.address = address;
    _writable = {};
    _settled = _owed = false;
    _silentSince = _owedSince = 0;
    freeLines();
    return Status::refused;
}

template <class Hardware> void Host<Hardware>::takeNoWrites()
{
    _noWrites = true;
    _writable = {};
    if (_stuck == writes) { _stuck = nothing; }
}

/// A request went well.
template <class Hardware> void Host<Hardware>::wentWell(bool write)
{
    _lostTime[write] = 0;
    if (write) { _refused = false; }
    if (_stuck == (write ? writes : reads)) { _stuck = nothing; }
}

/// A request failed, `time` after the last of its blocks that got through. It is time that counts, not the kind of failure: macOS must not lose minutes to a card, however it fails.
template <class Hardware> void Host<Hardware>::failed(bool write, uint64_t time)
{
    if (write && _refusals >= kTries) { _refused = true; }
    _lostTime[write] += time;
    if (_lostTime[write] < kLostTime || _loss != Loss::none) { return; }
    _lostTime[write] = 0;
    if (write && _stuck == writes) {
        takeNoWrites();
    } else if (_stuck != nothing || (_noWrites && !write)) {
        lose(Loss::neverEnds);
    } else {
        _stuck = write ? writes : reads;
        // Before it is said twice, the slowest mode has to have had its try. One that still stores is not cured by that.
        if (!isSlowest() && _settled) {
            noteUse(_mode);
            _lastStepDown.why = Step::use;
            _ruledOut |= kAllModes & ~only(Mode::defaultSpeed);
            _restart = true;
        }
    }
}

// MARK: The modes at 1.8 V

/// Those that are worth going to 1.8 V for, by the host's word. None if the way back is not certain.
template <class Hardware> uint32_t Host<Hardware>::hostModes() const
{
    if (!_pinsDrive) { return 0; }
    const uint32_t can = _capabilities[1];
    return (can & kCanSDR104 ? only(Mode::SDR104) : 0) | (can & kCanSDR50 ? only(Mode::SDR50) : 0) | (can & kCanDDR50 ? only(Mode::DDR50) : 0);
}

/// Those for which a start goes to 1.8 V. SDR25 is only among them if high speed, which is as fast, is held back: so that it can be tried by itself.
template <class Hardware> uint32_t Host<Hardware>::lowModes() const
{
    const uint32_t can = hostModes();
    return (can | (can && !(_allowed & only(Mode::highSpeed)) ? only(Mode::SDR25) : 0)) & _allowed & ~_ruledOut;
}

/// The fastest mode at 1.8 V that host, card and driver allow and that has not failed
template <class Hardware> bool Host<Hardware>::bestLow(Mode &mode) const
{
    const uint32_t possible = (hostModes() | only(Mode::SDR25)) & _allowed & ~_ruledOut;
    constexpr Mode order[] = { Mode::SDR104, Mode::SDR50, Mode::DDR50, Mode::SDR25 };
    for (Mode each : order) {
        if (possible & only(each) && _functions >> function(each) & 1) {
            mode = each;
            return true;
        }
    }
    return false;
}

/// The change of the lines to 1.8 V. If it fails, only the card's power brings it back. _seen.count says how far it came: 1 the command, 2 the card holds the lines down, 3 the host
/// keeps 1.8 V, 4 its clock and the lines go up again; 0 is a card that does not agree to it at all.
template <class Hardware> bool Host<Hardware>::goLow()
{
    auto lines = [this] { return hardware.read(kPresent) >> 20 & 15; };
    uint32_t answer = 0;
    _wentLow = true;
    _seen.count = 1;
    _seen.result = command({ 11, kR1, 0 }, &answer);
    if (_seen.result != Status::ok || answer & kCardErrors & ~kOfTheOneBefore) { return false; }
    _seen.count = 2;
    hardware.write(kClock, hardware.read(kClock) & 0x00ffffff & ~kCardClock);
    if (!await(5000, [&] { return lines() == 0; })) { return false; }           // the card holds them down: it has understood
    _linesLow = true;
    hardware.changePins(0, k18VoltsPin);
    _control2 = k18Volts;
    hardware.write(kControl2, _control2);
    _seen.count = 3;
    pause(10);                      // 5 ms are asked for
    if (!(hardware.read(kControl2) & k18Volts)) { return false; }               // the host has taken it back
    _seen.count = 4;
    return setClock(400000) && await(50000, [&] { return lines() == 15; });     // it lets go of them: it runs at 1.8 V
}

/// Each of these modes that has no entry yet gets one, with what is known now.
template <class Hardware> void Host<Hardware>::noteUnnoted(uint32_t modes, Step step)
{
    _seen = {};
    _looked = false;
    for (uint32_t i = uint32_t(Mode::SDR104); i >= uint32_t(Mode::SDR25); i--) {
        if (modes >> i & 1) { note(Mode(i), step); }
    }
}

/// The round at 1.8 V has come to its end before a mode was chosen: that goes to the fastest one that was wanted. One entry for that is enough, whatever ends the next round.
template <class Hardware> void Host<Hardware>::noteFastest(Step step)
{
    const uint32_t wanted = lowModes();
    note(wanted & only(Mode::SDR104) ? Mode::SDR104 : wanted & only(Mode::SDR50) ? Mode::SDR50 : wanted & only(Mode::DDR50) ? Mode::DDR50 : Mode::SDR25, step);
}

/// `mode` had worked, and is given up while the card is in use. 25 MHz at 1.8 V is not one of those that anybody asks for.
template <class Hardware> void Host<Hardware>::noteUse(Mode mode)
{
    if (mode == Mode::defaultSpeed) { return; }
    _seen = {};
    _looked = false;
    look();
    _seen.has = uint8_t(_functions);
    _seen.megahertz = hertz(mode) / 1000000;
    _seen.status = _hostStatus;
    if (_ranClock) {                // by now the host runs at 25 MHz, and what is wanted is how it ran when the failures came
        _seen.clock = _ranClock;
        _seen.control2 = _ranControl2;
        _seen.state = _ranState;
    }
    note(mode, Step::use);
}

/// 25 MHz, which a card can do in every mode, so that it can be spoken to if its lines fail at full speed
template <class Hardware> void Host<Hardware>::slowHost()
{
    if (!_fullSpeed || _hostLost || (!isLow() && _mode != Mode::highSpeed)) { return; }
    _fullSpeed = false;
    _ranClock = hardware.read(kClock);
    _ranControl2 = hardware.read(kControl2);
    _ranState = hardware.read(kPresent);
    hardware.write(kClock, hardware.read(kClock) & 0x00ffffff & ~kCardClock);
    if (isLow()) {
        slowMode();
        hardware.write(kControl2, _control2);                   // without kTuned: that was for the other clock
    }
    setClock(25000000);
}

/// The host's mode at 1.8 V for 25 MHz: by the clock, whatever the card is in. Only a card that sends on both edges needs a host that does the same.
template <class Hardware> void Host<Hardware>::slowMode()
{
    if ((_control2 >> 16 & 7) != function(Mode::DDR50)) { _control2 = k18Volts; }
}

/// The registers at the first failure of the try that goes on now, before anything is reset
template <class Hardware> void Host<Hardware>::look()
{
    if (_looked) { return; }
    _looked = true;
    _seen.clock = hardware.read(kClock);
    _seen.control2 = hardware.read(kControl2);
    _seen.status = hardware.read(kStatus);
    _seen.state = hardware.read(kPresent);
}

/// `mode` is given up, with what _seen has. There is one entry for a mode: the first, but one that only says that the mode was not reached gives way to one of the mode itself.
template <class Hardware> void Host<Hardware>::note(Mode mode, Step step)
{
    look();
    _seen.mode = mode;
    _seen.step = step;
    auto general = [](Step it) { return it == Step::voltage || it == Step::start || it == Step::before || it == Step::noTime; };
    for (uint32_t i = 0; i < _givenUps; i++) {
        if (_givenUp[i].mode != mode) { continue; }
        if (!general(_givenUp[i].step) || general(step)) { return; }
        for (_givenUps--; i < _givenUps; i++) { _givenUp[i] = _givenUp[i + 1]; }
    }
    if (_givenUps < sizeof(_givenUp) / sizeof(_givenUp[0])) {
        _givenUp[_givenUps++] = _seen;
        _notes++;
    }
}

/// The host's side of `mode`, for a card that is in it. false: tuning does not work.
template <class Hardware> bool Host<Hardware>::fastHost(Mode mode)
{
    hardware.write(kClock, hardware.read(kClock) & 0x00ffffff & ~kCardClock);       // the card must not see the host change
    if (mode == Mode::highSpeed) {
        _control |= kHighSpeed;
        hardware.write(kControl, _control);
    } else {
        _control2 = k18Volts | function(mode) << 16;
        hardware.write(kControl2, _control2);
    }
    _seen.step = Step::clock;
    _seen.megahertz = hertz(mode) / 1000000;
    _fullSpeed = true;              // also if it fails: then slowHost() has something to undo
    if (!setClock(hertz(mode))) { return false; }
    _seen.step = Step::tuning;
    return !isTuned(mode) || tune(true);
}

/// The host looks for the moment at which it reads the lines, while the card sends it a pattern. `anew`: not from where it is now.
/// Each block is read out of the host's buffer, although nobody needs it: the host may keep the data line busy until that is done, and then the next one could not be asked for.
template <class Hardware> bool Host<Hardware>::tune(bool anew)
{
    // Of a tuning block only its data are announced, not the command's end. Errors are only looked at for the report.
    hardware.write(kStatusEnable, kErrors | 0x8000 | kDataThere | kRemoved);
    hardware.write(kControl2, _control2 | (anew ? 0 : kTuned) | kTune);
    uint32_t rounds = 0, came = 0, damaged = 0, all = 0, control = 0;
    bool good = false;
    for (const uint64_t start = hardware.now(); rounds < kTuneBlocks && passed(start, hardware.now()) < kTuningLimit;) {
        if (!await(kTuneLimit, [this] { return !(hardware.read(kPresent) & 3); })) { break; }
        hardware.write(kStatus, kStatuses | kDataThere);
        hardware.write(kBlocks, 1u << 16 | 64);
        hardware.write(kArgument, 0);
        hardware.write(kCommand, 19u << 24 | kR1 | kData | kReads);
        rounds++;
        uint32_t status = 0;
        const bool there = await(kTuneLimit, [this, &status] { return ((status = hardware.read(kStatus)) & kDataThere) != 0; });
        all |= status;
        if (!there) { break; }
        came++;
        if (status & kErrors) { damaged++; }
        for (uint32_t i = 0; i < 64; i += 4) { (void)hardware.read(kDataPort); }
        control = hardware.read(kControl2);
        if (!(control & kTune)) {
            good = control & kTuned;
            break;
        }
    }
    if (!good && !_looked) {
        look();
        _seen.status = all;
        _seen.count = rounds;
        _seen.came = came;
        _seen.damaged = damaged;
    }
    hardware.write(kStatus, kStatuses | kDataThere);
    hardware.write(kStatusEnable, kStatuses | kRemoved);
    if (!good) {
        hardware.write(kControl2, _control2);
        freeLines();
    }
    _tunedAt = hardware.now();
    _stale = false;
    return good;
}

/// The host names a time after which it has to be tuned again. Half of it, so that a long transfer still fits in.
template <class Hardware> bool Host<Hardware>::tuneIsDue()
{
    if (!isLow() || !isTuned(_mode)) { return false; }
    if (_stale) { return true; }
    const uint32_t n = _capabilities[1] >> 8 & 15;
    const uint64_t seconds = n == 0 ? 0 : n <= 11 ? 1ull << (n - 1) : 1;
    return (seconds && passed(_tunedAt, hardware.now()) >= seconds * 500000) || hardware.read(kPresent) & kTuneAgain;
}

/// Brings card and host to `mode` at 1.8 V and lets it prove itself. The card has to wait for a command.
template <class Hardware> bool Host<Hardware>::change(Mode mode)
{
    slowHost();
    _settled = false;               // if anything fails from here on, nobody knows what the card is doing
    _seen = {};
    _seen.step = Step::before;
    _seen.has = uint8_t(_functions);
    _looked = false;
    uint64_t expected = 0;
    _seen.result = findReadable(expected);
    if (_seen.result != Status::ok) { return false; }

    uint8_t said[64];
    _seen.step = Step::answer;
    if (!readSwitch(0x80fffff0 | function(mode), said)) { return false; }
    _seen.chosen = said[16] & 15;
    if (_seen.chosen != function(mode)) { return false; }
    hardware.delay(10);
    if (!fastHost(mode) || !proves(expected)) { return false; }
    _settled = true;
    nowIn(mode);
    return true;
}

template <class Hardware> void Host<Hardware>::nowIn(Mode mode)
{
    _mode = _card.mode = mode;
    _ranClock = 0;
    _card.highSpeed = mode != Mode::defaultSpeed;
    _failures = 0;
    // It works after all, so it was not given up.
    uint32_t kept = 0;
    for (uint32_t i = 0; i < _givenUps; i++) {
        if (_givenUp[i].mode != mode) { _givenUp[kept++] = _givenUp[i]; }
    }
    _givenUps = kept;
}

/// Some blocks that the card can read, at 25 MHz, and what is in them: at _place, or else elsewhere on the card, for one bad block says nothing about the others. cardError: it
/// can read none of them. Anything else: the lines fail already at this clock, or the card does not send.
template <class Hardware> Status Host<Hardware>::findReadable(uint64_t &expected)
{
    constexpr uint32_t eighths[] = { 0, 4, 2, 6, 1, 7 };
    Status read = Status::ok;
    for (uint32_t i = 0; i <= sizeof(eighths) / sizeof(eighths[0]); i++) {
        if (i) { _place = _size / 8 * eighths[i - 1] / kLargest * kLargest; }
        read = now({ 18, kR1 | kData | kByTable | kCounted | kStops | kReads | kSeveral, uint32_t(_place), kLargest << 16 | kBlockSize, kProofLimit });
        if (read != Status::cardError) { break; }
    }
    if (read == Status::ok) { expected = sum(kCompared * kBlockSize); }
    return read;
}

/// Whether data get through as the host now runs. `expected`: the sum of the first blocks at _place, read slowly. An error that the card itself reports is no proof.
template <class Hardware> bool Host<Hardware>::proves(uint64_t expected)
{
    // The commands first: a write whose command arrives damaged, and passes for a good one, goes to a wrong place.
    _seen.step = Step::commands;
    for (_seen.count = 0; _seen.count < kProofCommands; _seen.count++) {
        uint32_t answer = 0;
        _seen.result = command({ 13, kR1, ofCard() }, &answer);
        if (_seen.result != Status::ok || state(answer) != transfer || answer & kOfTheOneBefore) { return false; }
    }
    // The card's blocks may be empty, and then the lines hardly move. The pattern for tuning is made to be hard for them.
    if (function(Mode::SDR50) == (_control2 >> 16 & 7) || function(Mode::SDR104) == (_control2 >> 16 & 7)) {
        _seen.step = Step::pattern;
        uint64_t pattern = 0;
        for (_seen.count = 0; _seen.count < kTuneBlocks && !_skipsPattern; _seen.count++) {
            const uint64_t unanswered = _unanswered;
            const bool failed = _lineFailed;
            _seen.result = now({ 19, kR1 | kData | kByTable | kReads, 0, 1u << 16 | 64, kProofLimit });
            if (_seen.result == Status::timeout && !_seen.count) {
                // The host says neither that it ends nor that anything is wrong. EDK2 says that CMD19 has no end; so this speaks of the host and not of the lines.
                _skipsPattern = true;
                if (!_fullSpeed) { return false; }      // the host had to start anew for it and runs at 25 MHz: nothing more would be proven
                _looked = false;
                _unanswered = unanswered;
                _lineFailed = failed;
                break;
            }
            if (_seen.result != Status::ok) { return false; }
            const uint64_t got = sum(64);
            if (_seen.count && got != pattern) { return false; }
            pattern = got;
        }
    }
    // Then one piece of the largest size: that is what has to get through from now on.
    _seen.step = Step::read;
    _seen.count = 0;
    _seen.result = now({ 18, kR1 | kData | kByTable | kCounted | kStops | kReads | kSeveral, uint32_t(_place), kLargest << 16 | kBlockSize, kProofLimit });
    return _seen.result == Status::ok && sum(kCompared * kBlockSize) == expected;
}

/// Of the buffer's first bytes. Never 0.
template <class Hardware> uint64_t Host<Hardware>::sum(uint32_t length)
{
    uint64_t sum = 0xcbf29ce484222325;
    for (uint32_t i = 0; i < length; i += 8) {
        uint64_t word;
        __builtin_memcpy(&word, hardware.buffer() + i, 8);
        sum = (sum ^ word) * 0x100000001b3;
        sum ^= sum >> 32;
    }
    return sum ? sum : 1;
}

/// From a mode that failed too often to the next slower one that works, and never to one that is not allowed. false: there is none for now, and begin() goes on with it; or the
/// card is gone. As long as there is a way without cutting the card's power it is taken: macOS may run from this card, and a cut is the one step after which it might not come
/// back in time. So the last step at 1.8 V is 25 MHz there, which is the card's state at each start before its first fast mode. Only if that fails as well, 3.3 V is next.
template <class Hardware> bool Host<Hardware>::stepDown(Step why)
{
    _lastStepDown = { _mode, _mode, why == Step::use ? _hostStatus : _seen.status, why };
    Mode mode = _mode;
    if (why == Step::use) { noteUse(mode); } else { note(mode, why); }
    _ruledOut |= only(_mode);
    slowHost();
    settle();
    bool good = false;
    while (!good && isLow() && _settled) {
        if (!bestLow(mode)) {
            if (_ruledOut & only(Mode::defaultSpeed)) { break; }
            mode = Mode::defaultSpeed;
        }
        good = change(mode);
        if (!good) {
            if (goesDown() && over(hardware.now())) { break; }  // nor is the sleep
            if (_seen.step == Step::before) { break; }          // not this mode's fault: it gets a start of its own
            note(mode, _seen.step);
            _ruledOut |= only(mode);
            slowHost();
            settle();
        }
    }
    if (good) {
        _lastStepDown.to = _mode;
        _stepsDown++;
        return true;
    }
    _restart = true;
    return bringBack() == Status::ok;           // counts the step itself
}

// MARK: The sleep

template <class Hardware> bool Host<Hardware>::rests(bool missed)
{
    if (_loss == Loss::none && !_left && _card.sectors) {
        _until = ~0ull;
        // A card that still stores something is asked until it is done. But one that owes an answer is asked nothing else, nor one that does not know its address.
        if (_mayStore && !_settled && !_owed && !_forgotten && !_resetting && !over(hardware.now())) {
            slowHost();
            settle();
            if (_mayStore) { _writeAt = hardware.now() | 1; }
        }
        // If the sleep before is not looked into yet, what the host shows now says nothing.
        if (!missed && (!_owed || _hostSeen)) {
            takePicture(_picture);
            _pictured = true;
        }
        _owed = true;
        _hostSeen = false;
    }
    return goesDown() && hardware.now() >= __atomic_load_n(&_downBy, __ATOMIC_ACQUIRE);
}

template <class Hardware> void Host<Hardware>::awake(uint64_t slept, Request *request)
{
    sleepBy(~0ull);
    uint64_t *const times[] = { &_unanswered, &_silentSince, &_owedSince, &_transferAt, &_writeAt, &_progressAt };
    for (uint64_t *time : times) {
        if (*time) { *time += slept; }
    }
    if (request && request->since) { request->since += slept; }
    _open = request;
    _stale = true;
}

template <class Hardware> Status Host<Hardware>::ask()
{
    if (_loss != Loss::none || _left) { return Status::refused; }
    if (!_owed) { return Status::ok; }
    const uint64_t begun = hardware.now();
    const Status result = question();
    if (_open && _open->since) { _open->since += passed(begun, hardware.now()); }
    _open = nullptr;
    return result;
}

template <class Hardware> Status Host<Hardware>::question()
{
    const Hasty hasty(*this);
    const uint64_t begun = hardware.now();
    if (!_owedSince) { _owedSince = _silentSince ? _silentSince : begun | 1; }
    const uint64_t last = _owedSince + kSilentLimit;
    _until = (last > begun ? last : begun) + kReturnLimit;
    auto comesFirst = [this] { return goesDown() || hardware.now() >= __atomic_load_n(&_end, __ATOMIC_ACQUIRE); };

    // The host, before the card is believed anything: if that had no power, nobody knows what the card had.
    if (!_hostSeen) {
        if (!isAsLeft()) {
            _hostLost = true;
            drop();
            return _dead ? Status::refused : lose(Loss::powerGone);
        }
        _hostSeen = true;
    }
    if (_forgotten) { return lose(Loss::outAsleep); }           // its power was cut before the sleep, and it was not found again: it has no address by which it could be known
    // It may still be about to forget the transfer that was put off. It gets the time that the card gets.
    while (_resetting && hardware.read(kClock) & kResetLines) {
        if (comesFirst()) { return Status::busy; }
        if (hardware.now() >= last) { drop(); } else { pause(10); }
    }
    if (_resetting) {
        _linesFree = true;
        _dma = _resetting = false;
        if (_mayStore) { _writeAt = hardware.now() | 1; }       // as in drop()
    }
    if (!_dma) { letGo(); }
    drop();
    if (_dead) { return Status::refused; }

    uint32_t empty = 0;
    for (uint32_t asked = 1;; asked++) {
        if (comesFirst()) { return Status::busy; }
        uint32_t answer = 0;
        const uint64_t time = hardware.now();
        const bool runs = putRight();
        if (runs && command({ 13, kR1, ofCard() }, &answer) == Status::ok && state(answer) >= standby) {
            if (_silentSince && _silent) {                      // since before the sleep
                _returns++;
                _lastSilence = uint32_t(passed(_silentSince, time) / 1000);
            }
            _owed = _silent = false;
            _silentSince = _unanswered = _owedSince = 0;
            // It knows its address, so it was never out, whatever the switch has seen.
            _sawRemoval = _pinSawRemoval = false;
            const bool ready = state(answer) == transfer && answer & kReady;
            if (_mayStore && !ready) { _writeAt = hardware.now() | 1; }
            _mayStore &= !ready;
            _settled &= ready;
            return Status::ok;
        }
        if (_dead) { return Status::refused; }
        if (comesFirst()) { return Status::busy; }
        // One answer that is lost proves nothing, nor do two. In a fast mode it may be the lines.
        if (asked == 2) { slowHost(); }
        empty = isEmpty() ? empty + 1 : 0;
        if (asked >= 4) {
            const bool sure = (empty >= 4 && passed(begun, time) >= kEmptyFor) || (asked % 4 == 0 && !isLow() && isNew());
            if (comesFirst()) { return Status::busy; }
            if (sure) { _mayStore = false; }                    // what was in the slot has lost its power
            if (sure || time >= last) { return lose(runs || sure ? Loss::outAsleep : Loss::powerGone); }
        }
        pause(asked < 5 ? 10 * asked : 50);
    }
}

/// Cuts the card's power and finds it again: the only way back to 3.3 V, and the last way to a card that is silent. It has to be the same one. It goes to the fastest mode that
/// is not ruled out. The caller knows that it stores nothing.
template <class Hardware> Status Host<Hardware>::restart()
{
    const Card before = _card;
    // A card that is still at 1.8 V only comes back if its power was really gone; so the second time takes longer, and the next ones much longer.
    const uint32_t off = _restarts == 0 ? 100 : _restarts == 1 ? kPowerAway : kLongestAway;
    _restarts++;
    const Within within(*this, kRestartLimit + (off > kPowerAway ? (off - kPowerAway) * 1000 : 0));
    const bool low = !_restartHigh && lowModes();
    const uint32_t ruledOut = _ruledOut;
    const Found found = attempt(off, false, !_restartSlowly, low);
    if (found == Found::stopsAnswering || found == Found::noOperatingConditions) {
        // A round that has found out that one more mode does not work says nothing against the others at 1.8 V. There are only so many.
        if (low) { _restartHigh = _ruledOut == ruledOut; } else { _restartSlowly |= found == Found::stopsAnswering; }        // perhaps it cannot do that any more
    }
    if (_dead) { return Status::refused; }
    if (found != Found::card) {
        _card = before;
        _settled = false;
        return Status::noResponse;
    }
    if (wasOut()) { return lose(Loss::wasOut); }
    bool same = _card.sectors == before.sectors;
    for (uint32_t i = 0; i < sizeof(_card.identity); i++) { same &= _card.identity[i] == before.identity[i]; }
    if (!same) { return lose(Loss::otherCard); }
    _restart = false;
    _restarts = 0;
    return Status::ok;
}

/// The card does not answer, or has to start again: asks it, and has it start again, until it is back or its time is over. Then it counts as gone.
/// ok: it waits for a command. refused: it is gone. Anything else: the time of this call is over, and the next one goes on here.
template <class Hardware> Status Host<Hardware>::bringBack()
{
    if (!_restart) { _lastStepDown.why = Step::use; }       // else a step down is under way, and has its own reason
    if (!_silentSince) { _silentSince = _unanswered ? _unanswered : hardware.now() | 1; }
    const uint64_t since = _silentSince, last = since + kSilentLimit, begun = hardware.now();
    const Mode mode = _mode;
    const bool low = isLow();
    const uint32_t failures = _failures + (_restart ? 0 : kFailure);            // a mode in which the card falls silent again and again is too fast as well
    const Within within(*this, uint32_t(last > begun ? last - begun + kReturnLimit : kReturnLimit));
    bool silent = _silent;
    for (uint32_t round = 0;; round++) {
        if (hardware.now() >= last) { return lose(Loss::silent); }
        bool back = false;
        if (!_forgotten) {
            slowHost();
            const Status result = settle();
            if (result != Status::ok && !_silent) {
                if (_wasBusy) { _silentSince = 0; }                             // it answers, and is still storing: that is another case, with its own limit
                return result;                                                  // or the host hangs
            }
            back = _settled && !_restart;
            if (_settled) {                                                     // it knows its address, so it was never out, whatever the card detect saw
                hardware.write(kStatus, kRemoved);
                _sawRemoval = _pinSawRemoval = false;
            }
            silent |= _silent;
        }
        if (!back) {
            if (wasOut()) { return lose(Loss::wasOut); }
            // One that answers has said that it stores nothing. One that is silent gets its time.
            const uint64_t time = hardware.now();
            // No cut of the power begins when the machine is to sleep: as long as the card has its address, it can prove afterwards that it was never out. One that has lost it is
            // brought back if there is time for it.
            if (goesDown() && (!_forgotten || over(time + (_restarts < 2 ? kPowerAway * 1000 : kLongestAway * 1000) + kBringTakes))) { return Status::timeout; }
            if (_forgotten || _settled || (passed(since, time) >= kCutAfter && (!_mayStore || passed(_writeAt, time) >= kStoreLimit))) {
                if (isLow() && !_forgotten && failures >= kTooMany && !(_ruledOut & only(mode))) {
                    noteUse(mode);
                    _lastStepDown.why = Step::use;
                    _ruledOut |= only(mode);
                }
                back = restart() == Status::ok;
                if (back && _mode == mode && isLow() == low) { _failures = failures; }
            }
            if (_loss != Loss::none) { return Status::refused; }
        }
        if (back) {
            _silentSince = _unanswered = 0;
            _silent = false;
            if (silent) {
                _returns++;
                _lastSilence = uint32_t(passed(since, hardware.now()) / 1000);
            }
            if (_mode != mode || isLow() != low) {
                _lastStepDown = { mode, _mode, _lastStepDown.why != Step::use ? _lastStepDown.hostStatus : _hostStatus, _lastStepDown.why };
                _stepsDown++;
            }
            return Status::ok;
        }
        const uint64_t now = hardware.now();
        if (over(now)) { return Status::timeout; }
        const uint64_t left = last > now ? (last - now) / 1000 + 1 : 1, wait = goesDown() ? 50 : round < 4 ? 100 * (round + 1) : 500;
        pause(uint32_t(wait < left ? wait : left));
    }
}

/// The card waits for a command and runs in its mode, whatever was before.
template <class Hardware> Status Host<Hardware>::makeReady()
{
    if (!_settled && !_restart && !_silentSince) {
        const Status result = settle();
        if (result != Status::ok && !_silent) { return result; }
    }
    if (!_settled || _restart || _silentSince) {
        const Status result = bringBack();
        if (result != Status::ok) { return result; }
    }
    _seen = {};
    _looked = false;
    bool good = !_fullSpeed ? fastHost(_mode) : tuneIsDue() ? tune(false) : true;
    if (!good) {                    // one block of the pattern that got lost is no reason to give up a mode: once more, from the start
        slowHost();
        settle();
        if (!_settled) {            // nor is a card that is silent just now: first it has to be back, and perhaps it starts anew for that
            const Status result = bringBack();
            if (result != Status::ok) { return result; }
        }
        _seen = {};
        _looked = false;
        good = _fullSpeed || fastHost(_mode);
        _seen.has = uint8_t(_functions);
    }
    if (!good && goesDown() && over(hardware.now())) {      // the time was over, and that says nothing of the mode
        slowHost();
        return Status::busy;
    }
    if (good || stepDown(_seen.step)) { return Status::ok; }
    return _loss != Loss::none ? Status::refused : Status::error;
}

/// Asks nothing of a card that is under way elsewhere: only for the time between two requests.
template <class Hardware> void Host<Hardware>::check()
{
    if (_loss != Loss::none || _left || _card.sectors == 0 || _owed || goesDown()) { return; }
    _until = hardware.now() + kSilentLimit + kReturnLimit;
    _lineFailed = false;
    if (_settled && !_restart && !_silentSince) {
        uint32_t answer = 0;
        if (command({ 13, kR1, ofCard() }, &answer) == Status::ok && state(answer) == transfer) {
            _pinSawRemoval = false;
            return;
        }
        _settled = false;
        slowHost();
    }
    makeReady();
}

template <class Hardware> bool Host<Hardware>::leave(uint64_t until)
{
    endBy(~0ull);
    if (_left) { return _how.asNew; }
    _left = true;
    const uint64_t start = hardware.now();
    if (!until) { until = start + kLeaveLimit; }
    if (goesDown() && until > __atomic_load_n(&_downBy, __ATOMIC_ACQUIRE)) { until = __atomic_load_n(&_downBy, __ATOMIC_ACQUIRE); }
    drop();
    _insists = true;                // there is no later
    if (_owed && _loss == Loss::none) {                         // the end came before the question
        if (isAsLeft()) {
            putRight();
        } else {
            _hostLost = true;
            _loss = Loss::powerGone;
        }
    }
    _owed = false;
    _cutBy = until;
    const uint64_t last = until > start + kCutTakes + kAskAtLeast ? until - kCutTakes : start + kAskAtLeast;
    _writable = {};
    // A card that says that it stores is asked on for as long as there is time: only its own word that it is done ends that. One that is silent gets kStoreLimit, and is asked in
    // that time too, for it may come back. One that never ended a transfer answers, so it is asked as well; only one that was exchanged, or that has lost its address, is not.
    bool stores = false;
    if (_card.address && !_forgotten && (_loss == Loss::none || _loss == Loss::silent || _loss == Loss::neverEnds)) {
        _until = last;
        slowHost();
        for (;;) {
            {
                const Within within(*this, kAskLimit);
                settle();
            }
            stores = !_settled && !_silent && !_hostLost && _wasBusy;
            const uint64_t time = hardware.now();
            if (_settled || _dead || time >= last) { break; }
            if (!stores) {
                if (!_linesLow || !_mayStore || time >= _writeAt + kStoreLimit || wasOut()) { break; }
                pause(50);
            }
        }
    }
    _until = hardware.now() + kAskLimit;
    const bool well = _settled && _loss == Loss::none;
    bool wentOut = false;
    if (!well) {
        freeLines();
        // Only a write of ours can be a reason to keep the power, and only if the card that got it is still the one in the slot.
        if (stores) {
            _mayStore = true;
        } else if (_loss == Loss::wasOut || _loss == Loss::otherCard || (!_settled && wasOut())) {
            _mayStore = false;
            wentOut = true;
        } else if (_mayStore) {
            const uint64_t done = _writeAt + kStoreLimit, time = hardware.now();
            if (_linesLow && done > time && done + kCutTakes <= until) { pause(uint32_t((done - time) / 1000 + 1)); }      // the host hangs, and nobody can ask
            _mayStore = hardware.now() < done;
        }
        if (_linesLow && !_mayStore) { backToHigh(); }
        // At 3.3 V there is nothing to win by a cut: the next system finds it as it is.
    } else if (!isLow()) {
        command({ 0, kNone, 0 });
    } else if (resetHost()) {
        _control2 = 0;
        _control = kVoltage33 | kPowerOn;
        cyclePower(away(), false);
    } else {
        backToHigh();                           // the host hangs; the pins do it alone
    }
    const bool rests = !_dead && resetHost();
    if (rests && hostModes() & _allowed) { hardware.write(kMaximum50MHz, _maximum); }       // after the reset, which sets it anew
    _how = { well && rests, _linesLow, _toldNothing, _mayStore, wentOut, _loss };
    return _how.asNew;
}

// MARK: Requests

template <class Hardware> Status Host<Hardware>::begin(Request &request)
{
    _piece = {};
    _lineFailed = false;
    if (!request.since || _slept) {
        if (!request.since) {
            _most = kLargest;
            _progressAt = 0;
        }
        request.since = hardware.now() | 1;
        _refusals = 0;
        _slept = false;
    }
    _until = request.since + kRequestLimit;
    if (_loss != Loss::none || _left) { return Status::refused; }
    if (!Range { 0, _card.sectors }.has(request.block, request.count) || request.done >= request.count) { return Status::refused; }
    if (request.write && !_writable.has(request.block, request.count)) { return Status::refused; }
    if (_owed || goesDown()) { return Status::busy; }
    if (over(hardware.now())) { return Status::timeout; }
    if (!_settled || !_fullSpeed || _restart || tuneIsDue()) {
        const Status result = makeReady();
        if (result != Status::ok) { return result; }
        if (goesDown()) { return Status::busy; }
    }
    if (hardware.now() + kTransferTimeout * 1000 > _until) { return Status::timeout; }      // a try that does not end would take too long

    const uint64_t left = request.count - request.done, offset = request.done * kBlockSize, first = request.block + request.done;
    const uint32_t count = left < _most ? uint32_t(left) : _most, length = count * kBlockSize;
    _piece.count = count;
    _piece.writes = request.write;
    _piece.direct = _piece.mapped = request.tries < kDirectTries && useCallersMemory(request, offset, length);
    if (!_piece.direct) {
        if (request.write) {
            if constexpr (requires { bool(hardware.copyIn(request, offset, length)); }) {
                if (!hardware.copyIn(request, offset, length)) { return Status::error; }    // the buffer holds something else
            } else {
                hardware.copyIn(request, offset, length);
            }
        }
        useBuffer(length);
    }

    const bool wasAtEnd = _atEnd;
    _atEnd = first + count == _card.sectors;
    _settled = false;               // until its end is known
    const uint32_t kind = kR1 | kData | kByTable | kCounted | kStops | kSeveral;
    const Status result = send({ uint8_t(request.write ? 25 : 18), kind | (request.write ? 0 : kReads), uint32_t(first), count << 16 | kBlockSize });
    if (result == Status::refused) { _settled = true; }
    if (result != Status::ok) { return result; }
    const uint32_t answer = hardware.read(kAnswer);
    if (answer & kCardErrors & ~kOfTheOneBefore & ~(wasAtEnd ? kOutOfRange : 0)) { return say(answer); }
    _piece.started = _piece.runs = true;
    return Status::ok;
}

template <class Hardware> void Host<Hardware>::arm()
{
    if (!_piece.runs) { return; }
    _piece.armed = true;
    hardware.write(kSignalEnable, kErrors | kTransferDone);
}

template <class Hardware> bool Host<Hardware>::interrupted(Status &result, uint32_t &status)
{
    status = hardware.read(kStatus);
    if (!_piece.runs || !(status & (kErrors | kTransferDone))) { return false; }
    hardware.write(kSignalEnable, 0);
    _piece.runs = _piece.armed = false;
    if (_piece.writes) { _writeAt = hardware.now() | 1; }
    result = judge(status);
    if (result == Status::ok) {
        _dma = false;
        // The host has ended the transfer with a CMD12 of its own. In its answer the card says what went wrong with the data, and says it only once.
        const uint32_t answer = hardware.read(kAnswerToStop);
        const bool bad = answer & kCardErrors & ~(_atEnd ? kOutOfRange : 0);
        // A card that is asked to stop says that it was in a transfer. If this is something else, the host has not kept the answer, and an error in it would
        // be lost: then a write does not count.
        const bool lost = _piece.writes && state(answer) < transfer;
        if (bad || lost) { result = say(answer); } else if (!_heard) { say(answer); }
    }
    _piece.arrived = result == Status::ok;
    return true;
}

/// `count` more blocks of the request are done, all of its last piece. true: that was the rest of it.
template <class Hardware> bool Host<Hardware>::goodBlocks(Request &request, uint32_t count)
{
    request.done += count;
    _progressAt = hardware.now() | 1;
    request.tries = 0;
    _refusals = 0;
    if (request.done == request.count) {
        wentWell(request.write);
        return true;
    }
    if (count >= kEnough) { request.since = hardware.now() | 1; }
    return false;
}

template <class Hardware> bool Host<Hardware>::end(Request &request, Status result)
{
    const Piece piece = _piece;
    const uint64_t began = _transferAt;
    _piece = {};
    _putOff = false;
    if (!request.since) { request.since = hardware.now() | 1; }
    _until = request.since + kRequestLimit;
    if (piece.armed) { hardware.write(kSignalEnable, 0); }
    if (result == Status::ok && !piece.arrived) { result = Status::timeout; }   // nobody has seen its end

    // The host complains of nothing but the time that a write takes: that says nothing yet against the card or the lines.
    const bool slow = piece.writes && piece.started && (result == Status::timeout || (result == Status::error && (_hostStatus & kErrors) == kDataTimeout));
    const bool doubt = slow && hardware.read(kAnswerToStop) & kCardErrors & ~(_atEnd ? kOutOfRange : 0);        // the reset of the lines may take that away

    // The host first, then the caller's memory: until then the DMA may go on.
    if (result != Status::ok && result != Status::refused) {
        freeLines();
        if (piece.writes && _mayStore) { _writeAt = hardware.now() | 1; }       // and so may the card have got something
    }
    if (piece.mapped && _dma && !_dead) {       // it has not confirmed that it is over, and after the sleep there is more time for that
        _kept = &request;
    } else if (piece.mapped) {
        if constexpr (requires { bool(hardware.unmap(request)); }) {
            if (!hardware.unmap(request) && result == Status::ok && !request.write) { result = Status::error; }     // the processor may still see what was there before
        } else {
            hardware.unmap(request);
        }
    }
    if (result == Status::refused) {
        if (_kept) { drop(); }
        return true;
    }
    // That the machine goes to sleep is no failure of the card, nor of its mode, and not one of the tries.
    auto putOff = [this, &result, &piece] {
        _putOff = result != Status::ok && _loss == Loss::none && (_kept || _owed || goesDown());
        if (_putOff && piece.writes && _mayStore) { _writeAt = hardware.now() | 1; }        // an answer that it still stores may have come too late to be seen
        return _putOff;
    };
    if (putOff()) { return false; }

    if (result == Status::ok && request.write) { result = stored(); }
    if (result == Status::ok && !request.write && !piece.direct) {
        const uint32_t length = piece.count * kBlockSize;
        hardware.flush(0, length);
        if constexpr (requires { bool(hardware.copyOut(request, uint64_t(0), length)); }) {
            if (!hardware.copyOut(request, request.done * kBlockSize, length)) { result = Status::error; }
        } else {
            hardware.copyOut(request, request.done * kBlockSize, length);
        }
    }
    if (result == Status::ok) {
        _settled = true;
        if (_failures) { _failures--; }
        return goodBlocks(request, piece.count);
    }
    if (putOff()) { return false; }

    bool lines = _lineFailed || (result == Status::timeout && piece.started), counts = true;     // begin() also says timeout if there is no time left for a try
    if (result == Status::cardError && request.write && _said & kProtected) {
        _refusals++;
        if (_refused) { takeNoWrites(); }                           // the second request to which it says that it is write-protected
    }
    if (piece.count && (result == Status::timeout || lines)) { _unanswered = _unanswered ? _unanswered : _transferAt; }
    if (_loss == Loss::none && !_restart && !_silentSince) {
        slowHost();
        settle();                   // if it does not work now, begin() goes on with it
        if (_silent) { counts = false; }                            // begin() waits for the card, and that is not one of the tries
        if (slow && _settled && _wasBusy) {
            const bool clean = _clean;                              // readBack() may ask again
            uint32_t good = readBack(request, piece.count);
            if (doubt || !clean) { good = 0; }                      // read all the same: an old error stays in 1Ch until the next transfer that ends well
            if (good == piece.count) { return goodBlocks(request, good); }      // it only took long to store. Nothing else speaks for that:
            if (good) {                                             // this one broke off, whatever the card did afterwards. What is there counts, and the rest is sent again
                request.done += good;
                _progressAt = hardware.now() | 1;
                counts = false;
            } else {
                _most = piece.count > 1 ? piece.count / 2 : 1;
            }
        }
    } else {
        counts = false;
    }
    // Errors that a slower clock may cure, unlike a transfer that does not end
    const bool curable = lines && !isSlowest() && (result == Status::noResponse || result == Status::cardError || (result == Status::error && _hostStatus & kErrors & ~kDataTimeout));
    // A mode that fails too often is given up, and the next one gets all its tries. There are only so many modes.
    if (!isSlowest() && lines && _settled) {
        _failures += kFailure;
        // No request ends with an error in a mode that may be the reason. If one more try like this one, or one that ends
        // with the time of its transfer, would leave no time for the step and a full try after it, the slowest mode is next.
        constexpr uint64_t full = kTransferTimeout * 1000;
        const uint64_t now = hardware.now(), spent = passed(request.since, now), took = piece.started && passed(began, now) > full ? passed(began, now) : full;
        if (_failures >= kTooMany || spent + took + kRestartLimit > kRequestLimit - full) {
            if (spent >= kLong) { _ruledOut |= kAllModes & ~only(Mode::defaultSpeed); }
            if (stepDown()) {
                request.tries = 0;
                counts = false;
            }
        }
    }
    if (goesDown() && _loss == Loss::none) {                        // it came just now: then the time that is over is not the request's
        _putOff = true;
        return false;
    }
    if (counts) { request.tries++; }
    const uint64_t time = hardware.now();
    const bool ends = _loss != Loss::none || (request.write && _noWrites) || request.tries >= kTries || over(time);
    if (ends) {
        const uint64_t lost = passed(_progressAt > request.since ? _progressAt : request.since, time);
        // A card that is slow, and gets something through at each try, still takes writes: what it loses in one request is not added to what it loses in the next.
        const bool onlySlow = request.write && _progressAt && lost < kLostTime;
        // Not if it is only the system that has no more time.
        if (time < __atomic_load_n(&_end, __ATOMIC_ACQUIRE)) { failed(request.write, curable || onlySlow ? 0 : lost); }
    } else if (counts && request.tries > 1) {
        pause(request.tries == 2 ? 10 : 100);                       // what disturbs the lines may need a moment to pass
    }
    return ends;
}

} // namespace SD

#endif /* SDHost_hpp */
