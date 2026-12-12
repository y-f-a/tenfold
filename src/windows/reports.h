#pragma once

#include "touch.h"

namespace tf {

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
