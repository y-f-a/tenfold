#pragma once

#include <windows.h>

namespace tf {

// Auto-reset event shared by the device worker and its owner.
class WinEvent {
public:
    WinEvent() = default;
    WinEvent(const WinEvent &) = delete;
    WinEvent &operator=(const WinEvent &) = delete;
    ~WinEvent() {
        if (handle)
            CloseHandle(handle);
    }

    HANDLE const handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
};

}
