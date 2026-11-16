#pragma once

#include <QDateTime>
#include <QHash>
#include <QString>
#include <QVector>

namespace vibez::ui {

// One line of the local chat log. `self` keeps the authorship of messages sent
// by this client so the log survives a restart and still marks them as "você".
struct ChatEntry {
    QDateTime timestamp;
    QString author;
    bool self{};
    QString text;
};

// Local-only chat history. Each server + channel owns one JSON Lines file inside
// %APPDATA%\VibeZ\history; nothing is ever sent back to the server or to other
// participants.
//
// The directory is injected so tests can use a temporary folder. File names are
// a hash of the key because server names and channel ids must not be able to
// escape the directory (or be invalid on Windows).
class ChatHistoryStore {
public:
    static QString DefaultDirectory();
    // Hard ceiling per file. The store trims the oldest lines once it is hit,
    // so a long-running channel cannot grow without bound.
    static constexpr qint64 kMaxFileBytes = 1024 * 1024;
    static constexpr int kKeepLines = 400;

    explicit ChatHistoryStore(QString directory = DefaultDirectory());

    [[nodiscard]] QString directory() const { return directory_; }
    [[nodiscard]] QString filePath(const QString& server, quint32 channelId) const;

    // Appends one message, creating the file and directory as needed.
    void append(const QString& server, quint32 channelId, const ChatEntry& entry);
    // Returns at most `limit` messages, oldest first. Malformed lines (a partial
    // write after a crash, a hand edit) are skipped instead of aborting.
    [[nodiscard]] QVector<ChatEntry> load(const QString& server, quint32 channelId, int limit = 200) const;
    // Removes the log for one channel (used by "Limpar conversa").
    void clear(const QString& server, quint32 channelId) const;

private:
    void trim(const QString& path) const;
    // Cached line count per file. Reading the whole log on every message would
    // cost more than writing it, so the count is computed once and then kept
    // in step by append()/trim().
    [[nodiscard]] int lineCount(const QString& path) const;

    QString directory_;
    mutable QHash<QString, int> lineCounts_;
};

} // namespace vibez::ui
