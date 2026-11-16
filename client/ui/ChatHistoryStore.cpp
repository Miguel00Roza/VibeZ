#include "client/ui/ChatHistoryStore.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>
#include <utility>

namespace vibez::ui {
namespace {

constexpr qsizetype kMaxTextLength = 4000;

QString KeyFor(const QString& server, const quint32 channelId) {
    return server + QLatin1Char('|') + QString::number(channelId);
}

QString EncodeLine(const ChatEntry& entry) {
    QJsonObject object;
    object.insert(QStringLiteral("t"), entry.timestamp.toString(Qt::ISODateWithMs));
    object.insert(QStringLiteral("a"), entry.author);
    object.insert(QStringLiteral("self"), entry.self);
    object.insert(QStringLiteral("m"), entry.text);
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact)) + QLatin1Char('\n');
}

bool DecodeLine(const QString& line, ChatEntry& entry) {
    const QJsonDocument document = QJsonDocument::fromJson(line.toUtf8());
    if (!document.isObject()) return false;
    const QJsonObject object = document.object();

    const QString author = object.value(QStringLiteral("a")).toString().trimmed();
    const QString text = object.value(QStringLiteral("m")).toString();
    if (author.isEmpty() || text.isEmpty()) return false;

    entry.timestamp = QDateTime::fromString(object.value(QStringLiteral("t")).toString(), Qt::ISODateWithMs);
    if (!entry.timestamp.isValid()) entry.timestamp = QDateTime::fromSecsSinceEpoch(0);
    entry.author = author.left(64);
    entry.self = object.value(QStringLiteral("self")).toBool(false);
    entry.text = text.left(kMaxTextLength);
    return true;
}

} // namespace

QString ChatHistoryStore::DefaultDirectory() {
    const QString appData = qEnvironmentVariable("APPDATA");
    const QString base = appData.isEmpty() ? QDir::homePath() : appData;
    return QDir(base).filePath(QStringLiteral("VibeZ/history"));
}

ChatHistoryStore::ChatHistoryStore(QString directory) : directory_(std::move(directory)) {}

QString ChatHistoryStore::filePath(const QString& server, const quint32 channelId) const {
    // A stable hash keeps "host:port|channel" out of the file name while still
    // giving one file per channel. Sha1 is used only as a name, not for
    // security, and is deterministic across runs (qHash is not).
    const QByteArray digest =
        QCryptographicHash::hash(KeyFor(server, channelId).toUtf8(), QCryptographicHash::Sha1).toHex();
    return QDir(directory_).filePath(QString::fromLatin1(digest.left(20)) + QStringLiteral(".jsonl"));
}

void ChatHistoryStore::append(const QString& server, const quint32 channelId, const ChatEntry& entry) {
    if (directory_.isEmpty() || entry.text.isEmpty()) return;
    const QDir directory(directory_);
    if (!directory.exists() && !directory.mkpath(QStringLiteral("."))) return;

    const QString path = filePath(server, channelId);
    const int lines = lineCount(path) + 1;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) return;
    file.write(EncodeLine(entry).toUtf8());
    const bool tooBig = file.size() > kMaxFileBytes;
    file.close();
    lineCounts_.insert(path, lines);

    // Two independent ceilings: bytes keep the file small on disk, lines keep
    // the history readable. Either one crossing its limit trims the file.
    if (tooBig || lines > kKeepLines) trim(path);
}

QVector<ChatEntry> ChatHistoryStore::load(const QString& server, const quint32 channelId,
                                          const int limit) const {
    QVector<ChatEntry> entries;
    if (limit <= 0 || directory_.isEmpty()) return entries;

    QFile file(filePath(server, channelId));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return entries;

    while (!file.atEnd()) {
        const QString line = QString::fromUtf8(file.readLine()).trimmed();
        if (line.isEmpty()) continue;
        ChatEntry entry;
        if (!DecodeLine(line, entry)) continue;
        entries.push_back(std::move(entry));
    }

    if (entries.size() > limit) entries = entries.mid(entries.size() - limit);
    return entries;
}

void ChatHistoryStore::clear(const QString& server, const quint32 channelId) const {
    const QString path = filePath(server, channelId);
    lineCounts_.remove(path);
    if (QFile::exists(path)) QFile::remove(path);
}

int ChatHistoryStore::lineCount(const QString& path) const {
    const auto cached = lineCounts_.constFind(path);
    if (cached != lineCounts_.constEnd()) return cached.value();

    int count = 0;
    QFile file(path);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        while (!file.atEnd()) {
            if (!QString::fromUtf8(file.readLine()).trimmed().isEmpty()) ++count;
        }
    }
    lineCounts_.insert(path, count);
    return count;
}

void ChatHistoryStore::trim(const QString& path) const {
    QFile source(path);
    if (!source.open(QIODevice::ReadOnly | QIODevice::Text)) return;

    QStringList lines;
    while (!source.atEnd()) {
        const QString line = QString::fromUtf8(source.readLine()).trimmed();
        if (!line.isEmpty()) lines.append(line);
    }
    source.close();
    if (lines.size() <= kKeepLines) return;
    // Keeping whole lines (never partial JSON) means a crash during the rewrite
    // can at worst lose history, never corrupt it into unreadable records.
    const QStringList kept = lines.mid(lines.size() - kKeepLines);

    // QSaveFile writes beside the target and renames on commit.
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Text)) return;
    for (const QString& line : kept) output.write(line.toUtf8() + '\n');
    if (output.commit()) lineCounts_.insert(path, static_cast<int>(kept.size()));
}

} // namespace vibez::ui
