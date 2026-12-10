#include "client/capture/ScreenCapture.hpp"

#include "client/capture/GpuNv12.hpp"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <synchapi.h>
#include <wrl/client.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.System.h>
#include <winrt/base.h>

#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

using Microsoft::WRL::ComPtr;
namespace capture_api = winrt::Windows::Graphics::Capture;
namespace directx = winrt::Windows::Graphics::DirectX;
namespace directx11 = winrt::Windows::Graphics::DirectX::Direct3D11;

namespace vibez::capture {
namespace {

constexpr int kMaxWindowTitle = 96;

QString ToQString(const std::wstring& value) {
    return QString::fromWCharArray(value.c_str(), static_cast<int>(value.size()));
}

QString WindowTitle(const HWND window) {
    const int length = GetWindowTextLengthW(window);
    if (length <= 0) return {};
    std::wstring buffer(static_cast<std::size_t>(length) + 1, L'\0');
    const int written = GetWindowTextW(window, buffer.data(), length + 1);
    if (written <= 0) return {};
    buffer.resize(static_cast<std::size_t>(written));
    return ToQString(buffer);
}

QString ProcessName(const DWORD pid) {
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) return {};
    wchar_t path[MAX_PATH * 2] = {};
    DWORD size = static_cast<DWORD>(std::size(path));
    QString name;
    if (QueryFullProcessImageNameW(process, 0, path, &size) != 0) {
        name = QFileInfo(QString::fromWCharArray(path, static_cast<int>(size))).fileName();
    }
    CloseHandle(process);
    return name;
}

bool IsCloaked(const HWND window) {
    BOOL cloaked = FALSE;
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) return false;
    return cloaked != FALSE;
}

bool IsToolWindow(const HWND window) {
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    return (style & WS_EX_TOOLWINDOW) != 0;
}

QRect WindowRect(const HWND window) {
    RECT rect{};
    if (window == nullptr || GetWindowRect(window, &rect) == 0) return {};
    return QRect(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
}

// The Win32 enumeration callbacks cannot capture, so the index lookup uses a
// small stack context reached through LPARAM.
HMONITOR MonitorHandle(const int index) {
    struct Context {
        int wanted{};
        int current{};
        HMONITOR found{};
    } context{index, 0, nullptr};

    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            auto* ctx = reinterpret_cast<Context*>(data);
            if (ctx->current == ctx->wanted) {
                ctx->found = monitor;
                return FALSE;
            }
            ++ctx->current;
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&context));
    return context.found;
}

struct SourceTarget {
    HMONITOR monitor{};
    HWND window{};
    QRect region;
};

bool ResolveTarget(const Source& source, SourceTarget& target) {
    switch (source.kind) {
    case Source::Kind::Monitor:
        target.monitor = MonitorHandle(source.monitorIndex);
        return target.monitor != nullptr;
    case Source::Kind::Window:
        target.window = reinterpret_cast<HWND>(source.window);
        return target.window != nullptr && IsWindow(target.window) != FALSE;
    case Source::Kind::Region:
        target.monitor = MonitorHandle(source.monitorIndex);
        target.region = source.region;
        return target.monitor != nullptr && !source.region.isEmpty();
    }
    return false;
}

} // namespace

QVector<MonitorInfo> ListMonitors() {
    QVector<MonitorInfo> monitors;
    struct Context {
        QVector<MonitorInfo>* out{};
    } context{&monitors};

    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            auto* ctx = reinterpret_cast<Context*>(data);
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            if (GetMonitorInfoW(monitor, &info) == 0) return TRUE;

            MonitorInfo entry;
            entry.index = ctx->out->size();
            entry.deviceName = QString::fromWCharArray(info.szDevice);
            entry.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
            entry.geometry = QRect(info.rcMonitor.left, info.rcMonitor.top,
                                   info.rcMonitor.right - info.rcMonitor.left,
                                   info.rcMonitor.bottom - info.rcMonitor.top);
            entry.label = QStringLiteral("Tela %1 — %2×%3%4")
                              .arg(entry.index + 1)
                              .arg(entry.geometry.width())
                              .arg(entry.geometry.height())
                              .arg(entry.primary ? QStringLiteral(" (principal)") : QString());
            ctx->out->push_back(entry);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&context));
    return monitors;
}

QVector<WindowInfo> ListWindows() {
    QVector<WindowInfo> windows;
    const DWORD ownPid = GetCurrentProcessId();
    struct Context {
        QVector<WindowInfo>* out{};
        DWORD ownPid{};
        QRect ownBounds{};
    } context{&windows, ownPid, {}};

    EnumWindows(
        [](HWND window, LPARAM data) -> BOOL {
            auto* ctx = reinterpret_cast<Context*>(data);
            if (IsWindowVisible(window) == 0) return TRUE;
            if (IsToolWindow(window) || IsCloaked(window)) return TRUE;
            if (GetWindow(window, GW_OWNER) != nullptr) return TRUE;

            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            if (pid == ctx->ownPid) return TRUE;

            const QString title = WindowTitle(window);
            if (title.trimmed().isEmpty()) return TRUE;

            WindowInfo info;
            info.handle = reinterpret_cast<quintptr>(window);
            info.title = title.size() > kMaxWindowTitle
                             ? title.left(kMaxWindowTitle - 1) + QStringLiteral("…")
                             : title;
            info.process = ProcessName(pid);
            ctx->out->push_back(info);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&context));
    return windows;
}

QString DescribeSource(const Source& source) {
    switch (source.kind) {
    case Source::Kind::Monitor: {
        const auto monitors = ListMonitors();
        if (source.monitorIndex >= 0 && source.monitorIndex < monitors.size()) {
            return monitors.at(source.monitorIndex).label;
        }
        return QStringLiteral("Tela %1").arg(source.monitorIndex + 1);
    }
    case Source::Kind::Window: {
        const QString title = WindowTitle(reinterpret_cast<HWND>(source.window));
        if (!title.isEmpty()) return QStringLiteral("Janela — %1").arg(title);
        return QStringLiteral("Janela");
    }
    case Source::Kind::Region:
        return QStringLiteral("Região %1×%2").arg(source.region.width()).arg(source.region.height());
    }
    return QStringLiteral("Tela");
}

QSize SourceSize(const Source& source) {
    switch (source.kind) {
    case Source::Kind::Monitor: {
        const auto monitors = ListMonitors();
        if (source.monitorIndex >= 0 && source.monitorIndex < monitors.size()) {
            return monitors.at(source.monitorIndex).geometry.size();
        }
        return {};
    }
    case Source::Kind::Window:
        return WindowRect(reinterpret_cast<HWND>(source.window)).size();
    case Source::Kind::Region:
        return source.region.size();
    }
    return {};
}

// Everything the frame callback touches. The callback outlives Stop() for a
// moment (WinRT may still be finishing a frame), so it owns this through a
// shared_ptr instead of reaching into the ScreenCapture instance.
struct FrameState {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> staging;
    QSize stagingSize;
    QSize poolSize;
    QRect crop;
    std::chrono::steady_clock::time_point lastConverted{};
    int fps = 10;
    bool captureCursor = true;
    // GPU BGRA->NV12 path for H.264. It is disabled for region captures, whose
    // BGRA crop cannot be applied cleanly to a chroma-subsampled frame.
    bool nv12Enabled = false;
    int nv12MaxWidth = 0;
    GpuNv12Converter nv12Converter;
    std::atomic_bool nv12Failed{false};

    mutable std::mutex mutex;
    QImage latest;
    bool fresh = false;
    Nv12FramePtr nv12;
    bool nv12Fresh = false;
    bool failed = false;
    QString failure;
};

// The frame notification is owned separately from the ScreenCapture instance:
// a WinRT callback can still be running right after Stop() returns, and it must
// never touch a destroyed `this`. Holding this through a shared_ptr keeps the
// read side alive until the last in-flight callback finishes.
struct FrameNotifier {
    std::mutex mutex;
    std::function<void()> onFrame;
};

struct ScreenCapture::Impl {
    std::thread thread;
    std::mutex stopMutex;
    std::condition_variable stopSignal;
    std::atomic_bool stop{false};
    std::atomic_bool running{false};
    std::atomic_bool captureCursor{true};
    std::atomic_bool nv12Enabled{false};
    std::atomic_int nv12MaxWidth{0};
    std::shared_ptr<FrameState> state;
    std::shared_ptr<FrameNotifier> notifier = std::make_shared<FrameNotifier>();
};

namespace {

// Creates the BGRA staging texture used to read the GPU frame on the CPU.
bool EnsureStaging(FrameState& state, const D3D11_TEXTURE2D_DESC& source) {
    if (state.staging && state.stagingSize == QSize(static_cast<int>(source.Width),
                                                    static_cast<int>(source.Height))) {
        return true;
    }
    D3D11_TEXTURE2D_DESC desc = source;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    desc.ArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    state.staging.Reset();
    if (FAILED(state.device->CreateTexture2D(&desc, nullptr, state.staging.ReleaseAndGetAddressOf()))) {
        state.stagingSize = {};
        return false;
    }
    state.stagingSize = QSize(static_cast<int>(desc.Width), static_cast<int>(desc.Height));
    return true;
}

void Fail(FrameState& state, const QString& reason) {
    std::lock_guard lock(state.mutex);
    state.failed = true;
    state.failure = reason;
    state.fresh = false;
}

ComPtr<ID3D11Texture2D> CaptureTexture(const directx11::IDirect3DSurface& surface) {
    ComPtr<ID3D11Texture2D> texture;
    try {
        const auto access = surface.as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        if (access) access->GetInterface(IID_PPV_ARGS(texture.ReleaseAndGetAddressOf()));
    } catch (...) {
    }
    return texture;
}

// Copies the capture texture into `out`. Returns false when the texture is
// unavailable (content protection or a lost device).
bool ConvertFrame(FrameState& state, ID3D11Texture2D* texture, QImage& out) {
    if (texture == nullptr) return false;
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    if (!EnsureStaging(state, desc)) return false;

    state.context->CopyResource(state.staging.Get(), texture);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(state.context->Map(state.staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;

    const int width = static_cast<int>(desc.Width);
    const int height = static_cast<int>(desc.Height);
    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    const auto* source = static_cast<const std::uint8_t*>(mapped.pData);
    for (int row = 0; row < height; ++row) {
        std::memcpy(image.scanLine(row), source + static_cast<std::size_t>(row) * mapped.RowPitch,
                    static_cast<std::size_t>(width) * 4);
    }
    state.context->Unmap(state.staging.Get(), 0);

    if (!state.crop.isEmpty()) {
        const QRect bounds(0, 0, width, height);
        const QRect crop = state.crop.intersected(bounds);
        if (crop.isEmpty()) return false;
        image = image.copy(crop);
    }
    out = std::move(image);
    return true;
}

} // namespace

ScreenCapture::ScreenCapture() : impl_(std::make_unique<Impl>()) {}

ScreenCapture::~ScreenCapture() { Stop(); }

bool ScreenCapture::IsSupported() {
    try {
        return capture_api::GraphicsCaptureSession::IsSupported();
    } catch (...) {
        return false;
    }
}

bool ScreenCapture::Start(const Source& source, const int fps, QString& error) {
    Stop();

    if (!IsSupported()) {
        error = QStringLiteral("Windows Graphics Capture não está disponível neste Windows");
        return false;
    }

    SourceTarget target;
    if (!ResolveTarget(source, target)) {
        error = source.kind == Source::Kind::Window
                    ? QStringLiteral("a janela escolhida não existe mais")
                    : QStringLiteral("nenhum monitor disponível");
        return false;
    }

    auto state = std::make_shared<FrameState>();
    state->fps = std::clamp(fps, 1, 60);
    state->captureCursor = impl_->captureCursor.load();
    // A region is cropped from the full monitor after capture; NV12 chroma
    // cannot be cropped at arbitrary odd offsets, so that source stays on BGRA.
    state->nv12Enabled = impl_->nv12Enabled.load() && source.kind != Source::Kind::Region;
    state->nv12MaxWidth = impl_->nv12MaxWidth.load();
    if (source.kind == Source::Kind::Region && target.monitor != nullptr) {
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(target.monitor, &info)) {
            // WGC captures the whole monitor; the region is cropped locally and
            // the coordinates arrive relative to that monitor.
            state->crop = source.region;
        }
    }

    impl_->state = state;
    impl_->stop.store(false);
    auto started = std::make_shared<std::promise<QString>>();
    auto ready = started->get_future();

    impl_->thread = std::thread([this, state, target, started] {
        // The promise is satisfied exactly once: either with the startup error
        // or with an empty string once the first frame path is live. Any later
        // exception ends the thread with a failure already reported or ignored.
        auto reported = std::make_shared<std::atomic_bool>(false);
        auto report = [started, reported](const QString& message) {
            if (!reported->exchange(true)) started->set_value(message);
        };
        QString failure;
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);

            const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
            const HRESULT hr = D3D11CreateDevice(
                nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                state->device.ReleaseAndGetAddressOf(), nullptr,
                state->context.ReleaseAndGetAddressOf());
            if (FAILED(hr)) {
                failure = QStringLiteral("dispositivo D3D11 indisponível (0x%1)").arg(static_cast<quint32>(hr), 8, 16, QLatin1Char('0'));
            }

            ComPtr<IDXGIDevice> dxgiDevice;
            winrt::com_ptr<::IInspectable> inspectable;
            if (failure.isEmpty() && (FAILED(state->device.As(&dxgiDevice)) ||
                                      FAILED(CreateDirect3D11DeviceFromDXGIDevice(dxgiDevice.Get(), inspectable.put())))) {
                failure = QStringLiteral("não foi possível preparar o dispositivo de captura");
            }

            directx11::IDirect3DDevice winrtDevice{nullptr};
            if (failure.isEmpty()) winrtDevice = inspectable.as<directx11::IDirect3DDevice>();

            capture_api::GraphicsCaptureItem item{nullptr};
            if (failure.isEmpty()) {
                const auto interop = winrt::get_activation_factory<capture_api::GraphicsCaptureItem,
                    IGraphicsCaptureItemInterop>();
                HRESULT itemHr = E_FAIL;
                if (target.window != nullptr) {
                    itemHr = interop->CreateForWindow(target.window, winrt::guid_of<capture_api::GraphicsCaptureItem>(),
                                                      winrt::put_abi(item));
                } else {
                    itemHr = interop->CreateForMonitor(target.monitor, winrt::guid_of<capture_api::GraphicsCaptureItem>(),
                                                       winrt::put_abi(item));
                }
                if (FAILED(itemHr) || !item) {
                    failure = QStringLiteral("o Windows recusou capturar esta fonte (0x%1)")
                                  .arg(static_cast<quint32>(itemHr), 8, 16, QLatin1Char('0'));
                }
            }

            capture_api::Direct3D11CaptureFramePool pool{nullptr};
            capture_api::GraphicsCaptureSession session{nullptr};
            winrt::event_token token{};
            winrt::event_token closedToken{};
            if (failure.isEmpty()) {
                const auto initialSize = item.Size();
                state->poolSize = QSize(static_cast<int>(initialSize.Width), static_cast<int>(initialSize.Height));
                pool = capture_api::Direct3D11CaptureFramePool::CreateFreeThreaded(
                    winrtDevice, directx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, initialSize);
                session = pool.CreateCaptureSession(item);
                try {
                    session.IsCursorCaptureEnabled(state->captureCursor);
                } catch (...) {
                }
                try {
                    // Windows 11 draws a yellow border around the shared item;
                    // asking for none is best effort (older builds ignore it).
                    session.IsBorderRequired(false);
                } catch (...) {
                }

                token = pool.FrameArrived([notifier = impl_->notifier, state, winrtDevice](
                                              const capture_api::Direct3D11CaptureFramePool& sender,
                                              const winrt::Windows::Foundation::IInspectable&) {
                    auto frame = sender.TryGetNextFrame();
                    if (!frame) return;

                    const auto content = frame.ContentSize();
                    bool resized = false;
                    {
                        std::lock_guard lock(state->mutex);
                        if (content.Width > 0 && content.Height > 0 &&
                            (content.Width != state->poolSize.width() ||
                             content.Height != state->poolSize.height())) {
                            state->poolSize =
                                QSize(static_cast<int>(content.Width), static_cast<int>(content.Height));
                            resized = true;
                        }
                    }
                    if (resized) {
                        // The window changed size: WGC keeps delivering frames at
                        // the old buffer size until the pool is recreated.
                        sender.Recreate(winrtDevice, directx::DirectXPixelFormat::B8G8R8A8UIntNormalized, 2, content);
                        return;
                    }

                    const auto now = std::chrono::steady_clock::now();
                    const auto interval = std::chrono::milliseconds(1000 / (std::max)(1, state->fps));
                    if (state->lastConverted.time_since_epoch().count() != 0 &&
                        now - state->lastConverted < interval) {
                        return;
                    }
                    state->lastConverted = now;

                    const auto texture = CaptureTexture(frame.Surface());
                    if (!texture) {
                        Fail(*state, QStringLiteral("o quadro recebido não pôde ser lido (conteúdo protegido?)"));
                        return;
                    }

                    // H.264 path: convert on the GPU and hand the encoder NV12
                    // without reading the 8 MB BGRA frame back to the CPU. On
                    // any driver failure the next frame falls back to BGRA, so
                    // the share itself never stops.
                    if (state->nv12Enabled && !state->nv12Failed.load()) {
                        if (!state->nv12Converter.Ready() &&
                            !state->nv12Converter.Initialize(state->device.Get(), state->context.Get())) {
                            state->nv12Failed.store(true);
                        } else {
                            auto nv12 = std::make_shared<Nv12Frame>();
                            if (state->nv12Converter.Convert(texture.Get(), state->nv12MaxWidth, *nv12)) {
                                std::lock_guard lock(state->mutex);
                                state->nv12 = std::move(nv12);
                                state->nv12Fresh = true;
                            } else {
                                state->nv12Failed.store(true);
                                std::lock_guard lock(state->mutex);
                                state->nv12.reset();
                                state->nv12Fresh = false;
                            }
                        }
                    }

                    QImage image;
                    if (!state->nv12Enabled || state->nv12Failed.load()) {
                        if (!ConvertFrame(*state, texture.Get(), image)) {
                            Fail(*state, QStringLiteral("o quadro recebido não pôde ser lido (conteúdo protegido?)"));
                            return;
                        }
                        std::lock_guard lock(state->mutex);
                        state->latest = std::move(image);
                        state->fresh = true;
                    }

                    // Notify outside the frame mutex: the callback must never
                    // wait for the lock it just released.
                    std::function<void()> notify;
                    {
                        std::lock_guard callbackLock(notifier->mutex);
                        notify = notifier->onFrame;
                    }
                    if (notify) notify();
                });

                closedToken = item.Closed([state](const capture_api::GraphicsCaptureItem&,
                                                  const winrt::Windows::Foundation::IInspectable&) {
                    Fail(*state, QStringLiteral("a fonte compartilhada foi fechada"));
                });

                session.StartCapture();
            }
            report(failure);

            if (failure.isEmpty()) {
                std::unique_lock lock(impl_->stopMutex);
                impl_->stopSignal.wait(lock, [this] { return impl_->stop.load(); });
            }

            if (item) {
                try {
                    item.Closed(closedToken);
                } catch (...) {
                }
            }
            if (session) {
                try {
                    pool.FrameArrived(token);
                } catch (...) {
                }
                try {
                    session.Close();
                } catch (...) {
                }
                try {
                    pool.Close();
                } catch (...) {
                }
            }
            winrt::uninit_apartment();
        } catch (const winrt::hresult_error& error) {
            const QString message = QStringLiteral("falha do Windows Runtime (0x%1)")
                                        .arg(static_cast<quint32>(error.code()), 8, 16, QLatin1Char('0'));
            report(message);
        } catch (...) {
            report(QStringLiteral("falha inesperada ao iniciar a captura"));
        }
    });

    QString result;
    if (ready.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
        result = QStringLiteral("a captura não respondeu a tempo");
        impl_->stop.store(true);
        impl_->stopSignal.notify_all();
    } else {
        result = ready.get();
    }

    if (!result.isEmpty()) {
        if (impl_->thread.joinable()) impl_->thread.join();
        impl_->state.reset();
        error = result;
        return false;
    }

    impl_->running.store(true);
    return true;
}

void ScreenCapture::Stop() {
    if (!impl_) return;
    impl_->stop.store(true);
    impl_->stopSignal.notify_all();
    if (impl_->thread.joinable()) impl_->thread.join();
    impl_->running.store(false);
    impl_->state.reset();
}

bool ScreenCapture::running() const { return impl_ && impl_->running.load(); }

bool ScreenCapture::usesWgc() const { return running(); }

bool ScreenCapture::TakeLatest(QImage& frame) {
    if (!impl_ || !impl_->state) return false;
    auto& state = *impl_->state;
    std::lock_guard lock(state.mutex);
    if (!state.fresh || state.latest.isNull()) return false;
    frame = state.latest;
    state.fresh = false;
    return true;
}

bool ScreenCapture::PeekLast(QImage& frame) {
    if (!impl_ || !impl_->state) return false;
    auto& state = *impl_->state;
    std::lock_guard lock(state.mutex);
    if (state.latest.isNull()) return false;
    frame = state.latest;
    return true;
}

bool ScreenCapture::TakeLatestNv12(Nv12FramePtr& frame) {
    if (!impl_ || !impl_->state) return false;
    auto& state = *impl_->state;
    std::lock_guard lock(state.mutex);
    if (!state.nv12Fresh || !state.nv12) return false;
    frame = state.nv12;
    state.nv12Fresh = false;
    return true;
}

bool ScreenCapture::PeekLastNv12(Nv12FramePtr& frame) {
    if (!impl_ || !impl_->state) return false;
    auto& state = *impl_->state;
    std::lock_guard lock(state.mutex);
    if (!state.nv12) return false;
    frame = state.nv12;
    return true;
}

void ScreenCapture::SetNv12Enabled(const bool enabled) {
    if (impl_) impl_->nv12Enabled.store(enabled);
}

void ScreenCapture::SetNv12MaxWidth(const int maxWidth) {
    if (impl_) impl_->nv12MaxWidth.store(maxWidth > 0 ? maxWidth : 0);
}

bool ScreenCapture::Nv12Enabled() const {
    if (!impl_) return false;
    // While a capture is running the effective flag is the one fixed at Start(),
    // so a region source (which cannot use NV12) reports false here.
    return impl_->state ? impl_->state->nv12Enabled : impl_->nv12Enabled.load();
}

bool ScreenCapture::Nv12Failed() const {
    if (!impl_ || !impl_->state) return false;
    return impl_->state->nv12Failed.load();
}

QSize ScreenCapture::frameSize() const {
    if (!impl_ || !impl_->state) return {};
    auto& state = *impl_->state;
    std::lock_guard lock(state.mutex);
    return state.latest.size();
}

bool ScreenCapture::takeFailure(QString& reason) {
    if (!impl_ || !impl_->state) return false;
    auto& state = *impl_->state;
    std::lock_guard lock(state.mutex);
    if (!state.failed) return false;
    state.failed = false;
    reason = state.failure;
    return true;
}

void ScreenCapture::SetCursorCapture(const bool enabled) {
    if (impl_) impl_->captureCursor.store(enabled);
}

bool ScreenCapture::CursorCapture() const { return !impl_ || impl_->captureCursor.load(); }

void ScreenCapture::SetFrameCallback(std::function<void()> callback) {
    if (!impl_) return;
    std::lock_guard lock(impl_->notifier->mutex);
    impl_->notifier->onFrame = std::move(callback);
}

} // namespace vibez::capture
