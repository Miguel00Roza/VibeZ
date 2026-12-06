#include "client/ui/ChatHistoryStore.hpp"
#include "client/ui/ChatRender.hpp"
#include "client/ui/Theme.hpp"

#include "tests/TestSupport.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <string>

namespace {

using vibez::ui::ChatEntry;
using vibez::ui::ChatHistoryStore;
using vibez::ui::ChatMessageHtml;
using vibez::ui::Mentions;
using vibez::ui::ShouldGroup;

QString Server() { return QStringLiteral("127.0.0.1:28765"); }

ChatEntry MakeEntry(const QString& author, const QString& text, const bool self = false) {
    ChatEntry entry;
    entry.author = author;
    entry.text = text;
    entry.self = self;
    entry.timestamp = QDateTime::currentDateTime();
    return entry;
}

void TestRoundTripPreservesOrderAndFlags() {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    ChatHistoryStore store(directory.path());

    const QDateTime first = QDateTime::fromString(QStringLiteral("2026-11-15T10:00:00-03:00"), Qt::ISODate);
    ChatEntry hello;
    hello.author = QStringLiteral("Ana");
    hello.text = QStringLiteral("bom dia");
    hello.timestamp = first;
    ChatEntry mine;
    mine.author = QStringLiteral("Eu");
    mine.text = QStringLiteral("oi @Ana");
    mine.self = true;
    mine.timestamp = first.addSecs(60);

    store.append(Server(), 1, hello);
    store.append(Server(), 1, mine);

    const auto loaded = store.load(Server(), 1);
    CHECK(loaded.size() == 2);
    CHECK(loaded.at(0).author == QStringLiteral("Ana"));
    CHECK(loaded.at(0).text == QStringLiteral("bom dia"));
    CHECK(!loaded.at(0).self);
    CHECK(loaded.at(0).timestamp.toSecsSinceEpoch() == first.toSecsSinceEpoch());
    CHECK(loaded.at(1).self);
}

void TestLimitKeepsTheNewestMessages() {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    ChatHistoryStore store(directory.path());
    for (int index = 0; index < 10; ++index) {
        store.append(Server(), 1, MakeEntry(QStringLiteral("Ana"), QString::number(index)));
    }

    const auto loaded = store.load(Server(), 1, 3);
    CHECK(loaded.size() == 3);
    CHECK(loaded.at(0).text == QStringLiteral("7"));
    CHECK(loaded.at(2).text == QStringLiteral("9"));
}

void TestChannelsAndServersAreIsolated() {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    ChatHistoryStore store(directory.path());
    store.append(Server(), 1, MakeEntry(QStringLiteral("Ana"), QStringLiteral("canal 1")));
    store.append(Server(), 2, MakeEntry(QStringLiteral("Ana"), QStringLiteral("canal 2")));
    store.append(QStringLiteral("10.0.0.5:28765"), 1, MakeEntry(QStringLiteral("Ana"), QStringLiteral("outro")));

    const auto channel1 = store.load(Server(), 1);
    CHECK(channel1.size() == 1);
    CHECK(channel1.at(0).text == QStringLiteral("canal 1"));
    CHECK(store.load(Server(), 2).at(0).text == QStringLiteral("canal 2"));
    CHECK(store.load(QStringLiteral("10.0.0.5:28765"), 1).at(0).text == QStringLiteral("outro"));
    CHECK(store.filePath(Server(), 1) != store.filePath(Server(), 2));
}

void TestMalformedLinesAreSkipped() {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    ChatHistoryStore store(directory.path());
    store.append(Server(), 1, MakeEntry(QStringLiteral("Ana"), QStringLiteral("válida")));

    QFile file(store.filePath(Server(), 1));
    CHECK(file.open(QIODevice::Append | QIODevice::Text));
    file.write("{truncated\n");
    file.write("[]\n");
    file.write("{\"a\":\"\",\"m\":\"sem autor\"}\n");
    file.close();

    const auto loaded = store.load(Server(), 1);
    CHECK(loaded.size() == 1);
    CHECK(loaded.at(0).text == QStringLiteral("válida"));
}

void TestFileNamesAreStableAndSafe() {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    const ChatHistoryStore one(directory.path());
    const ChatHistoryStore two(directory.path());
    const QString path = one.filePath(QStringLiteral("a/b\\c:d?"), 7);
    CHECK(path == two.filePath(QStringLiteral("a/b\\c:d?"), 7));
    CHECK(path.endsWith(QStringLiteral(".jsonl")));
    // The directory part is a normal Windows path; the *name* must stay safe.
    const QString name = QFileInfo(path).fileName();
    CHECK(!name.contains(QLatin1Char(':')));
    CHECK(!name.contains(QLatin1Char('\\')));
    CHECK(!name.contains(QLatin1Char('/')));
    CHECK(!name.contains(QStringLiteral("..")));
}

void TestClearRemovesOnlyOneChannel() {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    ChatHistoryStore store(directory.path());
    store.append(Server(), 1, MakeEntry(QStringLiteral("Ana"), QStringLiteral("um")));
    store.append(Server(), 2, MakeEntry(QStringLiteral("Ana"), QStringLiteral("dois")));

    store.clear(Server(), 1);
    CHECK(store.load(Server(), 1).isEmpty());
    CHECK(store.load(Server(), 2).size() == 1);
}

void TestHistoryIsTrimmedToTheCap() {
    QTemporaryDir directory;
    CHECK(directory.isValid());
    ChatHistoryStore store(directory.path());
    // Long messages reach the 1 MiB ceiling quickly; the store must keep the
    // newest lines and never leave a half-written record behind.
    const QString padding(600, QLatin1Char('x'));
    const int total = 2000;
    for (int index = 0; index < total; ++index) {
        store.append(Server(), 1, MakeEntry(QStringLiteral("Ana"), QString::number(index) + padding));
    }

    const auto loaded = store.load(Server(), 1, 5000);
    CHECK(loaded.size() <= ChatHistoryStore::kKeepLines);
    CHECK(loaded.size() > 0);
    CHECK(loaded.constLast().text.startsWith(QString::number(total - 1)));
    CHECK(QFileInfo(store.filePath(Server(), 1)).size() <= ChatHistoryStore::kMaxFileBytes);
}

void TestMentionsAreCaseInsensitiveAndNeedTheAt() {
    CHECK(Mentions(QStringLiteral("olá @Ana"), QStringLiteral("ana")));
    CHECK(Mentions(QStringLiteral("@ANA olha isso"), QStringLiteral("Ana")));
    CHECK(!Mentions(QStringLiteral("falei com Ana"), QStringLiteral("Ana")));
    CHECK(!Mentions(QStringLiteral("nada"), QString()));
}

void TestHtmlEscapesTextAndHighlightsMentions() {
    ChatEntry entry = MakeEntry(QStringLiteral("Bia"), QStringLiteral("<b>oi</b> @Ana"));
    entry.timestamp = QDateTime::fromString(QStringLiteral("2026-11-15T10:04:00-03:00"), Qt::ISODate);

    const QString normal = ChatMessageHtml(entry, QStringLiteral("#5865f2"), QStringLiteral("Outro"), false);
    const QString accentSurface = vibez::ui::theme::accentSurfaceColor().name();
    CHECK(normal.contains(QStringLiteral("&lt;b&gt;oi&lt;/b&gt;")));
    CHECK(!normal.contains(QStringLiteral("<b>oi</b>")));
    CHECK(!normal.contains(QStringLiteral("background-color:%1").arg(accentSurface)));
    CHECK(normal.contains(QStringLiteral("10:04")));

    const QString mention = ChatMessageHtml(entry, QStringLiteral("#5865f2"), QStringLiteral("Ana"), false);
    CHECK(mention.contains(QStringLiteral("background-color:%1").arg(accentSurface)));
    CHECK(mention.contains(QStringLiteral("@Ana</span>")));
    CHECK(mention.contains(QStringLiteral("#5865f2")));
}

void TestGroupingRule() {
    ChatEntry first = MakeEntry(QStringLiteral("Ana"), QStringLiteral("um"));
    first.timestamp = QDateTime::fromString(QStringLiteral("2026-11-15T10:00:00-03:00"), Qt::ISODate);
    ChatEntry second = first;
    second.text = QStringLiteral("dois");
    second.timestamp = first.timestamp.addSecs(120);
    CHECK(ShouldGroup(first, second));

    second.timestamp = first.timestamp.addSecs(6 * 60);
    CHECK(!ShouldGroup(first, second));

    second = first;
    second.author = QStringLiteral("Bia");
    CHECK(!ShouldGroup(first, second));

    second.author = first.author;
    second.timestamp = QDateTime();
    CHECK(!ShouldGroup(first, second));
}

void TestGroupedRowHidesTheHeader() {
    ChatEntry entry = MakeEntry(QStringLiteral("Ana"), QStringLiteral("continuação"));
    const QString html = ChatMessageHtml(entry, QStringLiteral("#5865f2"), QString(), true);
    CHECK(!html.contains(QStringLiteral("font-weight:600")));
    CHECK(html.contains(QStringLiteral("continuação")));
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    TestRoundTripPreservesOrderAndFlags();
    TestLimitKeepsTheNewestMessages();
    TestChannelsAndServersAreIsolated();
    TestMalformedLinesAreSkipped();
    TestFileNamesAreStableAndSafe();
    TestClearRemovesOnlyOneChannel();
    TestHistoryIsTrimmedToTheCap();
    TestMentionsAreCaseInsensitiveAndNeedTheAt();
    TestHtmlEscapesTextAndHighlightsMentions();
    TestGroupingRule();
    TestGroupedRowHidesTheHeader();
    return vibez::test::Finish("vibez_chat_tests");
}
