#include "client/ui/ChatInput.hpp"

#include <QKeyEvent>
#include <QTextDocument>

namespace vibez::ui {
namespace {

constexpr int kLineHeight = 38;

} // namespace

ChatInput::ChatInput(QWidget* parent) : QPlainTextEdit(parent) {
    setObjectName(QStringLiteral("composerInput"));
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setTabChangesFocus(true);
    setFixedHeight(kLineHeight);
    connect(document(), &QTextDocument::contentsChanged, this, [this] { updateHeight(); });
}

void ChatInput::keyPressEvent(QKeyEvent* event) {
    const bool isEnter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
    if (isEnter) {
        if ((event->modifiers() & Qt::ShiftModifier) != 0) {
            // QPlainTextEdit does not insert a line break on Shift+Enter by
            // itself, so the multi-line behaviour is explicit here.
            insertPlainText(QStringLiteral("\n"));
            updateHeight();
        } else {
            // Enter always sends, which avoids sending by accident while
            // writing a longer message.
            emit submitted();
        }
        event->accept();
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
    updateHeight();
}

void ChatInput::updateHeight() {
    const int lines = qBound(1, document()->blockCount(), 3);
    setFixedHeight(kLineHeight + (lines - 1) * 18);
}

} // namespace vibez::ui
