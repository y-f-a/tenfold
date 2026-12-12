#pragma once

#include "touch.h"
#include <atomic>

namespace tf {

// On systems without touchpad message tagging, a tap can generate a
// normal mouse press just after the last finger lifts. Never delay the
// musical frame or suppress a release from an existing mouse drag.
class TouchpadClicks {
public:
    void observe(const Frame &frame) {
        const bool down = frame.count || frame.button;
        if (down || held) until = frame.t + 0.150;
        held = down;
    }
    bool suppressPress(double now, bool identifiedMouse) const {
        return !identifiedMouse && now < until.load();
    }
    void reset() {
        held = false;
        until = 0;
    }
private:
    bool held = false; // Raw input thread only, reset after joining.
    std::atomic<double> until{0};
};

// A Precision Touchpad frame can span several HID reports. The first report
// gives the number of slots, including lifts. Continuations carry zero.
class ContactReports {
public:
    bool begin(unsigned count, unsigned scan, double time) {
        // A zero count on the next scan releases the last touch even if
        // a continuation was lost. All slots in one scan share its time.
        if (count == 0 && remaining && scan == scanTime) return false;
        scanTime = scan;
        frame = {};
        frame.t = time;
        remaining = count;
        return true;
    }
    void slot() { --remaining; }
    void touch(const Touch &t) {
        if (frame.count < int(frame.touches.size())) frame.touches[frame.count++] = t;
    }
    Frame frame;
    unsigned remaining = 0;
private:
    unsigned scanTime = 0;
};

}
