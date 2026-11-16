#include "client/ui/ChatInput.hpp"

#include "tests/TestSupport.hpp"

#include <QApplication>
#include <QKeyEvent>
#include <QTextCursor>
#include <QTextDocument>

namespace {

using vibez::ui::ChatInput;

void TestEnterSubmitsWithoutInsertingALine() {
    ChatInput input;
    input.setPlainText(QStringLiteral("primeira linha"));
    int submitted = 0;
    QObject::connect(&input, &ChatInput::submitted, [&submitted] { ++submitted; });

    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(&input, &enter);

    CHECK(submitted == 1);
    CHECK(input.toPlainText() == QStringLiteral("primeira linha"));
    CHECK(input.document()->blockCount() == 1);
}

void TestShiftEnterInsertsALineBreak() {
    ChatInput input;
    // Editing keys only reach the document when the widget can take focus.
    input.show();
    input.activateWindow();
    input.setFocus();
    QApplication::processEvents();
    input.setPlainText(QStringLiteral("primeira"));
    input.moveCursor(QTextCursor::End);
    int submitted = 0;
    QObject::connect(&input, &ChatInput::submitted, [&submitted] { ++submitted; });

    QKeyEvent shiftEnter(QEvent::KeyPress, Qt::Key_Return, Qt::ShiftModifier);
    QApplication::sendEvent(&input, &shiftEnter);

    CHECK(submitted == 0);
    CHECK(input.document()->blockCount() == 2);
    CHECK(input.toPlainText() == QStringLiteral("primeira\n"));
}

void TestHeightGrowsUpToThreeLines() {
    ChatInput input;
    const int single = input.height();
    input.setPlainText(QStringLiteral("a\nb"));
    const int twoLines = input.height();
    input.setPlainText(QStringLiteral("a\nb\nc"));
    const int threeLines = input.height();
    input.setPlainText(QStringLiteral("a\nb\nc\nd\ne"));
    const int capped = input.height();

    CHECK(single > 0);
    CHECK(twoLines > single);
    CHECK(threeLines > twoLines);
    // The composer never eats the conversation: it stops growing at three lines.
    CHECK(capped == threeLines);
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    TestEnterSubmitsWithoutInsertingALine();
    TestShiftEnterInsertsALineBreak();
    TestHeightGrowsUpToThreeLines();
    return vibez::test::Finish("vibez_chat_input_tests");
}
