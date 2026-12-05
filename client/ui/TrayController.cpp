#include "client/ui/TrayController.hpp"

#include "client/ui/Icons.hpp"

#include <QAction>
#include <QIcon>
#include <QMenu>
#include <QSignalBlocker>
#include <QSystemTrayIcon>

namespace vibez::ui {

TrayController::TrayController(QObject* parent) : QObject(parent) {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;

    menu_ = new QMenu;

    openAction_ = menu_->addAction(QStringLiteral("Abrir o VibeZ"));
    openAction_->setObjectName(QStringLiteral("trayOpen"));
    connect(openAction_, &QAction::triggered, this, &TrayController::openRequested);

    menu_->addSeparator();

    muteAction_ = menu_->addAction(QStringLiteral("Microfone"));
    muteAction_->setObjectName(QStringLiteral("trayMute"));
    muteAction_->setCheckable(true);
    // The action shows the mute state ("checked" means muted), while the signal
    // already carries the same meaning so the window does not have to negate it.
    connect(muteAction_, &QAction::toggled, this, [this](const bool muted) {
        if (muted == muted_) return;
        muted_ = muted;
        updateTooltip();
        emit muteToggled(muted);
    });

    deafenAction_ = menu_->addAction(QStringLiteral("Ensurdecer"));
    deafenAction_->setObjectName(QStringLiteral("trayDeafen"));
    deafenAction_->setCheckable(true);
    connect(deafenAction_, &QAction::toggled, this, [this](const bool deafened) {
        if (deafened == deafened_) return;
        deafened_ = deafened;
        updateTooltip();
        emit deafenToggled(deafened);
    });

    menu_->addSeparator();

    closeToTrayAction_ = menu_->addAction(QStringLiteral("Fechar para a bandeja"));
    closeToTrayAction_->setObjectName(QStringLiteral("trayCloseToTray"));
    closeToTrayAction_->setCheckable(true);
    closeToTrayAction_->setChecked(true);
    connect(closeToTrayAction_, &QAction::toggled, this, [this](const bool enabled) {
        emit closeToTrayToggled(enabled);
    });

    quitAction_ = menu_->addAction(QStringLiteral("Sair do VibeZ"));
    quitAction_->setObjectName(QStringLiteral("trayQuit"));
    connect(quitAction_, &QAction::triggered, this, &TrayController::quitRequested);

    tray_ = new QSystemTrayIcon(this);
    tray_->setObjectName(QStringLiteral("vibezTray"));
    tray_->setContextMenu(menu_);
    tray_->setIcon(QIcon(icons::appIcon(64)));
    updateTooltip();
    connect(tray_, &QSystemTrayIcon::activated, this,
            [this](const QSystemTrayIcon::ActivationReason reason) {
                // Windows reports a single left click as Trigger; DoubleClick is
                // kept for shells that only send the second event.
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
                    emit openRequested();
                }
            });
}

TrayController::~TrayController() {
    if (tray_) tray_->hide();
    // The context menu is not owned by the tray icon, only referenced by it.
    delete menu_;
}

bool TrayController::isAvailable() const {
    return tray_ != nullptr;
}

void TrayController::show() {
    if (tray_) tray_->show();
}

void TrayController::hide() {
    if (tray_) tray_->hide();
}

void TrayController::setMuted(const bool muted) {
    muted_ = muted;
    if (muteAction_) {
        const QSignalBlocker blocker(muteAction_);
        muteAction_->setChecked(muted);
    }
    refreshIcon();
    updateTooltip();
}

void TrayController::refreshIcon() {
    if (tray_) tray_->setIcon(QIcon(icons::appIcon(64, muted_)));
}

void TrayController::setDeafened(const bool deafened) {
    deafened_ = deafened;
    if (deafenAction_) {
        const QSignalBlocker blocker(deafenAction_);
        deafenAction_->setChecked(deafened);
    }
    updateTooltip();
}

void TrayController::setIdentity(const QString& nickname, const bool connected) {
    nickname_ = nickname;
    connected_ = connected;
    updateTooltip();
}

void TrayController::setCloseToTray(const bool enabled) {
    if (!closeToTrayAction_) return;
    const QSignalBlocker blocker(closeToTrayAction_);
    closeToTrayAction_->setChecked(enabled);
}

void TrayController::notify(const QString& title, const QString& body) {
    if (!tray_ || !tray_->isVisible()) return;
    tray_->showMessage(title, body, QIcon(icons::appIcon(64)), 5000);
}

void TrayController::updateTooltip() {
    if (!tray_) return;
    QString text = QStringLiteral("VibeZ");
    if (connected_) {
        text += nickname_.isEmpty() ? QStringLiteral(" — conectado")
                                    : QStringLiteral(" — conectado como %1").arg(nickname_);
    } else {
        text += QStringLiteral(" — desconectado");
    }
    if (muted_) text += QStringLiteral("\nMicrofone mutado");
    if (deafened_) text += QStringLiteral("\nÁudio silenciado");
    tray_->setToolTip(text);
}

} // namespace vibez::ui
