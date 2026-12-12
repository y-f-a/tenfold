// Precision Touchpad digitizer reports. Windows can continue to process its
// desktop gestures while a foreground application reads the raw contacts.
#include "platform.h"
#include "event.h"
#include "reports.h"
#include "pointer.h"
#include <QAbstractNativeEventFilter>
#include <QGuiApplication>
#include <QTimer>
#include <QWindow>
#include <windows.h>
extern "C" {
#include <hidsdi.h>
}
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>

namespace tf {
namespace {
constexpr USAGE digitizer = 0x0d, touchpad = 0x05, finger = 0x22;
constexpr USAGE tip = 0x42, confidence = 0x47, contactId = 0x51, contactCount = 0x54, scanTime = 0x56;
constexpr USAGE desktop = 1, axisX = 0x30, axisY = 0x31;

// Keep the cursor inside the foreground client area, even when returning
// from another application with the pointer on a different monitor.
struct WindowsCursor {
    HWND owner = nullptr;
    RECT pixel{};

    bool pin() {
        HWND hwnd = GetForegroundWindow();
        POINT at{}, origin{};
        RECT area{};
        if (!hwnd || hwnd != GetFocus() || !GetCursorPos(&at) ||
            !GetClientRect(hwnd, &area) || IsRectEmpty(&area) || !ClientToScreen(hwnd, &origin))
            return false;
        OffsetRect(&area, origin.x, origin.y);
        if (!PtInRect(&area, at))
            at = {(area.left + area.right) / 2, (area.top + area.bottom) / 2};
        pixel = {at.x, at.y, at.x + 1, at.y + 1};
        if (WindowFromPoint(at) != hwnd || !ClipCursor(&pixel)) return false;
        owner = hwnd;
        return true;
    }
    void unpin() {
        // Another foreground app may already have installed its own clip.
        RECT current{};
        if (!GetClipCursor(&current) || EqualRect(&current, &pixel)) ClipCursor(nullptr);
        owner = nullptr;
    }
    int show(bool visible) { return ShowCursor(visible); }
};

struct Axis {
    LONG low = 0, high = 0;
    double physical = 0;
    ULONG units = 0;
    float unit(ULONG value) const { return float(double(value) - low) / float(high - low); }
};

struct Device {
    HANDLE handle = nullptr;
    std::string id;
};

std::vector<Device> devices() {
    UINT count = 0;
    if (GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST)) != 0 || !count) return {};
    std::vector<RAWINPUTDEVICELIST> list(count);
    count = GetRawInputDeviceList(list.data(), &count, sizeof(RAWINPUTDEVICELIST));
    if (count == UINT(-1)) return {};
    std::vector<Device> result;
    for (UINT i = 0; i < count; ++i) {
        if (list[i].dwType != RIM_TYPEHID) continue;
        RID_DEVICE_INFO info{};
        UINT size = info.cbSize = sizeof(info);
        HANDLE h = list[i].hDevice;
        if (GetRawInputDeviceInfoW(h, RIDI_DEVICEINFO, &info, &size) == UINT(-1) ||
            info.hid.usUsagePage != digitizer || info.hid.usUsage != touchpad) continue;
        UINT n = 0;
        GetRawInputDeviceInfoW(h, RIDI_DEVICENAME, nullptr, &n);
        std::vector<wchar_t> path(n + 1);
        if (GetRawInputDeviceInfoW(h, RIDI_DEVICENAME, path.data(), &n) != UINT(-1))
            result.push_back({h, QString::fromWCharArray(path.data()).toStdString()});
    }
    return result;
}

class RawPad final : public Pad, private QAbstractNativeEventFilter {
public:
    explicit RawPad(FrameSink *sink) : sink(sink) {
        rescan();
        // Also cover device loss and native file dialogs, which can take
        // focus while Qt still considers the application active.
        QObject::connect(&watch, &QTimer::timeout, &watch, [this] { syncPointer(); });
        QCoreApplication::instance()->installNativeEventFilter(this);
    }
    ~RawPad() override {
        QCoreApplication::instance()->removeNativeEventFilter(this);
        stop();
    }
    bool found() const override { return selected.handle; }
    bool needsPermission() const override { return false; }
    std::string name() const override { return "Precision Touchpad (Windows gestures active)"; }
    float aspect() const override { return shape; }
    Status status() const override { return state; }
    std::string error() const override {
        if (pointerFailed) return "Could not lock the pointer. Bring tenfold to the front and retry.";
        return state == Failed ? "Cannot read complete Precision Touchpad contact reports." : "";
    }
    std::vector<DeviceInfo> listDevices() const override {
        std::vector<DeviceInfo> result;
        for (const auto &d : devices())
            result.push_back({d.id, "Precision Touchpad " + std::to_string(result.size() + 1), result.empty()});
        return result;
    }
    std::string deviceId() const override { return selected.id; }
    bool selectDevice(const std::string &id) override {
        const bool wasPlaying = state == Grabbed;
        stop();
        wanted = id;
        rescan();
        if (wasPlaying) grab(true);
        return found();
    }
    bool rescan() override {
        if (worker.joinable()) {
            if (state != Failed) return false;
            stop();
        }
        Device previous = selected;
        selected = {};
        for (const auto &d : devices()) {
            if (wanted.empty() || wanted == d.id) { selected = d; break; }
        }
        if (previous.handle == selected.handle) return false;
        state = Idle;
        return true;
    }
    void start() override { state = found() ? Ready : Failed; }
    void grab(bool on) override {
        if (!on) { stop(); return; }
        if (!found() || state == Grabbed) return;
        stop();
        state = Starting;
        if (!started.handle) {
            state = Failed;
            return;
        }
        worker = std::thread([this] { read(); });
        WaitForSingleObject(started.handle, INFINITE);
        if (state == Grabbed) {
            sink->setAspect(shape);
            watch.start(50);
            syncPointer();
        }
    }
    void stop() override {
        watch.stop();
        releasePointer();
        pointerFailed = false;
        if (worker.joinable()) {
            if (HWND hwnd = window.load()) PostMessageW(hwnd, WM_CLOSE, 0, 0);
            worker.join();
        }
        window = nullptr;
        state = Idle;
    }
    Contacts::Calibration calibration() const override {
        std::lock_guard lock(mutex);
        return contacts.calibration();
    }
    void setCalibration(const Contacts::Calibration &c) override {
        std::lock_guard lock(mutex);
        if (c.learned) contacts.setCalibration(c);
        else contacts.resetCalibration();
    }
private:
    void releasePointer() {
        if (playing.exchange(nullptr)) {
            if (HWND hwnd = window.load()) PostMessageW(hwnd, WM_APP, 0, 0);
        }
        pointer.release();
    }

    void syncPointer() {
        if (state != Grabbed) {
            watch.stop();
            releasePointer();
            return;
        }
        QWindow *focus = QGuiApplication::focusWindow();
        HWND hwnd = focus && focus->isVisible() ? reinterpret_cast<HWND>(focus->winId()) : nullptr;
        if (cursor.owner != hwnd) releasePointer();
        if (!hwnd || GetForegroundWindow() != hwnd || GetFocus() != hwnd ||
            !IsWindowEnabled(hwnd) || IsIconic(hwnd)) {
            releasePointer();
            return;
        }
        if (!pointer.take()) {
            stop();
            pointerFailed = true;
            state = Failed;
            return;
        }
        playing = hwnd;
    }

    bool nativeEventFilter(const QByteArray &type, void *message, qintptr *result) override {
        if (!pointer.active() || type != "windows_generic_MSG") return false;
        const MSG &msg = *static_cast<MSG *>(message);
        if (msg.hwnd != cursor.owner) return false;
        if (msg.message == WM_KILLFOCUS || msg.message == WM_DESTROY ||
            msg.message == WM_MOVE || msg.message == WM_SIZE ||
            (msg.message == WM_ENABLE && !msg.wParam) ||
            (msg.message == WM_ACTIVATEAPP && !msg.wParam)) {
            releasePointer();
            return false;
        }
        // All pointing devices share the hidden pointer. A tap must never
        // click the control underneath it, even on a driver without tags.
        if (msg.message < WM_MOUSEFIRST || msg.message > WM_MOUSELAST) return false;
        if (result) *result = 0;
        return true;
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        if (message == WM_NCCREATE) {
            auto *create = reinterpret_cast<CREATESTRUCTW *>(l);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        auto *self = reinterpret_cast<RawPad *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self && message == WM_APP) {
            // Focus can pass to a file picker without stopping the worker.
            // End any notes held before focus changed.
            self->lift();
            return 0;
        }
        if (self && message == WM_INPUT) self->input(reinterpret_cast<HRAWINPUT>(l));
        if (self && message == WM_INPUT_DEVICE_CHANGE && w == GIDC_REMOVAL &&
            reinterpret_cast<HANDLE>(l) == self->selected.handle) {
            self->state = Failed;
            DestroyWindow(hwnd);
            return 0;
        }
        if (message == WM_DESTROY) {
            if (self) self->window = nullptr;
            PostQuitMessage(0);
        }
        return DefWindowProcW(hwnd, message, w, l);
    }

    bool describe() {
        UINT size = 0;
        GetRawInputDeviceInfoW(selected.handle, RIDI_PREPARSEDDATA, nullptr, &size);
        if (!size) return false;
        descriptor.resize(size);
        if (GetRawInputDeviceInfoW(selected.handle, RIDI_PREPARSEDDATA, descriptor.data(), &size) == UINT(-1))
            return false;
        data = reinterpret_cast<PHIDP_PREPARSED_DATA>(descriptor.data());
        HIDP_CAPS caps{};
        if (HidP_GetCaps(data, &caps) != HIDP_STATUS_SUCCESS) return false;
        ULONG n = caps.NumberLinkCollectionNodes;
        std::vector<HIDP_LINK_COLLECTION_NODE> nodes(n);
        if (HidP_GetLinkCollectionNodes(nodes.data(), &n, data) != HIDP_STATUS_SUCCESS) return false;
        fingers.clear();
        for (USHORT i = 0; i < n; ++i)
            if (nodes[i].LinkUsagePage == digitizer && nodes[i].LinkUsage == finger) fingers.push_back(i);
        if (fingers.empty()) return false;
        auto axis = [&](USAGE page, USAGE usage) {
            USHORT count = 1;
            HIDP_VALUE_CAPS v{};
            if (HidP_GetSpecificValueCaps(HidP_Input, page, fingers.front(), usage, &v, &count, data) == HIDP_STATUS_SUCCESS) {
                int exponent = int(v.UnitsExp & 15);
                if (exponent >= 8) exponent -= 16;
                return Axis{v.LogicalMin, v.LogicalMax,
                            (double(v.PhysicalMax) - v.PhysicalMin) * std::pow(10.0, exponent), v.Units};
            }
            return Axis{};
        };
        x = axis(desktop, axisX);
        y = axis(desktop, axisY);
        pressure = axis(digitizer, 0x30);
        const Axis width = axis(digitizer, 0x48);
        if (x.high <= x.low || y.high <= y.low) return false;
        shape = 1.6f;
        if (x.physical > 0 && y.physical > 0 && x.units == y.units)
            shape = float(x.physical / y.physical);
        std::lock_guard lock(mutex);
        contacts.setScale(width.high - width.low, pressure.high - pressure.low);
        return true;
    }

    void read() {
        WNDCLASSW cls{};
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpfnWndProc = proc;
        cls.lpszClassName = L"TenfoldRawPad";
        RegisterClassW(&cls);
        HWND hwnd = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, cls.hInstance, this);
        RAWINPUTDEVICE device{digitizer, touchpad, RIDEV_INPUTSINK | RIDEV_DEVNOTIFY, hwnd};
        if (!hwnd || !describe() || !RegisterRawInputDevices(&device, 1, sizeof(device))) {
            if (hwnd) DestroyWindow(hwnd);
            state = Failed;
            SetEvent(started.handle);
            return;
        }
        window = hwnd;
        reports = {};
        state = Grabbed;
        SetEvent(started.handle);
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
        device.dwFlags = RIDEV_REMOVE;
        device.hwndTarget = nullptr;
        RegisterRawInputDevices(&device, 1, sizeof(device));
        lift();
        window = nullptr;
    }

    void lift() {
        reports = {};
        Frame frame;
        frame.t = monotonicSeconds();
        sink->frame(frame);
    }

    void input(HRAWINPUT raw) {
        HWND owner = playing.load();
        if (!owner || owner != GetForegroundWindow()) return;
        UINT size = 0;
        if (GetRawInputData(raw, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0) return;
        bytes.resize(size);
        if (GetRawInputData(raw, RID_INPUT, bytes.data(), &size, sizeof(RAWINPUTHEADER)) != size) return;
        auto *input = reinterpret_cast<RAWINPUT *>(bytes.data());
        if (input->header.dwType != RIM_TYPEHID || input->header.hDevice != selected.handle) return;
        RAWHID &hid = input->data.hid;
        for (DWORD i = 0; i < hid.dwCount; ++i)
            report(reinterpret_cast<char *>(hid.bRawData) + i * hid.dwSizeHid, hid.dwSizeHid);
    }

    void report(char *report, ULONG length) {
        auto get = [&](USAGE page, USHORT collection, USAGE usage, ULONG &value) {
            return HidP_GetUsageValue(HidP_Input, page, collection, usage, &value, data, report, length) == HIDP_STATUS_SUCCESS;
        };
        ULONG count = 0, scan = 0;
        if (!get(digitizer, 0, contactCount, count) || !get(digitizer, 0, scanTime, scan)) return;
        // A hybrid device puts the total in its first report and zero in
        // continuation reports. Count includes the slots reporting a lift.
        std::unique_lock lock(mutex);
        if (reports.begin(count, scan, monotonicSeconds())) contacts.beginFrame();
        for (USHORT slot : fingers) {
            if (!reports.remaining) break;
            ULONG id = 0, px = 0, py = 0;
            if (!get(digitizer, slot, contactId, id)) continue;
            reports.slot();
            USAGE buttons[32]{};
            ULONG n = 32;
            if (HidP_GetUsages(HidP_Input, digitizer, slot, buttons, &n, data, report, length) != HIDP_STATUS_SUCCESS ||
                std::find(buttons, buttons + n, tip) == buttons + n ||
                std::find(buttons, buttons + n, confidence) == buttons + n) continue;
            if (!get(desktop, slot, axisX, px) || !get(desktop, slot, axisY, py)) continue;
            ULONG w = 0, h = 0, p = 0;
            get(digitizer, slot, 0x48, w);
            get(digitizer, slot, 0x49, h);
            get(digitizer, slot, 0x30, p);
            reports.touch(contacts.touch(id, x.unit(px), 1 - y.unit(py), w, h, 0, float(p) - pressure.low));
        }
        USAGE buttons[8]{};
        ULONG n = 8;
        if (HidP_GetUsages(HidP_Input, 9, 0, buttons, &n, data, report, length) == HIDP_STATUS_SUCCESS)
            reports.frame.button = std::find(buttons, buttons + n, USAGE(1)) != buttons + n;
        lock.unlock();
        if (!reports.remaining) sink->frame(reports.frame);
    }

    FrameSink *sink;
    Device selected;
    std::string wanted;
    std::atomic<Status> state{Idle};
    std::atomic<HWND> window{nullptr};
    WinEvent started;
    std::thread worker;
    std::vector<BYTE> descriptor, bytes;
    PHIDP_PREPARSED_DATA data = nullptr;
    std::vector<USHORT> fingers;
    Axis x, y, pressure;
    std::atomic<float> shape{1.6f};
    mutable std::mutex mutex;
    Contacts contacts;
    ContactReports reports;
    WindowsCursor cursor;
    PlayingPointer<WindowsCursor> pointer{cursor};
    QTimer watch;
    std::atomic<HWND> playing{nullptr};
    bool pointerFailed = false;
};
}
std::unique_ptr<Pad> platform::openPad(FrameSink *sink) { return std::make_unique<RawPad>(sink); }
}
