#pragma once

#include <QColor>
#include <QString>

#include "client/ui/SettingsStore.hpp"

class QApplication;

namespace vibez::ui {

// Discord-inspired dark palette. Every colour used by the client comes from
// here so the shell, the member list and the settings sheet stay in sync.
namespace theme {

inline const QString kRail = QStringLiteral("#1e1f22");
inline const QString kSidebar = QStringLiteral("#2b2d31");
inline const QString kContent = QStringLiteral("#313338");
inline const QString kPanel = QStringLiteral("#232428");
inline const QString kDeep = QStringLiteral("#111214");
inline const QString kHover = QStringLiteral("#35373c");
inline const QString kActive = QStringLiteral("#404249");
inline const QString kInput = QStringLiteral("#383a40");
inline const QString kBorder = QStringLiteral("#26282d");
inline const QString kText = QStringLiteral("#f2f3f5");
inline const QString kMuted = QStringLiteral("#b5bac1");
inline const QString kMutedDim = QStringLiteral("#949ba4");
inline const QString kAccent = QStringLiteral("#5865f2");
inline const QString kAccentHover = QStringLiteral("#4752c4");
inline const QString kGreen = QStringLiteral("#23a55a");
inline const QString kRed = QStringLiteral("#f23f43");
inline const QString kYellow = QStringLiteral("#f0b232");

// Applies palette + stylesheet to the whole application.
void apply(QApplication& app, const AppearanceSettings& appearance = {});

// Single global sheet, so widgets built in code only need an object name.
[[nodiscard]] QString styleSheet(const AppearanceSettings& appearance = {});
[[nodiscard]] QColor accentColor();
[[nodiscard]] QColor accentSurfaceColor();
[[nodiscard]] QColor primaryTextColor();
[[nodiscard]] QColor mutedTextColor();
[[nodiscard]] QColor mutedDimColor();

// Deterministic colour for a participant avatar, based on the nickname.
[[nodiscard]] QColor avatarColor(const QString& name);

// "Miguel Santos" -> "MS", "Miguel" -> "MI", "" -> "?".
[[nodiscard]] QString initials(const QString& name);

} // namespace theme
} // namespace vibez::ui
