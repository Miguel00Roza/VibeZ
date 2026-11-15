#include "client/ui/PresenceDiff.hpp"

#include "tests/TestSupport.hpp"

#include <QStringList>

namespace {

using vibez::ui::DiffPresence;
using vibez::ui::IndexPresence;
using vibez::ui::PresenceUser;

PresenceUser MakeUser(const quint32 id, const QString& name, const quint32 channel = 1, const bool sharing = false) {
    return PresenceUser{id, name, channel, sharing};
}

QStringList Names(const QVector<PresenceUser>& users) {
    QStringList names;
    for (const PresenceUser& user : users) names << user.name;
    // The hash iteration order is unspecified, so the comparison sorts first.
    names.sort();
    return names;
}

void TestFirstSnapshotReportsEveryoneJoining() {
    const auto delta = DiffPresence({}, {MakeUser(2, QStringLiteral("Ana")), MakeUser(3, QStringLiteral("Bia"))}, 1);
    CHECK(Names(delta.joined) == (QStringList{QStringLiteral("Ana"), QStringLiteral("Bia")}));
    CHECK(delta.left.isEmpty());
}

void TestJoinAndLeave() {
    const auto previous = IndexPresence({MakeUser(2, QStringLiteral("Ana"))});

    const auto joined = DiffPresence(previous, {MakeUser(2, QStringLiteral("Ana")), MakeUser(3, QStringLiteral("Bia"))}, 1);
    CHECK(Names(joined.joined) == (QStringList{QStringLiteral("Bia")}));
    CHECK(joined.left.isEmpty());

    const auto left = DiffPresence(previous, {}, 1);
    CHECK(Names(left.left) == (QStringList{QStringLiteral("Ana")}));
    CHECK(left.joined.isEmpty());
}

void TestSharingFiresOnlyOnTheTransition() {
    const auto start = DiffPresence(IndexPresence({MakeUser(2, QStringLiteral("Ana"), 1, false)}),
                                    {MakeUser(2, QStringLiteral("Ana"), 1, true)}, 1);
    CHECK(start.startedSharing.size() == 1);
    CHECK(start.joined.isEmpty());

    // A new snapshot with the same sharing flag must not repeat the notice.
    const auto ongoing = DiffPresence(IndexPresence({MakeUser(2, QStringLiteral("Ana"), 1, true)}),
                                      {MakeUser(2, QStringLiteral("Ana"), 1, true)}, 1);
    CHECK(ongoing.isEmpty());

    // Stopping a share is not worth a notification.
    const auto stopped = DiffPresence(IndexPresence({MakeUser(2, QStringLiteral("Ana"), 1, true)}),
                                      {MakeUser(2, QStringLiteral("Ana"), 1, false)}, 1);
    CHECK(stopped.isEmpty());
}

void TestSelfIsNeverAnnounced() {
    const auto joined = DiffPresence({}, {MakeUser(1, QStringLiteral("Eu")), MakeUser(2, QStringLiteral("Ana"))}, 1);
    CHECK(Names(joined.joined) == (QStringList{QStringLiteral("Ana")}));

    const auto left = DiffPresence(IndexPresence({MakeUser(1, QStringLiteral("Eu")), MakeUser(2, QStringLiteral("Ana"))}),
                                   {MakeUser(2, QStringLiteral("Ana"))}, 1);
    CHECK(left.left.isEmpty());
}

void TestRenameAndChannelMoveAreSilent() {
    const auto renamed = DiffPresence(IndexPresence({MakeUser(2, QStringLiteral("Ana"))}),
                                      {MakeUser(2, QStringLiteral("Ana Souza"))}, 1);
    CHECK(renamed.isEmpty());

    const auto moved = DiffPresence(IndexPresence({MakeUser(2, QStringLiteral("Ana"), 1)}),
                                    {MakeUser(2, QStringLiteral("Ana"), 7)}, 1);
    CHECK(moved.isEmpty());
}

} // namespace

int main() {
    TestFirstSnapshotReportsEveryoneJoining();
    TestJoinAndLeave();
    TestSharingFiresOnlyOnTheTransition();
    TestSelfIsNeverAnnounced();
    TestRenameAndChannelMoveAreSilent();
    return vibez::test::Finish("vibez_presence_tests");
}
