#pragma once

#include <QImage>
#include <QRect>
#include <QSize>
#include <QString>
#include <QVector>

#include <memory>

#include <cstdint>
#include <functional>
#include <vector>

#include "client/capture/GpuNv12.hpp"

namespace vibez::capture {

// A captured picture in NV12, produced on the GPU for the H.264 encoder. The
// buffer is tightly packed: `stride` bytes per Y row, then the UV plane right
// after `stride * height`. Shared so the encoder and the static-frame check can
// hold it without copying several megabytes per frame.
using Nv12Frame = Nv12Image;
using Nv12FramePtr = std::shared_ptr<const Nv12Frame>;

// One entry of the Windows monitor list. The index matches the enumeration
// order used by Source::monitorIndex.
struct MonitorInfo {
    int index{};
    QString deviceName; // \\.\DISPLAY1
    QString label;      // "Tela 1 — 1920×1080 (principal)"
    QRect geometry;     // virtual-screen pixels
    bool primary{};
};

struct WindowInfo {
    quintptr handle{};
    QString title;
    QString process; // executable name, without path
};

// Every monitor, in enumeration order.
QVector<MonitorInfo> ListMonitors();

// Visible top-level windows with a title, except the windows of this process:
// sharing VibeZ itself would only mirror the app into the stage.
QVector<WindowInfo> ListWindows();

struct Source {
    enum class Kind { Monitor, Window, Region };
    Kind kind{Kind::Monitor};
    int monitorIndex{};
    quintptr window{};
    QRect region; // Kind::Region only, relative to the monitor
    QString label;
};

// Human-readable label used both in the picker and in the log.
QString DescribeSource(const Source& source);

// Pixel size announced to the channel before the first frame arrives.
QSize SourceSize(const Source& source);

// Captures a monitor or a window through Windows Graphics Capture and keeps
// the newest frame as a QImage. Encoding, pacing and transport stay in the
// caller, which keeps the GDI fallback (QScreen::grabWindow) in one place.
//
// Frames are converted from the GPU texture on a WinRT thread-pool callback
// and handed to the UI thread under a mutex; the monitor copy never touches
// the desktop DC, which is what the GDI path costs every frame.
class ScreenCapture {
public:
    ScreenCapture();
    ~ScreenCapture();
    ScreenCapture(const ScreenCapture&) = delete;
    ScreenCapture& operator=(const ScreenCapture&) = delete;

    // Windows 10 1903+ with the capture session available. False on older
    // builds and when the OS refuses the feature policy.
    static bool IsSupported();

    // Starts capturing. Returns false with `error` filled when WGC cannot be
    // used for this source, so the caller can fall back to GDI.
    bool Start(const Source& source, int fps, QString& error);
    void Stop();

    // Whether the mouse pointer is composited into the captured frame. WGC
    // supports it natively; the GDI fallback cannot draw it.
    void SetCursorCapture(bool enabled);
    [[nodiscard]] bool CursorCapture() const;

    // Invoked from the capture thread whenever a fresh frame is stored, already
    // rate-limited to the configured FPS. The caller must marshal to its own
    // thread; the callback may outlive a Stop() call, so it must tolerate the
    // capture being inactive.
    void SetFrameCallback(std::function<void()> callback);

    // Enables the GPU BGRA->NV12 conversion used by the H.264 path. When it is
    // on, no QImage is produced unless the conversion fails; callers read the
    // frames through TakeLatestNv12/PeekLastNv12. Must be set before Start().
    void SetNv12Enabled(bool enabled);
    // Width cap for the NV12 output; the GPU video processor scales the frame
    // down, so the encoder never has to process the full monitor resolution.
    // 0 keeps the native size. Must be set before Start().
    void SetNv12MaxWidth(int maxWidth);
    [[nodiscard]] bool Nv12Enabled() const;
    // True when the driver refused the GPU conversion and the capture fell back
    // to BGRA. The caller must then use the QImage path.
    [[nodiscard]] bool Nv12Failed() const;

    [[nodiscard]] bool running() const;
    [[nodiscard]] bool usesWgc() const;

    // Newest frame, but only when it arrived after the previous call.
    bool TakeLatest(QImage& frame);
    // Newest frame regardless of freshness, for keyframe resends.
    bool PeekLast(QImage& frame);
    // NV12 equivalents, sharing the frame instead of copying it.
    bool TakeLatestNv12(Nv12FramePtr& frame);
    bool PeekLastNv12(Nv12FramePtr& frame);
    [[nodiscard]] QSize frameSize() const;

    // Set when capture ended on its own (the shared window was closed, the
    // display changed). The caller stops sharing and tells the user.
    bool takeFailure(QString& reason);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace vibez::capture
