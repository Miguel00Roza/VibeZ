#include "client/ui/ChatRender.hpp"
#include "client/ui/Theme.hpp"

namespace vibez::ui {
namespace {

QString EscapeAndHighlight(const QString& text, const QString& nickname) {
    QString escaped = text.toHtmlEscaped();
    if (nickname.isEmpty()) return escaped;

    // The term is searched inside the *escaped* text, so entities are never
    // split and the replacement can be inserted by index safely.
    const QString term = (QLatin1Char('@') + nickname).toHtmlEscaped();
    int index = escaped.indexOf(term, 0, Qt::CaseInsensitive);
    while (index >= 0) {
        const QString hit = escaped.mid(index, term.size());
        const QColor accent = theme::accentColor();
        const QString replacement = QStringLiteral(
            "<span style=\"color:%1;background:%2;border-radius:3px;padding:0 3px;\">%3</span>")
            .arg(accent.lightness() < 145 ? QStringLiteral("#ffffff") : QStringLiteral("#202127"),
                 accent.name(), hit);
        escaped.replace(index, term.size(), replacement);
        index = escaped.indexOf(term, index + replacement.size(), Qt::CaseInsensitive);
    }
    return escaped;
}

} // namespace

bool Mentions(const QString& text, const QString& nickname) {
    if (nickname.isEmpty() || text.isEmpty()) return false;
    return text.contains(QLatin1Char('@') + nickname, Qt::CaseInsensitive);
}

bool ShouldGroup(const ChatEntry& previous, const ChatEntry& next) {
    if (previous.author != next.author || previous.self != next.self) return false;
    if (!previous.timestamp.isValid() || !next.timestamp.isValid()) return false;
    return previous.timestamp.secsTo(next.timestamp) <= kGroupingSeconds;
}

QString ChatMessageHtml(const ChatEntry& entry, const QString& authorColor, const QString& nickname,
                        const bool grouped) {
    const QString when = entry.timestamp.isValid()
                             ? entry.timestamp.toLocalTime().toString(QStringLiteral("HH:mm"))
                             : QStringLiteral("--:--");
    const QString author = entry.self ? entry.author + QStringLiteral(" (você)") : entry.author;
    const QString text = EscapeAndHighlight(entry.text, nickname);
    const bool mention = !entry.self && Mentions(entry.text, nickname);

    // A mention paints the whole row; grouping only affects the header.
    const QString rowStyle =
        mention ? QStringLiteral("margin:0 0 8px 0;background-color:%1;"
                                 "border-left:3px solid %2;padding:3px 6px;")
                                 .arg(theme::accentSurfaceColor().name(), theme::accentColor().name())
                : QStringLiteral("margin:0 0 8px 0;");

    if (grouped) {
        return QStringLiteral("<div style=\"%1\"><div style=\"color:%2;\">%3</div></div>")
            .arg(rowStyle, theme::primaryTextColor().name(), text);
    }
    return QStringLiteral(
               "<div style=\"%1\">"
               "<div style=\"font-size:11px;color:%5;\">%2&nbsp;"
               "<span style=\"color:%3;font-weight:600;\">%4</span></div>"
               "<div style=\"color:%6;\">%7</div>"
               "</div>")
        .arg(rowStyle, when, authorColor, author.toHtmlEscaped(), theme::mutedDimColor().name(),
             theme::primaryTextColor().name(), text);
}

} // namespace vibez::ui
