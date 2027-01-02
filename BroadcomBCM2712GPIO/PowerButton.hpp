//
//  PowerButton.hpp
//  BroadcomBCM2712GPIO
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  The Raspberry Pi 5's power button: line 20 of the GPIO block, in the data register of its first bank, and 0 while it is pressed. Read on a
//  C1 and on a D0 with nobody at the button, where the bit is 1. Nothing here or in the driver writes to the line: it is only read.
//

#ifndef PowerButton_hpp
#define PowerButton_hpp

#include <stdint.h>

namespace PowerButton {

constexpr uint32_t kLine = 20;

constexpr bool isPressed(uint32_t data) {                     // the first bank's data register
    return (data >> kLine & 1) == 0;
}

// Which press wakes the Pi: one that begins in the sleep. A button that is still down from before has to be let go first, so neither the
// press with which somebody puts the Pi to sleep nor something that lies on the button wakes it.
class Wake {
public:
    void sleepBegins() { fLetGo = false; }

    // One look in the sleep, at the data register. True: wake up.
    bool look(uint32_t data) {
        if (isPressed(data)) return fLetGo;
        fLetGo = true;
        return false;
    }

private:
    bool fLetGo = false;                                      // in this sleep
};

} // namespace PowerButton

#endif /* PowerButton_hpp */
