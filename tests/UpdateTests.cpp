#include "client/update/UpdateManifest.hpp"
#include "client/update/UpdateService.hpp"
#include "client/update/UpdateSignature.hpp"
#include "tests/TestSupport.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include <cstring>
#include <string>

namespace {

using vibez::update::CompareVersions;
using vibez::update::IsValidVersion;
using vibez::update::ParseManifest;
using vibez::update::UpdateConfig;
using vibez::update::UpdateManifest;
using vibez::update::UpdateService;
using vibez::update::UpdateState;
using vibez::update::VerifyManifestSignature;

// Signed with the offline key whose public half is embedded in the client. If
// this fixture is regenerated, sign with installer\publish-release.ps1 (or the
// same Signing.ps1 helpers) after rotating the key.
const QByteArray kManifest =
    R"json({"schema":1,"product":"VibeZ","version":"9.9.9","notes":"Fixture de teste do atualizador.","installer":{"name":"VibeZ-Setup-9.9.9.exe","size":33,"sha256":"e0447ace81f1675e1536ee6fa8868c04e9898ba6ed98d9a11f42d138360b0acc"}})json";
const char kSignatureHex[] =
    "3f0306f511639d12691b804a4f1246757d6f61bc66adaaa97bbe9e9a134cd70c"
    "afc5436afed8936da185bf96e9f5be27749dc0dde2bbd938c9e4ebac2691174e";
const QByteArray kInstaller = "VibeZ integration test installer\n";

QByteArray DecodeHex(const QByteArray& hex) {
    QByteArray bytes;
    if (hex.size() % 2 != 0) return bytes;
    for (qsizetype i = 0; i < hex.size(); i += 2) {
        bool ok = false;
        const int value = hex.mid(i, 2).toInt(&ok, 16);
        if (!ok) return {};
        bytes.append(static_cast<char>(value));
    }
    return bytes;
}

void TestVersionOrdering() {
    CHECK(IsValidVersion(QStringLiteral("0.4.0")));
    CHECK(IsValidVersion(QStringLiteral("1.20.300")));
    CHECK(IsValidVersion(QStringLiteral("1.2.3-rc1")));
    CHECK(!IsValidVersion(QStringLiteral("0.4")));
    CHECK(!IsValidVersion(QStringLiteral("0.4.0.0")));
    CHECK(!IsValidVersion(QString()));
    CHECK(!IsValidVersion(QStringLiteral("a.b.c")));

    CHECK(CompareVersions(QStringLiteral("0.4.0"), QStringLiteral("0.3.9")) > 0);
    CHECK(CompareVersions(QStringLiteral("0.4.0"), QStringLiteral("0.4.0")) == 0);
    CHECK(CompareVersions(QStringLiteral("0.4.0"), QStringLiteral("0.10.0")) < 0);
    // A prerelease sorts before the final release of the same core version.
    CHECK(CompareVersions(QStringLiteral("0.4.0"), QStringLiteral("0.4.0-rc1")) > 0);
    CHECK(CompareVersions(QStringLiteral("0.4.0-rc1"), QStringLiteral("0.4.0")) < 0);
}

void TestManifestParsing() {
    UpdateManifest manifest;
    QString error;
    CHECK_MSG(ParseManifest(kManifest, manifest, error), error.toStdString());
    CHECK(manifest.version == QStringLiteral("9.9.9"));
    CHECK(manifest.installerName == QStringLiteral("VibeZ-Setup-9.9.9.exe"));
    CHECK(manifest.installerSize == 33);
    CHECK(manifest.installerSha256 == DecodeHex(QByteArray(
              "e0447ace81f1675e1536ee6fa8868c04e9898ba6ed98d9a11f42d138360b0acc")));
    CHECK(!manifest.notes.isEmpty());

    auto rejects = [&](const QByteArray& json, const char* what) {
        UpdateManifest rejected;
        QString reason;
        CHECK_MSG(!ParseManifest(json, rejected, reason), what);
        CHECK_MSG(!reason.isEmpty(), what);
    };

    QByteArray wrongSchema = kManifest;
    wrongSchema.replace("\"schema\":1", "\"schema\":2");
    rejects(wrongSchema, "schema desconhecido");

    QByteArray wrongProduct = kManifest;
    wrongProduct.replace("\"product\":\"VibeZ\"", "\"product\":\"Outro\"");
    rejects(wrongProduct, "produto diferente");

    QByteArray traversal = kManifest;
    traversal.replace("VibeZ-Setup-9.9.9.exe", "../evil.exe");
    rejects(traversal, "nome de arquivo com caminho");

    // A Windows separator inside the JSON string (escaped as \\ in the source).
    QByteArray windowsTraversal = kManifest;
    windowsTraversal.replace("VibeZ-Setup-9.9.9.exe", "..\\\\evil.exe");
    rejects(windowsTraversal, "nome de arquivo com barra invertida");

    QByteArray badSha = kManifest;
    badSha.replace("e0447ace81f1675e1536ee6fa8868c04e9898ba6ed98d9a11f42d138360b0acc",
                   "zz447ace81f1675e1536ee6fa8868c04e9898ba6ed98d9a11f42d138360b0acc");
    rejects(badSha, "SHA-256 nao hexadecimal");

    QByteArray emptySize = kManifest;
    emptySize.replace("\"size\":33", "\"size\":0");
    rejects(emptySize, "tamanho invalido");

    rejects(QByteArray(""), "manifesto vazio");
    rejects(QByteArray("{}"), "JSON sem campos");
}

void TestSignatureVerification() {
    CHECK(vibez::update::EmbeddedPublicKey().size() == 64);

    const QByteArray signature = DecodeHex(QByteArray(kSignatureHex));
    CHECK(signature.size() == 64);

    QString error;
    CHECK_MSG(VerifyManifestSignature(kManifest, signature, error), error.toStdString());

    // One changed byte must be rejected: this is what protects the download.
    QByteArray tampered = kManifest;
    tampered.replace("\"version\":\"9.9.9\"", "\"version\":\"9.9.8\"");
    CHECK(!VerifyManifestSignature(tampered, signature, error));
    CHECK(!error.isEmpty());

    CHECK(!VerifyManifestSignature(kManifest, signature.left(32), error));
}

struct DownloadOutcome {
    bool finished{};
    QString error;
    QString installerPath;
    QString version;
};

// Serves the signed manifest, its signature and an installer over a loopback
// HTTP server, exercising the real QNetworkAccessManager path end to end.
DownloadOutcome RunDownloadScenario(const QByteArray& manifest,
                                    const QByteArray& signature,
                                    const QByteArray& installer,
                                    const QString& updatesDirectory) {
    QTcpServer server;
    if (!server.listen(QHostAddress::LocalHost, 0)) {
        return {true, QStringLiteral("nao foi possivel abrir o servidor de teste")};
    }

    QObject::connect(&server, &QTcpServer::newConnection, &server, [&server, &manifest, &signature,
                                                                    &installer] {
        while (QTcpSocket* socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, &manifest, &signature,
                                                                      &installer] {
                QByteArray request = socket->property("request").toByteArray();
                request += socket->readAll();
                socket->setProperty("request", request);
                if (!request.contains("\r\n\r\n") || socket->property("replied").toBool()) return;
                socket->setProperty("replied", true);

                const QList<QByteArray> requestLine = request.left(request.indexOf("\r\n")).split(' ');
                const QByteArray path = requestLine.size() > 1 ? requestLine.at(1) : QByteArray();

                QByteArray body;
                if (path == "/update-manifest.json") body = manifest;
                else if (path == "/update-manifest.json.sig") body = signature;
                else if (path == "/VibeZ-Setup-9.9.9.exe") body = installer;
                else {
                    const QByteArray notFound = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
                    socket->write(notFound);
                    socket->disconnectFromHost();
                    return;
                }

                QByteArray response = "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n"
                                      "Content-Length: " + QByteArray::number(body.size()) +
                                      "\r\nConnection: close\r\n\r\n";
                response += body;
                socket->write(response);
                socket->disconnectFromHost();
            });
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        }
    });

    const QUrl base(QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort()));
    UpdateConfig config = UpdateConfig::Defaults();
    config.manifestUrl = base.resolved(QUrl(QStringLiteral("update-manifest.json")));
    config.signatureUrl = base.resolved(QUrl(QStringLiteral("update-manifest.json.sig")));
    config.installerBaseUrl = base;
    config.currentVersion = QStringLiteral("0.4.0");
    config.updatesDirectory = updatesDirectory;

    DownloadOutcome outcome;
    {
        UpdateService service;
        // The test server is plain HTTP on loopback; never let a machine-wide
        // proxy setting reroute it. UpdateService re-enables the system proxy in
        // its constructor, so this must happen afterwards.
        QNetworkProxyFactory::setUseSystemConfiguration(false);
        QNetworkProxy::setApplicationProxy(QNetworkProxy(QNetworkProxy::NoProxy));
        service.setConfig(config);

        QEventLoop loop;
        QObject::connect(&service, &UpdateService::updateAvailable, &loop,
                         [&service](const QString&, const QString&) { service.downloadUpdate(); });
        QObject::connect(&service, &UpdateService::readyToInstall, &loop,
                         [&](const QString& path, const QString& version) {
                             outcome.finished = true;
                             outcome.installerPath = path;
                             outcome.version = version;
                             loop.quit();
                         });
        QObject::connect(&service, &UpdateService::failed, &loop, [&](const QString& message) {
            outcome.finished = true;
            outcome.error = message;
            loop.quit();
        });
        QObject::connect(&service, &UpdateService::upToDate, &loop, [&](const QString& version) {
            outcome.finished = true;
            outcome.error = QStringLiteral("inesperadamente atualizado: ") + version;
            loop.quit();
        });

        QTimer::singleShot(15000, &loop, &QEventLoop::quit);
        service.checkForUpdates(true);
        loop.exec();
    }
    server.close();
    return outcome;
}

void TestServiceDownloadsAndVerifies() {
    const QString updatesDirectory =
        QDir(QDir::tempPath()).filePath(QStringLiteral("vibez-update-tests-%1")
                                            .arg(QCoreApplication::applicationPid()));
    QDir(updatesDirectory).removeRecursively();
    QDir().mkpath(updatesDirectory);

    const QByteArray signature = DecodeHex(QByteArray(kSignatureHex));
    DownloadOutcome outcome = RunDownloadScenario(kManifest, signature, kInstaller, updatesDirectory);
    CHECK_MSG(outcome.finished, outcome.error.toStdString());
    CHECK(outcome.error.isEmpty());
    CHECK(outcome.version == QStringLiteral("9.9.9"));
    CHECK(outcome.installerPath.endsWith(QStringLiteral("VibeZ-Setup-9.9.9.exe")));

    QFile downloaded(outcome.installerPath);
    CHECK(downloaded.open(QIODevice::ReadOnly));
    CHECK(downloaded.readAll() == kInstaller);
    downloaded.close();

    // A corrupted payload must never be reported as ready to install.
    QByteArray tamperedInstaller = kInstaller;
    tamperedInstaller[0] = 'X';
    DownloadOutcome corrupted =
        RunDownloadScenario(kManifest, signature, tamperedInstaller, updatesDirectory);
    CHECK_MSG(corrupted.finished, corrupted.error.toStdString());
    CHECK(corrupted.installerPath.isEmpty());
    CHECK_MSG(corrupted.error.contains(QStringLiteral("SHA-256")), corrupted.error.toStdString());

    // A bad signature must fail before any installer is read.
    QByteArray badSignature = signature;
    badSignature[0] = static_cast<char>(badSignature[0] ^ 0xFF);
    DownloadOutcome rejected =
        RunDownloadScenario(kManifest, badSignature, kInstaller, updatesDirectory);
    CHECK_MSG(rejected.finished, rejected.error.toStdString());
    CHECK(rejected.installerPath.isEmpty());
    CHECK_MSG(rejected.error.contains(QStringLiteral("assinatura")), rejected.error.toStdString());

    QDir(updatesDirectory).removeRecursively();
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("VibeZ"));
    QCoreApplication::setOrganizationName(QStringLiteral("VibeZ"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.4.0"));

    TestVersionOrdering();
    TestManifestParsing();
    TestSignatureVerification();
    TestServiceDownloadsAndVerifies();
    return vibez::test::Finish("vibez_update_tests");
}
