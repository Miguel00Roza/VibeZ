#pragma once

#include <QHash>
#include <QString>
#include <QVector>

namespace vibez::ui {

// One participant as seen in a presence snapshot.
struct PresenceUser {
    quint32 id{};
    QString name;
    quint32 channel{};
    bool sharing{};
};

// What changed between two snapshots. The caller turns each list into one
// notification, which keeps the "announce once" rule testable without a window.
struct PresenceDelta {
    QVector<PresenceUser> joined;
    QVector<PresenceUser> left;
    QVector<PresenceUser> startedSharing;

    [[nodiscard]] bool isEmpty() const {
        return joined.isEmpty() && left.isEmpty() && startedSharing.isEmpty();
    }
};

[[nodiscard]] inline QHash<quint32, PresenceUser> IndexPresence(const QVector<PresenceUser>& users) {
    QHash<quint32, PresenceUser> index;
    index.reserve(users.size());
    for (const PresenceUser& user : users) index.insert(user.id, user);
    return index;
}

// Compares two snapshots keyed by user id. Users only in `current` joined, users
// only in `previous` left, and users that flipped `sharing` from false to true
// are reported separately. The local user is never reported: their own actions
// are already visible in the interface.
[[nodiscard]] inline PresenceDelta DiffPresence(const QHash<quint32, PresenceUser>& previous,
                                                const QVector<PresenceUser>& current,
                                                const quint32 selfId) {
    PresenceDelta delta;
    QHash<quint32, bool> seen;
    seen.reserve(current.size());

    for (const PresenceUser& user : current) {
        seen.insert(user.id, true);
        if (user.id == selfId) continue;

        const auto it = previous.constFind(user.id);
        if (it == previous.constEnd()) {
            delta.joined.push_back(user);
        } else if (!it->sharing && user.sharing) {
            delta.startedSharing.push_back(user);
        }
    }

    for (auto it = previous.constBegin(); it != previous.constEnd(); ++it) {
        if (it.key() == selfId || seen.contains(it.key())) continue;
        delta.left.push_back(it.value());
    }
    return delta;
}

} // namespace vibez::ui
