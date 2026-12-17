//---------------------------------------------
// @file: platform/windows/src/audio_wasapi.cpp
// @author: John Durham (KD8UFZ)
// @date: 2026-12-06
// @description: Native Windows WASAPI AudioHAL implementation with shared-mode capture/render threads, 5-tier device classification, and IMMNotificationClient hot-plug callbacks.
// @license: SPDX-License-Identifier: GPL-3.0-or-later
//---------------------------------------------
// Copyright (c) 2026 John Durham (KD8UFZ)

#include "kilocw_windows/audio_wasapi.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <sstream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <initguid.h>
#include <propkey.h>
#include <propsys.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <combaseapi.h>
#include <ksmedia.h>
#include <mmreg.h>
#endif

namespace kilocw::windows_hal {

namespace {

/// @brief Converts an ASCII/UTF-8 string to lowercase for case-insensitive device matching.
std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

/// @brief Returns true if @p haystack contains @p needle (case-insensitive ASCII).
bool contains_ci(const std::string& haystack_lower, const char* needle_lower) {
    return haystack_lower.find(needle_lower) != std::string::npos;
}

#if defined(_WIN32)

/// @brief Converts a Windows UTF-16 `LPCWSTR` string to UTF-8 `std::string`.
std::string wide_to_utf8(LPCWSTR wstr) {
    if (wstr == nullptr || wstr[0] == L'\0') {
        return {};
    }
    const int needed = ::WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(needed - 1), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

/// @brief Converts a UTF-8 `std::string` to Windows UTF-16 `std::wstring`.
std::wstring utf8_to_wide(const std::string& str) {
    if (str.empty()) {
        return {};
    }
    const int needed = ::MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
    if (needed <= 1) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, out.data(), needed);
    return out;
}

/// @brief Formats a Windows `HRESULT` as a concise hex string for error diagnostics.
std::string format_hr(const char* step, HRESULT hr) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%s (HRESULT=0x%08lX)", step, static_cast<unsigned long>(hr));
    return std::string(buf);
}

/// @brief Scoped COM initializer balancing CoInitializeEx/CoUninitialize on the calling thread.
struct ScopedComInit {
    bool initialized = false;
    explicit ScopedComInit(DWORD flags = COINIT_MULTITHREADED) {
        const HRESULT hr = ::CoInitializeEx(nullptr, flags);
        initialized = (hr == S_OK || hr == S_FALSE);
    }
    ~ScopedComInit() {
        if (initialized) {
            ::CoUninitialize();
        }
    }
};

/// @brief Queries `PKEY_Device_FriendlyName` from an `IMMDevice` endpoint.
std::string get_device_friendly_name(IMMDevice* dev) {
    if (!dev) {
        return {};
    }
    IPropertyStore* store = nullptr;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, &store)) || !store) {
        return {};
    }
    PROPVARIANT pv;
    ::PropVariantInit(&pv);
    std::string name;
    if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
        name = wide_to_utf8(pv.pwszVal);
    }
    ::PropVariantClear(&pv);
    store->Release();
    return name;
}

/// @brief Determines whether a WASAPI `WAVEFORMATEX` mix format encodes 32-bit IEEE floating-point PCM.
bool is_ieee_float_format(const WAVEFORMATEX* fmt) {
    if (!fmt) {
        return false;
    }
    if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) {
        return true;
    }
    if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
        return ::IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != 0;
    }
    return false;
}

/// @brief Downmixes interleaved WASAPI capture packets (Float32 or 16/24/32-bit PCM) into mono Float32.
void downmix_capture_packet(const BYTE* src,
                            UINT32 frames,
                            const WAVEFORMATEX* fmt,
                            bool silent,
                            std::vector<float>& mono_out) {
    mono_out.resize(frames);
    if (silent || src == nullptr || fmt == nullptr || fmt->nChannels == 0) {
        std::fill(mono_out.begin(), mono_out.end(), 0.0f);
        return;
    }

    const UINT32 ch_count = fmt->nChannels;
    const float inv_ch = 1.0f / static_cast<float>(ch_count);

    if (is_ieee_float_format(fmt) && fmt->wBitsPerSample == 32) {
        const auto* fptr = reinterpret_cast<const float*>(src);
        if (ch_count == 1) {
            std::memcpy(mono_out.data(), fptr, frames * sizeof(float));
        } else {
            for (UINT32 i = 0; i < frames; ++i) {
                float sum = 0.0f;
                const UINT32 base = i * ch_count;
                for (UINT32 c = 0; c < ch_count; ++c) {
                    sum += fptr[base + c];
                }
                mono_out[i] = sum * inv_ch;
            }
        }
        return;
    }

    if (fmt->wBitsPerSample == 16) {
        const auto* s16 = reinterpret_cast<const int16_t*>(src);
        constexpr float kScale = 1.0f / 32768.0f;
        for (UINT32 i = 0; i < frames; ++i) {
            float sum = 0.0f;
            const UINT32 base = i * ch_count;
            for (UINT32 c = 0; c < ch_count; ++c) {
                sum += static_cast<float>(s16[base + c]) * kScale;
            }
            mono_out[i] = sum * inv_ch;
        }
        return;
    }

    if (fmt->wBitsPerSample == 32) {
        const auto* s32 = reinterpret_cast<const int32_t*>(src);
        constexpr float kScale = 1.0f / 2147483648.0f;
        for (UINT32 i = 0; i < frames; ++i) {
            float sum = 0.0f;
            const UINT32 base = i * ch_count;
            for (UINT32 c = 0; c < ch_count; ++c) {
                sum += static_cast<float>(s32[base + c]) * kScale;
            }
            mono_out[i] = sum * inv_ch;
        }
        return;
    }

    if (fmt->wBitsPerSample == 24) {
        constexpr float kScale = 1.0f / 8388608.0f;
        const UINT32 stride = ch_count * 3;
        for (UINT32 i = 0; i < frames; ++i) {
            float sum = 0.0f;
            const BYTE* frame_ptr = src + i * stride;
            for (UINT32 c = 0; c < ch_count; ++c) {
                const BYTE* p = frame_ptr + c * 3;
                int32_t v = static_cast<int32_t>(p[0]) |
                            (static_cast<int32_t>(p[1]) << 8) |
                            (static_cast<int32_t>(p[2]) << 16);
                if (v & 0x00800000) {
                    v |= ~0x00FFFFFF;
                }
                sum += static_cast<float>(v) * kScale;
            }
            mono_out[i] = sum * inv_ch;
        }
        return;
    }

    std::fill(mono_out.begin(), mono_out.end(), 0.0f);
}

/// @brief Upmixes mono Float32 rendered sidetone/monitor audio into the WASAPI output mix format.
void write_render_buffer(const float* mono_in, UINT32 frames, const WAVEFORMATEX* fmt, BYTE* dst) {
    if (!mono_in || !fmt || !dst || fmt->nChannels == 0) {
        return;
    }
    const UINT32 ch_count = fmt->nChannels;
    if (is_ieee_float_format(fmt) && fmt->wBitsPerSample == 32) {
        auto* out = reinterpret_cast<float*>(dst);
        for (UINT32 i = 0; i < frames; ++i) {
            const float sample = std::clamp(mono_in[i], -1.0f, 1.0f);
            const UINT32 base = i * ch_count;
            for (UINT32 c = 0; c < ch_count; ++c) {
                out[base + c] = sample;
            }
        }
        return;
    }

    if (fmt->wBitsPerSample == 16) {
        auto* out = reinterpret_cast<int16_t*>(dst);
        for (UINT32 i = 0; i < frames; ++i) {
            const float sample = std::clamp(mono_in[i], -1.0f, 1.0f);
            const auto q = static_cast<int16_t>(sample * 32767.0f);
            const UINT32 base = i * ch_count;
            for (UINT32 c = 0; c < ch_count; ++c) {
                out[base + c] = q;
            }
        }
        return;
    }

    std::memset(dst, 0, static_cast<size_t>(frames) * fmt->nBlockAlign);
}

/// @brief COM `IMMNotificationClient` implementation forwarding endpoint plug/unplug events to KiloCW.
class KiloCwNotificationClient final : public IMMNotificationClient {
public:
    explicit KiloCwNotificationClient(std::function<void()> cb) : cb_(std::move(cb)) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(ref_count_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const LONG next = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0) {
            delete this;
        }
        return static_cast<ULONG>(next);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, VOID** ppvInterface) override {
        if (!ppvInterface) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == __uuidof(IMMNotificationClient)) {
            AddRef();
            *ppvInterface = static_cast<IMMNotificationClient*>(this);
            return S_OK;
        }
        *ppvInterface = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
        notify();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
        notify();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {
        notify();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole, LPCWSTR) override {
        if (flow == eCapture || flow == eAll) {
            notify();
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
        return S_OK;
    }

private:
    void notify() {
        if (cb_) {
            cb_();
        }
    }

    std::atomic<LONG> ref_count_{1};
    std::function<void()> cb_;
};

#endif  // defined(_WIN32)

}  // namespace

/// @brief Platform-specific holder for the active WASAPI `IMMDeviceEnumerator` and `IMMNotificationClient`.
struct WasapiAudioHAL::NotifyState {
#if defined(_WIN32)
    IMMDeviceEnumerator* enumerator = nullptr;
    KiloCwNotificationClient* client = nullptr;
#endif
};

WasapiAudioHAL::WasapiAudioHAL() = default;

WasapiAudioHAL::~WasapiAudioHAL() {
    stop_device_change_monitoring();
    stop_input();
    stop_output();
}

/// @brief Classifies a capture device into the 5-tier KiloCW priority order.
WasapiDeviceDescriptor WasapiAudioHAL::classify_endpoint(const std::string& id,
                                                         const std::string& name,
                                                         bool is_default) {
    WasapiDeviceDescriptor desc{};
    desc.info.id = id;
    desc.info.name = name.empty() ? "Windows Audio Input" : name;
    desc.info.default_sample_rate = kDefaultSampleRate;
    desc.info.is_default = is_default;

    const std::string lower = to_lower_ascii(desc.info.name);
    const std::string lower_id = to_lower_ascii(id);

    // Priority 1: Proprietary KiloCW USB Keyer / Audio Hub
    if (contains_ci(lower, "kilocw") || contains_ci(lower, "kd8ufz") ||
        contains_ci(lower_id, "vid_1209&pid_4b43") || contains_ci(lower_id, "vid_303a")) {
        desc.info.source_type = AudioSourceType::KiloCwHardware;
        desc.info.transport_label = "KiloCW Hub";
        desc.priority_rank = 1;
        desc.badge_label = "P1 • KILOCW HUB";
        return desc;
    }

    // Priority 2: Supported 3rd-Party Radio / Keyer Interface (Digirig, Signalink, WinKeyer, Rig CODECs)
    if (contains_ci(lower, "digirig") || contains_ci(lower, "signalink") ||
        contains_ci(lower, "winkeyer") || contains_ci(lower, "usb audio codec") ||
        contains_ci(lower, "usb pnp sound") || contains_ci(lower, "burr-brown") ||
        contains_ci(lower, "ic-705") || contains_ci(lower, "ic-7300") ||
        contains_ci(lower, "yaesu") || contains_ci(lower, "elecraft")) {
        desc.info.source_type = AudioSourceType::ThirdPartyRadio;
        desc.info.transport_label = "Radio USB";
        desc.priority_rank = 2;
        desc.badge_label = "P2 • RIG INTERFACE";
        return desc;
    }

    // Priority 3: Generic USB Audio Device
    if (contains_ci(lower, "usb") || contains_ci(lower_id, "usb")) {
        desc.info.source_type = AudioSourceType::UsbAudio;
        desc.info.transport_label = "USB";
        desc.priority_rank = 3;
        desc.badge_label = "P3 • USB AUDIO";
        return desc;
    }

    // Priority 4: 3.5mm External Line-In / TRRS Headset Jack
    if (contains_ci(lower, "line in") || contains_ci(lower, "line-in") ||
        contains_ci(lower, "headset") || contains_ci(lower, "external") ||
        contains_ci(lower, "trrs") || contains_ci(lower, "jack") ||
        contains_ci(lower, "aux")) {
        desc.info.source_type = AudioSourceType::BuiltInTrrs;
        desc.info.transport_label = "3.5mm Line-In";
        desc.priority_rank = 4;
        desc.is_external_line_in = true;
        desc.badge_label = "P4 • 3.5mm LINE-IN";
        return desc;
    }

    // Priority 5: Built-In Internal Microphone (final fallback; speaker monitor defaults OFF)
    desc.info.source_type = AudioSourceType::BuiltInTrrs;
    desc.info.transport_label = "Built-in Mic";
    desc.priority_rank = 5;
    desc.is_internal_mic = true;
    desc.badge_label = "P5 • BUILT-IN MIC";
    return desc;
}

std::vector<hal::AudioDeviceInfo> WasapiAudioHAL::list_input_devices() const {
    const auto classified = list_classified_input_devices();
    std::vector<hal::AudioDeviceInfo> out;
    out.reserve(classified.size());
    for (const auto& d : classified) {
        out.push_back(d.info);
    }
    return out;
}

std::vector<WasapiDeviceDescriptor> WasapiAudioHAL::list_classified_input_devices() const {
    std::vector<WasapiDeviceDescriptor> results;
#if defined(_WIN32)
    ScopedComInit com(COINIT_MULTITHREADED);

    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator),
                                  reinterpret_cast<void**>(&enumerator))) ||
        !enumerator) {
        return results;
    }

    std::string default_id;
    IMMDevice* def_dev = nullptr;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &def_dev)) && def_dev) {
        LPWSTR wid = nullptr;
        if (SUCCEEDED(def_dev->GetId(&wid)) && wid) {
            default_id = wide_to_utf8(wid);
            ::CoTaskMemFree(wid);
        }
        def_dev->Release();
    }

    IMMDeviceCollection* collection = nullptr;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &collection)) && collection) {
        UINT count = 0;
        if (SUCCEEDED(collection->GetCount(&count))) {
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* dev = nullptr;
                if (FAILED(collection->Item(i, &dev)) || !dev) {
                    continue;
                }
                LPWSTR wid = nullptr;
                std::string id;
                if (SUCCEEDED(dev->GetId(&wid)) && wid) {
                    id = wide_to_utf8(wid);
                    ::CoTaskMemFree(wid);
                }
                const std::string friendly = get_device_friendly_name(dev);
                auto desc = classify_endpoint(id, friendly, (!default_id.empty() && id == default_id));

                IAudioClient* client = nullptr;
                if (SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                            reinterpret_cast<void**>(&client))) &&
                    client) {
                    WAVEFORMATEX* mix = nullptr;
                    if (SUCCEEDED(client->GetMixFormat(&mix)) && mix) {
                        desc.info.default_sample_rate = static_cast<int>(mix->nSamplesPerSec);
                        ::CoTaskMemFree(mix);
                    }
                    client->Release();
                }

                results.push_back(std::move(desc));
                dev->Release();
            }
        }
        collection->Release();
    }
    enumerator->Release();
#endif
    return results;
}

int WasapiAudioHAL::preferred_device_index(const std::vector<WasapiDeviceDescriptor>& devices) {
    if (devices.empty()) {
        return -1;
    }
    int best_idx = 0;
    for (size_t i = 0; i < devices.size(); ++i) {
        const auto& cand = devices[i];
        const auto& best = devices[static_cast<size_t>(best_idx)];
        if (cand.priority_rank < best.priority_rank) {
            best_idx = static_cast<int>(i);
        } else if (cand.priority_rank == best.priority_rank && cand.info.is_default && !best.info.is_default) {
            best_idx = static_cast<int>(i);
        }
    }
    return best_idx;
}

void WasapiAudioHAL::set_error(const std::string& msg) {
    std::lock_guard<std::mutex> lock(err_mu_);
    last_error_ = msg;
}

std::string WasapiAudioHAL::last_error() const {
    std::lock_guard<std::mutex> lock(err_mu_);
    return last_error_;
}

bool WasapiAudioHAL::start_input(const std::string& device_id, int /*sample_rate*/, InputCallback cb) {
    stop_input();
#if defined(_WIN32)
    if (!cb) {
        set_error("WASAPI capture callback is null");
        return false;
    }
    input_stop_req_.store(false, std::memory_order_release);
    input_init_ok_.store(false, std::memory_order_release);

    HANDLE ready_event = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ready_event) {
        set_error("CreateEventW failed for WASAPI capture");
        return false;
    }

    input_thread_ = std::thread(&WasapiAudioHAL::capture_thread_main, this, device_id, std::move(cb), ready_event);
    ::WaitForSingleObject(ready_event, 3000);
    ::CloseHandle(ready_event);

    if (!input_init_ok_.load(std::memory_order_acquire)) {
        stop_input();
        return false;
    }
    return true;
#else
    (void)device_id;
    (void)cb;
    set_error("WASAPI is only available on Windows");
    return false;
#endif
}

void WasapiAudioHAL::stop_input() {
    input_stop_req_.store(true, std::memory_order_release);
    if (input_thread_.joinable()) {
        input_thread_.join();
    }
    input_running_.store(false, std::memory_order_release);
    active_input_sr_.store(0, std::memory_order_relaxed);
}

bool WasapiAudioHAL::is_input_running() const {
    return input_running_.load(std::memory_order_acquire);
}

void WasapiAudioHAL::capture_thread_main(std::string device_id, InputCallback cb, void* ready_event) {
#if defined(_WIN32)
    ScopedComInit com(COINIT_MULTITHREADED);

    auto signal_ready = [&]() {
        if (ready_event) {
            ::SetEvent(static_cast<HANDLE>(ready_event));
        }
    };

    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = ::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    __uuidof(IMMDeviceEnumerator),
                                    reinterpret_cast<void**>(&enumerator));
    if (FAILED(hr) || !enumerator) {
        set_error(format_hr("WASAPI CoCreateInstance(MMDeviceEnumerator) failed", hr));
        signal_ready();
        return;
    }

    IMMDevice* device = nullptr;
    if (!device_id.empty() && device_id != "default") {
        const std::wstring wid = utf8_to_wide(device_id);
        hr = enumerator->GetDevice(wid.c_str(), &device);
    } else {
        hr = enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device);
    }
    enumerator->Release();
    if (FAILED(hr) || !device) {
        set_error(format_hr("WASAPI failed opening capture endpoint", hr));
        signal_ready();
        return;
    }

    IAudioClient* client = nullptr;
    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
    device->Release();
    if (FAILED(hr) || !client) {
        set_error(format_hr("WASAPI device->Activate(IAudioClient) failed", hr));
        signal_ready();
        return;
    }

    WAVEFORMATEX* mix_fmt = nullptr;
    hr = client->GetMixFormat(&mix_fmt);
    if (FAILED(hr) || !mix_fmt) {
        set_error(format_hr("WASAPI GetMixFormat failed", hr));
        client->Release();
        signal_ready();
        return;
    }

    // 20 ms shared-mode buffer duration (in 100-ns REFERENCE_TIME units).
    constexpr REFERENCE_TIME kBufferDuration = 200000;
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                            kBufferDuration, 0, mix_fmt, nullptr);
    if (FAILED(hr)) {
        set_error(format_hr("WASAPI IAudioClient::Initialize(capture) failed", hr));
        ::CoTaskMemFree(mix_fmt);
        client->Release();
        signal_ready();
        return;
    }

    HANDLE sample_event = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!sample_event || FAILED(hr = client->SetEventHandle(sample_event))) {
        set_error(format_hr("WASAPI SetEventHandle(capture) failed", hr));
        if (sample_event) {
            ::CloseHandle(sample_event);
        }
        ::CoTaskMemFree(mix_fmt);
        client->Release();
        signal_ready();
        return;
    }

    IAudioCaptureClient* capture = nullptr;
    hr = client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&capture));
    if (FAILED(hr) || !capture) {
        set_error(format_hr("WASAPI GetService(IAudioCaptureClient) failed", hr));
        ::CloseHandle(sample_event);
        ::CoTaskMemFree(mix_fmt);
        client->Release();
        signal_ready();
        return;
    }

    hr = client->Start();
    if (FAILED(hr)) {
        set_error(format_hr("WASAPI IAudioClient::Start(capture) failed", hr));
        capture->Release();
        ::CloseHandle(sample_event);
        ::CoTaskMemFree(mix_fmt);
        client->Release();
        signal_ready();
        return;
    }

    const int hw_sr = static_cast<int>(mix_fmt->nSamplesPerSec);
    active_input_sr_.store(hw_sr, std::memory_order_relaxed);
    input_running_.store(true, std::memory_order_release);
    input_init_ok_.store(true, std::memory_order_release);
    set_error("");
    signal_ready();

    // Request Pro Audio MMCSS scheduling to minimize capture underruns.
    DWORD task_idx = 0;
    HANDLE mmcss = ::AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_idx);

    std::vector<float> mono_scratch;
    mono_scratch.reserve(2048);

    while (!input_stop_req_.load(std::memory_order_acquire)) {
        const DWORD wait_rc = ::WaitForSingleObject(sample_event, 40);
        if (wait_rc != WAIT_OBJECT_0 && wait_rc != WAIT_TIMEOUT) {
            break;
        }
        UINT32 packet_len = 0;
        while (!input_stop_req_.load(std::memory_order_acquire) &&
               SUCCEEDED(capture->GetNextPacketSize(&packet_len)) && packet_len > 0) {
            BYTE* data = nullptr;
            UINT32 num_frames = 0;
            DWORD flags = 0;
            hr = capture->GetBuffer(&data, &num_frames, &flags, nullptr, nullptr);
            if (FAILED(hr)) {
                if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
                    set_error("Audio capture device unplugged or invalidated");
                    input_stop_req_.store(true, std::memory_order_release);
                }
                break;
            }
            const bool is_silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
            downmix_capture_packet(data, num_frames, mix_fmt, is_silent, mono_scratch);
            capture->ReleaseBuffer(num_frames);
            if (!mono_scratch.empty()) {
                cb(mono_scratch.data(), mono_scratch.size(), hw_sr);
            }
        }
    }

    if (mmcss) {
        ::AvRevertMmThreadCharacteristics(mmcss);
    }
    client->Stop();
    capture->Release();
    ::CloseHandle(sample_event);
    ::CoTaskMemFree(mix_fmt);
    client->Release();
    input_running_.store(false, std::memory_order_release);
#else
    (void)device_id;
    (void)cb;
    (void)ready_event;
#endif
}

bool WasapiAudioHAL::start_output(int /*sample_rate*/, OutputCallback cb) {
    stop_output();
#if defined(_WIN32)
    if (!cb) {
        set_error("WASAPI output render callback is null");
        return false;
    }
    output_stop_req_.store(false, std::memory_order_release);
    output_init_ok_.store(false, std::memory_order_release);

    HANDLE ready_event = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ready_event) {
        set_error("CreateEventW failed for WASAPI output");
        return false;
    }

    output_thread_ = std::thread(&WasapiAudioHAL::render_thread_main, this, std::move(cb), ready_event);
    ::WaitForSingleObject(ready_event, 3000);
    ::CloseHandle(ready_event);

    if (!output_init_ok_.load(std::memory_order_acquire)) {
        stop_output();
        return false;
    }
    return true;
#else
    (void)cb;
    return false;
#endif
}

void WasapiAudioHAL::set_output_device(const std::string& device_id) {
    std::lock_guard<std::mutex> lock(output_dev_mu_);
    output_device_id_ = device_id;
}

std::vector<hal::AudioDeviceInfo> WasapiAudioHAL::list_output_devices() const {
    std::vector<hal::AudioDeviceInfo> out;
#if defined(_WIN32)
    ScopedComInit com(COINIT_MULTITHREADED);
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator),
                                  reinterpret_cast<void**>(&enumerator))) || !enumerator) {
        return out;
    }

    std::string default_id;
    IMMDevice* def_dev = nullptr;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &def_dev)) && def_dev) {
        LPWSTR wid = nullptr;
        if (SUCCEEDED(def_dev->GetId(&wid)) && wid) {
            default_id = wide_to_utf8(wid);
            ::CoTaskMemFree(wid);
        }
        def_dev->Release();
    }

    IMMDeviceCollection* coll = nullptr;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &coll)) && coll) {
        UINT count = 0;
        if (SUCCEEDED(coll->GetCount(&count))) {
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* dev = nullptr;
                if (FAILED(coll->Item(i, &dev)) || !dev) continue;
                LPWSTR wid = nullptr;
                std::string id;
                if (SUCCEEDED(dev->GetId(&wid)) && wid) {
                    id = wide_to_utf8(wid);
                    ::CoTaskMemFree(wid);
                }
                std::string friendly = id;
                IPropertyStore* store = nullptr;
                if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &store)) && store) {
                    PROPVARIANT pv;
                    ::PropVariantInit(&pv);
                    if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &pv)) &&
                        pv.vt == VT_LPWSTR && pv.pwszVal != nullptr) {
                        friendly = wide_to_utf8(pv.pwszVal);
                    }
                    ::PropVariantClear(&pv);
                    store->Release();
                }
                dev->Release();

                hal::AudioDeviceInfo info{};
                info.id = id;
                info.name = friendly;
                info.default_sample_rate = kDefaultSampleRate;
                info.is_default = (!default_id.empty() && id == default_id);
                out.push_back(std::move(info));
            }
        }
        coll->Release();
    }
    enumerator->Release();

    // Sort built-in speakers ahead of external headphones/headsets so TRRS splitters don't hijack monitor audio.
    std::stable_sort(out.begin(), out.end(), [](const hal::AudioDeviceInfo& a, const hal::AudioDeviceInfo& b) {
        auto score = [](const hal::AudioDeviceInfo& d) {
            std::string lo = d.name;
            for (char& c : lo) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            const bool is_hp = (lo.find("headphone") != std::string::npos || lo.find("headset") != std::string::npos);
            const bool is_spk = (!is_hp && lo.find("speaker") != std::string::npos);
            if (is_spk) return 0;
            if (d.is_default && !is_hp) return 1;
            if (!is_hp) return 2;
            return 3;
        };
        return score(a) < score(b);
    });
#endif
    return out;
}

void WasapiAudioHAL::stop_output() {
    output_stop_req_.store(true, std::memory_order_release);
    if (output_thread_.joinable()) {
        output_thread_.join();
    }
    output_running_.store(false, std::memory_order_release);
}

bool WasapiAudioHAL::is_output_running() const {
    return output_running_.load(std::memory_order_acquire);
}

void WasapiAudioHAL::render_thread_main(OutputCallback cb, void* ready_event) {
#if defined(_WIN32)
    ScopedComInit com(COINIT_MULTITHREADED);

    auto signal_ready = [&]() {
        if (ready_event) {
            ::SetEvent(static_cast<HANDLE>(ready_event));
        }
    };

    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = ::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    __uuidof(IMMDeviceEnumerator),
                                    reinterpret_cast<void**>(&enumerator));
    if (FAILED(hr) || !enumerator) {
        set_error(format_hr("WASAPI CoCreateInstance(output) failed", hr));
        signal_ready();
        return;
    }

    std::string chosen_out_id;
    {
        std::lock_guard<std::mutex> lock(output_dev_mu_);
        chosen_out_id = output_device_id_;
    }

    IMMDevice* device = nullptr;
    if (!chosen_out_id.empty() && chosen_out_id != "default") {
        const std::wstring wid = utf8_to_wide(chosen_out_id);
        hr = enumerator->GetDevice(wid.c_str(), &device);
        if (FAILED(hr) || !device) {
            hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        }
    } else {
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    }
    enumerator->Release();
    if (FAILED(hr) || !device) {
        set_error(format_hr("WASAPI GetDefaultAudioEndpoint(eRender) failed", hr));
        signal_ready();
        return;
    }

    IAudioClient* client = nullptr;
    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
    device->Release();
    if (FAILED(hr) || !client) {
        set_error(format_hr("WASAPI device->Activate(output) failed", hr));
        signal_ready();
        return;
    }

    WAVEFORMATEX* mix_fmt = nullptr;
    hr = client->GetMixFormat(&mix_fmt);
    if (FAILED(hr) || !mix_fmt) {
        set_error(format_hr("WASAPI GetMixFormat(output) failed", hr));
        client->Release();
        signal_ready();
        return;
    }

    constexpr REFERENCE_TIME kBufferDuration = 200000;
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                            kBufferDuration, 0, mix_fmt, nullptr);
    if (FAILED(hr)) {
        set_error(format_hr("WASAPI IAudioClient::Initialize(output) failed", hr));
        ::CoTaskMemFree(mix_fmt);
        client->Release();
        signal_ready();
        return;
    }

    HANDLE render_event = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!render_event || FAILED(hr = client->SetEventHandle(render_event))) {
        set_error(format_hr("WASAPI SetEventHandle(output) failed", hr));
        if (render_event) {
            ::CloseHandle(render_event);
        }
        ::CoTaskMemFree(mix_fmt);
        client->Release();
        signal_ready();
        return;
    }

    UINT32 buffer_frames = 0;
    hr = client->GetBufferSize(&buffer_frames);
    IAudioRenderClient* render = nullptr;
    if (SUCCEEDED(hr)) {
        hr = client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render));
    }
    if (FAILED(hr) || !render || buffer_frames == 0) {
        set_error(format_hr("WASAPI GetService(IAudioRenderClient) failed", hr));
        if (render) {
            render->Release();
        }
        ::CloseHandle(render_event);
        ::CoTaskMemFree(mix_fmt);
        client->Release();
        signal_ready();
        return;
    }

    // Pre-fill silence before Start() so WASAPI does not play uninitialized buffer contents.
    BYTE* pre_dst = nullptr;
    if (SUCCEEDED(render->GetBuffer(buffer_frames, &pre_dst)) && pre_dst) {
        std::memset(pre_dst, 0, static_cast<size_t>(buffer_frames) * mix_fmt->nBlockAlign);
        render->ReleaseBuffer(buffer_frames, AUDCLNT_BUFFERFLAGS_SILENT);
    }

    hr = client->Start();
    if (FAILED(hr)) {
        set_error(format_hr("WASAPI IAudioClient::Start(output) failed", hr));
        render->Release();
        ::CloseHandle(render_event);
        ::CoTaskMemFree(mix_fmt);
        client->Release();
        signal_ready();
        return;
    }

    const int out_sr = static_cast<int>(mix_fmt->nSamplesPerSec);
    output_running_.store(true, std::memory_order_release);
    output_init_ok_.store(true, std::memory_order_release);
    signal_ready();

    DWORD task_idx = 0;
    HANDLE mmcss = ::AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_idx);

    std::vector<float> mono_buf(buffer_frames, 0.0f);
    while (!output_stop_req_.load(std::memory_order_acquire)) {
        const DWORD wait_rc = ::WaitForSingleObject(render_event, 40);
        if (wait_rc != WAIT_OBJECT_0 && wait_rc != WAIT_TIMEOUT) {
            break;
        }
        UINT32 padding = 0;
        if (FAILED(client->GetCurrentPadding(&padding))) {
            break;
        }
        if (padding >= buffer_frames) {
            continue;
        }
        const UINT32 avail = buffer_frames - padding;
        BYTE* dst = nullptr;
        hr = render->GetBuffer(avail, &dst);
        if (FAILED(hr) || !dst) {
            if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
                break;
            }
            continue;
        }
        if (mono_buf.size() < avail) {
            mono_buf.resize(avail);
        }
        std::fill_n(mono_buf.data(), avail, 0.0f);
        cb(mono_buf.data(), avail, out_sr);
        write_render_buffer(mono_buf.data(), avail, mix_fmt, dst);
        render->ReleaseBuffer(avail, 0);
    }

    if (mmcss) {
        ::AvRevertMmThreadCharacteristics(mmcss);
    }
    client->Stop();
    render->Release();
    ::CloseHandle(render_event);
    ::CoTaskMemFree(mix_fmt);
    client->Release();
    output_running_.store(false, std::memory_order_release);
#else
    (void)cb;
    (void)ready_event;
#endif
}

void WasapiAudioHAL::start_device_change_monitoring(std::function<void()> on_change) {
    stop_device_change_monitoring();
#if defined(_WIN32)
    std::lock_guard<std::mutex> lock(notify_mu_);
    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(::CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator),
                                  reinterpret_cast<void**>(&enumerator))) ||
        !enumerator) {
        return;
    }
    auto* client = new KiloCwNotificationClient(std::move(on_change));
    if (FAILED(enumerator->RegisterEndpointNotificationCallback(client))) {
        client->Release();
        enumerator->Release();
        return;
    }
    auto* state = new NotifyState();
    state->enumerator = enumerator;
    state->client = client;
    notify_state_ = state;
#else
    (void)on_change;
#endif
}

void WasapiAudioHAL::stop_device_change_monitoring() {
#if defined(_WIN32)
    std::lock_guard<std::mutex> lock(notify_mu_);
    if (!notify_state_) {
        return;
    }
    if (notify_state_->enumerator && notify_state_->client) {
        notify_state_->enumerator->UnregisterEndpointNotificationCallback(notify_state_->client);
    }
    if (notify_state_->client) {
        notify_state_->client->Release();
    }
    if (notify_state_->enumerator) {
        notify_state_->enumerator->Release();
    }
    delete notify_state_;
    notify_state_ = nullptr;
#else
    (void)notify_state_;
#endif
}

}  // namespace kilocw::windows_hal
