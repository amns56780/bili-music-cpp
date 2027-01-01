#include "media/GameVoice.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <propsys.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "media/AppVolume.h"
#include "util/AppLog.h"

namespace media {
namespace {

// MinGW/GCC 没有 __uuidof，GUID 全部显式定义（与系统头文件中的值一致）。
const GUID kClsidMmDeviceEnumerator = {
    0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
const GUID kIidMmDeviceEnumerator = {
    0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
const GUID kIidAudioClient = {
    0x1CB9AD4C, 0xDBFA, 0x4c32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
const GUID kIidAudioRenderClient = {
    0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}};
const GUID kIidAudioCaptureClient = {
    0xC8ADBD64, 0xE71E, 0x48a0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};
const GUID kSubtypeIeeeFloat = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
const PROPERTYKEY kPkeyDeviceFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
const PROPERTYKEY kPkeyDeviceDesc = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};
const PROPERTYKEY kPkeyDeviceInterfaceFriendlyName = {
    {0x026e516e, 0xb814, 0x414b, {0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22}}, 2};

constexpr int kSampleRate = 48000;
constexpr unsigned kChannels = 2;

struct ComScope {
    bool shouldUninitialize = false;
    ComScope() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        shouldUninitialize = SUCCEEDED(hr);
    }
    ~ComScope() {
        if (shouldUninitialize) CoUninitialize();
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
};

template <typename T>
void releaseCom(T*& pointer) {
    if (pointer != nullptr) {
        pointer->Release();
        pointer = nullptr;
    }
}

std::wstring utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0);
    if (size <= 0) return {};
    std::wstring out((size_t)size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size);
    return out;
}

std::string wideToUtf8(const wchar_t* text) {
    if (text == nullptr) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string out((size_t)(size - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size - 1, nullptr, nullptr);
    return out;
}

std::string upperAscii(std::string text) {
    for (char& c : text) {
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    }
    return text;
}

bool containsCI(const std::string& haystack, const std::string& needle) {
    return upperAscii(haystack).find(upperAscii(needle)) != std::string::npos;
}

struct EndpointInfo {
    EDataFlow flow = eRender;
    std::string id;
    std::string name;
    std::string interfaceName;
};

std::string readStringProperty(IPropertyStore* store, const PROPERTYKEY& key) {
    if (store == nullptr) return {};
    PROPVARIANT value;
    PropVariantInit(&value);
    std::string out;
    if (SUCCEEDED(store->GetValue(key, &value)) && value.vt == VT_LPWSTR && value.pwszVal != nullptr) {
        out = wideToUtf8(value.pwszVal);
    }
    PropVariantClear(&value);
    return out;
}

std::vector<EndpointInfo> enumerateEndpoints(EDataFlow flow) {
    std::vector<EndpointInfo> result;
    ComScope com;
    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = CoCreateInstance(kClsidMmDeviceEnumerator, nullptr, CLSCTX_ALL,
                                  kIidMmDeviceEnumerator, (void**)&enumerator);
    if (FAILED(hr) || enumerator == nullptr) return result;
    IMMDeviceCollection* collection = nullptr;
    hr = enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection);
    if (SUCCEEDED(hr) && collection != nullptr) {
        UINT count = 0;
        collection->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* device = nullptr;
            if (FAILED(collection->Item(i, &device)) || device == nullptr) continue;
            EndpointInfo info;
            info.flow = flow;
            LPWSTR endpointId = nullptr;
            if (SUCCEEDED(device->GetId(&endpointId)) && endpointId != nullptr) {
                info.id = wideToUtf8(endpointId);
                CoTaskMemFree(endpointId);
            }
            IPropertyStore* store = nullptr;
            if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) && store != nullptr) {
                info.name = readStringProperty(store, kPkeyDeviceFriendlyName);
                info.interfaceName = readStringProperty(store, kPkeyDeviceInterfaceFriendlyName);
                releaseCom(store);
            }
            releaseCom(device);
            if (!info.id.empty()) result.push_back(std::move(info));
        }
        releaseCom(collection);
    }
    releaseCom(enumerator);
    return result;
}

bool isVirtualCableRender(const EndpointInfo& e) {
    return containsCI(e.name, "CABLE INPUT") || containsCI(e.interfaceName, "VB-AUDIO VIRTUAL CABLE");
}

bool isVirtualCableCapture(const EndpointInfo& e) {
    return containsCI(e.name, "BILIMUSIC") || containsCI(e.name, "CABLE OUTPUT") ||
           containsCI(e.interfaceName, "VB-AUDIO VIRTUAL CABLE");
}

bool isVirtualOrInternalCapture(const EndpointInfo& e) {
    return isVirtualCableCapture(e) || containsCI(e.name, "VOICEMEETER") ||
           containsCI(e.interfaceName, "VB-AUDIO VOICEMEETER") ||
           containsCI(e.name, "STEAM STREAMING");
}

EndpointInfo findVirtualCableRender() {
    for (const EndpointInfo& e : enumerateEndpoints(eRender)) {
        if (isVirtualCableRender(e)) return e;
    }
    return {};
}

WAVEFORMATEXTENSIBLE makeFloatFormat() {
    WAVEFORMATEXTENSIBLE format{};
    format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    format.Format.nChannels = (WORD)kChannels;
    format.Format.nSamplesPerSec = kSampleRate;
    format.Format.wBitsPerSample = 32;
    format.Format.nBlockAlign = (WORD)(kChannels * 4);
    format.Format.nAvgBytesPerSec = kSampleRate * (DWORD)format.Format.nBlockAlign;
    format.Format.cbSize = (WORD)(sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX));
    format.Samples.wValidBitsPerSample = 32;
    format.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    format.SubFormat = kSubtypeIeeeFloat;
    return format;
}

const DWORD kSharedRenderFlags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                                 AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                 AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

int clampPercent(int percent) {
    return percent < 0 ? 0 : (percent > 100 ? 100 : percent);
}

std::string hresultText(const char* what, HRESULT hr) {
    char buffer[160];
    std::snprintf(buffer, sizeof(buffer), "%s（错误 0x%08lx）", what, (unsigned long)hr);
    return buffer;
}

}  // namespace

struct GameVoiceEngine::Impl {
    struct ThreadReport {
        std::mutex mutex;
        std::condition_variable cv;
        bool ready = false;
        bool ok = false;
        std::string error;
    };

    struct MusicStream {
        static constexpr uint64_t kCapacity = 48000ULL * 8;  // 8 秒：VLC 回调会预先送来约 1 秒多的数据
        std::mutex mutex;
        std::vector<float> ring = std::vector<float>((size_t)kCapacity * 2, 0.0f);
        uint64_t writeFrame = 0;
        uint64_t readFrame[2] = {0, 0};  // 0 = 本机监听，1 = 虚拟麦克风
        bool drained = false;
        float gain = 1.0f;  // 混音器级增益：影子预热阶段先静音，淡变开始才放开

        void push(const int16_t* src, unsigned frames) {
            if (src == nullptr || frames == 0) return;
            std::lock_guard<std::mutex> lock(mutex);
            if (frames > kCapacity) {
                const unsigned skip = frames - (unsigned)kCapacity;
                src += (size_t)skip * 2;
                frames = (unsigned)kCapacity;
            }
            const uint64_t minRead = std::min(readFrame[0], readFrame[1]);
            if (writeFrame - minRead + frames > kCapacity) {
                // 正常领先量远小于 8 秒；真达到上限时只能丢弃未被消费的旧缓存，避免越界。
                readFrame[0] = readFrame[1] = writeFrame;
            }
            for (unsigned i = 0; i < frames; ++i) {
                const size_t index = (size_t)((writeFrame + i) % kCapacity) * 2;
                ring[index] = (float)src[i * 2] / 32768.0f;
                ring[index + 1] = (float)src[i * 2 + 1] / 32768.0f;
            }
            writeFrame += frames;
        }

        void addTo(float* out, unsigned frames, int reader) {
            std::lock_guard<std::mutex> lock(mutex);
            if (readFrame[reader] >= writeFrame) return;
            const uint64_t available = writeFrame - readFrame[reader];
            const unsigned take = (unsigned)std::min<uint64_t>(available, frames);
            for (unsigned i = 0; i < take; ++i) {
                const size_t index = (size_t)((readFrame[reader] + i) % kCapacity) * 2;
                out[i * 2] += ring[index] * gain;
                out[i * 2 + 1] += ring[index + 1] * gain;
            }
            readFrame[reader] += take;
        }

        void flush() {
            std::lock_guard<std::mutex> lock(mutex);
            readFrame[0] = readFrame[1] = writeFrame;
            drained = false;
        }

        void setGain(float value) {
            std::lock_guard<std::mutex> lock(mutex);
            gain = value < 0.0f ? 0.0f : value;
        }

        void markDrained() {
            std::lock_guard<std::mutex> lock(mutex);
            drained = true;
        }

        bool fullyConsumed() {
            std::lock_guard<std::mutex> lock(mutex);
            return drained && readFrame[0] >= writeFrame && readFrame[1] >= writeFrame;
        }
    };

    static constexpr uint64_t kMicCapacity = 48000ULL * 2;  // 2 秒采集缓冲

    std::atomic<bool> running{false};
    std::atomic<bool> micRunning{false};
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> monitorStop{false};
    std::atomic<bool> cableStop{false};
    std::atomic<bool> micStop{false};
    std::atomic<bool> paused{false};
    std::atomic<bool> mixMic{false};
    std::atomic<float> musicGain{1.0f};
    std::atomic<float> micGain{1.0f};
    std::atomic<int> nextStreamId{1};

    std::mutex streamsMutex;
    std::map<int, std::shared_ptr<MusicStream>> streams;

    std::mutex micMutex;
    std::vector<float> micRing = std::vector<float>((size_t)kMicCapacity * 2, 0.0f);
    uint64_t micWriteFrame = 0;
    uint64_t micReadFrame = 0;

    std::string monitorDeviceId;
    std::string micDeviceId;
    std::thread monitorThread;
    std::thread cableThread;
    std::thread micThread;

    static bool waitReport(const std::shared_ptr<ThreadReport>& report, const char* what,
                           std::string* error) {
        std::unique_lock<std::mutex> lock(report->mutex);
        if (!report->cv.wait_for(lock, std::chrono::seconds(6), [&] { return report->ready; })) {
            if (error != nullptr) *error = std::string(what) + "启动超时";
            return false;
        }
        if (!report->ok) {
            if (error != nullptr) {
                *error = report->error.empty() ? (std::string(what) + "启动失败") : report->error;
            }
            return false;
        }
        return true;
    }

    static void notifyReport(ThreadReport* report, bool ok, const std::string& error) {
        std::lock_guard<std::mutex> lock(report->mutex);
        report->ready = true;
        report->ok = ok;
        report->error = error;
        report->cv.notify_all();
    }

    void pushMic(const float* frames, UINT32 count) {
        if (frames == nullptr || count == 0) return;
        std::lock_guard<std::mutex> lock(micMutex);
        if (count > kMicCapacity) {
            frames += (size_t)(count - (unsigned)kMicCapacity) * 2;
            count = (unsigned)kMicCapacity;
        }
        if (micWriteFrame - micReadFrame + count > kMicCapacity) {
            micReadFrame = micWriteFrame;  // 输出端落后超过 2 秒，丢弃旧采集数据
        }
        for (UINT32 i = 0; i < count; ++i) {
            const size_t index = (size_t)((micWriteFrame + i) % kMicCapacity) * 2;
            micRing[index] = frames[i * 2];
            micRing[index + 1] = frames[i * 2 + 1];
        }
        micWriteFrame += count;
    }

    void addMicTo(float* out, unsigned frames, float gain) {
        std::lock_guard<std::mutex> lock(micMutex);
        if (micReadFrame >= micWriteFrame) return;
        const unsigned take =
            (unsigned)std::min<uint64_t>(micWriteFrame - micReadFrame, frames);
        for (unsigned i = 0; i < take; ++i) {
            const size_t index = (size_t)((micReadFrame + i) % kMicCapacity) * 2;
            out[i * 2] += micRing[index] * gain;
            out[i * 2 + 1] += micRing[index + 1] * gain;
        }
        micReadFrame += take;
    }

    void fillOutput(float* out, unsigned frames, int readerIndex, bool cable) {
        std::memset(out, 0, (size_t)frames * 2 * sizeof(float));
        if (!paused.load(std::memory_order_relaxed)) {
            std::vector<std::shared_ptr<MusicStream>> snapshot;
            {
                std::lock_guard<std::mutex> lock(streamsMutex);
                snapshot.reserve(streams.size());
                for (const auto& entry : streams) snapshot.push_back(entry.second);
            }
            for (const auto& stream : snapshot) stream->addTo(out, frames, readerIndex);
        }
        if (cable) {
            const float music = musicGain.load(std::memory_order_relaxed);
            if (music != 1.0f) {
                for (unsigned i = 0; i < frames * 2; ++i) out[i] *= music;
            }
            if (mixMic.load(std::memory_order_relaxed)) {
                addMicTo(out, frames, micGain.load(std::memory_order_relaxed));
            }
        }
        for (unsigned i = 0; i < frames * 2; ++i) {
            if (out[i] > 1.0f) out[i] = 1.0f;
            if (out[i] < -1.0f) out[i] = -1.0f;
        }
    }

    void runRender(std::string deviceId, int readerIndex, bool cable,
                   std::atomic<bool>* stopFlag, ThreadReport* report) {
        ComScope com;
        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDevice* device = nullptr;
        IAudioClient* client = nullptr;
        IAudioRenderClient* render = nullptr;
        HANDLE event = nullptr;
        UINT32 bufferFrames = 0;
        std::string error;
        bool ok = false;
        auto cleanup = [&] {
            if (client != nullptr) client->Stop();
            if (event != nullptr) CloseHandle(event);
            releaseCom(render);
            releaseCom(client);
            releaseCom(device);
            releaseCom(enumerator);
        };
        do {
            HRESULT hr = CoCreateInstance(kClsidMmDeviceEnumerator, nullptr, CLSCTX_ALL,
                                          kIidMmDeviceEnumerator, (void**)&enumerator);
            if (FAILED(hr) || enumerator == nullptr) {
                error = "无法访问音频设备枚举器";
                break;
            }
            if (deviceId.empty()) {
                hr = enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device);
            } else {
                const std::wstring wideId = utf8ToWide(deviceId);
                hr = enumerator->GetDevice(wideId.c_str(), &device);
            }
            if (FAILED(hr) || device == nullptr) {
                error = cable ? "找不到虚拟声卡输出端点（CABLE Input）"
                              : "找不到监听输出设备（可能已被拔出）";
                break;
            }
            hr = device->Activate(kIidAudioClient, CLSCTX_ALL, nullptr, (void**)&client);
            if (FAILED(hr) || client == nullptr) {
                error = hresultText("无法打开输出设备", hr);
                break;
            }
            WAVEFORMATEXTENSIBLE format = makeFloatFormat();
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, kSharedRenderFlags, 200000, 0,
                                    (WAVEFORMATEX*)&format, nullptr);
            if (FAILED(hr)) {
                error = cable ? hresultText("虚拟声卡输出不支持 48kHz 立体声共享模式", hr)
                              : hresultText("监听输出设备不支持 48kHz 立体声共享模式", hr);
                break;
            }
            hr = client->GetBufferSize(&bufferFrames);
            if (FAILED(hr) || bufferFrames == 0) {
                error = hresultText("读取输出缓冲大小失败", hr);
                break;
            }
            event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (event == nullptr) {
                error = "创建输出事件失败";
                break;
            }
            hr = client->SetEventHandle(event);
            if (FAILED(hr)) {
                error = hresultText("设置输出事件失败", hr);
                break;
            }
            hr = client->GetService(kIidAudioRenderClient, (void**)&render);
            if (FAILED(hr) || render == nullptr) {
                error = hresultText("获取渲染接口失败", hr);
                break;
            }
            hr = client->Start();
            if (FAILED(hr)) {
                error = hresultText("启动音频输出失败", hr);
                break;
            }
            ok = true;
        } while (false);
        notifyReport(report, ok, error);
        if (!ok) {
            cleanup();
            return;
        }

        while (!stopRequested.load() && !stopFlag->load()) {
            const DWORD wait = WaitForSingleObject(event, 50);
            if (stopRequested.load() || stopFlag->load()) break;
            if (wait != WAIT_OBJECT_0) continue;
            UINT32 padding = 0;
            if (FAILED(client->GetCurrentPadding(&padding))) break;
            if (padding >= bufferFrames) continue;
            const UINT32 available = bufferFrames - padding;
            BYTE* data = nullptr;
            if (FAILED(render->GetBuffer(available, &data)) || data == nullptr) {
                Sleep(2);
                continue;
            }
            fillOutput(reinterpret_cast<float*>(data), available, readerIndex, cable);
            render->ReleaseBuffer(available, 0);
        }
        cleanup();
    }

    void runMic(std::atomic<bool>* stopFlag, ThreadReport* report) {
        ComScope com;
        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDevice* device = nullptr;
        IAudioClient* client = nullptr;
        IAudioCaptureClient* capture = nullptr;
        HANDLE event = nullptr;
        std::string error;
        auto cleanup = [&] {
            if (client != nullptr) client->Stop();
            if (event != nullptr) CloseHandle(event);
            releaseCom(capture);
            releaseCom(client);
            releaseCom(device);
            releaseCom(enumerator);
        };
        bool ok = false;
        do {
            HRESULT hr = CoCreateInstance(kClsidMmDeviceEnumerator, nullptr, CLSCTX_ALL,
                                          kIidMmDeviceEnumerator, (void**)&enumerator);
            if (FAILED(hr) || enumerator == nullptr) {
                error = "无法访问音频设备枚举器";
                break;
            }
            if (micDeviceId.empty()) {
                hr = enumerator->GetDefaultAudioEndpoint(eCapture, eCommunications, &device);
                if (FAILED(hr) || device == nullptr) {
                    hr = enumerator->GetDefaultAudioEndpoint(eCapture, eMultimedia, &device);
                }
            } else {
                const std::wstring wideId = utf8ToWide(micDeviceId);
                hr = enumerator->GetDevice(wideId.c_str(), &device);
            }
            if (FAILED(hr) || device == nullptr) {
                error = "找不到所选主麦克风（可能已被拔出）";
                break;
            }
            hr = device->Activate(kIidAudioClient, CLSCTX_ALL, nullptr, (void**)&client);
            if (FAILED(hr) || client == nullptr) {
                error = hresultText("无法打开主麦克风", hr);
                break;
            }
            WAVEFORMATEXTENSIBLE format = makeFloatFormat();
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, kSharedRenderFlags, 0, 0,
                                    (WAVEFORMATEX*)&format, nullptr);
            if (FAILED(hr)) {
                error = hresultText("主麦克风不支持 48kHz 立体声共享模式采集", hr);
                break;
            }
            event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (event == nullptr) {
                error = "创建采集事件失败";
                break;
            }
            hr = client->SetEventHandle(event);
            if (FAILED(hr)) {
                error = hresultText("设置采集事件失败", hr);
                break;
            }
            hr = client->GetService(kIidAudioCaptureClient, (void**)&capture);
            if (FAILED(hr) || capture == nullptr) {
                error = hresultText("获取采集接口失败", hr);
                break;
            }
            hr = client->Start();
            if (FAILED(hr)) {
                error = hresultText("启动主麦克风采集失败", hr);
                break;
            }
            ok = true;
        } while (false);
        notifyReport(report, ok, error);
        if (!ok) {
            cleanup();
            return;
        }
        micRunning.store(true);
        std::vector<float> silence;
        while (!stopRequested.load() && !stopFlag->load()) {
            WaitForSingleObject(event, 50);
            if (stopRequested.load() || stopFlag->load()) break;
            UINT32 packet = 0;
            while (SUCCEEDED(capture->GetNextPacketSize(&packet)) && packet > 0) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                if (FAILED(capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
                if (frames > 0) {
                    if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || data == nullptr) {
                        if (silence.size() < (size_t)frames * 2) silence.assign((size_t)frames * 2, 0.0f);
                        pushMic(silence.data(), frames);
                    } else {
                        pushMic(reinterpret_cast<const float*>(data), frames);
                    }
                }
                capture->ReleaseBuffer(frames);
                if (stopRequested.load() || stopFlag->load()) break;
            }
        }
        micRunning.store(false);
        cleanup();
    }

    bool start(const std::string& monitorId, const std::string& micId, bool mix,
               int musicPercent, int micPercent, std::string* error) {
        stop();
        const EndpointInfo cable = findVirtualCableRender();
        if (cable.id.empty()) {
            if (error != nullptr) {
                *error = "未检测到 VB-CABLE 虚拟声卡（CABLE Input）。请先安装随包提供的 VB-CABLE 驱动并重启电脑。";
            }
            return false;
        }
        stopRequested.store(false);
        monitorStop.store(false);
        cableStop.store(false);
        micStop.store(false);
        paused.store(false);
        mixMic.store(mix);
        musicGain.store(AppVolume::uiToLevel(clampPercent(musicPercent)));
        micGain.store((float)clampPercent(micPercent) / 100.0f);
        {
            std::lock_guard<std::mutex> lock(streamsMutex);
            streams.clear();
        }
        {
            std::lock_guard<std::mutex> lock(micMutex);
            std::fill(micRing.begin(), micRing.end(), 0.0f);
            micWriteFrame = 0;
            micReadFrame = 0;
        }
        monitorDeviceId = monitorId;
        micDeviceId = micId;

        auto monitorReport = std::make_shared<ThreadReport>();
        auto cableReport = std::make_shared<ThreadReport>();
        auto micReport = std::make_shared<ThreadReport>();
        const std::string monitorArg = monitorDeviceId;
        monitorThread = std::thread([this, monitorReport, monitorArg] {
            runRender(monitorArg, 0, false, &monitorStop, monitorReport.get());
        });
        cableThread = std::thread([this, cableReport, cableId = cable.id] {
            runRender(cableId, 1, true, &cableStop, cableReport.get());
        });
        if (mix) {
            micThread = std::thread([this, micReport] {
                runMic(&micStop, micReport.get());
            });
        }
        std::string failure;
        bool ok = waitReport(monitorReport, "监听输出", &failure);
        if (!waitReport(cableReport, "虚拟麦克风输出", &failure)) ok = false;
        if (ok && mix && !waitReport(micReport, "主麦克风采集", &failure)) ok = false;
        if (!ok) {
            if (error != nullptr) *error = failure;
            AppLog::warn("GameVoice", "启动游戏内放歌音频失败：" + failure);
            stop();
            return false;
        }
        running.store(true);
        AppLog::info("GameVoice", std::string("游戏内放歌音频已启动：监听=") +
                                     (monitorId.empty() ? "系统默认输出" : monitorId) +
                                     "，音乐音量=" + std::to_string(musicPercent) +
                                     "% ，主麦混音=" + (mix ? "开" : "关") +
                                     "，主麦音量=" + std::to_string(micPercent) + "%");
        return true;
    }

    void stop() {
        stopRequested.store(true);
        monitorStop.store(true);
        cableStop.store(true);
        micStop.store(true);
        if (monitorThread.joinable()) monitorThread.join();
        if (cableThread.joinable()) cableThread.join();
        if (micThread.joinable()) micThread.join();
        micRunning.store(false);
        {
            std::lock_guard<std::mutex> lock(streamsMutex);
            streams.clear();
        }
        {
            std::lock_guard<std::mutex> lock(micMutex);
            std::fill(micRing.begin(), micRing.end(), 0.0f);
            micWriteFrame = 0;
            micReadFrame = 0;
        }
        if (running.exchange(false)) AppLog::info("GameVoice", "游戏内放歌音频已停止");
    }

    bool setMonitorDevice(const std::string& deviceId, std::string* error) {
        if (!running.load()) {
            monitorDeviceId = deviceId;
            return true;
        }
        if (deviceId == monitorDeviceId) return true;
        monitorStop.store(true);
        if (monitorThread.joinable()) monitorThread.join();
        monitorStop.store(false);
        monitorDeviceId = deviceId;
        auto report = std::make_shared<ThreadReport>();
        const std::string monitorArg = monitorDeviceId;
        monitorThread = std::thread([this, report, monitorArg] {
            runRender(monitorArg, 0, false, &monitorStop, report.get());
        });
        std::string failure;
        if (!waitReport(report, "监听输出", &failure)) {
            if (error != nullptr) *error = failure;
            AppLog::warn("GameVoice", "切换游戏内放歌监听输出失败：" + failure);
            return false;
        }
        AppLog::info("GameVoice", std::string("游戏内放歌监听输出改为：") +
                                     (deviceId.empty() ? "系统默认输出" : deviceId));
        return true;
    }

    int addStream() {
        const int id = nextStreamId.fetch_add(1);
        auto stream = std::make_shared<MusicStream>();
        std::lock_guard<std::mutex> lock(streamsMutex);
        streams[id] = std::move(stream);
        return id;
    }

    void removeStream(int streamId) {
        std::lock_guard<std::mutex> lock(streamsMutex);
        streams.erase(streamId);
    }

    std::shared_ptr<MusicStream> findStream(int streamId) {
        std::lock_guard<std::mutex> lock(streamsMutex);
        const auto it = streams.find(streamId);
        return it == streams.end() ? nullptr : it->second;
    }

    std::vector<std::shared_ptr<MusicStream>> snapshotStreams() {
        std::vector<std::shared_ptr<MusicStream>> snapshot;
        std::lock_guard<std::mutex> lock(streamsMutex);
        snapshot.reserve(streams.size());
        for (const auto& entry : streams) snapshot.push_back(entry.second);
        return snapshot;
    }

    bool allDrained() {
        const auto snapshot = snapshotStreams();
        if (snapshot.empty()) return true;
        for (const auto& stream : snapshot) {
            if (!stream->fullyConsumed()) return false;
        }
        return true;
    }
};

GameVoiceEngine::GameVoiceEngine() : impl_(new Impl()) {}

GameVoiceEngine::~GameVoiceEngine() { stop(); }

bool GameVoiceEngine::renameVirtualCableCapture(const std::wstring& newName, std::string* error) {
    if (newName.empty()) {
        if (error != nullptr) *error = "新名称为空";
        return false;
    }
    ComScope com;
    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = CoCreateInstance(kClsidMmDeviceEnumerator, nullptr, CLSCTX_ALL,
                                  kIidMmDeviceEnumerator, (void**)&enumerator);
    if (FAILED(hr) || enumerator == nullptr) {
        if (error != nullptr) *error = "无法访问音频设备枚举器";
        return false;
    }
    IMMDevice* target = nullptr;
    IMMDeviceCollection* collection = nullptr;
    hr = enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection);
    if (SUCCEEDED(hr) && collection != nullptr) {
        UINT count = 0;
        collection->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* device = nullptr;
            if (FAILED(collection->Item(i, &device)) || device == nullptr) continue;
            EndpointInfo info;
            info.flow = eCapture;
            LPWSTR endpointId = nullptr;
            if (SUCCEEDED(device->GetId(&endpointId)) && endpointId != nullptr) {
                info.id = wideToUtf8(endpointId);
                CoTaskMemFree(endpointId);
            }
            IPropertyStore* readStore = nullptr;
            if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &readStore)) && readStore != nullptr) {
                info.name = readStringProperty(readStore, kPkeyDeviceFriendlyName);
                info.interfaceName = readStringProperty(readStore, kPkeyDeviceInterfaceFriendlyName);
                releaseCom(readStore);
            }
            if (isVirtualCableCapture(info)) {
                target = device;
                break;
            }
            releaseCom(device);
        }
        releaseCom(collection);
    }
    releaseCom(enumerator);
    if (target == nullptr) {
        if (error != nullptr) *error = "找不到 VB-CABLE 的虚拟麦克风录音端点";
        return false;
    }
    // Windows 11“设置 → 声音 → 设备属性 → 重命名”改的就是端点属性存储里的 PKEY_Device_DeviceDesc；
    // 这个属性存储的只写接口受系统保护：直接改 HKLM 注册表会被拒绝/忽略，必须通过 IMMDevice 并带管理员权限提交。
    IPropertyStore* store = nullptr;
    hr = target->OpenPropertyStore(STGM_READWRITE, &store);
    if (FAILED(hr) || store == nullptr) {
        releaseCom(target);
        if (error != nullptr) {
            *error = hr == E_ACCESSDENIED ? "修改虚拟麦克风名称需要管理员权限"
                                           : "无法打开虚拟麦克风的系统属性存储";
        }
        return false;
    }
    PROPVARIANT value;
    PropVariantInit(&value);
    value.vt = VT_LPWSTR;
    value.pwszVal =
        (LPWSTR)CoTaskMemAlloc((newName.size() + 1) * sizeof(wchar_t));
    if (value.pwszVal == nullptr) {
        releaseCom(store);
        releaseCom(target);
        if (error != nullptr) *error = "内存不足";
        return false;
    }
    std::memcpy(value.pwszVal, newName.c_str(), (newName.size() + 1) * sizeof(wchar_t));
    hr = store->SetValue(kPkeyDeviceDesc, value);
    if (SUCCEEDED(hr)) hr = store->Commit();
    PropVariantClear(&value);
    releaseCom(store);
    releaseCom(target);
    if (FAILED(hr)) {
        if (error != nullptr) *error = "写入虚拟麦克风名称失败";
        return false;
    }
    AppLog::info("GameVoice", std::string("虚拟麦克风显示名已改为 ") +
                                  wideToUtf8(newName.c_str()) + "（Windows 会显示为 " +
                                  wideToUtf8(newName.c_str()) + " (VB-Audio Virtual Cable)）");
    return true;
}

VirtualCableStatus GameVoiceEngine::probeVirtualCable() {
    VirtualCableStatus status;
    for (const EndpointInfo& e : enumerateEndpoints(eRender)) {
        if (isVirtualCableRender(e)) {
            status.renderPresent = true;
            status.renderId = e.id;
            status.renderName = e.name;
            break;
        }
    }
    for (const EndpointInfo& e : enumerateEndpoints(eCapture)) {
        if (isVirtualCableCapture(e)) {
            status.capturePresent = true;
            status.captureId = e.id;
            status.captureName = e.name;
            break;
        }
    }
    return status;
}

std::vector<AudioCaptureDevice> GameVoiceEngine::captureDevices() {
    std::vector<AudioCaptureDevice> devices;
    for (const EndpointInfo& e : enumerateEndpoints(eCapture)) {
        if (isVirtualOrInternalCapture(e)) continue;
        devices.push_back(AudioCaptureDevice{e.id, e.name});
    }
    return devices;
}

bool GameVoiceEngine::start(const std::string& monitorDeviceId, const std::string& micDeviceId,
                            bool mixMic, int musicPercent, int micPercent, std::string* error) {
    return impl_->start(monitorDeviceId, micDeviceId, mixMic, musicPercent, micPercent, error);
}

void GameVoiceEngine::stop() { impl_->stop(); }

bool GameVoiceEngine::running() const { return impl_->running.load(); }

bool GameVoiceEngine::micActive() const { return impl_->micRunning.load(); }

bool GameVoiceEngine::setMonitorDevice(const std::string& deviceId, std::string* error) {
    return impl_->setMonitorDevice(deviceId, error);
}

void GameVoiceEngine::setMusicPercent(int percent) {
    impl_->musicGain.store(AppVolume::uiToLevel(clampPercent(percent)));
}

void GameVoiceEngine::setMicPercent(int percent) {
    impl_->micGain.store((float)clampPercent(percent) / 100.0f);
}

int GameVoiceEngine::addStream() { return impl_->addStream(); }

void GameVoiceEngine::removeStream(int streamId) { impl_->removeStream(streamId); }

void GameVoiceEngine::pushPcm(int streamId, const int16_t* samples, unsigned frameCount) {
    if (samples == nullptr || frameCount == 0) return;
    const auto stream = impl_->findStream(streamId);
    if (stream) stream->push(samples, frameCount);
}

void GameVoiceEngine::flushStream(int streamId) {
    const auto stream = impl_->findStream(streamId);
    if (stream) stream->flush();
}

void GameVoiceEngine::setStreamGain(int streamId, float gain) {
    const auto stream = impl_->findStream(streamId);
    if (stream) stream->setGain(gain);
}

void GameVoiceEngine::drainStream(int streamId) {
    const auto stream = impl_->findStream(streamId);
    if (stream) stream->markDrained();
}

void GameVoiceEngine::setPaused(bool paused) { impl_->paused.store(paused); }

bool GameVoiceEngine::allDrained() { return impl_->allDrained(); }

}  // namespace media
