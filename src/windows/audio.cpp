// Event-driven shared-mode WASAPI. The studio stays at its own rate while the
// Windows audio engine converts to the endpoint format if needed.
#include "platform.h"
#include "event.h"
#include "studio.h"

#include <windows.h>
#include <initguid.h>
#include <audioclient.h>
#include <avrt.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cstdio>
#include <mutex>
#include <thread>

// Older MinGW headers omit these shared-mode flags from audioclient.h.
#ifndef AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000
#define AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY 0x08000000
#endif

namespace tf {
namespace {
using Microsoft::WRL::ComPtr;

struct Apartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};

std::string failure(const char *what, HRESULT hr) {
    return QString("%1 (WASAPI 0x%2)").arg(what).arg(ULONG(hr), 8, 16, QLatin1Char('0')).toStdString();
}

HRESULT enumerator(ComPtr<IMMDeviceEnumerator> &devices) {
    return CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&devices));
}

std::string idOf(IMMDevice *device) {
    LPWSTR id = nullptr;
    if (!device || FAILED(device->GetId(&id))) return {};
    const auto name = QString::fromWCharArray(id).toStdString();
    CoTaskMemFree(id);
    return name;
}

std::vector<DeviceInfo> list(EDataFlow flow) {
    Apartment apt;
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDeviceCollection> all;
    if (FAILED(enumerator(devices)) || FAILED(devices->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &all))) return {};
    ComPtr<IMMDevice> primary;
    devices->GetDefaultAudioEndpoint(flow, eConsole, &primary);
    const auto defaultId = idOf(primary.Get());
    UINT count = 0;
    all->GetCount(&count);
    std::vector<DeviceInfo> result;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(all->Item(i, &dev))) continue;
        const auto id = idOf(dev.Get());
        auto name = id;
        ComPtr<IPropertyStore> props;
        PROPVARIANT value{};
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) &&
            SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR)
            name = QString::fromWCharArray(value.pwszVal).toStdString();
        PropVariantClear(&value);
        result.push_back({id, name, id == defaultId});
    }
    return result;
}

struct Stream {
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    UINT32 frames = 0;

    float latencyMs() const {
        REFERENCE_TIME latency = 0;
        return client && SUCCEEDED(client->GetStreamLatency(&latency)) ? float(latency) / 10000 : 0;
    }

    HRESULT open(IMMDeviceEnumerator *devices, EDataFlow flow, const std::string &id, int rate,
                 HANDLE event, UINT32 requested = 0) {
        HRESULT hr = id.empty() ? devices->GetDefaultAudioEndpoint(flow, eConsole, &device)
                                : devices->GetDevice(QString::fromStdString(id).toStdWString().c_str(), &device);
        if (FAILED(hr)) return hr;
        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                              reinterpret_cast<void **>(client.GetAddressOf()));
        if (FAILED(hr)) return hr;
        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        format.nChannels = flow == eRender ? 2 : 1;
        format.nSamplesPerSec = rate;
        format.wBitsPerSample = 32;
        format.nBlockAlign = format.nChannels * sizeof(float);
        format.nAvgBytesPerSec = rate * format.nBlockAlign;
        const DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY |
                            (event ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0);
#ifdef __IAudioClient3_INTERFACE_DEFINED__
        // Low-latency periods are only available for formats the shared
        // engine accepts directly. Other endpoints need format conversion.
        ComPtr<IAudioClient3> lowLatency;
        if (requested && SUCCEEDED(client.As(&lowLatency))) {
            UINT32 usual, step, minimum, maximum;
            hr = lowLatency->GetSharedModeEnginePeriod(&format, &usual, &step, &minimum, &maximum);
            if (SUCCEEDED(hr) && step) {
                const UINT32 period = std::clamp(((requested + step - 1) / step) * step, minimum, maximum);
                hr = lowLatency->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period, &format, nullptr);
                if (SUCCEEDED(hr)) {
                    hr = client->SetEventHandle(event);
                    return SUCCEEDED(hr) ? client->GetBufferSize(&frames) : hr;
                }
                lowLatency.Reset();
                client.Reset();
                hr = device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                                      reinterpret_cast<void **>(client.GetAddressOf()));
                if (FAILED(hr)) return hr;
            }
        }
#endif
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, &format, nullptr);
        if (SUCCEEDED(hr) && event) hr = client->SetEventHandle(event);
        if (SUCCEEDED(hr)) hr = client->GetBufferSize(&frames);
        return hr;
    }
};

class WindowsAudio final : public Audio {
public:
    explicit WindowsAudio(Studio *studio) : studio(studio) {}
    ~WindowsAudio() override { stop(); }
    bool start() override {
        stop();
        stopping = false;
        if (!wake.handle || !started.handle) {
            std::lock_guard lock(mutex);
            outputError = "Cannot create audio events.";
            return false;
        }
        worker = std::thread([this] { run(); });
        WaitForSingleObject(started.handle, INFINITE);
        return running();
    }
    void stop() override {
        stopping = true;
        SetEvent(wake.handle);
        if (worker.joinable()) worker.join();
        ResetEvent(wake.handle);
    }
    bool running() const override { return live; }
    int quantum() const override { return block; }
    int rate() const override { return int(studio->sampleRate()); }
    std::string error() const override { std::lock_guard lock(mutex); return outputError; }
    std::string inputError() const override { std::lock_guard lock(mutex); return micError; }
    std::vector<DeviceInfo> listOutputs() const override { return list(eRender); }
    std::vector<DeviceInfo> listInputs() const override { return list(eCapture); }
    int targetQuantum() const override { return requested; }
    std::string outputDevice() const override { return output; }
    std::string inputDevice() const override { return input; }
    bool configure(const std::string &out, const std::string &in, int buffer) override {
        const bool restart = worker.joinable();
        stop();
        requested = std::clamp(buffer, 64, 512);
        output = out;
        input = in;
        return !restart || start();
    }

private:
    void run() {
        Apartment apt;
        ComPtr<IMMDeviceEnumerator> devices;
        Stream out, in;
        WinEvent ready;
        ComPtr<IAudioRenderClient> render;
        ComPtr<IAudioCaptureClient> capture;
        HRESULT hr = apt.result;
        if (SUCCEEDED(hr)) hr = enumerator(devices);
        if (SUCCEEDED(hr)) hr = ready.handle ? out.open(devices.Get(), eRender, output, rate(), ready.handle, requested) : E_FAIL;
        if (SUCCEEDED(hr)) hr = out.client->GetService(IID_PPV_ARGS(&render));
        // Prime the endpoint before starting it. Finish device discovery
        // before the first callback deadline.
        BYTE *initial = nullptr;
        if (SUCCEEDED(hr)) hr = render->GetBuffer(out.frames, &initial);
        if (SUCCEEDED(hr)) hr = render->ReleaseBuffer(out.frames, AUDCLNT_BUFFERFLAGS_SILENT);
        if (FAILED(hr)) {
            std::lock_guard lock(mutex);
            outputError = failure("Cannot open audio output", hr);
            SetEvent(started.handle);
            return;
        }
        ComPtr<IPropertyStore> props;
        PROPVARIANT value{};
        int kind = StudioView::OutputUnknown;
        if (SUCCEEDED(out.device->OpenPropertyStore(STGM_READ, &props)) &&
            SUCCEEDED(props->GetValue(PKEY_AudioEndpoint_FormFactor, &value)) && value.vt == VT_UI4) {
            if (value.ulVal == Speakers) kind = StudioView::OutputSpeakers;
            if (value.ulVal == Headphones || value.ulVal == Headset) kind = StudioView::OutputHeadphones;
        }
        PropVariantClear(&value);
        studio->setOutput(kind);
        // Microphone permission and playback are independent.
        HRESULT mic = in.open(devices.Get(), eCapture, input, rate(), nullptr);
        if (SUCCEEDED(mic)) mic = in.client->GetService(IID_PPV_ARGS(&capture));
        std::vector<float> silence(in.frames, 0.0f);
        const float inputMs = in.latencyMs(), outputMs = out.latencyMs();
        if (SUCCEEDED(mic)) mic = in.client->Start();
        if (FAILED(mic)) capture.Reset();
        hr = out.client->Start();
        {
            std::lock_guard lock(mutex);
            micError = FAILED(mic) ? failure("Cannot open microphone", mic) : "";
            outputError = FAILED(hr) ? failure("Cannot start audio output", hr) : "";
        }
        if (FAILED(hr)) {
            if (capture) in.client->Stop();
            SetEvent(started.handle);
            return;
        }
        studio->setInput(capture ? StudioView::InputConnecting : StudioView::InputFailed, inputMs, outputMs);
        studio->setTimeOrigin(monotonicSeconds() - double(studio->samples()) / rate());
        flushDenormals();
        DWORD task = 0;
        HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
        HANDLE events[] = {wake.handle, ready.handle};
        live = true;
        SetEvent(started.handle);
        while (!stopping) {
            const DWORD waited = WaitForMultipleObjects(2, events, FALSE, 2000);
            if (waited == WAIT_OBJECT_0) break;
            if (waited != WAIT_OBJECT_0 + 1) { hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT); break; }
            while (capture) {
                BYTE *data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                mic = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
                if (mic == AUDCLNT_S_BUFFER_EMPTY) break;
                if (SUCCEEDED(mic)) {
                    studio->pushInput(flags & AUDCLNT_BUFFERFLAGS_SILENT ? silence.data() :
                                      reinterpret_cast<const float *>(data), int(frames));
                    studio->setInput(StudioView::InputLive, inputMs, outputMs);
                    mic = capture->ReleaseBuffer(frames);
                }
                if (FAILED(mic)) {
                    studio->setInput(StudioView::InputFailed);
                    std::lock_guard lock(mutex);
                    micError = failure("Microphone disconnected", mic);
                    capture.Reset();
                }
            }
            UINT32 padding = 0;
            hr = out.client->GetCurrentPadding(&padding);
            if (FAILED(hr)) break;
            const UINT32 frames = out.frames - padding;
            if (!frames) continue;
            BYTE *data = nullptr;
            hr = render->GetBuffer(frames, &data);
            if (FAILED(hr)) break;
            studio->render(reinterpret_cast<float *>(data), int(frames));
            block = int(frames);
            hr = render->ReleaseBuffer(frames, 0);
            if (FAILED(hr)) break;
        }
        if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
        if (in.client) in.client->Stop();
        out.client->Stop();
        if (FAILED(hr)) {
            std::lock_guard lock(mutex);
            outputError = failure("Audio output stopped", hr);
        }
        block = 0;
        live = false;
    }

    Studio *studio;
    int requested = 128;
    WinEvent wake, started;
    std::thread worker;
    std::atomic<bool> stopping{false}, live{false};
    std::atomic<int> block{0};
    std::string output, input, outputError, micError;
    mutable std::mutex mutex;
};
}
std::unique_ptr<Audio> platform::openAudio(Studio *studio) { return std::make_unique<WindowsAudio>(studio); }

int platform::measureLatency(bool json) {
    Apartment apt;
    ComPtr<IMMDeviceEnumerator> devices;
    WinEvent ready;
    Stream out, in;
    HRESULT hr = apt.result;
    if (SUCCEEDED(hr)) hr = enumerator(devices);
    if (SUCCEEDED(hr)) hr = ready.handle ? out.open(devices.Get(), eRender, {}, 48000, ready.handle, 128) : E_FAIL;
    if (FAILED(hr)) {
        const auto message = failure("Cannot query output latency", hr);
        if (json)
            std::puts(QJsonDocument(QJsonObject{{"error", QString::fromStdString(message)}}).toJson().constData());
        else
            std::fprintf(stderr, "%s\n", message.c_str());
        return 1;
    }
    const HRESULT mic = in.open(devices.Get(), eCapture, {}, 48000, nullptr);
    const float output = out.latencyMs(), input = in.latencyMs();
    if (json) {
        QJsonObject info{{"rate", 48000}, {"source", "WASAPI maximum stream latency"},
                         {"output_ms", output}, {"input_ms", input}};
        if (FAILED(mic)) info["input_error"] = QString::fromStdString(failure("Cannot open microphone", mic));
        std::puts(QJsonDocument(info).toJson().constData());
    } else {
        std::printf("WASAPI maximum stream latency at 48000 Hz\noutput   %.2f ms\n", output);
        if (FAILED(mic)) std::printf("input    %s\n", failure("Cannot open microphone", mic).c_str());
        else std::printf("input    %.2f ms\n", input);
    }
    return 0;
}
}
