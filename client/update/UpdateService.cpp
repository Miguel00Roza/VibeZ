#include "client/update/UpdateService.hpp"

#include "client/update/UpdateInstaller.hpp"
#include "client/update/UpdateSignature.hpp"
#include "VibeZVersion.hpp"

#include <QDir>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QStandardPaths>

namespace vibez::update {
namespace {

constexpr char kDefaultRepository[] = "Miguel00Roza/VibeZ";

QString DownloadUrlBase() {
    return QStringLiteral("https://github.com/%1/releases/latest/download/")
        .arg(QLatin1String(kDefaultRepository));
}

} // namespace

UpdateConfig UpdateConfig::Defaults() {
    UpdateConfig config;
    const QString base = DownloadUrlBase();
    config.manifestUrl = QUrl(base + QStringLiteral("update-manifest.json"));
    config.signatureUrl = QUrl(base + QStringLiteral("update-manifest.json.sig"));
    config.installerBaseUrl = QUrl(base);
    config.currentVersion = QStringLiteral(VIBEZ_VERSION_STRING);
    return config;
}

UpdateService::UpdateService(QObject* parent) : QObject(parent) {
    // Honour the Windows proxy configuration; the updater only talks to GitHub.
    QNetworkProxyFactory::setUseSystemConfiguration(true);
    manager_ = new QNetworkAccessManager(this);
}

UpdateService::~UpdateService() {
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_ = nullptr;
    }
    if (download_) {
        download_->close();
        download_->deleteLater();
        download_ = nullptr;
    }
    if (!partPath_.isEmpty()) QFile::remove(partPath_);
}

void UpdateService::setConfig(const UpdateConfig& config) { config_ = config; }

bool UpdateService::busy() const {
    return state_ == UpdateState::Checking || state_ == UpdateState::Downloading;
}

void UpdateService::setState(const UpdateState state) {
    if (state_ == state) return;
    state_ = state;
    emit stateChanged(state_);
}

void UpdateService::fail(const QString& message) {
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_ = nullptr;
    }
    if (download_) {
        download_->close();
        download_->deleteLater();
        download_ = nullptr;
    }
    if (!partPath_.isEmpty()) QFile::remove(partPath_);
    partPath_.clear();
    finalPath_.clear();
    setState(UpdateState::Failed);
    emit failed(message);
}

QNetworkRequest UpdateService::request(const QUrl& url) const {
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("VibeZ-Updater/%1").arg(config_.currentVersion));
    request.setTransferTimeout(30000);
    return request;
}

QString UpdateService::updatesDirectory() const {
    if (!config_.updatesDirectory.isEmpty()) return config_.updatesDirectory;
    return UpdatesDirectory();
}

void UpdateService::checkForUpdates(const bool userInitiated) {
    if (busy()) return;
    userInitiated_ = userInitiated;
    manifest_ = {};
    manifestBytes_.clear();
    signatureBytes_.clear();
    setState(UpdateState::Checking);
    fetchManifest();
}

void UpdateService::fetchManifest() {
    reply_ = manager_->get(request(config_.manifestUrl));
    QNetworkReply* const current = reply_;
    connect(current, &QNetworkReply::finished, this, [this, current] {
        handleManifestReply(current);
    });
}

void UpdateService::handleManifestReply(QNetworkReply* reply) {
    if (reply != reply_) return;
    reply_ = nullptr;
    reply->deleteLater();

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() != QNetworkReply::NoError || status != 200) {
        fail(QStringLiteral("não foi possível consultar as atualizações: %1")
                 .arg(reply->errorString()));
        return;
    }
    manifestBytes_ = reply->readAll();
    if (manifestBytes_.isEmpty()) {
        fail(QStringLiteral("o servidor de atualizações devolveu um manifesto vazio"));
        return;
    }
    fetchSignature();
}

void UpdateService::fetchSignature() {
    reply_ = manager_->get(request(config_.signatureUrl));
    QNetworkReply* const current = reply_;
    connect(current, &QNetworkReply::finished, this, [this, current] {
        handleSignatureReply(current);
    });
}

void UpdateService::handleSignatureReply(QNetworkReply* reply) {
    if (reply != reply_) return;
    reply_ = nullptr;
    reply->deleteLater();

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() != QNetworkReply::NoError || status != 200) {
        fail(QStringLiteral("não foi possível consultar as atualizações: %1")
                 .arg(reply->errorString()));
        return;
    }
    signatureBytes_ = reply->readAll();

    QString error;
    if (!VerifyManifestSignature(manifestBytes_, signatureBytes_, error)) {
        fail(QStringLiteral("manifesto de atualização rejeitado: %1").arg(error));
        return;
    }
    if (!ParseManifest(manifestBytes_, manifest_, error)) {
        fail(QStringLiteral("manifesto de atualização inválido: %1").arg(error));
        return;
    }
    finishCheck();
}

void UpdateService::finishCheck() {
    if (CompareVersions(manifest_.version, config_.currentVersion) <= 0) {
        setState(UpdateState::UpToDate);
        emit upToDate(config_.currentVersion);
        return;
    }
    setState(UpdateState::Available);
    emit updateAvailable(manifest_.version, manifest_.notes);
}

void UpdateService::downloadUpdate() {
    if (state_ != UpdateState::Available) return;

    const QString directory = QDir(updatesDirectory()).filePath(manifest_.version);
    if (!QDir().mkpath(directory)) {
        fail(QStringLiteral("não foi possível criar a pasta de atualizações"));
        return;
    }
    finalPath_ = QDir(directory).filePath(manifest_.installerName);
    partPath_ = finalPath_ + QStringLiteral(".part");
    QFile::remove(partPath_);

    download_ = new QFile(partPath_, this);
    if (!download_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString reason = download_->errorString();
        download_->deleteLater();
        download_ = nullptr;
        fail(QStringLiteral("não foi possível gravar o instalador: %1").arg(reason));
        return;
    }
    hash_.reset();

    setState(UpdateState::Downloading);
    const QUrl url(config_.installerBaseUrl.toString() + manifest_.installerName);
    reply_ = manager_->get(request(url));
    QNetworkReply* const current = reply_;
    connect(current, &QNetworkReply::readyRead, this, &UpdateService::handleDownloadReadyRead);
    connect(current, &QNetworkReply::downloadProgress, this,
            [this](const qint64 received, const qint64 total) {
                emit downloadProgress(received, total);
            });
    connect(current, &QNetworkReply::finished, this, [this, current] {
        handleDownloadFinished(current);
    });
}

void UpdateService::handleDownloadReadyRead() {
    if (!reply_ || !download_) return;
    const QByteArray chunk = reply_->readAll();
    if (chunk.isEmpty()) return;
    download_->write(chunk);
    hash_.addData(chunk);
}

void UpdateService::handleDownloadFinished(QNetworkReply* reply) {
    if (reply != reply_) return;
    reply_ = nullptr;
    reply->deleteLater();

    if (!download_) return;
    const QByteArray tail = reply->readAll();
    if (!tail.isEmpty()) {
        download_->write(tail);
        hash_.addData(tail);
    }
    download_->flush();
    const qint64 written = download_->size();
    download_->close();
    download_->deleteLater();
    download_ = nullptr;

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() != QNetworkReply::NoError || status != 200) {
        fail(QStringLiteral("falha ao baixar o instalador: %1").arg(reply->errorString()));
        return;
    }
    if (written != manifest_.installerSize) {
        fail(QStringLiteral("instalador baixado com tamanho diferente do manifesto"));
        return;
    }
    if (hash_.result() != manifest_.installerSha256) {
        fail(QStringLiteral("SHA-256 do instalador não confere"));
        return;
    }

    QFile::remove(finalPath_);
    if (!QFile::rename(partPath_, finalPath_)) {
        fail(QStringLiteral("não foi possível finalizar o download do instalador"));
        return;
    }
    partPath_.clear();
    setState(UpdateState::Ready);
    emit readyToInstall(finalPath_, manifest_.version);
}

void UpdateService::cancel() {
    if (!busy()) return;
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_ = nullptr;
    }
    if (download_) {
        download_->close();
        download_->deleteLater();
        download_ = nullptr;
    }
    if (!partPath_.isEmpty()) QFile::remove(partPath_);
    partPath_.clear();
    setState(UpdateState::Idle);
}

} // namespace vibez::update
