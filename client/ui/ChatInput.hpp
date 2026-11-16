#pragma once

#include <QPlainTextEdit>

namespace vibez::ui {

// Chat composer. Enter sends, Shift+Enter inserts a line break (plain
// QLineEdit cannot do the latter), and the box grows up to three lines so a
// multi-line message is readable while typing.
class ChatInput : public QPlainTextEdit {
    Q_OBJECT

public:
    explicit ChatInput(QWidget* parent = nullptr);

signals:
    void submitted();

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void updateHeight();
};

} // namespace vibez::ui
