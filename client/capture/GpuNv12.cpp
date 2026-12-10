#include "client/capture/GpuNv12.hpp"

#include <algorithm>
#include <cstring>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <d3d11.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace vibez::capture {

struct GpuNv12Converter::Impl {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VideoDevice> videoDevice;
    ComPtr<ID3D11VideoContext> videoContext;
    ComPtr<ID3D11VideoProcessorEnumerator> enumerator;
    ComPtr<ID3D11VideoProcessor> processor;
    ComPtr<ID3D11Texture2D> bgraTexture;
    ComPtr<ID3D11Texture2D> nv12Texture;
    ComPtr<ID3D11Texture2D> nv12Staging;
    ComPtr<ID3D11VideoProcessorInputView> inputView;
    ComPtr<ID3D11VideoProcessorOutputView> outputView;
    int inputWidth{};
    int inputHeight{};
    int maxWidth{};
    int outputWidth{};
    int outputHeight{};
    std::string error;

    void ReleaseResources() {
        inputView.Reset();
        outputView.Reset();
        nv12Staging.Reset();
        nv12Texture.Reset();
        bgraTexture.Reset();
        processor.Reset();
        enumerator.Reset();
        inputWidth = inputHeight = 0;
        maxWidth = 0;
        outputWidth = outputHeight = 0;
    }

    // Keeps the encoder on even dimensions and, when the share asks for a
    // smaller picture, scales on the GPU instead of the CPU. The aspect ratio
    // is preserved so the viewer never sees a stretched desktop.
    static void ComputeOutputSize(const int width, const int height, const int limit, int& outWidth,
                                  int& outHeight) {
        outWidth = width & ~1;
        outHeight = height & ~1;
        if (limit > 0 && outWidth > limit) {
            const int target = limit & ~1;
            if (target >= 16) {
                outWidth = target;
                outHeight = static_cast<int>(static_cast<long long>(height) * target / width) & ~1;
            }
        }
        outWidth = (std::max)(outWidth, 16);
        outHeight = (std::max)(outHeight, 16);
    }

    bool EnsureResources(const int width, const int height, const int limit) {
        if (processor && inputWidth == width && inputHeight == height && maxWidth == limit) return true;
        ReleaseResources();

        int outWidth = 0;
        int outHeight = 0;
        ComputeOutputSize(width, height, limit, outWidth, outHeight);
        if (width < 16 || height < 16) {
            error = "dimensoes pequenas demais para NV12";
            return false;
        }

        D3D11_TEXTURE2D_DESC sourceDesc{};
        sourceDesc.Width = static_cast<UINT>(width);
        sourceDesc.Height = static_cast<UINT>(height);
        sourceDesc.MipLevels = 1;
        sourceDesc.ArraySize = 1;
        sourceDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sourceDesc.SampleDesc.Count = 1;
        sourceDesc.Usage = D3D11_USAGE_DEFAULT;
        sourceDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&sourceDesc, nullptr, bgraTexture.ReleaseAndGetAddressOf()))) {
            error = "nao foi possivel criar a textura BGRA de conversao";
            return false;
        }

        D3D11_TEXTURE2D_DESC nv12Desc{};
        nv12Desc.Width = static_cast<UINT>(outWidth);
        nv12Desc.Height = static_cast<UINT>(outHeight);
        nv12Desc.MipLevels = 1;
        nv12Desc.ArraySize = 1;
        nv12Desc.Format = DXGI_FORMAT_NV12;
        nv12Desc.SampleDesc.Count = 1;
        nv12Desc.Usage = D3D11_USAGE_DEFAULT;
        nv12Desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&nv12Desc, nullptr, nv12Texture.ReleaseAndGetAddressOf()))) {
            error = "nao foi possivel criar a textura NV12";
            return false;
        }

        D3D11_TEXTURE2D_DESC stagingDesc = nv12Desc;
        stagingDesc.Usage = D3D11_USAGE_STAGING;
        stagingDesc.BindFlags = 0;
        stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&stagingDesc, nullptr, nv12Staging.ReleaseAndGetAddressOf()))) {
            error = "nao foi possivel criar a textura NV12 de leitura";
            return false;
        }

        D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
        content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        content.InputWidth = static_cast<UINT>(width);
        content.InputHeight = static_cast<UINT>(height);
        content.OutputWidth = static_cast<UINT>(outWidth);
        content.OutputHeight = static_cast<UINT>(outHeight);
        content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        if (FAILED(videoDevice->CreateVideoProcessorEnumerator(
                &content, enumerator.ReleaseAndGetAddressOf()))) {
            error = "o driver recusou o processador de video NV12";
            return false;
        }
        if (FAILED(videoDevice->CreateVideoProcessor(enumerator.Get(), 0,
                                                     processor.ReleaseAndGetAddressOf()))) {
            error = "nao foi possivel criar o processador de video";
            return false;
        }

        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputDesc{};
        inputDesc.FourCC = 0;
        inputDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        inputDesc.Texture2D.MipSlice = 0;
        inputDesc.Texture2D.ArraySlice = 0;
        if (FAILED(videoDevice->CreateVideoProcessorInputView(
                bgraTexture.Get(), enumerator.Get(), &inputDesc, inputView.ReleaseAndGetAddressOf()))) {
            error = "nao foi possivel criar a entrada do processador de video";
            return false;
        }

        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputDesc{};
        outputDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        outputDesc.Texture2D.MipSlice = 0;
        if (FAILED(videoDevice->CreateVideoProcessorOutputView(
                nv12Texture.Get(), enumerator.Get(), &outputDesc, outputView.ReleaseAndGetAddressOf()))) {
            error = "nao foi possivel criar a saida do processador de video";
            return false;
        }

        videoContext->VideoProcessorSetStreamFrameFormat(processor.Get(), 0,
                                                         D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE inputSpace{};
        inputSpace.Usage = 0;
        inputSpace.RGB_Range = 0;      // BGRA from the desktop is full range.
        inputSpace.YCbCr_Matrix = 1;   // BT.709 for HD screen content.
        inputSpace.YCbCr_xvYCC = 0;
        inputSpace.Nominal_Range = 0;
        videoContext->VideoProcessorSetStreamColorSpace(processor.Get(), 0, &inputSpace);

        D3D11_VIDEO_PROCESSOR_COLOR_SPACE outputSpace{};
        outputSpace.Usage = 0;
        outputSpace.RGB_Range = 0;
        outputSpace.YCbCr_Matrix = 1;
        outputSpace.YCbCr_xvYCC = 0;
        outputSpace.Nominal_Range = 1; // Limited range, what Media Foundation expects.
        videoContext->VideoProcessorSetOutputColorSpace(processor.Get(), &outputSpace);

        const RECT sourceRect{0, 0, width, height};
        const RECT targetRect{0, 0, outWidth, outHeight};
        videoContext->VideoProcessorSetStreamSourceRect(processor.Get(), 0, TRUE, &sourceRect);
        videoContext->VideoProcessorSetStreamDestRect(processor.Get(), 0, TRUE, &targetRect);
        videoContext->VideoProcessorSetOutputTargetRect(processor.Get(), TRUE, &targetRect);

        inputWidth = width;
        inputHeight = height;
        maxWidth = limit;
        outputWidth = outWidth;
        outputHeight = outHeight;
        return true;
    }
};

GpuNv12Converter::GpuNv12Converter() : impl_(std::make_unique<Impl>()) {}

GpuNv12Converter::~GpuNv12Converter() = default;

bool GpuNv12Converter::Initialize(ID3D11Device* device, ID3D11DeviceContext* context) {
    Reset();
    if (device == nullptr || context == nullptr) {
        impl_->error = "dispositivo D3D11 ausente";
        return false;
    }
    impl_->device = device;
    impl_->context = context;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(impl_->videoDevice.ReleaseAndGetAddressOf()))) ||
        !impl_->videoDevice) {
        impl_->error = "o dispositivo nao expoe ID3D11VideoDevice";
        return false;
    }
    if (FAILED(context->QueryInterface(IID_PPV_ARGS(impl_->videoContext.ReleaseAndGetAddressOf()))) ||
        !impl_->videoContext) {
        impl_->error = "o contexto nao expoe ID3D11VideoContext";
        return false;
    }
    return true;
}

bool GpuNv12Converter::Convert(ID3D11Texture2D* source, const int limit, Nv12Image& out) {
    out = {};
    if (!impl_->device || !impl_->context) {
        impl_->error = "conversor NV12 nao inicializado";
        return false;
    }
    if (source == nullptr) {
        impl_->error = "textura de origem ausente";
        return false;
    }

    D3D11_TEXTURE2D_DESC sourceDesc{};
    source->GetDesc(&sourceDesc);
    if (sourceDesc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
        impl_->error = "a textura de captura nao esta em BGRA";
        return false;
    }
    if (!impl_->EnsureResources(static_cast<int>(sourceDesc.Width), static_cast<int>(sourceDesc.Height),
                                limit)) {
        return false;
    }

    impl_->context->CopyResource(impl_->bgraTexture.Get(), source);

    D3D11_VIDEO_PROCESSOR_STREAM stream{};
    stream.Enable = TRUE;
    stream.OutputIndex = 0;
    stream.InputFrameOrField = 0;
    stream.PastFrames = 0;
    stream.FutureFrames = 0;
    stream.pInputSurface = impl_->inputView.Get();
    if (FAILED(impl_->videoContext->VideoProcessorBlt(impl_->processor.Get(), impl_->outputView.Get(), 0,
                                                      1, &stream))) {
        impl_->error = "a conversao BGRA para NV12 falhou";
        return false;
    }

    impl_->context->CopyResource(impl_->nv12Staging.Get(), impl_->nv12Texture.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(impl_->context->Map(impl_->nv12Staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)) ||
        mapped.pData == nullptr) {
        impl_->error = "nao foi possivel ler o quadro NV12 da GPU";
        return false;
    }

    const auto width = static_cast<std::size_t>(impl_->outputWidth);
    const auto height = static_cast<std::size_t>(impl_->outputHeight);
    out.width = impl_->outputWidth;
    out.height = impl_->outputHeight;
    out.stride = impl_->outputWidth;
    out.bytes.resize(width * height * 3 / 2);

    const auto* base = static_cast<const std::uint8_t*>(mapped.pData);
    const auto pitch = static_cast<std::size_t>(mapped.RowPitch);
    const std::size_t ySize = width * height;
    std::uint8_t* yPlane = out.bytes.data();
    std::uint8_t* uvPlane = out.bytes.data() + ySize;
    for (std::size_t row = 0; row < height; ++row) {
        std::memcpy(yPlane + row * width, base + row * pitch, width);
    }
    const auto* uvBase = base + pitch * height;
    for (std::size_t row = 0; row < height / 2; ++row) {
        std::memcpy(uvPlane + row * width, uvBase + row * pitch, width);
    }
    impl_->context->Unmap(impl_->nv12Staging.Get(), 0);

    impl_->error.clear();
    return true;
}

void GpuNv12Converter::Reset() {
    if (!impl_) return;
    impl_->ReleaseResources();
    impl_->videoContext.Reset();
    impl_->videoDevice.Reset();
    impl_->context.Reset();
    impl_->device.Reset();
    impl_->error.clear();
}

bool GpuNv12Converter::Ready() const noexcept {
    return impl_ && impl_->device && impl_->videoContext;
}

const std::string& GpuNv12Converter::LastError() const noexcept {
    static const std::string empty;
    return impl_ ? impl_->error : empty;
}

} // namespace vibez::capture
