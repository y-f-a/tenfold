#include "platform.h"
#include <windows.h>
#include <mmsystem.h>
#include <mutex>

namespace tf {
namespace {

class WinMidi final : public MidiIO {
public:
    ~WinMidi() override { closeInput(); closeOutput(); }

    std::vector<DeviceInfo> listOutputs() const override {
        std::vector<DeviceInfo> ports;
        for (UINT i = 0; i < midiOutGetNumDevs(); ++i) {
            MIDIOUTCAPSW caps{};
            if (midiOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR)
                ports.push_back({std::to_string(i), QString::fromWCharArray(caps.szPname).toStdString()});
        }
        return ports;
    }
    std::vector<DeviceInfo> listInputs() const override {
        std::vector<DeviceInfo> ports;
        for (UINT i = 0; i < midiInGetNumDevs(); ++i) {
            MIDIINCAPSW caps{};
            if (midiInGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR)
                ports.push_back({std::to_string(i), QString::fromWCharArray(caps.szPname).toStdString()});
        }
        return ports;
    }
    bool openOutput(const std::string &id) override {
        closeOutput();
        bool valid = false;
        UINT index = QString::fromStdString(id).toUInt(&valid);
        if (!valid) return false;
        std::lock_guard lock(outputMutex);
        return midiOutOpen(&output, index, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR;
    }
    void closeOutput() override {
        std::lock_guard lock(outputMutex);
        if (output) {
            midiOutReset(output);
            midiOutClose(output);
            output = nullptr;
        }
    }
    bool outputOpen() const override { std::lock_guard lock(outputMutex); return output != nullptr; }
    bool openInput(const std::string &id, std::function<void(const MidiMessage &)> callback) override {
        closeInput();
        bool valid = false;
        UINT index = QString::fromStdString(id).toUInt(&valid);
        if (!valid) return false;
        receive = std::move(callback);
        if (midiInOpen(&input, index, reinterpret_cast<DWORD_PTR>(&onMidi),
                       reinterpret_cast<DWORD_PTR>(this), CALLBACK_FUNCTION) != MMSYSERR_NOERROR) return false;
        if (midiInStart(input) == MMSYSERR_NOERROR) return true;
        closeInput();
        return false;
    }
    void closeInput() override {
        if (input) {
            midiInStop(input);
            midiInReset(input);
            midiInClose(input);
            input = nullptr;
        }
        receive = {};
    }
    bool inputOpen() const override { return input != nullptr; }
    void send(const MidiMessage &msg) override {
        if (!msg.len || msg.len > 3) return;
        DWORD data = 0;
        for (int i = 0; i < msg.len; ++i) data |= DWORD(msg.data[i]) << (8 * i);
        std::lock_guard lock(outputMutex);
        if (output) midiOutShortMsg(output, data);
    }
private:
    static void CALLBACK onMidi(HMIDIIN, UINT kind, DWORD_PTR context, DWORD_PTR packed, DWORD_PTR) {
        if (kind != MIM_DATA) return;
        auto *self = reinterpret_cast<WinMidi *>(context);
        MidiMessage msg{};
        for (int i = 0; i < 3; ++i) msg.data[i] = uint8_t(packed >> (8 * i));
        const int status = msg.data[0];
        if (status < 0x80 || (status >= 0xf0 && status < 0xf8)) return;
        msg.len = status >= 0xf8 ? 1 : ((status >> 4) == 0xc || (status >> 4) == 0xd) ? 2 : 3;
        msg.t = monotonicSeconds();
        self->receive(msg);
    }
    mutable std::mutex outputMutex;
    HMIDIOUT output = nullptr;
    HMIDIIN input = nullptr;
    std::function<void(const MidiMessage &)> receive;
};
}
std::unique_ptr<MidiIO> platform::openMidi() { return std::make_unique<WinMidi>(); }
}
