#include "client/video/VideoRecorder.hpp"

#include "client/video/VideoCodec.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <mfapi.h>
#include <codecapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>

namespace vibez::video {
namespace {

using Microsoft::WRL::ComPtr;

std::once_flag gRecorderMfOnce;
HRESULT gRecorderMfResult = E_FAIL;

void EnsureMediaFoundation() {
    std::call_once(gRecorderMfOnce, [] { gRecorderMfResult = MFStartup(MF_VERSION, MFSTARTUP_FULL); });
}

std::string HresultText(const HRESULT hr) {
    char buffer[64]{};
    _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "0x%08lX", static_cast<unsigned long>(hr));
    return buffer;
}

void SetSize(IMFMediaType* type, const int width, const int height) {
    MFSetAttributeSize(type, MF_MT_FRAME_SIZE, static_cast<UINT32>(width), static_cast<UINT32>(height));
}

void SetRate(IMFMediaType* type, const int fps) {
    MFSetAttributeRatio(type, MF_MT_FRAME_RATE, static_cast<UINT32>(std::max(1, fps)), 1u);
    MFSetAttributeRatio(type, MF_MT_PIXEL_ASPECT_RATIO, 1u, 1u);
    type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
}

} // namespace

struct VideoRecorder::Impl {
    ComPtr<IMFSinkWriter> writer;
    DWORD stream{};
    int width{};
    int height{};
    int fps{30};
    bool active{};
    std::vector<std::uint8_t> nv12;
    std::string error;

    void Reset() {
        if (writer) {
            writer->Finalize();
            writer.Reset();
        }
        active = false;
        width = 0;
        height = 0;
        nv12.clear();
    }
};

VideoRecorder::VideoRecorder() : impl_(std::make_unique<Impl>()) {}

VideoRecorder::~VideoRecorder() { Stop(); }

bool VideoRecorder::Start(const std::wstring& path, const int width, const int height, const int fps,
                          const int bitrateBps, std::string& error) {
    Stop();
    error.clear();
    if (path.empty() || width < 16 || height < 16) {
        error = "invalid recording arguments";
        return false;
    }
    EnsureMediaFoundation();
    if (FAILED(gRecorderMfResult)) {
        error = "Media Foundation unavailable (" + HresultText(gRecorderMfResult) + ")";
        return false;
    }

    ComPtr<IMFAttributes> attributes;
    if (FAILED(MFCreateAttributes(&attributes, 2))) {
        error = "could not create Sink Writer attributes";
        return false;
    }
    attributes->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
    attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);

    ComPtr<IMFSinkWriter> writer;
    HRESULT hr = MFCreateSinkWriterFromURL(path.c_str(), nullptr, attributes.Get(), &writer);
    if (FAILED(hr) || !writer) {
        error = "could not create the MP4 writer (" + HresultText(hr) + ")";
        return false;
    }

    ComPtr<IMFMediaType> output;
    hr = MFCreateMediaType(&output);
    if (SUCCEEDED(hr)) hr = output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    if (SUCCEEDED(hr)) hr = output->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(std::max(500000, bitrateBps)));
    if (SUCCEEDED(hr)) SetSize(output.Get(), width, height);
    if (SUCCEEDED(hr)) SetRate(output.Get(), fps);
    if (SUCCEEDED(hr)) hr = output->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
    DWORD stream = 0;
    if (SUCCEEDED(hr)) hr = writer->AddStream(output.Get(), &stream);
    if (FAILED(hr)) {
        error = "the H.264 encoder rejected the recording format (" + HresultText(hr) + ")";
        return false;
    }

    ComPtr<IMFMediaType> input;
    hr = MFCreateMediaType(&input);
    if (SUCCEEDED(hr)) hr = input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    if (SUCCEEDED(hr)) SetSize(input.Get(), width, height);
    if (SUCCEEDED(hr)) SetRate(input.Get(), fps);
    if (SUCCEEDED(hr)) hr = input->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(width));
    if (SUCCEEDED(hr)) hr = writer->SetInputMediaType(stream, input.Get(), nullptr);
    if (SUCCEEDED(hr)) hr = writer->BeginWriting();
    if (FAILED(hr)) {
        error = "could not start the MP4 writer (" + HresultText(hr) + ")";
        return false;
    }

    impl_->writer = writer;
    impl_->stream = stream;
    impl_->width = width;
    impl_->height = height;
    impl_->fps = std::max(1, fps);
    impl_->nv12.assign(static_cast<std::size_t>(width) * height * 3 / 2, 0);
    impl_->error.clear();
    impl_->active = true;
    return true;
}

bool VideoRecorder::WriteFrame(const std::uint8_t* bgra, const int stride, const std::int64_t timestampMs) {
    if (!impl_ || !impl_->active || !impl_->writer || bgra == nullptr) return false;
    const int width = impl_->width;
    const int height = impl_->height;
    if (width <= 0 || height <= 0) return false;

    BgraToNv12(bgra, width, height, stride, impl_->nv12);

    ComPtr<IMFMediaBuffer> buffer;
    HRESULT hr = MFCreateMemoryBuffer(static_cast<DWORD>(impl_->nv12.size()), &buffer);
    if (FAILED(hr) || !buffer) {
        impl_->error = "could not allocate a recording buffer (" + HresultText(hr) + ")";
        return false;
    }
    BYTE* destination = nullptr;
    if (FAILED(buffer->Lock(&destination, nullptr, nullptr)) || destination == nullptr) {
        impl_->error = "could not lock the recording buffer";
        return false;
    }
    std::memcpy(destination, impl_->nv12.data(), impl_->nv12.size());
    buffer->Unlock();
    buffer->SetCurrentLength(static_cast<DWORD>(impl_->nv12.size()));

    ComPtr<IMFSample> sample;
    hr = MFCreateSample(&sample);
    if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
    if (SUCCEEDED(hr)) hr = sample->SetSampleTime(timestampMs * 10000);
    if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(10000000 / impl_->fps);
    if (SUCCEEDED(hr)) hr = impl_->writer->WriteSample(impl_->stream, sample.Get());
    if (FAILED(hr)) {
        impl_->error = "could not write a recording frame (" + HresultText(hr) + ")";
        return false;
    }
    return true;
}

void VideoRecorder::Stop() {
    if (!impl_) return;
    impl_->Reset();
}

bool VideoRecorder::Active() const noexcept { return impl_ && impl_->active; }

int VideoRecorder::width() const { return impl_ ? impl_->width : 0; }

int VideoRecorder::height() const { return impl_ ? impl_->height : 0; }

const std::string& VideoRecorder::LastError() const noexcept {
    static const std::string empty;
    return impl_ ? impl_->error : empty;
}

} // namespace vibez::video
