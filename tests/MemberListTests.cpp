#include "client/ui/MemberList.hpp"

#include "tests/TestSupport.hpp"

#include <QApplication>
#include <QLabel>
#include <QListWidgetItem>

#include <string>
#include <vector>

namespace {

using vibez::ui::MemberList;
using vibez::ui::MemberView;

MemberView MakeMember(const quint32 id, const QString& name, const bool self = false) {
    MemberView member;
    member.id = id;
    member.name = name;
    member.channel = QStringLiteral("Lobby");
    member.isSelf = self;
    member.volume = 100;
    member.screenVolume = 100;
    return member;
}

// The list is the only interactive widget of the new shell, so the smoke test
// covers row creation, selection and the level updates driven by MainWindow.
void TestRowsFollowTheMembers() {
    MemberList list;
    const std::vector<MemberView> members{
        MakeMember(1, QStringLiteral("Miguel"), true),
        MakeMember(2, QStringLiteral("Ana Souza")),
        MakeMember(3, QStringLiteral("Bia")),
    };
    list.setMembers(members);

    CHECK(list.count() == 3);
    CHECK(list.selectedUserId() == 0);

    list.setCurrentRow(1);
    CHECK(list.selectedUserId() == 2);

    // Rebuilding keeps the selection so an incoming mute/share update does not
    // reset what the user was looking at.
    list.setMembers(members);
    CHECK(list.selectedUserId() == 2);
}

void TestSelfAndStateBadges() {
    MemberList list;
    MemberView muted = MakeMember(2, QStringLiteral("Ana Souza"));
    muted.muted = true;
    muted.sharing = true;
    muted.mutedForMe = true;
    list.setMembers({MakeMember(1, QStringLiteral("Miguel"), true), muted});

    const auto labels = list.findChildren<QLabel*>(QStringLiteral("memberName"));
    CHECK(labels.size() == 2);
    bool foundSelf = false;
    bool foundOther = false;
    for (const auto* label : labels) {
        if (label->text().contains(QStringLiteral("(você)"))) foundSelf = true;
        if (label->text() == QStringLiteral("Ana Souza")) foundOther = true;
    }
    CHECK(foundSelf);
    CHECK(foundOther);

    // Levels are advisory; the widget must accept any id without touching the
    // rows it does not know about.
    list.setLevels({{2, 0.9F}, {99, 0.5F}});
}

void TestEmptyListClearsSelection() {
    MemberList list;
    list.setMembers({MakeMember(7, QStringLiteral("Zeca"))});
    list.setCurrentRow(0);
    CHECK(list.selectedUserId() == 7);
    list.setMembers({});
    CHECK(list.count() == 0);
    CHECK(list.selectedUserId() == 0);
}

} // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestRowsFollowTheMembers();
    TestSelfAndStateBadges();
    TestEmptyListClearsSelection();
    return vibez::test::Finish("vibez_member_list_tests");
}
