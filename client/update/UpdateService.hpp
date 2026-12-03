#pragma once

#include "client/update/UpdateManifest.hpp"

#include <QByteArray>
#include <QCryptographicHash>
#include <QNetworkRequest>
#include <QObject>
#include <QString>
#include <QUrl>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;

namespace vibez::update {

enum class UpdateState {
    Idle,
    Checking,
    UpToDate,
    Available,
    Downloading,
    Ready,
    Failed,
};

struct UpdateConfig {
    QUrl manifestUrl;
    QUrl signatureUrl;
    QUrl installerBaseUrl;
    QString currentVersion;
    // Empty means %LOCALAPPDATA%/VibeZ/updates. Tests point it at a temp dir.
    QString updatesDirectory;

    [[nodiscard]] static UpdateConfig Defaults();
};

// Checks the signed GitHub release manifest and downloads the installer,
// verifying its size and SHA-256 before reporting it as ready.
class UpdateService : public QObject {
    Q_OBJECT

public:
    explicit UpdateService(QObject* parent = nullptr);
    ~UpdateService() override;

    void setConfig(const UpdateConfig& config);
    [[nodiscard]] const UpdateConfig& config() const { return config_; }

    [[nodiscard]] UpdateState state() const { return state_; }
    [[nodiscard]] const UpdateManifest& manifest() const { return manifest_; }
    [[nodiscard]] bool busy() const;
    [[nodiscard]] bool hasUpdate() const { return state_ == UpdateState::Available; }
    [[nodiscard]] bool userInitiated() const { return userInitiated_; }

    // Fetches the manifest, verifies its signature and compares versions.
    void checkForUpdates(bool userInitiated);

    // Starts downloading the installer advertised by the last available
    // manifest. Requires state() == Available.
    void downloadUpdate();

    // Aborts an in-flight check or download and removes the partial file.
    void cancel();

signals:
    void stateChanged(vibez::update::UpdateState state);
    void updateAvailable(QString version, QString notes);
    void upToDate(QString currentVersion);
    void downloadProgress(qint64 received, qint64 total);
    void readyToInstall(QString installerPath, QString version);
    void failed(QString message);

private:
    void setState(UpdateState state);
    void fail(const QString& message);
    void fetchManifest();
    void fetchSignature();
    void handleManifestReply(QNetworkReply* reply);
    void handleSignatureReply(QNetworkReply* reply);
    void finishCheck();
    void startDownload();
    void handleDownloadReadyRead();
    void handleDownloadFinished(QNetworkReply* reply);
    [[nodiscard]] QNetworkRequest request(const QUrl& url) const;
    [[nodiscard]] QString updatesDirectory() const;

    QNetworkAccessManager* manager_{};
    UpdateConfig config_ = UpdateConfig::Defaults();
    UpdateState state_ = UpdateState::Idle;
    UpdateManifest manifest_;
    QByteArray manifestBytes_;
    QByteArray signatureBytes_;
    QNetworkReply* reply_{};
    QFile* download_{};
    QCryptographicHash hash_{QCryptographicHash::Sha256};
    QString partPath_;
    QString finalPath_;
    bool userInitiated_{};
};

} // namespace vibez::update
