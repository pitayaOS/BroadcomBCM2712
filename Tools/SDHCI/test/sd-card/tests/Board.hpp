// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// The board for the tests: the host, the pins and the memory behind IOKit's stand-in, so that the driver's own SDDriver.cpp runs, on the model that sd-card-host is tested with;
// and the thread that lets time pass and interrupts come.

#ifndef Board_hpp
#define Board_hpp

#include "Kernel.hpp"
#include <array>
#include "SDModel.hpp"
#include "BroadcomBCM2712SDHCI.hpp"

struct Board {
    static constexpr uint64_t kHost = 0x1000fff000, kPins = 0x107d517c00;

    uint64_t hostAt = kHost, pinsAt = kPins;
    std::mutex lock;                                        ///< of all here that is not atomic
    SDModel model;
    IOService *node = new IOService;                        ///< with its properties
    IOService *arm = new IOService;                         ///< the bus above it
    IOService *loader = new IOService;                      ///< /chosen/bootloader
    IOService *gpio = new IOService;                        ///< /arm-io/gpio
    bool noGpio = false;                                    ///< It is not there
    bool simulator = false;                                 ///< Host and pins are elsewhere, and there are no pins
    std::function<void()> look;                             ///< Called at each access to the host's registers, with the lock held
    uint64_t reach = 0;                                     ///< So much of the host's page is mapped
    int hosts = 0, pins = 0, buffers = 0, prepared = 0;     ///< Maps and buffers that there are
    int failMap = 0;                                        ///< The how-many-th map fails
    bool bufferPrepares = true, bufferInOnePiece = true;
    IOReturn bufferFlushes = kIOReturnSuccess;
    enum { right, nothing, onlyWrites, firstPage, onlyMuch } flushes = right;       ///< What the kernel's flush really does. It always says that it went well
    std::vector<uint8_t> before = std::vector<uint8_t>(SDModel::kAll);
    int windows = 0;                                        ///< Maps of the buffer past the caches
    IOBufferMemoryDescriptor *buffer = nullptr;
    uint64_t bufferAt = SDModel::kAddress;
    IOMemoryDescriptor *mapped = nullptr;                   ///< whose memory is ready for DMA
    std::atomic<bool> deaf { false };                       ///< No interrupt arrives: also while the machine sleeps
    std::atomic<int> lose { 0 };                            ///< So many ends arrive without one
    std::atomic<uint64_t> late { 0 };                       ///< By so much, in nanoseconds of the kernel's
    std::atomic<unsigned> noise { 0 };                      ///< Interrupts that belong to nothing: so many each time that all threads wait, before time goes on. However busy the Mac is, they come
    std::atomic<unsigned> falseAmid { 0 }, falseElse { 0 }; ///< So many came while the host had a transfer to end, and at other times
    std::atomic<unsigned> reads { 0 }, maps { 0 };
    std::atomic<bool> running { true };
    std::thread clock;

    Board();
    ~Board();
    Board(const Board &) = delete;
    void run();
    void publish() { standin::micros = start + model.now; } ///< with the lock held
    void setTree(const char *name, std::vector<uint8_t> bytes, IOService *where = nullptr);
    void chip(const char *text) { setTree("pin-layout", std::vector<uint8_t>(text, text + strlen(text) + 1), gpio); }
    /// Whether the machine was started from the card
    void started(bool yes) { setTree("boot-mode", { 0, 0, 0, uint8_t(yes ? 1 : 6) }, loader); }
    const uint64_t start = standin::micros;
};
extern Board *theBoard;

#endif /* Board_hpp */
