#pragma once

#include <QHash>
#include <QListWidget>
#include <QString>

#include <vector>

namespace vibez::ui {

// Everything the member list needs to draw one participant. Formatting lives in
// MainWindow so this widget stays a pure view.
struct MemberView {
    quint32 id{};
    QString name;
    QString channel;
    bool isSelf{};
    bool muted{};
    bool sharing{};
    bool screenEnabled{};
    bool mutedForMe{};
    int volume{100};
    int screenVolume{100};
    float level{};
    // 0 = no data yet, 1 = good, 2 = fair, 3 = poor. Derived from ping/loss in
    // MainWindow and rendered as a small coloured dot with a tooltip.
    int quality{};
    QString qualityText;
};

// Discord-style participant list: round avatar with initials, a green ring while
// the person talks, and per-user audio controls behind the right-click menu.
class MemberList : public QListWidget {
    Q_OBJECT

public:
    explicit MemberList(QWidget* parent = nullptr);

    void setMembers(const std::vector<MemberView>& members);
    void setLevels(const QHash<quint32, float>& levels);
    [[nodiscard]] quint32 selectedUserId() const;

signals:
    void voiceVolumeChanged(quint32 id, int percent);
    void screenVolumeChanged(quint32 id, int percent);
    void mutedForMeToggled(quint32 id, bool muted);
    void keyframeRequested(quint32 id);
    // The user asked to watch a participant's screen. Emitted on double-click
    // and from the participant menu; MainWindow owns the actual viewer.
    void watchRequested(quint32 id);

private:
    class Row;

    void showContextMenu(const QPoint& position);

    QHash<quint32, Row*> rows_;
    std::vector<MemberView> members_;
};

} // namespace vibez::ui
