#pragma once

#include <android/looper.h>

#include <sys/poll.h>

#include <vector>

// A file descriptor registered with the looper.
struct LooperEvent {
    int fd = -1;
    int ident = -1;
    int events = 0;
    void *data = nullptr;
    ALooper_callbackFunc callback = nullptr;

    LooperEvent() = default;
    LooperEvent(int fd, int ident, int events, void *data, ALooper_callbackFunc callback)
        : fd(fd), ident(ident), events(events), data(data), callback(callback) {}

    void fill(int *outFd, void **outData) const {
        if (outFd)
            *outFd = fd;
        if (outData)
            *outData = data;
    }

    operator bool const() {
        return ident != -1;
    }
};

// Polls all registered file descriptors with a single poll() call and
// dispatches the ones that are ready.
//
// The callbacks of all ready descriptors are invoked, a descriptor without a
// callback ends the dispatch and its ident is returned.  The return value is
// the ident of such a descriptor, ALOOPER_POLL_CALLBACK if only callbacks
// were invoked and ALOOPER_POLL_TIMEOUT if nothing was ready at all.
//
// The timeout is always 0, the looper never blocks here.  `scratch` is used
// for the pollfd array, it is reused between the calls so that polling does
// not allocate.
inline int looperPollAll(std::vector<LooperEvent> &events, std::vector<pollfd> &scratch,
                         int *outFd, int *outEvents, void **outData) {
    scratch.clear();
    scratch.reserve(events.size());
    for (auto &&event : events) {
        scratch.push_back(pollfd{event.fd, (short) event.events, 0});
    }
    if (!scratch.empty())
        poll(scratch.data(), scratch.size(), 0);

    bool hasCallback = false;
    // The events are dispatched in the order they were registered, a callback
    // may register another descriptor, the loop is bounded by the number of
    // descriptors that were polled.
    for (size_t i = 0; i < scratch.size() && i < events.size(); i++) {
        auto &&event = events[i];
        short revents = scratch[i].revents;
        if (revents == 0)
            continue;
        if (event.callback) {
            hasCallback = true;
            event.callback(event.fd, event.events, event.data);
        } else {
            event.fill(outFd, outData);
            if (outEvents)
                *outEvents = revents;
            return event.ident;
        }
    }
    return hasCallback ? ALOOPER_POLL_CALLBACK : ALOOPER_POLL_TIMEOUT;
}
