#pragma once

#include <algorithm>
#include <chrono>
#include <climits>
#include <thread>

namespace audio {

// The time the audio device needs to play the bytes that are queued above
// the limit.
inline std::chrono::microseconds audioQueueDrainTime(int queuedBytes, int maxBufferLen,
                                                      int bytesPerSecond) {
    if (queuedBytes <= maxBufferLen || bytesPerSecond <= 0)
        return std::chrono::microseconds(0);
    int64_t excess = (int64_t) queuedBytes - maxBufferLen;
    return std::chrono::microseconds(excess * 1000000 / bytesPerSecond);
}

// Waits until the audio queue is below the limit.
//
// `queued` returns the number of bytes that are queued in the audio stream.
// The wait does not poll: the time the device needs to drain the queue is
// computed from the queue size and the sample rate, so the thread sleeps for
// exactly as long as the device needs.
//
// If the queue does not shrink at all, the device is probably not playing
// (or it was suspended).  The minimum sleep is then doubled, so that a stuck
// device cannot turn the wait into a hot loop.  As soon as the queue shrinks
// again, the minimum sleep goes back to its normal value.
template <class QueuedSize>
void waitForAudioQueue(QueuedSize queued, int maxBufferLen, int bytesPerSecond) {
    constexpr std::chrono::microseconds minSleep(100);
    constexpr std::chrono::microseconds maxSleep(5000);
    std::chrono::microseconds sleep = minSleep;
    int lastQueued = INT_MAX;
    while (true) {
        int queuedBytes = queued();
        if (queuedBytes <= maxBufferLen)
            return;
        auto drainTime = audioQueueDrainTime(queuedBytes, maxBufferLen, bytesPerSecond);
        auto wait = std::min(std::max(drainTime, sleep), maxSleep);
        std::this_thread::sleep_for(wait);
        if (queuedBytes >= lastQueued) {
            // The queue did not shrink, back off.
            sleep = std::min(sleep * 2, maxSleep);
        } else {
            sleep = minSleep;
        }
        lastQueued = queuedBytes;
    }
}

} // namespace audio
