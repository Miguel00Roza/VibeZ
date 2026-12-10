#include "client/video/VideoCodec.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <codecapi.h>
#include <icodecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mftransform.h>

#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace vibez::video {
namespace {

using Microsoft::WRL::ComPtr;

// MFT output samples are owned by the caller only when the stream advertises
// MFT_OUTPUT_STREAM_PROVIDES_SAMPLES. In the other case the sample belongs to
// the IMFSample we created, so releasing it again would corrupt the heap.
void ReleaseMftOutput(MFT_OUTPUT_DATA_BUFFER& output, const bool providesSamples) {
    if (output.pEvents) {
        output.pEvents->Release();
        output.pEvents = nullptr;
    }
    if (providesSamples && output.pSample) {
        output.pSample->Release();
        output.pSample = nullptr;
    }
}

std::once_flag gMediaFoundationOnce;
HRESULT gMediaFoundationResult = E_FAIL;

void EnsureMediaFoundation() {
    std::call_once(gMediaFoundationOnce, [] {
        gMediaFoundationResult = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    });
}

std::string HresultText(const HRESULT hr) {
    char buffer[64]{};
    _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "0x%08lX", static_cast<unsigned long>(hr));
    return buffer;
}

void SetFrameSize(IMFMediaType* type, const int width, const int height) {
    MFSetAttributeSize(type, MF_MT_FRAME_SIZE, static_cast<UINT32>(width), static_cast<UINT32>(height));
}

void SetFrameRate(IMFMediaType* type, const int fps) {
    MFSetAttributeRatio(type, MF_MT_FRAME_RATE, static_cast<UINT32>(std::max(1, fps)), 1u);
}

// Rate-control buffer (VBV) in bits. A quarter second lets a keyframe burst
// through without letting a backed-up encoder add hundreds of milliseconds of
// latency, which is exactly what a WAN screen share does not want.
std::uint32_t BufferBitsFor(const int bitrate) {
    const auto bits = static_cast<std::uint64_t>(std::max(500000, bitrate)) / 4;
    return static_cast<std::uint32_t>(std::clamp<std::uint64_t>(bits, 100000, 8u * 1024u * 1024u));
}

bool IsAsyncMft(IMFTransform* transform) {
    ComPtr<IMFAttributes> attributes;
    if (FAILED(transform->GetAttributes(&attributes)) || !attributes) return false;
    UINT32 async = 0;
    return SUCCEEDED(attributes->GetUINT32(MF_TRANSFORM_ASYNC, &async)) && async != 0;
}

void UnlockAsyncMft(IMFTransform* transform) {
    ComPtr<IMFAttributes> attributes;
    if (FAILED(transform->GetAttributes(&attributes)) || !attributes) return;
    attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
}

// Activates the first MFT in the category that accepts the input/output pair.
// Hardware is tried first; if every hardware MFT rejects the configuration the
// same list is enumerated again without the hardware flag.
ComPtr<IMFTransform> CreateTransform(const GUID category, const MFT_REGISTER_TYPE_INFO& input,
                                     const MFT_REGISTER_TYPE_INFO& output, bool& hardware,
                                     const bool allowHardware, std::string& error) {
    hardware = false;
    const UINT32 common = MFT_ENUM_FLAG_SORTANDFILTER | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SYNCMFT |
                          MFT_ENUM_FLAG_ASYNCMFT;
    const UINT32 passes[2] = {
        common | (allowHardware ? MFT_ENUM_FLAG_HARDWARE : 0u),
        common,
    };
    const int passCount = allowHardware ? 2 : 1;
    for (int pass = 0; pass < passCount; ++pass) {
        IMFActivate** activations = nullptr;
        UINT32 count = 0;
        const HRESULT enumerate = MFTEnumEx(category, passes[pass], &input, &output, &activations, &count);
        if (FAILED(enumerate) || activations == nullptr || count == 0) {
            if (activations != nullptr) CoTaskMemFree(activations);
            continue;
        }
        ComPtr<IMFTransform> chosen;
        for (UINT32 index = 0; index < count && !chosen; ++index) {
            // Async MFTs must be unlocked on the activation object before the
            // transform is created; setting the attribute afterwards is too
            // late for hardware encoders such as NVENC. Encoders that stay
            // asynchronous are driven through their event queue instead.
            activations[index]->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
            ComPtr<IMFTransform> candidate;
            if (FAILED(activations[index]->ActivateObject(IID_PPV_ARGS(&candidate))) || !candidate) continue;
            if (IsAsyncMft(candidate.Get())) UnlockAsyncMft(candidate.Get());
            chosen = std::move(candidate);
        }
        for (UINT32 index = 0; index < count; ++index) activations[index]->Release();
        CoTaskMemFree(activations);
        if (chosen) {
            hardware = pass == 0;
            return chosen;
        }
    }
    error = "No usable Media Foundation transform";
    return {};
}

bool SetCodecUInt(ICodecAPI* api, const GUID& property, const std::uint32_t value) {
    if (api == nullptr) return false;
    VARIANT variant {};
    VariantInit(&variant);
    variant.vt = VT_UI4;
    variant.ulVal = value;
    return SUCCEEDED(api->SetValue(const_cast<GUID*>(&property), &variant));
}

bool SetCodecBool(ICodecAPI* api, const GUID& property, const bool value) {
    if (api == nullptr) return false;
    VARIANT variant {};
    VariantInit(&variant);
    variant.vt = VT_BOOL;
    variant.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    return SUCCEEDED(api->SetValue(const_cast<GUID*>(&property), &variant));
}

void BgraToNv12Row(const std::uint8_t* src, std::uint8_t* yRow, std::uint8_t* uRow, std::uint8_t* vRow,
                   const int width) {
    for (int x = 0; x < width; ++x) {
        const int b = src[x * 4 + 0];
        const int g = src[x * 4 + 1];
        const int r = src[x * 4 + 2];
        // BT.709 limited range, matching what Media Foundation encoders expect
        // from screen content on Windows.
        const int luma = ((47 * r + 157 * g + 16 * b + 128) >> 8) + 16;
        yRow[x] = static_cast<std::uint8_t>(std::clamp(luma, 16, 235));
        if ((x & 1) == 0) {
            const int u = ((-26 * r - 87 * g + 112 * b + 128) >> 8) + 128;
            const int v = ((112 * r - 102 * g - 10 * b + 128) >> 8) + 128;
            uRow[x / 2] = static_cast<std::uint8_t>(std::clamp(u, 16, 240));
            vRow[x / 2] = static_cast<std::uint8_t>(std::clamp(v, 16, 240));
        }
    }
}

void Nv12PlanesToBgra(const std::uint8_t* yPlane, const std::uint8_t* uvPlane, const int yPitch, const int uvPitch,
                      const int width, const int height, std::vector<std::uint8_t>& out) {
    out.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* yRow = yPlane + static_cast<std::ptrdiff_t>(y) * yPitch;
        const std::uint8_t* uvRow = uvPlane + static_cast<std::ptrdiff_t>(y / 2) * uvPitch;
        std::uint8_t* dst = out.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4;
        for (int x = 0; x < width; ++x) {
            const int c = static_cast<int>(yRow[x]) - 16;
            const int d = static_cast<int>(uvRow[(x / 2) * 2 + 0]) - 128;
            const int e = static_cast<int>(uvRow[(x / 2) * 2 + 1]) - 128;
            // BT.709 limited range, the inverse of BgraToNv12Row. Using the
            // BT.601 coefficients here shifted every decoded colour.
            const int r = (298 * c + 459 * e + 128) >> 8;
            const int g = (298 * c - 55 * d - 136 * e + 128) >> 8;
            const int b = (298 * c + 541 * d + 128) >> 8;
            dst[x * 4 + 0] = static_cast<std::uint8_t>(std::clamp(b, 0, 255));
            dst[x * 4 + 1] = static_cast<std::uint8_t>(std::clamp(g, 0, 255));
            dst[x * 4 + 2] = static_cast<std::uint8_t>(std::clamp(r, 0, 255));
            dst[x * 4 + 3] = 255;
        }
    }
}

bool CopySampleBytes(IMFSample* sample, std::vector<std::uint8_t>& out, bool& cleanPoint) {
    if (sample == nullptr) return false;
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || !buffer) return false;
    BYTE* data = nullptr;
    DWORD length = 0;
    if (FAILED(buffer->Lock(&data, nullptr, &length)) || data == nullptr) return false;
    out.insert(out.end(), data, data + length);
    buffer->Unlock();
    UINT32 clean = 0;
    if (SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &clean)) && clean != 0) cleanPoint = true;
    return true;
}

// Reads the decoded NV12 image, honouring the real stride exposed by IMF2DBuffer
// (media foundation pads rows, so assuming width would skew wide frames).
bool DecodeNv12(IMFSample* sample, const int width, const int height, std::vector<std::uint8_t>& out) {
    ComPtr<IMFMediaBuffer> base;
    if (FAILED(sample->ConvertToContiguousBuffer(&base)) || !base) return false;

    const std::uint8_t* yPlane = nullptr;
    const std::uint8_t* uvPlane = nullptr;
    int yPitch = width;
    int uvPitch = width;

    ComPtr<IMF2DBuffer> buffer2d;
    if (SUCCEEDED(base.As(&buffer2d)) && buffer2d) {
        BYTE* scan0 = nullptr;
        LONG pitch = 0;
        if (FAILED(buffer2d->Lock2D(&scan0, &pitch)) || scan0 == nullptr) return false;
        yPlane = scan0;
        yPitch = static_cast<int>(pitch);
        uvPlane = scan0 + static_cast<std::ptrdiff_t>(pitch) * height;
        uvPitch = yPitch;
        Nv12PlanesToBgra(yPlane, uvPlane, yPitch, uvPitch, width, height, out);
        buffer2d->Unlock2D();
        return true;
    }

    BYTE* data = nullptr;
    DWORD length = 0;
    if (FAILED(base->Lock(&data, nullptr, &length)) || data == nullptr) return false;
    const auto expected = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3 / 2;
    if (length >= expected) {
        yPlane = data;
        uvPlane = data + static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        Nv12PlanesToBgra(yPlane, uvPlane, width, width, width, height, out);
    }
    base->Unlock();
    return length >= expected;
}

} // namespace

void BgraToNv12(const std::uint8_t* bgra, const int width, const int height, const int stride,
                std::vector<std::uint8_t>& out) {
    if (bgra == nullptr || width <= 0 || height <= 0) {
        out.clear();
        return;
    }
    const int pitch = stride > 0 ? stride : width * 4;
    const auto ySize = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    out.resize(ySize * 3 / 2);
    std::uint8_t* yPlane = out.data();
    std::uint8_t* uvPlane = out.data() + ySize;
    for (int y = 0; y < height; ++y) {
        const auto* src = bgra + static_cast<std::ptrdiff_t>(y) * pitch;
        std::uint8_t* yRow = yPlane + static_cast<std::size_t>(y) * width;
        std::uint8_t* uRow = uvPlane + static_cast<std::size_t>(y / 2) * width;
        std::uint8_t* vRow = uRow + 1;
        BgraToNv12Row(src, yRow, uRow, vRow, width);
    }
}

void Nv12ToBgra(const std::uint8_t* nv12, const int width, const int height, const int stride,
                std::vector<std::uint8_t>& out) {
    if (nv12 == nullptr || width <= 0 || height <= 0) {
        out.clear();
        return;
    }
    const int pitch = stride > 0 ? stride : width;
    Nv12PlanesToBgra(nv12, nv12 + static_cast<std::ptrdiff_t>(pitch) * height, pitch, pitch, width, height, out);
}

// ---------------------------------------------------------------------------
// Encoder
// ---------------------------------------------------------------------------

struct H264Encoder::Impl {
    ComPtr<IMFTransform> transform;
    ComPtr<IMFMediaEventGenerator> events;
    ComPtr<ICodecAPI> codecApi;
    int width{};
    int height{};
    int fps{30};
    int bitrate{4000000};
    bool hardware{};
    bool ready{};
    bool async{};
    bool providesSamples{};
    bool forceKeyframe{true};
    bool pendingKeyframe{};
    std::uint64_t frameIndex{};
    MFT_INPUT_STREAM_INFO inputInfo{};
    MFT_OUTPUT_STREAM_INFO outputInfo{};
    std::string error;

    void Release() {
        if (transform) {
            transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
            transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        codecApi.Reset();
        events.Reset();
        transform.Reset();
        ready = false;
        hardware = false;
        async = false;
        frameIndex = 0;
    }

    bool Configure() {
        if (!transform) return false;
        ComPtr<IMFMediaType> outputType;
        if (FAILED(MFCreateMediaType(&outputType)) || !outputType) return false;
        outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        outputType->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(std::max(500000, bitrate)));
        outputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        outputType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
        SetFrameSize(outputType.Get(), width, height);
        SetFrameRate(outputType.Get(), fps);

        ComPtr<IMFMediaType> inputType;
        if (FAILED(MFCreateMediaType(&inputType)) || !inputType) return false;
        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        inputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        SetFrameSize(inputType.Get(), width, height);
        SetFrameRate(inputType.Get(), fps);
        MFSetAttributeRatio(inputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        inputType->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(width));

        HRESULT hr = transform->SetOutputType(0, outputType.Get(), 0);
        if (SUCCEEDED(hr)) hr = transform->SetInputType(0, inputType.Get(), 0);
        if (FAILED(hr)) {
            // Some MFTs are picky about the order; retry with the input first.
            transform->SetInputType(0, nullptr, 0);
            transform->SetOutputType(0, nullptr, 0);
            hr = transform->SetInputType(0, inputType.Get(), 0);
            if (SUCCEEDED(hr)) hr = transform->SetOutputType(0, outputType.Get(), 0);
        }
        if (FAILED(hr)) {
            error = "Encoder rejected " + std::to_string(width) + "x" + std::to_string(height) +
                    " NV12/H.264 (" + HresultText(hr) + ")";
            return false;
        }

        transform.As(&codecApi);
        if (codecApi) {
            SetCodecUInt(codecApi.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
            SetCodecUInt(codecApi.Get(), CODECAPI_AVEncCommonMeanBitRate, static_cast<std::uint32_t>(bitrate));
            SetCodecUInt(codecApi.Get(), CODECAPI_AVEncCommonMaxBitRate, static_cast<std::uint32_t>(bitrate));
            SetCodecUInt(codecApi.Get(), CODECAPI_AVEncCommonBufferSize, BufferBitsFor(bitrate));
            SetCodecUInt(codecApi.Get(), CODECAPI_AVEncMPVGOPSize, static_cast<std::uint32_t>(std::max(1, fps) * 2));
            SetCodecUInt(codecApi.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 0);
            SetCodecBool(codecApi.Get(), CODECAPI_AVEncCommonLowLatency, true);
            SetCodecBool(codecApi.Get(), CODECAPI_AVEncH264CABACEnable, true);
        }

        inputInfo = {};
        outputInfo = {};
        transform->GetInputStreamInfo(0, &inputInfo);
        transform->GetOutputStreamInfo(0, &outputInfo);
        providesSamples = (outputInfo.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;
        async = IsAsyncMft(transform.Get());
        transform.As(&events);

        transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        frameIndex = 0;
        forceKeyframe = true;
        ready = true;
        return true;
    }

    // Pulls any access units the transform has ready. Synchronous MFTs are
    // drained directly; asynchronous ones (hardware NVENC/AMF/QuickSync) are
    // driven through their event queue. Returns false only on a hard error.
    bool PumpOutput(std::vector<std::uint8_t>& outData, bool& outKey, const DWORD timeoutMs) {
        const auto collect = [&](MFT_OUTPUT_DATA_BUFFER& output) {
            std::vector<std::uint8_t> bytes;
            bool clean = false;
            if (CopySampleBytes(output.pSample, bytes, clean)) {
                outData.insert(outData.end(), bytes.begin(), bytes.end());
                outKey = outKey || clean;
            }
        };

        if (!async) {
            for (;;) {
                MFT_OUTPUT_DATA_BUFFER output {};
                output.dwStreamID = 0;
                ComPtr<IMFSample> sample;
                ComPtr<IMFMediaBuffer> buffer;
                if (!providesSamples) {
                    const DWORD size = std::max<DWORD>(outputInfo.cbSize, 1);
                    if (FAILED(MFCreateSample(&sample)) || FAILED(MFCreateMemoryBuffer(size, &buffer))) break;
                    sample->AddBuffer(buffer.Get());
                    output.pSample = sample.Get();
                }
                DWORD status = 0;
                const HRESULT result = transform->ProcessOutput(0, 1, &output, &status);
                if (result == MF_E_TRANSFORM_STREAM_CHANGE || result == MF_E_TRANSFORM_TYPE_NOT_SET) {
                    ReleaseMftOutput(output, providesSamples);
                    if (!Configure()) return false;
                    continue;
                }
                if (result == MF_E_TRANSFORM_NEED_MORE_INPUT) {
                    ReleaseMftOutput(output, providesSamples);
                    break;
                }
                if (FAILED(result)) {
                    ReleaseMftOutput(output, providesSamples);
                    return false;
                }
                collect(output);
                ReleaseMftOutput(output, providesSamples);
            }
            return true;
        }

        if (!events) return false;
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        for (;;) {
            ComPtr<IMFMediaEvent> event;
            const HRESULT eventResult = events->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event);
            if (eventResult == MF_E_NO_EVENTS_AVAILABLE) {
                if (GetTickCount64() >= deadline) break;
                Sleep(1);
                continue;
            }
            if (FAILED(eventResult)) return false;
            MediaEventType type = MEUnknown;
            event->GetType(&type);
            if (type == METransformNeedInput || type == METransformDrainComplete) break;
            if (type != METransformHaveOutput) continue;

            MFT_OUTPUT_DATA_BUFFER output {};
            output.dwStreamID = 0;
            ComPtr<IMFSample> sample;
            ComPtr<IMFMediaBuffer> buffer;
            if (!providesSamples) {
                const DWORD size = std::max<DWORD>(outputInfo.cbSize, 1);
                if (FAILED(MFCreateSample(&sample)) || FAILED(MFCreateMemoryBuffer(size, &buffer))) break;
                sample->AddBuffer(buffer.Get());
                output.pSample = sample.Get();
            }
            DWORD status = 0;
            const HRESULT result = transform->ProcessOutput(0, 1, &output, &status);
            if (result == MF_E_TRANSFORM_STREAM_CHANGE || result == MF_E_TRANSFORM_TYPE_NOT_SET) {
                ReleaseMftOutput(output, providesSamples);
                if (!Configure()) return false;
                continue;
            }
            if (FAILED(result)) {
                ReleaseMftOutput(output, providesSamples);
                return false;
            }
            collect(output);
            ReleaseMftOutput(output, providesSamples);
        }
        return true;
    }
};

H264Encoder::H264Encoder() : impl_(std::make_unique<Impl>()) {}
H264Encoder::~H264Encoder() { Reset(); }

bool H264Encoder::Available() {
    EnsureMediaFoundation();
    if (FAILED(gMediaFoundationResult)) return false;
    MFT_REGISTER_TYPE_INFO input {MFMediaType_Video, MFVideoFormat_NV12};
    MFT_REGISTER_TYPE_INFO output {MFMediaType_Video, MFVideoFormat_H264};
    IMFActivate** activations = nullptr;
    UINT32 count = 0;
    const HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER,
                                 MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE |
                                     MFT_ENUM_FLAG_SORTANDFILTER,
                                 &input, &output, &activations, &count);
    if (activations != nullptr) {
        for (UINT32 index = 0; index < count; ++index) activations[index]->Release();
        CoTaskMemFree(activations);
    }
    return SUCCEEDED(hr) && count > 0;
}

bool H264Encoder::Initialize(const int width, const int height, const int fps, const int bitrateBps) {
    Reset();
    EnsureMediaFoundation();
    if (FAILED(gMediaFoundationResult)) {
        impl_->error = "Media Foundation is not available";
        return false;
    }
    const int evenWidth = std::max(2, width - (width % 2));
    const int evenHeight = std::max(2, height - (height % 2));
    if (evenWidth > 7680 || evenHeight > 4320) {
        impl_->error = "Frame size is too large";
        return false;
    }
    impl_->width = evenWidth;
    impl_->height = evenHeight;
    impl_->fps = std::max(1, fps);
    impl_->bitrate = std::max(500000, bitrateBps);

    MFT_REGISTER_TYPE_INFO input {MFMediaType_Video, MFVideoFormat_NV12};
    MFT_REGISTER_TYPE_INFO output {MFMediaType_Video, MFVideoFormat_H264};
    bool hardware = false;
    auto transform = CreateTransform(MFT_CATEGORY_VIDEO_ENCODER, input, output, hardware, true, impl_->error);
    if (!transform) return false;
    impl_->transform = std::move(transform);
    impl_->hardware = hardware;
    if (!impl_->Configure()) {
        impl_->Release();
        return false;
    }
    return true;
}

bool H264Encoder::Reconfigure(const int width, const int height, const int fps, const int bitrateBps) {
    return Initialize(width, height, fps, bitrateBps);
}

void H264Encoder::Reset() {
    if (impl_) impl_->Release();
}

void H264Encoder::SetBitrate(const int bitrateBps) {
    if (!impl_ || !impl_->ready) return;
    impl_->bitrate = std::max(500000, bitrateBps);
    SetCodecUInt(impl_->codecApi.Get(), CODECAPI_AVEncCommonMeanBitRate, static_cast<std::uint32_t>(impl_->bitrate));
    SetCodecUInt(impl_->codecApi.Get(), CODECAPI_AVEncCommonMaxBitRate, static_cast<std::uint32_t>(impl_->bitrate));
    SetCodecUInt(impl_->codecApi.Get(), CODECAPI_AVEncCommonBufferSize, BufferBitsFor(impl_->bitrate));
}

void H264Encoder::RequestKeyframe() noexcept {
    if (impl_) impl_->forceKeyframe = true;
}

bool H264Encoder::Ready() const noexcept { return impl_ && impl_->ready; }
bool H264Encoder::Hardware() const noexcept { return impl_ && impl_->hardware; }
const std::string& H264Encoder::LastError() const noexcept {
    static const std::string empty;
    return impl_ ? impl_->error : empty;
}

bool H264Encoder::Encode(const std::uint8_t* nv12, const int stride, EncodedFrame& out) {
    out = {};
    if (!impl_ || !impl_->ready || nv12 == nullptr) return false;
    auto& state = *impl_;
    const int pitch = stride > 0 ? stride : state.width;
    const auto ySize = static_cast<std::size_t>(state.width) * static_cast<std::size_t>(state.height);
    const std::size_t uvOffset = static_cast<std::size_t>(pitch) * static_cast<std::size_t>(state.height);
    const std::size_t total = uvOffset + static_cast<std::size_t>(pitch) * static_cast<std::size_t>(state.height) / 2;
    (void)ySize;

    if (state.forceKeyframe && state.codecApi) {
        if (SetCodecUInt(state.codecApi.Get(), CODECAPI_AVEncVideoForceKeyFrame, 1)) {
            state.pendingKeyframe = true;
            state.forceKeyframe = false;
        }
    }

    ComPtr<IMFSample> sample;
    ComPtr<IMFMediaBuffer> buffer;
    const auto capacity = static_cast<DWORD>(std::max<std::size_t>(total, state.inputInfo.cbSize));
    if (FAILED(MFCreateSample(&sample)) || FAILED(MFCreateMemoryBuffer(capacity, &buffer))) return false;
    BYTE* destination = nullptr;
    if (FAILED(buffer->Lock(&destination, nullptr, nullptr)) || destination == nullptr) return false;
    std::memcpy(destination, nv12, total);
    buffer->Unlock();
    buffer->SetCurrentLength(static_cast<DWORD>(total));
    sample->AddBuffer(buffer.Get());
    const LONGLONG frameDuration = 10000000LL / std::max(1, state.fps);
    sample->SetSampleTime(static_cast<LONGLONG>(state.frameIndex) * frameDuration);
    sample->SetSampleDuration(frameDuration);
    ++state.frameIndex;

    HRESULT hr = state.transform->ProcessInput(0, sample.Get(), 0);
    // A hardware MFT signals readiness through its event queue; if it is not
    // accepting yet, drain pending pictures (which also consumes the
    // METransformNeedInput event) and retry a couple of times.
    for (int attempt = 0; attempt < 4 && hr == MF_E_NOTACCEPTING; ++attempt) {
        if (!state.PumpOutput(out.data, out.keyframe, state.async ? 8 : 0)) {
            state.error = "Encoder could not drain its output queue";
            return false;
        }
        hr = state.transform->ProcessInput(0, sample.Get(), 0);
    }
    if (FAILED(hr)) {
        state.error = "Encoder ProcessInput failed (" + HresultText(hr) + ")";
        return false;
    }

    if (!state.PumpOutput(out.data, out.keyframe, state.async ? 12 : 0)) {
        state.error = "Encoder ProcessOutput failed";
        return false;
    }

    if (out.data.empty()) {
        // The transform accepted the frame but buffered it (common with B
        // frame-free low latency modes). Not an error: the next tick carries
        // the access unit.
        return true;
    }
    if (state.pendingKeyframe) {
        out.keyframe = true;
        state.pendingKeyframe = false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Decoder
// ---------------------------------------------------------------------------

struct H264Decoder::Impl {
    ComPtr<IMFTransform> transform;
    int width{};
    int height{};
    int outputWidth{};
    int outputHeight{};
    bool ready{};
    bool async{};
    bool providesSamples{};
    MFT_INPUT_STREAM_INFO inputInfo{};
    MFT_OUTPUT_STREAM_INFO outputInfo{};
    std::uint64_t frameIndex{};
    int expectedWidth{};
    int expectedHeight{};
    std::string error;

    void Release() {
        if (transform) {
            transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
            transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        transform.Reset();
        ready = false;
        outputWidth = outputHeight = 0;
        frameIndex = 0;
    }

    bool SetOutputType() {
        // Prefer the size the caller announced. The decoder's first enumeration
        // can still report its default 1080p surface before it parses the SPS,
        // and fixing the output type to that would make it wait forever.
        if (expectedWidth > 0 && expectedHeight > 0) {
            ComPtr<IMFMediaType> requested;
            if (SUCCEEDED(MFCreateMediaType(&requested)) && requested) {
                requested->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                requested->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
                SetFrameSize(requested.Get(), expectedWidth, expectedHeight);
                SetFrameRate(requested.Get(), 30);
                MFSetAttributeRatio(requested.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
                if (SUCCEEDED(transform->SetOutputType(0, requested.Get(), 0))) {
                    outputWidth = expectedWidth;
                    outputHeight = expectedHeight;
                    transform->GetOutputStreamInfo(0, &outputInfo);
                    providesSamples = (outputInfo.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;
                    ready = true;
                    return true;
                }
            }
        }
        // After MF_E_TRANSFORM_STREAM_CHANGE the decoder exposes the size it
        // parsed from the SPS. Prefer NV12; the painter expects BGRA and the
        // conversion is cheap.
        for (DWORD index = 0;; ++index) {
            ComPtr<IMFMediaType> type;
            const HRESULT available = transform->GetOutputAvailableType(0, index, &type);
            if (available == MF_E_NO_MORE_TYPES) break;
            if (FAILED(available) || !type) continue;
            GUID subtype {};
            if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)) || subtype != MFVideoFormat_NV12) continue;
            if (SUCCEEDED(transform->SetOutputType(0, type.Get(), 0))) {
                UINT32 width = 0, height = 0;
                if (SUCCEEDED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height))) {
                    outputWidth = static_cast<int>(width);
                    outputHeight = static_cast<int>(height);
                }
                if (outputWidth <= 0) outputWidth = expectedWidth;
                if (outputHeight <= 0) outputHeight = expectedHeight;
                transform->GetOutputStreamInfo(0, &outputInfo);
                providesSamples = (outputInfo.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;
                ready = outputWidth > 0 && outputHeight > 0;
                return ready;
            }
        }
        error = "Decoder does not expose an NV12 output";
        return false;
    }

    bool Configure() {
        if (!transform) return false;
        ComPtr<IMFMediaType> inputType;
        if (FAILED(MFCreateMediaType(&inputType)) || !inputType) return false;
        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);

        HRESULT hr = transform->SetInputType(0, inputType.Get(), 0);
        if (FAILED(hr)) {
            error = "Decoder rejected the H.264 input type (" + HresultText(hr) + ")";
            return false;
        }
        // The decoder only knows the real frame size after it parses the SPS,
        // so the output type is negotiated on the first STREAM_CHANGE instead
        // of guessing a default (which would be 1920x1080).
        outputWidth = outputHeight = 0;
        ready = true;
        transform->GetInputStreamInfo(0, &inputInfo);
        transform->GetOutputStreamInfo(0, &outputInfo);
        providesSamples = (outputInfo.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;
        async = IsAsyncMft(transform.Get());
        transform->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
        frameIndex = 0;
        return true;
    }
};

H264Decoder::H264Decoder() : impl_(std::make_unique<Impl>()) {}
H264Decoder::~H264Decoder() { Reset(); }

void H264Decoder::Reset() {
    if (impl_) impl_->Release();
}

void H264Decoder::SetStreamSize(const int width, const int height) {
    if (!impl_) return;
    if (impl_->expectedWidth == width && impl_->expectedHeight == height) return;
    impl_->expectedWidth = width;
    impl_->expectedHeight = height;
    // Force a fresh input type on the next keyframe so the new size is used.
    if (impl_->transform) impl_->Release();
}

bool H264Decoder::Ready() const noexcept { return impl_ && impl_->ready; }
const std::string& H264Decoder::LastError() const noexcept {
    static const std::string empty;
    return impl_ ? impl_->error : empty;
}

H264Decoder::DecodeStatus H264Decoder::DecodeFrame(const std::uint8_t* data, const std::size_t size,
                                                   DecodedFrame& out) {
    out = {};
    if (data == nullptr || size == 0) return DecodeStatus::Failed;
    EnsureMediaFoundation();
    if (FAILED(gMediaFoundationResult)) {
        impl_->error = "Media Foundation is not available";
        return DecodeStatus::Failed;
    }
    if (!impl_->transform) {
        MFT_REGISTER_TYPE_INFO input {MFMediaType_Video, MFVideoFormat_H264};
        MFT_REGISTER_TYPE_INFO output {MFMediaType_Video, MFVideoFormat_NV12};
        bool hardware = false;
        std::string error;
        auto transform = CreateTransform(MFT_CATEGORY_VIDEO_DECODER, input, output, hardware, false, error);
        if (!transform) {
            impl_->error = error;
            return DecodeStatus::Failed;
        }
        impl_->transform = std::move(transform);
        if (!impl_->Configure()) {
            impl_->Release();
            return DecodeStatus::Failed;
        }
    }
    auto& state = *impl_;

    ComPtr<IMFSample> sample;
    ComPtr<IMFMediaBuffer> buffer;
    const auto capacity = static_cast<DWORD>(std::max<std::size_t>(size, state.inputInfo.cbSize));
    if (FAILED(MFCreateSample(&sample)) || FAILED(MFCreateMemoryBuffer(capacity, &buffer))) {
        return DecodeStatus::Failed;
    }
    BYTE* destination = nullptr;
    if (FAILED(buffer->Lock(&destination, nullptr, nullptr)) || destination == nullptr) {
        return DecodeStatus::Failed;
    }
    std::memcpy(destination, data, size);
    buffer->Unlock();
    buffer->SetCurrentLength(static_cast<DWORD>(size));
    sample->AddBuffer(buffer.Get());
    const LONGLONG frameDuration = 10000000LL / 30;
    sample->SetSampleTime(static_cast<LONGLONG>(state.frameIndex) * frameDuration);
    sample->SetSampleDuration(frameDuration);
    ++state.frameIndex;

    HRESULT hr = state.transform->ProcessInput(0, sample.Get(), 0);
    if (hr == MF_E_NOTACCEPTING) {
        for (;;) {
            MFT_OUTPUT_DATA_BUFFER drain {};
            ComPtr<IMFSample> drainSample;
            ComPtr<IMFMediaBuffer> drainBuffer;
            if (!state.providesSamples) {
                if (FAILED(MFCreateSample(&drainSample)) ||
                    FAILED(MFCreateMemoryBuffer(std::max<DWORD>(state.outputInfo.cbSize, 1), &drainBuffer))) {
                    break;
                }
                drainSample->AddBuffer(drainBuffer.Get());
                drain.pSample = drainSample.Get();
            }
            DWORD status = 0;
            const HRESULT result = state.transform->ProcessOutput(0, 1, &drain, &status);
            if (result != S_OK) {
                ReleaseMftOutput(drain, state.providesSamples);
                break;
            }
            if (drain.pSample && state.outputWidth > 0) {
                DecodeNv12(drain.pSample, state.outputWidth, state.outputHeight, out.bgra);
                out.width = state.outputWidth;
                out.height = state.outputHeight;
            }
            ReleaseMftOutput(drain, state.providesSamples);
        }
        hr = state.transform->ProcessInput(0, sample.Get(), 0);
    }
    if (FAILED(hr) && hr != MF_E_NOTACCEPTING) {
        state.error = "Decoder ProcessInput failed (" + HresultText(hr) + ")";
        return DecodeStatus::Failed;
    }

    // A broken stream is different from a decoder that simply still owes a
    // picture: only the former justifies asking the sender for a keyframe.
    bool hardError = false;
    for (;;) {
        MFT_OUTPUT_DATA_BUFFER output {};
        output.dwStreamID = 0;
        ComPtr<IMFSample> outputSample;
        ComPtr<IMFMediaBuffer> outputBuffer;
        if (!state.providesSamples) {
            const DWORD size = std::max<DWORD>(state.outputInfo.cbSize, 1);
            if (FAILED(MFCreateSample(&outputSample)) || FAILED(MFCreateMemoryBuffer(size, &outputBuffer))) break;
            outputSample->AddBuffer(outputBuffer.Get());
            output.pSample = outputSample.Get();
        }
        DWORD status = 0;
        const HRESULT result = state.transform->ProcessOutput(0, 1, &output, &status);
        if (result == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            ReleaseMftOutput(output, state.providesSamples);
            break;
        }
        if (result == MF_E_TRANSFORM_STREAM_CHANGE || result == MF_E_TRANSFORM_TYPE_NOT_SET) {
            ReleaseMftOutput(output, state.providesSamples);
            if (!state.SetOutputType()) {
                state.error = "Decoder could not negotiate an output type";
                hardError = true;
                break;
            }
            continue;
        }
        if (FAILED(result)) {
            ReleaseMftOutput(output, state.providesSamples);
            state.error = "Decoder ProcessOutput failed (" + HresultText(result) + ")";
            hardError = true;
            break;
        }
        if (output.pSample && state.outputWidth > 0) {
            std::vector<std::uint8_t> image;
            if (DecodeNv12(output.pSample, state.outputWidth, state.outputHeight, image)) {
                out.width = state.outputWidth;
                out.height = state.outputHeight;
                out.bgra = std::move(image);
            }
        }
        ReleaseMftOutput(output, state.providesSamples);
    }
    if (hardError && out.Empty()) return DecodeStatus::Failed;
    return out.Empty() ? DecodeStatus::Pending : DecodeStatus::Frame;
}

} // namespace vibez::video
