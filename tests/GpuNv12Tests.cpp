#include "client/capture/GpuNv12.hpp"
#include "tests/TestSupport.hpp"

#include <d3d11.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;

void PutPixel(std::vector<std::uint8_t>& bgra, const int width, const int x, const int y, const std::uint8_t b,
              const std::uint8_t g, const std::uint8_t r) {
    const auto offset = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4;
    bgra[offset + 0] = b;
    bgra[offset + 1] = g;
    bgra[offset + 2] = r;
    bgra[offset + 3] = 255;
}

struct Yuv {
    int y{};
    int u{};
    int v{};
};

Yuv Sample(const vibez::capture::Nv12Image& image, const int x, const int y) {
    const auto width = static_cast<std::size_t>(image.width);
    const auto height = static_cast<std::size_t>(image.height);
    Yuv out;
    out.y = image.bytes[static_cast<std::size_t>(y) * static_cast<std::size_t>(image.stride) + static_cast<std::size_t>(x)];
    const std::size_t uvIndex = width * height +
                                static_cast<std::size_t>(y / 2) * static_cast<std::size_t>(image.stride) +
                                static_cast<std::size_t>(x / 2) * 2;
    out.u = image.bytes[uvIndex];
    out.v = image.bytes[uvIndex + 1];
    return out;
}

void CheckColor(const vibez::capture::Nv12Image& image, const int x, const int y, const Yuv expected,
                const char* name) {
    const Yuv actual = Sample(image, x, y);
    const auto closeEnough = [](const int a, const int b) { return std::abs(a - b) <= 6; };
    const auto detail = std::string("cor ") + name + ": Y=" + std::to_string(actual.y) +
                        " U=" + std::to_string(actual.u) + " V=" + std::to_string(actual.v);
    CHECK_MSG(closeEnough(actual.y, expected.y) && closeEnough(actual.u, expected.u) &&
                  closeEnough(actual.v, expected.v),
              detail);
}

HRESULT CreateTestDevice(ComPtr<ID3D11Device>& device, ComPtr<ID3D11DeviceContext>& context) {
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                                   device.ReleaseAndGetAddressOf(), nullptr,
                                   context.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                               device.ReleaseAndGetAddressOf(), nullptr,
                               context.ReleaseAndGetAddressOf());
    }
    return hr;
}

} // namespace

int main() {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(CreateTestDevice(device, context))) {
        std::cout << "GPU NV12 tests skipped: no D3D11 device\n";
        return 0;
    }

    constexpr int kWidth = 32;
    constexpr int kHeight = 32;
    std::vector<std::uint8_t> bgra(static_cast<std::size_t>(kWidth) * kHeight * 4);
    // Four solid quadrants: red, green, blue and white. Expected NV12 values are
    // the BT.709 limited-range coefficients the CPU converter also uses.
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            if (x < kWidth / 2 && y < kHeight / 2) {
                PutPixel(bgra, kWidth, x, y, 0, 0, 255);
            } else if (x >= kWidth / 2 && y < kHeight / 2) {
                PutPixel(bgra, kWidth, x, y, 0, 255, 0);
            } else if (x < kWidth / 2) {
                PutPixel(bgra, kWidth, x, y, 255, 0, 0);
            } else {
                PutPixel(bgra, kWidth, x, y, 255, 255, 255);
            }
        }
    }

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = kWidth;
    desc.Height = kHeight;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initial{};
    initial.pSysMem = bgra.data();
    initial.SysMemPitch = static_cast<UINT>(kWidth * 4);
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(device->CreateTexture2D(&desc, &initial, texture.ReleaseAndGetAddressOf()))) {
        std::cout << "GPU NV12 tests skipped: texture creation failed\n";
        return 0;
    }

    vibez::capture::GpuNv12Converter converter;
    if (!converter.Initialize(device.Get(), context.Get())) {
        std::cout << "GPU NV12 tests skipped: " << converter.LastError() << '\n';
        return 0;
    }

    vibez::capture::Nv12Image image;
    if (!converter.Convert(texture.Get(), 0, image)) {
        // A machine or driver without a usable D3D11 video processor is a real
        // possibility; the capture path falls back to the CPU converter there.
        std::cout << "GPU NV12 tests skipped: " << converter.LastError() << '\n';
        return 0;
    }

    CHECK(image.width == kWidth);
    CHECK(image.height == kHeight);
    CHECK(image.stride == kWidth);
    CHECK(image.bytes.size() == static_cast<std::size_t>(kWidth) * kHeight * 3 / 2);

    // Sample the middle of each quadrant; chroma is shared by 2x2 pixels, so an
    // even coordinate inside the block keeps the sample unambiguous.
    CheckColor(image, 8, 8, {63, 102, 240}, "vermelho");
    CheckColor(image, 24, 8, {173, 42, 26}, "verde");
    CheckColor(image, 8, 24, {32, 240, 118}, "azul");
    CheckColor(image, 24, 24, {235, 128, 128}, "branco");

    // Reusing the converter for the same size must not leak or recreate state;
    // a second conversion of the same texture yields the same pixels.
    vibez::capture::Nv12Image again;
    CHECK(converter.Convert(texture.Get(), 0, again));
    CHECK(again.bytes == image.bytes);

    // A width limit is applied by the GPU video processor and keeps the aspect
    // ratio and even dimensions the encoder needs.
    vibez::capture::Nv12Image scaled;
    if (converter.Convert(texture.Get(), 24, scaled)) {
        CHECK(scaled.width == 24);
        CHECK(scaled.height == 24);
        CHECK(scaled.stride == 24);
        CHECK(scaled.bytes.size() == static_cast<std::size_t>(24) * 24 * 3 / 2);
    }

    return vibez::test::Finish("GPU NV12 tests");
}
