//
//  SoundInterface.hpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What the display's port and the sound's device say to each other. The port belongs to the display driver, with the word that switches the picture's packets and the sound's: so that driver runs the
//  sound's steps (SoundPort.hpp), under the lock of its ports, and sets the sound up again after each change of mode. The sound's driver has the channel of the DMA and the ring.
//

#ifndef SoundInterface_hpp
#define SoundInterface_hpp

namespace Sound {

/// In the registry, on the port's service, before it is registered. Without the first there is no sound device
inline constexpr const char *kPortNumber = "HDMI Sound Port", *kPortEntrance = "HDMI Sound Entrance";      ///< 0 or 1; the place that the DMA writes to
/// callPlatformFunction() of the port. First parameter: the rate, or 0 for the end, before which the channel has to stand. In the dark it is kept for the waking, and the answer is good;
/// asked again there, it is kept again
inline constexpr const char *kPlay = "bcm2712-hdmi-sound-play";
/// The same. First parameter: null, or a uint32_t that is set to how often the port has been lit, unless the answer is kIOReturnBusy. kIOReturnSuccess once the port has been told to begin, also in the dark after that; kIOReturnNotReady again when it is somebody else's for good. Before that the channel must not run. Never waits: while a mode is being set up at either port, or a monitor's EDID is read, the answer is no, too.
/// It stays no if the port's begin failed at the lighting: so whoever waits asks kPlay again from time to time
inline constexpr const char *kReady = "bcm2712-hdmi-sound-ready";

} // namespace Sound

#endif /* SoundInterface_hpp */
