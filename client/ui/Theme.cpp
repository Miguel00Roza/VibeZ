#include "client/ui/Theme.hpp"

#include <QApplication>
#include <QHash>
#include <QFont>
#include <QFontDatabase>
#include <QPalette>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <array>

namespace vibez::ui::theme {
namespace {

const std::array<QString, 8>& avatarPalette() {
    static const std::array<QString, 8> palette{
        QStringLiteral("#5865f2"), QStringLiteral("#3ba55d"),
        QStringLiteral("#faa81a"), QStringLiteral("#ed4245"),
        QStringLiteral("#eb459e"), QStringLiteral("#9b59b6"),
        QStringLiteral("#00a8fc"), QStringLiteral("#f47fff"),
    };
    return palette;
}

struct ThemeColors {
    QString rail, sidebar, content, panel, deep, hover, active, input, border;
    QString text, muted, mutedDim, green, red, yellow;
};

ThemeColors colorsFor(const QString& preset) {
    if (preset == QLatin1String("oled")) {
        return {"#000000", "#080809", "#111214", "#050506", "#000000", "#1b1b1e", "#28282d",
                "#17171a", "#202024", "#f2f3f5", "#b5bac1", "#949ba4", "#23a55a", "#f23f43", "#f0b232"};
    }
    if (preset == QLatin1String("aubergine")) {
        return {"#17131b", "#241d29", "#302735", "#201a25", "#120f15", "#3a3040", "#483c4f",
                "#382f3e", "#29232e", "#f5eff8", "#c6b9ce", "#a596ae", "#55b879", "#f06470", "#edbd62"};
    }
    if (preset == QLatin1String("light")) {
        return {"#e4e6eb", "#f1f2f5", "#ffffff", "#f7f8fa", "#ffffff", "#e8eaf0", "#dfe3eb",
                "#ffffff", "#d5d8df", "#202127", "#4b4f58", "#6b7280", "#168447", "#d9363e", "#9c6900"};
    }
    return {"#1e1f22", "#2b2d31", "#313338", "#232428", "#111214", "#35373c", "#404249", "#383a40",
            "#26282d", "#f2f3f5", "#b5bac1", "#949ba4", "#23a55a", "#f23f43", "#f0b232"};
}

QColor currentAccent(QStringLiteral("#5865f2"));
ThemeColors currentColors = colorsFor(QStringLiteral("dark"));

QString accentHover(const QColor& accent) {
    return accent.darker(118).name();
}

QString scaledStyleSheet(QString sheet, const int scalePercent) {
    const QRegularExpression expression(QStringLiteral("font-size: ([0-9]+)px;"));
    auto matches = expression.globalMatch(sheet);
    QList<QPair<int, QString>> replacements;
    while (matches.hasNext()) {
        const auto match = matches.next();
        const int size = (match.captured(1).toInt() * scalePercent + 50) / 100;
        replacements.append({match.capturedStart(), QStringLiteral("font-size: %1px;").arg(size)});
    }
    for (auto it = replacements.crbegin(); it != replacements.crend(); ++it) {
        const auto match = expression.match(sheet, it->first);
        if (match.hasMatch()) sheet.replace(match.capturedStart(), match.capturedLength(), it->second);
    }
    return sheet;
}

} // namespace

QColor avatarColor(const QString& name) {
    // A stable FNV-1a hash keeps each participant on the same colour between
    // runs, which makes them recognisable while talking.
    quint32 hash = 2166136261U;
    for (const QChar character : name) {
        hash ^= static_cast<quint32>(character.unicode());
        hash *= 16777619U;
    }
    const auto& palette = avatarPalette();
    return QColor(palette[hash % palette.size()]);
}

QString initials(const QString& name) {
    const QStringList words = name.split(QRegularExpression(QStringLiteral("[\\s_\\-.]+")), Qt::SkipEmptyParts);
    if (words.isEmpty()) return QStringLiteral("?");
    if (words.size() == 1) {
        const QString word = words.front();
        return word.left(2).toUpper();
    }
    QString text;
    text += words.front().left(1);
    text += words.at(1).left(1);
    return text.toUpper();
}

void apply(QApplication& app, const AppearanceSettings& appearance) {
    QString family = QStringLiteral("Segoe UI");
    const QStringList families = QFontDatabase::families();
    for (const QString& candidate : {QStringLiteral("Segoe UI Variable Text"), QStringLiteral("Segoe UI")}) {
        if (families.contains(candidate)) {
            family = candidate;
            break;
        }
    }
    QFont font(family);
    font.setPointSizeF(10.0 * std::clamp(appearance.scalePercent, 90, 120) / 100.0);
    font.setStyleStrategy(QFont::PreferAntialias);
    app.setFont(font);

    QPalette palette;
    const ThemeColors colors = colorsFor(appearance.theme);
    currentColors = colors;
    currentAccent = QColor(appearance.accentColor);
    if (!currentAccent.isValid()) currentAccent = QColor(kAccent);
    palette.setColor(QPalette::Window, QColor(colors.content));
    palette.setColor(QPalette::WindowText, QColor(colors.text));
    palette.setColor(QPalette::Base, QColor(colors.deep));
    palette.setColor(QPalette::AlternateBase, QColor(colors.panel));
    palette.setColor(QPalette::ToolTipBase, QColor(colors.deep));
    palette.setColor(QPalette::ToolTipText, QColor(colors.text));
    palette.setColor(QPalette::Text, QColor(colors.text));
    palette.setColor(QPalette::Button, QColor(colors.input));
    palette.setColor(QPalette::ButtonText, QColor(colors.text));
    palette.setColor(QPalette::BrightText, QColor(colors.red));
    palette.setColor(QPalette::Link, currentAccent);
    palette.setColor(QPalette::Highlight, currentAccent);
    palette.setColor(QPalette::HighlightedText,
                     currentAccent.lightness() < 145 ? QColor(QStringLiteral("#ffffff"))
                                                     : QColor(QStringLiteral("#202127")));
    palette.setColor(QPalette::PlaceholderText, QColor(colors.mutedDim));
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor(colors.mutedDim));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(colors.mutedDim));
    palette.setColor(QPalette::Disabled, QPalette::WindowText, QColor(colors.mutedDim));
    app.setPalette(palette);
    app.setStyleSheet(styleSheet(appearance));
}

QColor accentColor() { return currentAccent; }
QColor accentSurfaceColor() {
    return QColor(currentColors.content).lightness() < 128 ? currentAccent.darker(180) : currentAccent.lighter(180);
}
QColor primaryTextColor() { return QColor(currentColors.text); }
QColor mutedTextColor() { return QColor(currentColors.muted); }
QColor mutedDimColor() { return QColor(currentColors.mutedDim); }

QString styleSheet(const AppearanceSettings& appearance) {
    QString sheet = QStringLiteral(R"(
        QWidget {
            font-family: "Segoe UI Variable Text", "Segoe UI", sans-serif;
            font-size: 14px;
            color: #f2f3f5;
        }
        QMainWindow { background: #313338; }
        QWidget#shell { background: #313338; }
        QWidget#rail { background: #1e1f22; }
        QWidget#sidebar { background: #2b2d31; }
        QWidget#panels { background: #232428; }
        QWidget#content { background: #313338; }
        QWidget#stage { background: #1e1f22; }
        QWidget#headerBar { background: #313338; border-bottom: 1px solid #26282d; }
        QWidget#stageBar { background: #232428; border-top: 1px solid #26282d; }
        QWidget#shareBanner {
            background: #2b2d31; border-bottom: 1px solid #26282d;
        }
        QWidget#streamViewer { background: #1e1f22; }
        QWidget#viewerBar { background: #232428; border-bottom: 1px solid #1a1b1e; }
        QWidget#viewerFooter { background: #232428; border-top: 1px solid #1a1b1e; }
        QLabel#viewerTitle { font-size: 14px; font-weight: 600; }
        QLabel#liveBadge {
            background: #da373c; color: #ffffff; font-size: 10px; font-weight: 700;
            letter-spacing: 1px; border-radius: 3px; padding: 2px 6px;
        }
        QComboBox#sharerCombo { padding: 4px 8px; }
        QLabel#reconnectBanner {
            background: #3d3115; color: #f0b232;
            border-bottom: 1px solid #26282d;
            font-size: 12px; font-weight: 600;
        }
        QWidget#chatPanel { background: #313338; }
        QWidget#composer { background: #313338; }
        QWidget#voicePanel {
            background: #232428; border-top: 1px solid #1a1b1e;
        }
        QWidget#userPanel {
            background: #232428; border-top: 1px solid #1a1b1e;
        }
        QWidget#settingsNav { background: #2b2d31; }
        QWidget#settingsFooter { background: #2b2d31; border-top: 1px solid #1a1b1e; }
        QStackedWidget#settingsStack { background: #313338; }
        QDialog { background: #313338; }

        QLabel#appTitle { font-size: 28px; font-weight: 700; color: #f2f3f5; }
        QLabel#appSubtitle { font-size: 13px; color: #b5bac1; }
        QLabel#sectionTitle {
            color: #949ba4; font-size: 11px; font-weight: 700; letter-spacing: 1px;
        }
        QLabel#hint, QLabel#testStatus { color: #949ba4; font-size: 12px; }
        QLabel#channelTitle { font-size: 15px; font-weight: 600; }
        QLabel#settingsTitle { font-size: 20px; font-weight: 700; color: #f2f3f5; }
        QLabel#serverName { font-size: 15px; font-weight: 600; }
        QLabel#userName { font-size: 14px; font-weight: 600; }
        QLabel#userTag { font-size: 11px; color: #949ba4; }
        QLabel#memberName { font-size: 14px; font-weight: 500; }
        QLabel#memberStatus { font-size: 11px; color: #949ba4; }
        QLabel#statusPill {
            color: #b5bac1; font-size: 12px; background: #2b2d31;
            border-radius: 9px; padding: 3px 10px;
        }
        QLabel#statusPill[state="ok"] { color: #23a55a; }
        QLabel#statusPill[state="warn"] { color: #f0b232; }
        QLabel#statusPill[state="bad"] { color: #f23f43; }

        QWidget#card {
            background: #1e1f22;
            border: 1px solid #26282d;
            border-radius: 8px;
        }
        QWidget#railSeparator { background: #35373c; }
        QWidget#badge {
            background: #5865f2; border-radius: 10px;
            color: #ffffff; font-size: 11px; font-weight: 700;
        }
        QLabel#badgeText { color: #ffffff; font-size: 11px; font-weight: 700; }

        QLineEdit, QSpinBox, QComboBox {
            background: #1e1f22;
            border: 1px solid transparent;
            border-radius: 3px;
            padding: 8px 10px;
            selection-background-color: #5865f2;
        }
        QLineEdit:hover, QSpinBox:hover, QComboBox:hover { border-color: #111214; }
        QLineEdit:focus, QSpinBox:focus, QComboBox:focus { border-color: #5865f2; }
        QLineEdit#composerInput {
            background: #383a40; border: 0; border-radius: 8px; padding: 11px 14px;
        }
        QPlainTextEdit#composerInput {
            background: #383a40; border: 0; border-radius: 8px;
            padding: 8px 12px; font-size: 14px;
        }
        QComboBox::drop-down { border: 0; width: 22px; }
        QComboBox QAbstractItemView {
            background: #111214; border: 0; selection-background-color: #5865f2;
            padding: 4px;
        }

        QPushButton {
            background: #4e5058;
            border: 0;
            border-radius: 3px;
            padding: 7px 14px;
            font-weight: 500;
        }
        QPushButton:hover { background: #6d6f78; }
        QPushButton:pressed { background: #3f4147; }
        QPushButton:disabled { background: #3f4147; color: #6b6f76; }
        QPushButton:checked { background: #5865f2; color: #ffffff; }

        QPushButton#primaryButton {
            background: #5865f2; font-weight: 600; padding: 10px 18px;
            min-height: 20px;
        }
        QPushButton#primaryButton:hover { background: #4752c4; }
        QPushButton#primaryButton:disabled { background: #3f4147; color: #6b6f76; }

        QPushButton#ghostButton {
            background: transparent; color: #b5bac1; padding: 6px 10px;
        }
        QPushButton#ghostButton:hover { background: #393c41; color: #f2f3f5; }
        QPushButton#ghostButton:checked { background: #404249; color: #f2f3f5; }
        QPushButton#ghostButton[unread="true"] {
            background: #5865f2; color: #ffffff; font-weight: 700;
        }

        QPushButton#iconButton {
            background: transparent; padding: 6px; border-radius: 4px;
        }
        QPushButton#iconButton:hover { background: #393c41; }
        QPushButton#iconButton:checked { background: #393c41; }

        QPushButton#dangerButton {
            background: #da373c; color: #ffffff; font-weight: 600;
        }
        QPushButton#dangerButton:hover { background: #a12828; }

        QPushButton#railButton {
            background: #313338; border-radius: 24px; font-size: 15px; font-weight: 700;
        }
        QPushButton#railButton:hover { background: #5865f2; border-radius: 18px; }
        QPushButton#railAddButton {
            background: #313338; border-radius: 24px; color: #23a55a;
            font-size: 22px; font-weight: 600;
        }
        QPushButton#railAddButton:hover { background: #23a55a; color: #ffffff; }

        QPushButton#userPanelButton { background: transparent; padding: 5px; border-radius: 4px; }
        QPushButton#userPanelButton:hover { background: #393c41; }
        QPushButton#userPanelButton:checked { background: #da373c; }
        QPushButton#userPanelButton[voice="true"]:checked { background: #404249; }

        QListWidget, QTableWidget {
            background: transparent; border: 0; outline: 0;
        }
        QListWidget#channelList::item {
            border-radius: 4px; padding: 6px 8px; margin: 1px 8px; color: #949ba4;
        }
        QListWidget#channelList::item:hover { background: #35373c; color: #dbdee1; }
        QListWidget#channelList::item:selected { background: #404249; color: #ffffff; }
        QListWidget#memberList { background: transparent; border: 0; }
        QListWidget#memberList::item { border: 0; margin: 1px 8px; border-radius: 4px; }
        QListWidget#memberList::item:hover { background: #35373c; }
        QListWidget#memberList::item:selected { background: #404249; }
        QListWidget#settingsSections {
            background: #2b2d31; border: 0; outline: 0;
        }
        QListWidget#settingsSections::item {
            padding: 8px 12px; margin: 1px 8px; border-radius: 4px; color: #b5bac1;
        }
        QListWidget#settingsSections::item:hover { background: #35373c; color: #dbdee1; }
        QListWidget#settingsSections::item:selected { background: #404249; color: #ffffff; }

        QPlainTextEdit {
            background: transparent; border: 0; padding: 4px 0;
            selection-background-color: #5865f2;
        }
        QPlainTextEdit#logView {
            font-family: "Cascadia Mono", "Consolas", monospace;
            font-size: 12px; color: #949ba4;
        }
        QPlainTextEdit#chatView { font-size: 14px; }
        QPlainTextEdit#chatView:focus, QPlainTextEdit#logView:focus { border: 0; }
        QLabel#typingIndicator {
            color: #b5bac1; font-size: 11px; padding: 0 16px 2px 16px;
        }

        QHeaderView::section {
            background: #2b2d31; color: #949ba4; border: 0;
            border-bottom: 1px solid #26282d; padding: 6px; font-weight: 600;
        }

        QProgressBar { background: #1e1f22; border: 0; border-radius: 3px; }
        QProgressBar::chunk { background: #23a55a; border-radius: 3px; }
        QProgressBar[clipping="true"]::chunk { background: #f23f43; }

        QSlider::groove:horizontal { height: 8px; background: #4e5058; border-radius: 4px; }
        QSlider::sub-page:horizontal { background: #5865f2; border-radius: 4px; }
        QSlider::handle:horizontal {
            background: #f2f3f5; width: 16px; height: 16px;
            margin: -4px 0; border-radius: 8px;
        }
        QSlider::handle:horizontal:hover { background: #ffffff; }
        QSlider::sub-page:horizontal:disabled { background: #4e5058; }
        QSlider::handle:horizontal:disabled { background: #80848e; }

        QCheckBox { spacing: 8px; color: #dbdee1; }
        QCheckBox::indicator {
            width: 18px; height: 18px; border: 2px solid #80848e; border-radius: 4px;
            background: transparent;
        }
        QCheckBox::indicator:hover { border-color: #b5bac1; }
        QCheckBox::indicator:checked { background: #5865f2; border-color: #5865f2; }

        QGroupBox {
            border: 1px solid #26282d; border-radius: 8px; margin-top: 14px;
            padding: 12px 12px 8px 12px; font-weight: 600; color: #f2f3f5;
        }
        QGroupBox::title {
            subcontrol-origin: margin; left: 12px; padding: 0 4px; color: #b5bac1;
            font-size: 11px; font-weight: 700; letter-spacing: 1px;
        }

        QMenu { background: #111214; border: 0; border-radius: 6px; padding: 6px; }
        QMenu::item { padding: 7px 26px 7px 12px; border-radius: 4px; color: #dbdee1; }
        QMenu::item:selected { background: #5865f2; color: #ffffff; }
        QMenu::item:disabled { color: #6b6f76; }
        QMenu::separator { height: 1px; background: #2b2d31; margin: 6px 8px; }

        QSplitter::handle { background: transparent; width: 1px; }

        QScrollBar:vertical { background: transparent; width: 8px; margin: 2px; }
        QScrollBar::handle:vertical {
            background: #1a1b1e; border-radius: 4px; min-height: 24px;
        }
        QScrollBar::handle:vertical:hover { background: #111214; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
        QScrollBar:horizontal { background: transparent; height: 8px; margin: 2px; }
        QScrollBar::handle:horizontal {
            background: #1a1b1e; border-radius: 4px; min-width: 24px;
        }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }

        QToolTip {
            background: #111214; color: #f2f3f5; border: 0; border-radius: 4px;
            padding: 6px 8px;
        }
    )");
    const ThemeColors colors = colorsFor(appearance.theme);
    QColor accent(appearance.accentColor);
    if (!accent.isValid()) accent = QColor(kAccent);
    const bool defaultDark = appearance.theme == QLatin1String("dark");
    const QHash<QString, QString> replacements{
        {"#1e1f22", colors.rail}, {"#2b2d31", colors.sidebar}, {"#313338", colors.content},
        {"#232428", colors.panel}, {"#111214", colors.deep}, {"#35373c", colors.hover},
        {"#404249", colors.active}, {"#383a40", colors.input}, {"#26282d", colors.border},
        {"#f2f3f5", colors.text}, {"#dbdee1", colors.text},
        {"#b5bac1", colors.muted}, {"#949ba4", colors.mutedDim},
        {"#5865f2", accent.name()}, {"#4752c4", accentHover(accent)},
        {"#23a55a", colors.green}, {"#f23f43", colors.red}, {"#f0b232", colors.yellow},
        {"#1a1b1e", defaultDark ? QStringLiteral("#1a1b1e") : colors.border},
        {"#4e5058", defaultDark ? QStringLiteral("#4e5058") : colors.active},
        {"#6d6f78", defaultDark ? QStringLiteral("#6d6f78") : colors.hover},
        {"#3f4147", defaultDark ? QStringLiteral("#3f4147") : colors.active},
        {"#393c41", defaultDark ? QStringLiteral("#393c41") : colors.hover},
        {"#da373c", colors.red}, {"#a12828", defaultDark ? QStringLiteral("#a12828") : colors.red},
        {"#5c5f66", defaultDark ? QStringLiteral("#5c5f66") : colors.mutedDim},
        {"#6b6f76", defaultDark ? QStringLiteral("#6b6f76") : colors.mutedDim},
        {"#80848e", defaultDark ? QStringLiteral("#80848e") : colors.mutedDim},
        {"#3c3f6b", accent.lighter(175).name()},
        {"#3d3115", defaultDark ? QStringLiteral("#3d3115") : QStringLiteral("#fff3cd")}
    };
    const QRegularExpression hex(QStringLiteral("#[0-9a-fA-F]{6}"));
    QString result;
    int offset = 0;
    auto matches = hex.globalMatch(sheet);
    while (matches.hasNext()) {
        const auto match = matches.next();
        result += sheet.mid(offset, match.capturedStart() - offset);
        result += replacements.value(match.captured(), match.captured());
        offset = match.capturedEnd();
    }
    result += sheet.mid(offset);
    const QString accentText = accent.lightness() < 145 ? QStringLiteral("#ffffff") : QStringLiteral("#202127");
    result += QStringLiteral(
        "\nQPushButton#primaryButton, QPushButton:checked { color: %1; }\n"
        "QPushButton#userPanelButton:checked { color: #ffffff; }\n"
        "QPushButton#userPanelButton[voice=\"true\"]:checked { color: %2; }\n"
        "QPushButton#railButton:hover { color: %1; }\n"
        "QWidget#badge, QLabel#badgeText { color: %1; }\n"
        "QListWidget::item:selected { color: %3; }\n")
                  .arg(accentText, colors.text, colors.text);
    return scaledStyleSheet(result, std::clamp(appearance.scalePercent, 90, 120));
}

} // namespace vibez::ui::theme
