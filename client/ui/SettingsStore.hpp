#pragma once

#include <QByteArray>
#include <QHash>
#include <QString>

namespace vibez::ui {

// Everything the client remembers between runs. Written as an INI file so the
// user can edit it by hand if a dialog is not enough.
struct AudioSettings {
    // An empty id means "whatever Windows considers the default", both for the
    // microphone and for the output. The names are only used for display.
    QString captureDeviceId;
    QString captureDeviceName;
    QString playbackDeviceId;
    QString playbackDeviceName;
    float microphoneGain{1.0F}; // 0..2, unity is 1.0
    int masterVolume{100};      // percent
    bool shareSystemAudio{true};
    // Microphone treatment before Opus. Mirrors MicProcessor's switches.
    bool echoCancellation{true};
    bool noiseSuppression{true};
    bool automaticGain{true};
    bool voiceActivity{true};
    // Minimum level, in dBFS, for the gate to open. Higher is less sensitive.
    int voiceActivityThresholdDb{-45}; // -60..-6
    int noiseSuppressionLevel{-25}; // dB, -60..-6
};

struct IdentitySettings {
    QString nickname{QStringLiteral("Convidado")};
    QString host{QStringLiteral("127.0.0.1")};
    quint16 port{28765};
};

struct VideoSettings {
    int fps{10};
    int jpegQuality{55};
    int maxWidth{960};
    int bitrateMbps{8};
    // Prefer H.264 when the local Media Foundation encoder and the server both
    // support it. Turning it off always shares JPEG, which the web viewer and
    // older clients can decode.
    bool preferH264{true};
    // Include the mouse pointer in the capture. WGC honours this directly.
    bool captureCursor{true};
    // Windows Graphics Capture reads frames on the GPU. Turning it off forces
    // the GDI path (monitor sharing only), which is slower but works around
    // drivers that misbehave with WGC.
    bool captureGpu{true};
};

struct NetworkSettings {
    // Keeps media on the TCP control connection instead of UDP. Set this when
    // a firewall blocks UDP; the client normally falls back automatically.
    bool forceTcpMedia{false};
};

struct PushToTalkSettings {
    bool enabled{false};
    QString shortcut{QStringLiteral("Ctrl+Space")};
};

struct StageSettings {
    // "fit", "fill" or "actual": how the shared screen is presented.
    QString mode{QStringLiteral("fit")};
};

struct TraySettings {
    // Closing the window during a call minimizes to the tray instead of hanging
    // up; the user can turn that off.
    bool closeToTray{true};
};

struct UpdateSettings {
    // Checks the signed GitHub release manifest a few seconds after startup.
    // The button in the settings dialog always works.
    bool checkOnStartup{true};
    // Unix seconds of the last successful check, used to throttle the startup
    // check to once a day.
    qint64 lastCheckUtc{};
};

struct AppearanceSettings {
    // Preset id: dark, oled, aubergine or light.
    QString theme{QStringLiteral("dark")};
    QString accentColor{QStringLiteral("#5865f2")};
    int scalePercent{100}; // 90..120
};

// Volumes are remembered per nickname, not per session id: ids are assigned by
// the server on every connection, so they cannot identify anyone across runs.
struct UserAudioSettings {
    int voiceVolume{100};   // percent, 0..150
    int screenVolume{100};  // percent, 0..150
    bool muted{false};
};

struct AppSettings {
    AudioSettings audio;
    IdentitySettings identity;
    VideoSettings video;
    NetworkSettings network;
    PushToTalkSettings pushToTalk;
    StageSettings stage;
    TraySettings tray;
    UpdateSettings updates;
    AppearanceSettings appearance;
    QHash<QString, UserAudioSettings> userAudio; // key: nickname
    QByteArray windowGeometry;

    // %APPDATA%\VibeZ\VibeZ.ini
    static QString FilePath();
    static AppSettings Load();
    static AppSettings LoadFrom(const QString& path);
    void Save() const;
    void SaveTo(const QString& path) const;
};

} // namespace vibez::ui
