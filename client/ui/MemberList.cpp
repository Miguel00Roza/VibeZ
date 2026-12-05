#include "client/ui/MemberList.hpp"

#include "client/ui/Icons.hpp"
#include "client/ui/Theme.hpp"

#include <QAction>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QSignalBlocker>
#include <QSlider>
#include <QStringList>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <algorithm>
#include <functional>

namespace vibez::ui {
namespace {

constexpr float kSpeakingThreshold = 0.045F;

QString StatusText(const MemberView& member) {
    QStringList parts;
    if (!member.channel.isEmpty()) parts << member.channel;
    if (member.sharing) parts << QStringLiteral("Compartilhando");
    if (member.muted) parts << QStringLiteral("Mudo");
    if (member.isSelf) parts << QStringLiteral("você");
    if (parts.size() <= 1) parts << QStringLiteral("Conectado");
    return parts.join(QStringLiteral(" · "));
}

// A labelled slider row used inside the right-click menu.
QWidget* SliderRow(const QString& title, const int maximum, const int value, const bool enabled,
                   const std::function<void(int)>& onChanged, QLabel** valueLabel) {
    auto* container = new QWidget;
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(6, 4, 6, 4);
    layout->setSpacing(4);

    auto* header = new QHBoxLayout;
    auto* label = new QLabel(title);
    label->setStyleSheet(QStringLiteral("color: %1; font-size: 12px;")
                             .arg(theme::mutedTextColor().name()));
    auto* readout = new QLabel(QStringLiteral("%1%").arg(value));
    readout->setStyleSheet(QStringLiteral("color: %1; font-size: 12px; font-weight: 600;")
                               .arg(theme::primaryTextColor().name()));
    header->addWidget(label, 1);
    header->addWidget(readout);
    layout->addLayout(header);

    auto* slider = new QSlider(Qt::Horizontal);
    slider->setRange(0, maximum);
    slider->setValue(value);
    slider->setEnabled(enabled);
    layout->addWidget(slider);

    QObject::connect(slider, &QSlider::valueChanged, readout, [readout](const int percent) {
        readout->setText(QStringLiteral("%1%").arg(percent));
    });
    QObject::connect(slider, &QSlider::valueChanged, container, [onChanged](const int percent) { onChanged(percent); });
    if (valueLabel) *valueLabel = readout;
    return container;
}

} // namespace

class MemberList::Row : public QWidget {
public:
    explicit Row(const MemberView& member) : member_(member) {
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(8, 5, 8, 5);
        layout->setSpacing(10);

        avatar_ = new QLabel;
        avatar_->setFixedSize(32, 32);
        avatar_->setPixmap(icons::avatar(member.name, 32, member.level > kSpeakingThreshold));
        layout->addWidget(avatar_, 0, Qt::AlignVCenter);

        auto* textColumn = new QVBoxLayout;
        textColumn->setContentsMargins(0, 0, 0, 0);
        textColumn->setSpacing(1);

        auto* nameRow = new QHBoxLayout;
        nameRow->setContentsMargins(0, 0, 0, 0);
        nameRow->setSpacing(5);
        name_ = new QLabel(member.isSelf ? member.name + QStringLiteral(" (você)") : member.name);
        name_->setObjectName(QStringLiteral("memberName"));
        nameRow->addWidget(name_);

        if (member.muted) {
            auto* mutedIcon = new QLabel;
            mutedIcon->setPixmap(icons::pixmap(icons::Glyph::MicOff, QColor(theme::kRed), 13));
            mutedIcon->setToolTip(QStringLiteral("Microfone desligado"));
            nameRow->addWidget(mutedIcon);
        }
        if (member.sharing) {
            auto* shareIcon = new QLabel;
            shareIcon->setPixmap(icons::pixmap(icons::Glyph::Monitor, QColor(theme::kGreen), 13));
            shareIcon->setToolTip(QStringLiteral("Compartilhando a tela"));
            nameRow->addWidget(shareIcon);
            if (!member.isSelf) {
                auto* live = new QLabel(QStringLiteral("AO VIVO"));
                live->setObjectName(QStringLiteral("liveBadge"));
                live->setToolTip(QStringLiteral("Clique para assistir à transmissão"));
                nameRow->addWidget(live);
            }
        }
        if (member.quality != 0) {
            static const QColor kQualityColors[] = {QColor(theme::kMutedDim), QColor(theme::kGreen),
                                                    QColor(theme::kYellow), QColor(theme::kRed)};
            auto* qualityDot = new QLabel;
            const int index = std::clamp(member.quality, 1, 3);
            qualityDot->setFixedSize(8, 8);
            qualityDot->setStyleSheet(QStringLiteral("background:%1; border-radius:4px;")
                                          .arg(kQualityColors[index].name()));
            qualityDot->setToolTip(member.qualityText.isEmpty()
                                       ? QStringLiteral("Qualidade da conexão")
                                       : member.qualityText);
            nameRow->addWidget(qualityDot);
        }
        nameRow->addStretch(1);
        textColumn->addLayout(nameRow);

        status_ = new QLabel(StatusText(member));
        status_->setObjectName(QStringLiteral("memberStatus"));
        textColumn->addWidget(status_);

        layout->addLayout(textColumn, 1);
        setFixedHeight(46);
        if (member.sharing && !member.isSelf) {
            setCursor(Qt::PointingHandCursor);
            setToolTip(QStringLiteral("Clique para assistir à transmissão de %1").arg(member.name));
        }
    }

    void setLevel(const float level) {
        const bool speaking = level > kSpeakingThreshold;
        if (speaking == speaking_) return;
        speaking_ = speaking;
        avatar_->setPixmap(icons::avatar(member_.name, 32, speaking));
    }

    [[nodiscard]] const MemberView& member() const { return member_; }

private:
    MemberView member_;
    QLabel* avatar_{};
    QLabel* name_{};
    QLabel* status_{};
    bool speaking_{};
};

MemberList::MemberList(QWidget* parent) : QListWidget(parent) {
    setObjectName(QStringLiteral("memberList"));
    setFrameShape(QFrame::NoFrame);
    setContextMenuPolicy(Qt::CustomContextMenu);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFocusPolicy(Qt::NoFocus);
    setSpacing(0);
    connect(this, &QListWidget::customContextMenuRequested, this, &MemberList::showContextMenu);
    // Clicking a live participant opens their stream; the banner and the context
    // menu offer the same action. Non-sharers only select the row as before.
    connect(this, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const quint32 userId = item->data(Qt::UserRole).toUInt();
        const auto found = std::find_if(members_.begin(), members_.end(),
                                        [userId](const MemberView& member) { return member.id == userId; });
        if (found != members_.end() && found->sharing && !found->isSelf) emit watchRequested(userId);
    });
}

void MemberList::setMembers(const std::vector<MemberView>& members) {
    const quint32 selected = selectedUserId();
    clear();
    rows_.clear();
    members_ = members;

    for (const auto& member : members) {
        auto* row = new Row(member);
        auto* item = new QListWidgetItem;
        item->setData(Qt::UserRole, member.id);
        item->setSizeHint(QSize(0, 46));
        addItem(item);
        setItemWidget(item, row);
        rows_.insert(member.id, row);
        if (selected != 0 && selected == member.id) setCurrentItem(item);
    }
}

void MemberList::setLevels(const QHash<quint32, float>& levels) {
    for (auto it = levels.constBegin(); it != levels.constEnd(); ++it) {
        const auto row = rows_.constFind(it.key());
        if (row != rows_.constEnd()) (*row)->setLevel(it.value());
    }
}

quint32 MemberList::selectedUserId() const {
    const auto* item = currentItem();
    return item ? item->data(Qt::UserRole).toUInt() : 0U;
}

void MemberList::showContextMenu(const QPoint& position) {
    auto* item = itemAt(position);
    if (!item) return;
    const quint32 userId = item->data(Qt::UserRole).toUInt();
    const auto found = std::find_if(members_.begin(), members_.end(),
                                    [userId](const MemberView& member) { return member.id == userId; });
    if (found == members_.end()) return;

    // Select the row first so "Pedir keyframe" in the header targets it too.
    setCurrentItem(item);

    const MemberView member = *found;
    QMenu menu(this);

    auto* header = new QWidgetAction(&menu);
    auto* headerLabel = new QLabel(member.isSelf ? member.name + QStringLiteral(" (você)") : member.name);
    headerLabel->setStyleSheet(QStringLiteral("padding: 6px 10px 2px 10px; font-weight: 600;"));
    header->setDefaultWidget(headerLabel);
    menu.addAction(header);
    menu.addSeparator();

    auto* voice = new QWidgetAction(&menu);
    voice->setDefaultWidget(SliderRow(QStringLiteral("Volume de voz"), 100, member.volume, true,
                                      [this, userId](const int percent) { emit voiceVolumeChanged(userId, percent); },
                                      nullptr));
    menu.addAction(voice);

    auto* screen = new QWidgetAction(&menu);
    screen->setDefaultWidget(SliderRow(QStringLiteral("Volume da tela"), 150, member.screenVolume,
                                       member.screenEnabled && !member.isSelf,
                                       [this, userId](const int percent) { emit screenVolumeChanged(userId, percent); },
                                       nullptr));
    menu.addAction(screen);

    menu.addSeparator();
    auto* muteForMe = menu.addAction(QStringLiteral("Silenciar para mim"));
    muteForMe->setCheckable(true);
    muteForMe->setChecked(member.mutedForMe);
    connect(muteForMe, &QAction::toggled, this, [this, userId](const bool muted) {
        emit mutedForMeToggled(userId, muted);
    });

    if (!member.isSelf) {
        if (member.sharing) {
            auto* watch = menu.addAction(QStringLiteral("Assistir transmissão"));
            connect(watch, &QAction::triggered, this, [this, userId] { emit watchRequested(userId); });
        }
        auto* keyframe = menu.addAction(QStringLiteral("Pedir keyframe"));
        connect(keyframe, &QAction::triggered, this, [this, userId] { emit keyframeRequested(userId); });
    }

    menu.exec(mapToGlobal(position));
}

} // namespace vibez::ui
