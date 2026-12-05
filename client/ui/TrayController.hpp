#pragma once

#include <QObject>
#include <QString>

class QAction;
class QMenu;
class QSystemTrayIcon;

namespace vibez::ui {

// Windows tray integration. It keeps the client reachable with the main window
// hidden, mirrors the microphone state on the icon and tooltip, and routes the
// menu actions back to the window through signals so the tray never touches the
// session directly.
class TrayController : public QObject {
    Q_OBJECT

public:
    explicit TrayController(QObject* parent = nullptr);
    ~TrayController() override;

    // False when Windows has no notification area (or the shell is not running),
    // in which case the caller must keep the old "close quits" behaviour.
    [[nodiscard]] bool isAvailable() const;

    void show();
    void hide();

    void setMuted(bool muted);
    void refreshIcon();
    void setDeafened(bool deafened);
    void setIdentity(const QString& nickname, bool connected);

    // Whether closing the window while in a call hides it in the tray. The
    // client persists the choice; the tray menu only reflects it.
    void setCloseToTray(bool enabled);

    // Native notification. Ignored while the tray is hidden so a closing client
    // never leaves a balloon behind.
    void notify(const QString& title, const QString& body);

signals:
    void openRequested();
    void muteToggled(bool muted);
    void deafenToggled(bool deafened);
    void closeToTrayToggled(bool enabled);
    void quitRequested();

private:
    void updateTooltip();

    QSystemTrayIcon* tray_{};
    QMenu* menu_{};
    QAction* openAction_{};
    QAction* muteAction_{};
    QAction* deafenAction_{};
    QAction* closeToTrayAction_{};
    QAction* quitAction_{};
    QString nickname_;
    bool connected_{};
    bool muted_{};
    bool deafened_{};
};

} // namespace vibez::ui
