#include "client/ui/MainWindow.hpp"

#include "client/ui/Icons.hpp"
#include "client/ui/Theme.hpp"
#include "VibeZVersion.hpp"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDebug>
#include <QIcon>
#include <QStyleFactory>
#include <QTimer>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#endif

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("VibeZ"));
    QApplication::setApplicationVersion(QStringLiteral(VIBEZ_VERSION_STRING));
    QApplication::setOrganizationName(QStringLiteral("VibeZ"));

#ifdef _WIN32
    // A stable AppUserModelID makes the shell group the window correctly and is
    // required for tray notifications to carry the VibeZ name instead of the
    // generic host process.
    SetCurrentProcessExplicitAppUserModelID(L"VibeZ.Client");
#endif

    QApplication::setWindowIcon(QIcon(vibez::ui::icons::appIcon(256)));

    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    vibez::ui::theme::apply(app);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Cliente de voz VibeZ"));
    parser.addHelpOption();
    parser.addVersionOption();

    const QCommandLineOption hostOption({QStringLiteral("H"), QStringLiteral("host")},
                                        QStringLiteral("Servidor (IPv4)."), QStringLiteral("host"),
                                        QStringLiteral("127.0.0.1"));
    const QCommandLineOption portOption({QStringLiteral("p"), QStringLiteral("port")},
                                        QStringLiteral("Porta do servidor."), QStringLiteral("port"),
                                        QStringLiteral("28765"));
    const QCommandLineOption nicknameOption({QStringLiteral("n"), QStringLiteral("nickname")},
                                            QStringLiteral("Apelido."), QStringLiteral("nickname"),
                                            QStringLiteral("Convidado"));
    const QCommandLineOption autoConnectOption({QStringLiteral("a"), QStringLiteral("auto-connect")},
                                               QStringLiteral("Conecta automaticamente ao iniciar."));
    const QCommandLineOption joinOption(QStringLiteral("join-channel"),
                                        QStringLiteral("Entra no canal informado após conectar."),
                                        QStringLiteral("id"));
    const QCommandLineOption quitOption(QStringLiteral("quit-after"),
                                        QStringLiteral("Encerra após N milissegundos (teste de fumaça)."),
                                        QStringLiteral("ms"));
    parser.addOptions({hostOption, portOption, nicknameOption, autoConnectOption, joinOption, quitOption});
    parser.process(app);

    bool portOk = false;
    const uint port = parser.value(portOption).toUInt(&portOk);
    if (!portOk || port == 0 || port > 65535) {
        qCritical("Porta inválida: %s", qPrintable(parser.value(portOption)));
        return 2;
    }

    MainWindow window;
    // Command line values are overrides: without them the window keeps whatever
    // the user saved in %APPDATA%\VibeZ\VibeZ.ini.
    const QString host = parser.isSet(hostOption) ? parser.value(hostOption) : QString();
    const QString nickname = parser.isSet(nicknameOption) ? parser.value(nicknameOption) : QString();
    if (parser.isSet(hostOption) || parser.isSet(portOption) || parser.isSet(nicknameOption)) {
        window.setConnectionFields(host.isEmpty() ? QStringLiteral("127.0.0.1") : host,
                                   static_cast<quint16>(port), nickname.isEmpty() ? QStringLiteral("Convidado")
                                                                                  : nickname);
    }

    bool joinOk = false;
    const uint joinId = parser.value(joinOption).toUInt(&joinOk);
    if (joinOk && joinId != 0) window.setAutoJoinChannel(joinId);

    window.show();

    if (parser.isSet(autoConnectOption)) {
        QTimer::singleShot(0, &window, &MainWindow::connectToServer);
    }

    bool quitOk = false;
    const int quitAfterMs = parser.value(quitOption).toInt(&quitOk);
    if (quitOk && quitAfterMs > 0) {
        QTimer::singleShot(quitAfterMs, &app, &QCoreApplication::quit);
    }

    return app.exec();
}
