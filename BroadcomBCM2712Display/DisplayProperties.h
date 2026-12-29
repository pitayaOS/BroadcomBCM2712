// Copyright 2026 Alex Garcia
// SPDX-License-Identifier: Apache-2.0

// What macOS reads about a display in the registry. The order: Prepare once; then for each monitor SetMonitor, SetMode (again at each change), ClearMonitor.
// One thread at a time for one display, never from an interrupt. Nothing that is passed is kept, and nothing is logged.

#pragma once

#include <stdint.h>

class IORegistryEntry;

struct DisplayPlace {
    uint32_t number;            // the output: 0 or 1
    bool isMain;                // macOS's main display; not always output 0
    bool isFirmwareScreen;      // the picture that the firmware set up
    const char *uuid;           // 36 characters, another one for each output, the same at each start
};

struct DisplayLimits {          // of one picture
    uint32_t maxWidth, maxHeight, maxPixels;
    bool takesFilms;            // YUV layers
};

struct DisplayAxis {            // pixels or lines
    uint32_t active, front, sync, back;
    bool isPositive;            // the sync pulse's sign
};

struct DisplayMode {
    uint32_t id;                // unique in the list, never 0
    DisplayAxis h, v;
    uint32_t clock;             // pixels a second, blanking included. 0: not known
    uint32_t rate;              // pictures a second, 16 bits after the point. Never 0
    bool isPreferred;           // the monitor's own first choice; at most one
};

struct DisplayMonitor {
    bool hasEDID;               // false: everything up to heightCm is ignored
    uint16_t maker;             // the EDID's bytes 8 and 9, the first one high
    char makerLetters[4];
    uint16_t product;
    uint32_t serial;            // 0: it says none
    char name[14], serialText[14];  // printable ASCII, ended by 0; may be empty
    uint8_t week;               // as in the EDID; 0: it says none
    uint16_t year;              // the whole year
    bool isModelYear;           // `year` is the model's, not when it was made
    uint8_t widthCm, heightCm;  // one of them 0: no size
    uint32_t colorID;           // of the one form of colour. Never 0
    uint32_t modeCount;         // 1 to 32, the best one first
    const DisplayMode *modes;
};

// The three that publish say false if memory is missing, a property is refused, or a "never" above is broken. The registry is then as it was before the call.

/// The limits. They stay as long as the object lives.
bool displayPropertiesPrepare(IORegistryEntry *display, const DisplayPlace &, const DisplayLimits &);

/// The monitor with its modes and its colour. `*widthCm`: the width that was published, 0 if none.
bool displayPropertiesSetMonitor(IORegistryEntry *display, const DisplayPlace &, const DisplayMonitor &, uint32_t *widthCm);

/// The mode that is set
bool displayPropertiesSetMode(IORegistryEntry *display, const DisplayMode &);

/// Takes the monitor and its mode away. Needs no memory, and does nothing if there is none.
void displayPropertiesClearMonitor(IORegistryEntry *display);
