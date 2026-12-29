//
//  StereoStream.hpp
//  BroadcomBCM2712Sound
//
//  Copyright 2026 Alex Garcia
//  SPDX-License-Identifier: Apache-2.0
//
//  What both kinds of our devices offer to macOS: two channels of 16 bits in 32, at 48,000 and 44,100 Hz.
//

#ifndef StereoStream_hpp
#define StereoStream_hpp

#include <IOKit/audio/IOAudioDefines.h>
#include <IOKit/audio/IOAudioEngine.h>
#include <IOKit/audio/IOAudioStream.h>
#include <IOKit/IOBufferMemoryDescriptor.h>

namespace Sound {

inline constexpr uint32_t kStereoRates[] = { 48'000, 44'100 }, kStereoBits = 16, kStereoBytes = 8;       ///< The last one: a frame, in the ring and as macOS's floating point numbers

inline bool isStereoRate(const IOAudioSampleRate &rate) { return rate.fraction == 0 && (rate.whole == kStereoRates[0] || rate.whole == kStereoRates[1]); }

inline bool addStereo(IOAudioEngine *engine, IOBufferMemoryDescriptor *ring)
{
    auto *stream = OSTypeAlloc(IOAudioStream);
    if (stream == nullptr || !stream->initWithAudioEngine(engine, kIOAudioStreamDirectionOutput, 1)) {
        OSSafeReleaseNULL(stream);
        return false;
    }
    IOAudioStreamFormat format = { 2, kIOAudioStreamSampleFormatLinearPCM, kIOAudioStreamNumericRepresentationSignedInt, kStereoBits, 32, kIOAudioStreamAlignmentHighByte, kIOAudioStreamByteOrderLittleEndian, true, 0 };
    stream->setSampleBuffer(ring->getBytesNoCopy(), static_cast<UInt32>(ring->getLength()));
    for (const uint32_t hertz : kStereoRates) {
        const IOAudioSampleRate rate = { hertz, 0 };
        stream->addAvailableFormat(&format, &rate, &rate);
    }
    stream->setFormat(&format);
    const bool isAdded = engine->addAudioStream(stream) == kIOReturnSuccess;
    stream->release();
    return isAdded;
}

} // namespace Sound

#endif /* StereoStream_hpp */
