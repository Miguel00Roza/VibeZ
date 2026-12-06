#include "client/ui/ShareDialog.hpp"

#include "client/ui/RegionSelector.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <climits>
#include <cmath>
#include <iterator>

namespace vibez::ui {
namespace {

struct SharePreset {
    const char* name;
    int fps;
    int quality;
    int width;
    int bitrate;
};

const SharePreset kPresets[] = {
    {"Automático (recomendado)", 30, 65, 1280, 8},
    {"Economia de dados", 10, 45, 640, 3},
    {"Equilibrado", 20, 60, 960, 6},
    {"Alta qualidade", 30, 75, 1280, 12},
    {"Fidelidade (LAN)", 60, 85, 1920, 20},
};
constexpr int kPresetCount = static_cast<int>(std::size(kPresets));
constexpr int kCustomPreset = kPresetCount;

void SelectData(QComboBox* combo, const int value) {
    if (combo == nullptr) return;
    const int index = combo->findData(value);
    if (index >= 0) {
        combo->setCurrentIndex(index);
        return;
    }
    int best = 0;
    int distance = INT_MAX;
    for (int candidate = 0; candidate < combo->count(); ++candidate) {
        const int diff = std::abs(combo->itemData(candidate).toInt() - value);
        if (diff < distance) {
            distance = diff;
            best = candidate;
        }
    }
    if (combo->count() > 0) combo->setCurrentIndex(best);
}

void ShowImage(QLabel* label, const QImage& image) {
    if (label == nullptr || image.isNull()) return;
    const QPixmap pixmap = QPixmap::fromImage(image).scaled(
        label->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
    label->setPixmap(pixmap);
}

QScreen* ScreenForMonitor(const int monitorIndex) {
    for (const auto& monitor : vibez::capture::ListMonitors()) {
        if (monitor.index != monitorIndex) continue;
        for (QScreen* screen : QGuiApplication::screens()) {
            if (screen != nullptr && screen->name() == monitor.deviceName) return screen;
        }
        break;
    }
    return QGuiApplication::primaryScreen();
}

} // namespace

ShareDialog::ShareDialog(const AppSettings& settings, const vibez::capture::Source& lastSource,
                         const bool h264Available, const bool serverSupportsH264, QWidget* parent)
    : QDialog(parent), h264Available_(h264Available), serverSupportsH264_(serverSupportsH264) {
    setWindowTitle(QStringLiteral("Compartilhar tela"));
    setModal(true);
    setMinimumWidth(860);

    buildUi(settings);
    populateSources(lastSource);

    SelectData(fps_, settings.video.fps);
    SelectData(quality_, settings.video.jpegQuality);
    SelectData(resolution_, settings.video.maxWidth);
    SelectData(bitrate_, settings.video.bitrateMbps);
    if (codec_->isEnabled()) {
        const int index = codec_->findData(settings.video.preferH264 ? 1 : 0);
        if (index >= 0) codec_->setCurrentIndex(index);
    }
    cursor_->setChecked(settings.video.captureCursor);
    systemAudio_->setChecked(settings.audio.shareSystemAudio);

    int presetIndex = kCustomPreset;
    for (int index = 0; index < kPresetCount; ++index) {
        if (kPresets[index].fps == fps_->currentData().toInt() &&
            kPresets[index].quality == quality_->currentData().toInt() &&
            kPresets[index].width == resolution_->currentData().toInt() &&
            kPresets[index].bitrate == bitrate_->currentData().toInt()) {
            presetIndex = index;
            break;
        }
    }
    const int presetComboIndex = presets_->findData(presetIndex);
    if (presetComboIndex >= 0) presets_->setCurrentIndex(presetComboIndex);

    connect(presets_, &QComboBox::currentIndexChanged, this, &ShareDialog::applyPreset);
    connect(sourceBox_, &QComboBox::currentIndexChanged, this, [this] { sourceChanged(); });
    connect(regionButton_, &QPushButton::clicked, this, &ShareDialog::chooseRegion);
    const auto markAdvanced = [this] {
        const int index = presets_->findData(kCustomPreset);
        if (index >= 0) {
            const QSignalBlocker blocker(presets_);
            presets_->setCurrentIndex(index);
        }
        refreshSummary();
    };
    for (QComboBox* combo : {fps_, quality_, resolution_, bitrate_}) {
        connect(combo, &QComboBox::currentIndexChanged, this, markAdvanced);
    }
    connect(codec_, &QComboBox::currentIndexChanged, this, [this] { refreshSummary(); });

    refreshSummary();
    sourceChanged();
}

ShareDialog::~ShareDialog() { releasePreview(); }

void ShareDialog::buildUi(const AppSettings& settings) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(24, 22, 24, 18);
    root->setSpacing(14);

    auto* title = new QLabel(QStringLiteral("Compartilhar tela"), this);
    QFont titleFont = title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() + 5.0);
    titleFont.setWeight(QFont::Bold);
    title->setFont(titleFont);
    auto* subtitle = new QLabel(
        QStringLiteral("Escolha o que transmitir, confira a prévia e ajuste a qualidade."), this);
    subtitle->setObjectName(QStringLiteral("hint"));
    root->addWidget(title);
    root->addWidget(subtitle);

    auto* body = new QHBoxLayout;
    body->setSpacing(20);

    auto* left = new QVBoxLayout;
    left->setSpacing(8);
    preview_ = new QLabel(this);
    preview_->setFixedSize(400, 225);
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setText(QStringLiteral("Iniciando prévia…"));
    preview_->setStyleSheet(QStringLiteral(
        "background:#0b0e14; border:1px solid #2a3140; border-radius:8px; color:#8a93a6;"));
    left->addWidget(preview_);
    summary_ = new QLabel(this);
    summary_->setObjectName(QStringLiteral("hint"));
    summary_->setWordWrap(true);
    left->addWidget(summary_);
    left->addStretch(1);

    auto* right = new QVBoxLayout;
    right->setSpacing(10);
    auto* form = new QFormLayout;
    form->setSpacing(8);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    presets_ = new QComboBox(this);
    presets_->setObjectName(QStringLiteral("sharePresets"));
    for (int index = 0; index < kPresetCount; ++index) {
        presets_->addItem(QString::fromUtf8(kPresets[index].name), index);
    }
    presets_->addItem(QStringLiteral("Personalizado"), kCustomPreset);
    form->addRow(QStringLiteral("Perfil:"), presets_);

    auto* sourceRow = new QWidget(this);
    auto* sourceLayout = new QHBoxLayout(sourceRow);
    sourceLayout->setContentsMargins(0, 0, 0, 0);
    sourceLayout->setSpacing(8);
    sourceBox_ = new QComboBox(sourceRow);
    sourceBox_->setObjectName(QStringLiteral("shareSource"));
    sourceBox_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    regionButton_ = new QPushButton(QStringLiteral("Selecionar região…"), sourceRow);
    regionButton_->setObjectName(QStringLiteral("shareRegionButton"));
    regionButton_->setToolTip(QStringLiteral(
        "Arraste um retângulo na tela para compartilhar apenas aquela área."));
    sourceLayout->addWidget(sourceBox_, 1);
    sourceLayout->addWidget(regionButton_);
    form->addRow(QStringLiteral("Fonte:"), sourceRow);

    fps_ = new QComboBox(this);
    for (const int value : {5, 10, 15, 20, 30, 60}) {
        fps_->addItem(QStringLiteral("%1 FPS").arg(value), value);
    }
    form->addRow(QStringLiteral("Fluidez:"), fps_);

    quality_ = new QComboBox(this);
    quality_->addItem(QStringLiteral("Baixa — mais leve"), 35);
    quality_->addItem(QStringLiteral("Média-baixa"), 45);
    quality_->addItem(QStringLiteral("Média — recomendada"), 55);
    quality_->addItem(QStringLiteral("Boa"), 65);
    quality_->addItem(QStringLiteral("Alta"), 75);
    quality_->addItem(QStringLiteral("Muito alta"), 85);
    quality_->addItem(QStringLiteral("Máxima"), 90);
    form->addRow(QStringLiteral("Qualidade:"), quality_);

    resolution_ = new QComboBox(this);
    resolution_->addItem(QStringLiteral("640 px — economia de dados"), 640);
    resolution_->addItem(QStringLiteral("960 px — recomendada"), 960);
    resolution_->addItem(QStringLiteral("1280 px — 720p"), 1280);
    resolution_->addItem(QStringLiteral("1920 px — 1080p"), 1920);
    resolution_->addItem(QStringLiteral("2560 px — 1440p"), 2560);
    resolution_->addItem(QStringLiteral("Nativa — resolução do monitor"), 0);
    form->addRow(QStringLiteral("Resolução máxima:"), resolution_);

    bitrate_ = new QComboBox(this);
    bitrate_->addItem(QStringLiteral("3 Mbps — internet lenta"), 3);
    bitrate_->addItem(QStringLiteral("4 Mbps — internet"), 4);
    bitrate_->addItem(QStringLiteral("6 Mbps — equilibrado"), 6);
    bitrate_->addItem(QStringLiteral("8 Mbps — recomendada (LAN)"), 8);
    bitrate_->addItem(QStringLiteral("10 Mbps"), 10);
    bitrate_->addItem(QStringLiteral("12 Mbps — alta qualidade"), 12);
    bitrate_->addItem(QStringLiteral("20 Mbps — LAN rápida"), 20);
    bitrate_->addItem(QStringLiteral("30 Mbps — LAN de 1 Gbps"), 30);
    form->addRow(QStringLiteral("Banda do vídeo:"), bitrate_);

    codec_ = new QComboBox(this);
    if (h264Available_ && serverSupportsH264_) {
        codec_->addItem(QStringLiteral("Automático — H.264 com fallback para JPEG"), 1);
        codec_->addItem(QStringLiteral("Somente JPEG — compatível com todos"), 0);
    } else {
        codec_->addItem(QStringLiteral("Somente JPEG"), 0);
        codec_->setEnabled(false);
    }
    form->addRow(QStringLiteral("Codificador:"), codec_);

    right->addLayout(form);

    codecHint_ = new QLabel(this);
    codecHint_->setObjectName(QStringLiteral("hint"));
    codecHint_->setWordWrap(true);
    if (!h264Available_) {
        codecHint_->setText(QStringLiteral(
            "Nenhum codificador H.264 disponível nesta máquina; a transmissão usará JPEG."));
    } else if (!serverSupportsH264_) {
        codecHint_->setText(QStringLiteral(
            "O servidor atual não oferece H.264; a transmissão usará JPEG. Atualize o servidor "
            "para habilitar a aceleração de hardware."));
    } else {
        codecHint_->setText(QStringLiteral(
            "H.264 usa NVENC/AMF/QuickSync quando disponível e cai para JPEG automaticamente. "
            "O visualizador web continua recebendo JPEG."));
    }
    right->addWidget(codecHint_);

    cursor_ = new QCheckBox(QStringLiteral("Incluir o cursor do mouse"), this);
    cursor_->setObjectName(QStringLiteral("shareCursorCheck"));
    cursor_->setChecked(settings.video.captureCursor);
    right->addWidget(cursor_);

    systemAudio_ = new QCheckBox(QStringLiteral("Compartilhar o som do computador"), this);
    systemAudio_->setObjectName(QStringLiteral("shareSystemAudioCheck"));
    systemAudio_->setChecked(settings.audio.shareSystemAudio);
    right->addWidget(systemAudio_);
    right->addStretch(1);

    body->addLayout(left, 0);
    body->addLayout(right, 1);
    root->addLayout(body);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Iniciar transmissão"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);

    previewTimer_ = new QTimer(this);
    previewTimer_->setInterval(250);
    connect(previewTimer_, &QTimer::timeout, this, &ShareDialog::tickPreview);
}

void ShareDialog::populateSources(const vibez::capture::Source& lastSource) {
    sources_.clear();
    labels_.clear();

    if (lastSource.kind == vibez::capture::Source::Kind::Region && !lastSource.region.isEmpty()) {
        sources_.append(lastSource);
        labels_.append(vibez::capture::DescribeSource(lastSource));
    }
    for (const auto& monitor : vibez::capture::ListMonitors()) {
        vibez::capture::Source source;
        source.kind = vibez::capture::Source::Kind::Monitor;
        source.monitorIndex = monitor.index;
        sources_.append(source);
        labels_.append(monitor.label);
    }
    for (const auto& window : vibez::capture::ListWindows()) {
        if (labels_.size() >= 80) break;
        vibez::capture::Source source;
        source.kind = vibez::capture::Source::Kind::Window;
        source.window = window.handle;
        sources_.append(source);
        labels_.append(window.process.isEmpty()
                          ? QStringLiteral("Janela — %1").arg(window.title)
                          : QStringLiteral("Janela — %1 (%2)").arg(window.title, window.process));
    }

    int select = 0;
    for (int index = 0; index < sources_.size(); ++index) {
        const auto& source = sources_.at(index);
        if (source.kind != lastSource.kind) continue;
        if (source.kind == vibez::capture::Source::Kind::Monitor &&
            source.monitorIndex == lastSource.monitorIndex) {
            select = index;
            break;
        }
        if (source.kind == vibez::capture::Source::Kind::Window && source.window == lastSource.window) {
            select = index;
            break;
        }
        if (source.kind == vibez::capture::Source::Kind::Region) {
            select = index;
            break;
        }
    }
    if (lastSource.kind == vibez::capture::Source::Kind::Region && !sources_.isEmpty()) select = 0;
    rebuildSourceCombo(select);
}

void ShareDialog::rebuildSourceCombo(const int select) {
    if (sourceBox_ == nullptr) return;
    const QSignalBlocker blocker(sourceBox_);
    sourceBox_->clear();
    sourceBox_->addItems(labels_);
    if (select >= 0 && select < sourceBox_->count()) sourceBox_->setCurrentIndex(select);
}

vibez::capture::Source ShareDialog::currentSource() const {
    if (sourceBox_ == nullptr) return {};
    const int index = sourceBox_->currentIndex();
    if (index < 0 || index >= sources_.size()) return {};
    return sources_.at(index);
}

void ShareDialog::sourceChanged() {
    refreshSummary();
    restartPreview();
}

void ShareDialog::applyPreset(const int /*index*/) {
    const int preset = presets_ ? presets_->currentData().toInt() : kCustomPreset;
    if (preset < 0 || preset >= kPresetCount) return;
    const auto& values = kPresets[preset];
    {
        const QSignalBlocker b1(fps_);
        const QSignalBlocker b2(quality_);
        const QSignalBlocker b3(resolution_);
        const QSignalBlocker b4(bitrate_);
        SelectData(fps_, values.fps);
        SelectData(quality_, values.quality);
        SelectData(resolution_, values.width);
        SelectData(bitrate_, values.bitrate);
    }
    if (codec_->isEnabled()) {
        const int autoIndex = codec_->findData(1);
        if (autoIndex >= 0) codec_->setCurrentIndex(autoIndex);
    }
    refreshSummary();
}

void ShareDialog::refreshSummary() {
    if (summary_ == nullptr) return;
    const auto source = currentSource();
    QSize size = vibez::capture::SourceSize(source);
    const int limit = maxWidth();
    if (limit > 0 && size.width() > limit) {
        size = size.scaled(limit, limit, Qt::KeepAspectRatio);
    }
    const bool h264 = codec_ != nullptr && codec_->isEnabled() && codec_->currentData().toInt() == 1;
    const QString codecText = h264 ? QStringLiteral("H.264 (hardware quando disponível)")
                                   : QStringLiteral("JPEG");
    const QString sizeText = size.isEmpty() ? QStringLiteral("—")
                                            : QStringLiteral("%1×%2").arg(size.width()).arg(size.height());
    summary_->setText(QStringLiteral("Prévia · %1 · %2 FPS · %3")
                          .arg(sizeText)
                          .arg(fps())
                          .arg(codecText));
}

void ShareDialog::chooseRegion() {
    RegionSelector selector(this);
    if (selector.exec() != QDialog::Accepted) return;
    int monitorIndex = 0;
    QRect region;
    if (!RegionSelector::ToRegionSource(selector.selectedRegion(), monitorIndex, region)) {
        QMessageBox::warning(this, QStringLiteral("Região inválida"),
                             QStringLiteral("Selecione uma área de pelo menos 16×16 pixels."));
        return;
    }
    vibez::capture::Source source;
    source.kind = vibez::capture::Source::Kind::Region;
    source.monitorIndex = monitorIndex;
    source.region = region;
    source.label = vibez::capture::DescribeSource(source);

    if (!sources_.isEmpty() && sources_.first().kind == vibez::capture::Source::Kind::Region) {
        sources_[0] = source;
        labels_[0] = source.label;
    } else {
        sources_.prepend(source);
        labels_.prepend(source.label);
    }
    rebuildSourceCombo(0);
    sourceChanged();
}

void ShareDialog::restartPreview() {
    releasePreview();
    const auto source = currentSource();
    if (source.kind == vibez::capture::Source::Kind::Window) {
        previewCapture_ = std::make_unique<vibez::capture::ScreenCapture>();
        QString error;
        if (!previewCapture_->Start(source, 5, error)) {
            previewCapture_.reset();
            preview_->setText(QStringLiteral("Prévia indisponível\n%1").arg(error));
        } else {
            preview_->setText(QStringLiteral("Iniciando prévia…"));
        }
    }
    if (previewTimer_ != nullptr) previewTimer_->start();
    tickPreview();
}

void ShareDialog::tickPreview() {
    if (preview_ == nullptr) return;
    const auto source = currentSource();
    if (source.kind == vibez::capture::Source::Kind::Window) {
        if (!previewCapture_) return;
        QImage frame;
        if (previewCapture_->TakeLatest(frame)) ShowImage(preview_, frame);
        return;
    }

    QScreen* screen = ScreenForMonitor(source.monitorIndex);
    if (screen == nullptr) return;
    const QPixmap shot = screen->grabWindow(0);
    if (shot.isNull()) return;
    QImage image = shot.toImage();
    if (image.isNull()) return;
    if (source.kind == vibez::capture::Source::Kind::Region && !source.region.isEmpty()) {
        const QRect logical = screen->geometry();
        if (!logical.isEmpty()) {
            const double scaleX = static_cast<double>(image.width()) / logical.width();
            const double scaleY = static_cast<double>(image.height()) / logical.height();
            const QRect crop(
                static_cast<int>(std::lround(source.region.x() * scaleX)),
                static_cast<int>(std::lround(source.region.y() * scaleY)),
                static_cast<int>(std::lround(source.region.width() * scaleX)),
                static_cast<int>(std::lround(source.region.height() * scaleY)));
            image = image.copy(crop.intersected(image.rect()));
        }
    }
    ShowImage(preview_, image);
}

void ShareDialog::releasePreview() {
    if (previewTimer_ != nullptr) previewTimer_->stop();
    if (previewCapture_) {
        previewCapture_->Stop();
        previewCapture_.reset();
    }
}

vibez::capture::Source ShareDialog::source() const { return currentSource(); }

int ShareDialog::fps() const {
    const int value = fps_ ? fps_->currentData().toInt() : 10;
    return std::clamp(value, 1, 60);
}

int ShareDialog::jpegQuality() const {
    const int value = quality_ ? quality_->currentData().toInt() : 55;
    return std::clamp(value, 10, 95);
}

int ShareDialog::maxWidth() const {
    const int value = resolution_ ? resolution_->currentData().toInt() : 960;
    return value <= 0 ? 0 : std::clamp(value, 320, 7680);
}

int ShareDialog::bitrateMbps() const {
    const int value = bitrate_ ? bitrate_->currentData().toInt() : 8;
    return std::clamp(value, 1, 100);
}

bool ShareDialog::preferH264() const {
    if (codec_ == nullptr || !codec_->isEnabled()) return false;
    return codec_->currentData().toInt() == 1;
}

bool ShareDialog::captureCursor() const { return cursor_ == nullptr || cursor_->isChecked(); }

bool ShareDialog::shareSystemAudio() const {
    return systemAudio_ == nullptr || systemAudio_->isChecked();
}

} // namespace vibez::ui
