#pragma once
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

// Only the render thread owns COM objects. Neither device enumeration nor an
// audio driver call runs on a vCPU, the bus worker, or under the PCM lock.
namespace vio {
// Optional diagnostics for silent host tests. The VM does not query the clock
// on every callback or retain any per-period traces.
struct WasapiTrace {
    virtual void opened(U primed, U capacity, Q frequency, LONGLONG latency) = 0;
    virtual void submitted(U frames, U padding, Q position, Q timestamp) = 0;
};
struct BufferPolicy {
    bool full = false;
    U select(U target, U capacity) const { return full ? capacity : target; }
    void observe(bool underrun) { full |= underrun; }
};
class WasapiOutput {
    template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    HANDLE wake = nullptr, quit = nullptr;
    std::thread worker;
    struct Endpoint {
        Ptr<IAudioClock> clock;
        WasapiTrace *trace = nullptr;
        U target = 0;
        Ptr<IAudioClient> client;
        Ptr<IAudioRenderClient> render;
        UINT32 capacity = 0;
        std::wstring id;
        ~Endpoint() {
            if (client)
                client->Stop();
        }

        static std::wstring name(IMMDevice *device) {
            LPWSTR value = nullptr;
            if (!device || FAILED(device->GetId(&value)))
                return {};
            std::wstring result(value);
            CoTaskMemFree(value);
            return result;
        }
        bool open(IMMDevice *device, HANDLE event, WasapiTrace *observer, U goal) {
            id = name(device);
            if (id.empty() || FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                                      reinterpret_cast<void **>(client.GetAddressOf()))))
                return false;
            WAVEFORMATEX format{WAVE_FORMAT_PCM, 2, 48000, 192000, 4, 16, 0};
            if (observer) {
                Ptr<IAudioClient3> modern;
                WAVEFORMATEX *mix = nullptr;
                if (SUCCEEDED(client.As(&modern)) && SUCCEEDED(modern->GetMixFormat(&mix))) {
                    U normal=0, unit=0, low=0, high=0;
                    auto hr=modern->GetSharedModeEnginePeriod(mix,&normal,&unit,&low,&high);
                    printf("mix %u Hz %u channels %u bits engine %#x default=%u unit=%u min=%u max=%u\n",
                           mix->nSamplesPerSec,mix->nChannels,mix->wBitsPerSample,unsigned(hr),normal,unit,low,high);
                    CoTaskMemFree(mix);
                }
            }
            constexpr DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                                    AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                    AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            if (FAILED(
                    client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 200000, 0, &format, nullptr)) ||
                FAILED(client->GetBufferSize(&capacity)) || !capacity || capacity > 48000 ||
                FAILED(client->SetEventHandle(event)) ||
                FAILED(client->GetService(IID_PPV_ARGS(render.GetAddressOf()))))
                return false;
            // Leave one engine period plus scheduling slack queued. Keep full
            // buffering on endpoints without a usable period estimate.
            target = std::min(capacity, goal);
            REFERENCE_TIME period = 0;
            if (goal == ~0u && SUCCEEDED(client->GetDevicePeriod(&period, nullptr)) &&
                period > 0 && period <= 1000000) {
                U frames = U((period * 48000 + 9999999) / 10000000);
                target = std::min(capacity, frames + (frames + 7) / 8);
            }
            if (observer) {
                Q frequency = 0;
                REFERENCE_TIME latency = 0;
                if (FAILED(client->GetService(IID_PPV_ARGS(clock.GetAddressOf()))) ||
                    FAILED(clock->GetFrequency(&frequency)) || !frequency)
                    return false;
                client->GetStreamLatency(&latency);
                trace = observer;
                trace->opened(target, capacity, frequency, latency);
            }
            // Prime with silence. Guest periods advance only on engine events.
            BYTE *data = nullptr;
            if (FAILED(render->GetBuffer(target, &data)) ||
                FAILED(render->ReleaseBuffer(target, AUDCLNT_BUFFERFLAGS_SILENT)) ||
                FAILED(client->Start()))
                return false;
            fprintf(stderr, "virtio-snd WASAPI render 48000 Hz stereo S16 buffer=%u frames\n", capacity);
            return true;
        }
        template <class Sink> bool fill(Sink &sink, BufferPolicy &policy) {
            UINT32 padding = 0;
            if (FAILED(client->GetCurrentPadding(&padding)) || padding > capacity)
                return false;
            policy.observe(!padding);
            target = policy.select(target, capacity);
            UINT32 frames = target - std::min(target, padding);
            if (!frames)
                return true;
            BYTE *data = nullptr;
            if (FAILED(render->GetBuffer(frames, &data)))
                return false;
            policy.observe(sink.render(data, frames, padding));
            if (FAILED(render->ReleaseBuffer(frames, 0)))
                return false;
            if (trace) {
                Q position = 0, timestamp = 0;
                if (clock->GetPosition(&position, &timestamp) != S_OK)
                    timestamp = 0;
                trace->submitted(frames, padding, position, timestamp);
            }
            return true;
        }
    };

    template <class Sink> void run(Sink &sink, WasapiTrace *trace, U goal) {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(hr))
            return; // The fallback clock also covers COM failure.
        {
            Ptr<IMMDeviceEnumerator> devices;
            BufferPolicy policy; // Keep the fallback across endpoint changes.
            HANDLE events[] = {quit, wake};
            while (WaitForSingleObject(quit, 0) == WAIT_TIMEOUT) {
                if (!devices)
                    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                     IID_PPV_ARGS(devices.GetAddressOf()));
                Ptr<IMMDevice> device;
                Endpoint output;
                if (!devices || FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
                    !output.open(device.Get(), wake, trace, goal)) {
                    devices.Reset();
                    if (WaitForSingleObject(quit, 1000) != WAIT_TIMEOUT)
                        break;
                    continue;
                }
                auto check = GetTickCount64() + 1000;
                while (WaitForMultipleObjects(2, events, FALSE, 250) == WAIT_OBJECT_0 + 1) {
                    if (!output.fill(sink, policy))
                        break;
                    if (GetTickCount64() >= check) {
                        Ptr<IMMDevice> current;
                        if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &current)) ||
                            Endpoint::name(current.Get()) != output.id)
                            break;
                        check = GetTickCount64() + 1000;
                    }
                }
            }
        }
        CoUninitialize();
    }

  public:
    template <class Sink> void start(Sink &sink, WasapiTrace *trace = nullptr, U goal = ~0u) {
        quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        require(quit && wake, "WASAPI events");
        worker = std::thread([this, &sink, trace, goal] { run(sink, trace, goal); });
    }
    void stop() {
        if (quit)
            SetEvent(quit);
        if (worker.joinable())
            worker.join();
        if (wake)
            CloseHandle(wake);
        if (quit)
            CloseHandle(quit);
        wake = quit = nullptr;
    }
    ~WasapiOutput() { stop(); }
};
} // namespace vio
