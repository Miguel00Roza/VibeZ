#include "client/ui/MainWindow.hpp"

#include "client/ui/AppPaths.hpp"
#include "client/ui/Icons.hpp"
#include "client/ui/Theme.hpp"
#include "VibeZVersion.hpp"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QMutex>
#include <QMutexLocker>
#include <QStyleFactory>
#include <QSysInfo>
#include <QTextStream>
#include <QTimer>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#endif

namespace {

QMutex g_logMutex;
QString g_logPath;
QtMessageHandler g_previousHandler{};
int g_logMessages{};

const char* LevelName(const QtMsgType type) {
    switch (type) {
    case QtDebugMsg: return "debug";
    case QtInfoMsg: return "info";
    case QtWarningMsg: return "warn";
    case QtCriticalMsg: return "error";
    case QtFatalMsg: return "fatal";
    }
    return "log";
}

void RotateLogLocked() {
    if (g_logPath.isEmpty()) return;
    // Bound the file to 2 MB and keep a single previous generation, enough for
    // a support report without letting a chatty session fill the disk.
    QFileInfo info(g_logPath);
    if (!info.exists() || info.size() < 2 * 1024 * 1024) return;
    const QString previous = g_logPath + QStringLiteral(".1");
    QFile::remove(previous);
    QFile::rename(g_logPath, previous);
}

void FileMessageHandler(const QtMsgType type, const QMessageLogContext& context, const QString& message) {
    {
        QMutexLocker lock(&g_logMutex);
        if (!g_logPath.isEmpty()) {
            if (++g_logMessages % 256 == 0) RotateLogLocked();
            QFile file(g_logPath);
            if (file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
                QTextStream out(&file);
                out << QDateTime::currentDateTime().toString(Qt::ISODateWithMs) << " ["
                    << LevelName(type) << "] " << message;
                if (context.file != nullptr) out << " (" << context.file << ':' << context.line << ')';
                out << '\n';
            }
        }
    }
    if (g_previousHandler != nullptr) g_previousHandler(type, context, message);
}

void InstallFileLogging() {
    QDir().mkpath(vibez::ui::LogDirectory());
    {
        QMutexLocker lock(&g_logMutex);
        g_logPath = vibez::ui::LogFilePath();
        RotateLogLocked();
    }
    g_previousHandler = qInstallMessageHandler(FileMessageHandler);
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("VibeZ"));
    QApplication::setApplicationVersion(QStringLiteral(VIBEZ_VERSION_STRING));
    QApplication::setOrganizationName(QStringLiteral("VibeZ"));

    InstallFileLogging();
    qInfo("VibeZ %s iniciado (Qt %s, %s)", VIBEZ_VERSION_STRING, qVersion(), QSysInfo::prettyProductName().toUtf8().constData());

#ifdef _WIN32
    // A stable AppUserModelID makes the shell group the window correctly and is
    // required for tray notifications to carry the VibeZ name instead of the
    // generic host process.
    SetCurrentProcessExplicitAppUserModelID(L"VibeZ.Client");
#endif

    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    const vibez::ui::AppSettings startupSettings = vibez::ui::AppSettings::Load();
    vibez::ui::theme::apply(app, startupSettings.appearance);
    QApplication::setWindowIcon(QIcon(vibez::ui::icons::appIcon(256)));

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
