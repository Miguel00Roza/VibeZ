#include "client/ui/SettingsDialog.hpp"

#include "client/audio/AudioFormat.hpp"
#include "client/audio/WasapiCapture.hpp"
#include "client/audio/WasapiDevices.hpp"
#include "client/audio/WasapiPlayback.hpp"
#include "client/ui/AppPaths.hpp"
#include "client/ui/Theme.hpp"
#include "VibeZVersion.hpp"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyle>
#include <QUrl>
#include <QVBoxLayout>

#include <atomic>
#include <algorithm>
#include <cmath>
#include <string>

namespace vibez::ui {
namespace {

constexpr int kMicTestMs = 12000;
constexpr int kToneMs = 1500;
constexpr double kToneFrequency = 440.0;
constexpr double kToneSampleRate = 48000.0;

QString DeviceLabel(const vibez::audio::AudioDeviceInfo& device) {
    QString name = QString::fromStdWString(device.name);
    if (device.isDefault) name += QStringLiteral("  (padrão do Windows)");
    return name;
}

// Selects `id` in a combo that uses the device id as item data, adding a
// disabled entry when the saved device is no longer present so the user sees
// what happened instead of silently falling back.
void SelectDevice(QComboBox* combo, const QString& id, const QString& name) {
    int index = id.isEmpty() ? 0 : combo->findData(id);
    if (index < 0) {
        combo->addItem(name.isEmpty() ? QStringLiteral("(dispositivo indisponível)") +
                                            QStringLiteral(" — escolha outro")
                                      : QStringLiteral("%1 (indisponível)").arg(name),
                       id);
        index = combo->count() - 1;
    }
    combo->setCurrentIndex(index);
}

} // namespace

// Captures from one device and exposes a smoothed level while the dialog is
// open. It is independent from the call engine: testing a microphone never
// touches the live streams.
class MicProbe {
public:
    bool Start(const QString& id, QString& error) {
        Stop();
        std::string nativeError;
        const bool ok = capture_.Start(id.toStdWString(), [this](const std::span<const std::int16_t> frame, const std::uint64_t) {
            level_.store(vibez::audio::RmsLevel(frame));
        }, nativeError);
        error = QString::fromStdString(nativeError);
        if (!ok) level_.store(0.0F);
        return ok;
    }

    void Stop() {
        capture_.Stop();
        level_.store(0.0F);
    }

    [[nodiscard]] float Level() const { return level_.load(); }

private:
    vibez::audio::WasapiCapture capture_;
    std::atomic<float> level_{};
};

// Plays a short sine wave on the selected output so the user can confirm that
// the right speakers/headphones were chosen.
class TonePlayer {
public:
    bool Start(const QString& id, QString& error) {
        Stop();
        phase_ = 0.0;
        playing_.store(true);
        std::string nativeError;
        const bool ok = playback_.Start(id.toStdWString(), [this](const std::span<std::int16_t> samples) {
            const double step = 2.0 * 3.14159265358979323846 * kToneFrequency / kToneSampleRate;
            for (auto& sample : samples) {
                sample = static_cast<std::int16_t>(std::sin(phase_) * 6000.0);
                phase_ += step;
                if (phase_ > 2.0 * 3.14159265358979323846) phase_ -= 2.0 * 3.14159265358979323846;
            }
        }, nativeError);
        error = QString::fromStdString(nativeError);
        if (!ok) playing_.store(false);
        return ok;
    }

    void Stop() {
        playing_.store(false);
        playback_.Stop();
    }

    [[nodiscard]] bool IsPlaying() const { return playing_.load(); }

private:
    vibez::audio::WasapiPlayback playback_;
    std::atomic_bool playing_{};
    double phase_{};
};

SettingsDialog::SettingsDialog(const AppSettings& settings, const bool connected, QWidget* parent)
    : QDialog(parent), settings_(settings), connected_(connected) {
    setWindowTitle(QStringLiteral("Configurações"));
    setModal(true);
    resize(780, 520);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);

    // Discord-style settings: a section rail on the left, the selected page on
    // the right. The QStackedWidget keeps the pages alive so tests and live
    // edits behave exactly like the old tab widget.
    auto* nav = new QWidget;
    nav->setObjectName(QStringLiteral("settingsNav"));
    nav->setAttribute(Qt::WA_StyledBackground, true);
    nav->setFixedWidth(220);
    auto* navLayout = new QVBoxLayout(nav);
    navLayout->setContentsMargins(12, 20, 12, 12);
    navLayout->setSpacing(8);
    auto* navTitle = new QLabel(QStringLiteral("CONFIGURAÇÕES"));
    navTitle->setObjectName(QStringLiteral("sectionTitle"));
    navLayout->addWidget(navTitle);
    sections_ = new QListWidget;
    sections_->setObjectName(QStringLiteral("settingsSections"));
    sections_->setFrameShape(QFrame::NoFrame);
    sections_->setFocusPolicy(Qt::NoFocus);
    for (const QString& section : {QStringLiteral("Aparência"), QStringLiteral("Áudio"),
                                   QStringLiteral("Identidade"), QStringLiteral("Vídeo"),
                                   QStringLiteral("Atualizações")}) {
        auto* item = new QListWidgetItem(section);
        item->setSizeHint(QSize(0, 38));
        sections_->addItem(item);
    }
    sections_->setCurrentRow(0);
    navLayout->addWidget(sections_, 1);
    body->addWidget(nav);

    stack_ = new QStackedWidget;
    stack_->setObjectName(QStringLiteral("settingsStack"));
    auto* appearanceTab = new QWidget;
    auto* audioTab = new QWidget;
    auto* identityTab = new QWidget;
    auto* videoTab = new QWidget;
    auto* updatesTab = new QWidget;
    buildAppearanceTab(appearanceTab);
    buildAudioTab(audioTab);
    buildIdentityTab(identityTab);
    buildVideoTab(videoTab);
    buildUpdatesTab(updatesTab);
    stack_->addWidget(appearanceTab);
    stack_->addWidget(audioTab);
    stack_->addWidget(identityTab);
    stack_->addWidget(videoTab);
    stack_->addWidget(updatesTab);
    body->addWidget(stack_, 1);
    connect(sections_, &QListWidget::currentRowChanged, stack_, &QStackedWidget::setCurrentIndex);
    layout->addLayout(body, 1);

    auto* footer = new QWidget;
    footer->setObjectName(QStringLiteral("settingsFooter"));
    footer->setAttribute(Qt::WA_StyledBackground, true);
    auto* footerLayout = new QHBoxLayout(footer);
    footerLayout->setContentsMargins(16, 10, 16, 10);
    footerLayout->setSpacing(8);
    footerLayout->addStretch(1);
    auto* cancel = new QPushButton(QStringLiteral("Cancelar"));
    cancel->setObjectName(QStringLiteral("ghostButton"));
    cancel->setCursor(Qt::PointingHandCursor);
    auto* save = new QPushButton(QStringLiteral("Salvar alterações"));
    save->setObjectName(QStringLiteral("primaryButton"));
    save->setCursor(Qt::PointingHandCursor);
    connect(cancel, &QPushButton::clicked, this, &SettingsDialog::reject);
    connect(save, &QPushButton::clicked, this, &SettingsDialog::accept);
    footerLayout->addWidget(cancel);
    footerLayout->addWidget(save);
    layout->addWidget(footer);

    testTimer_.setInterval(80);
    connect(&testTimer_, &QTimer::timeout, this, &SettingsDialog::updateTestLevels);

    reloadDevices();
    testStatus_->setText(QStringLiteral("Escolha o dispositivo e clique em testar."));
}

SettingsDialog::~SettingsDialog() { stopTests(); }

AppSettings SettingsDialog::settings() const { return settings_; }

void SettingsDialog::buildAudioTab(QWidget* tab) {
    // The audio page grew past a single screen once the voice treatment options
    // were added, so keep it scrollable instead of clipping the last controls.
    auto* scroll = new QScrollArea(tab);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget;
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(28, 24, 28, 24);
    layout->setSpacing(12);
    auto* outerLayout = new QVBoxLayout(tab);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    outerLayout->addWidget(scroll);
    scroll->setWidget(content);
    auto* title = new QLabel(QStringLiteral("Áudio"));
    title->setObjectName(QStringLiteral("settingsTitle"));
    auto* subtitle = new QLabel(QStringLiteral("Microfone, saída e volumes usados nas chamadas."));
    subtitle->setObjectName(QStringLiteral("hint"));
    layout->addWidget(title);
    layout->addWidget(subtitle);

    auto* devices = new QGroupBox(QStringLiteral("Dispositivos"), tab);
    auto* form = new QFormLayout(devices);
    form->setSpacing(8);

    micCombo_ = new QComboBox;
    micCombo_->setObjectName(QStringLiteral("micCombo"));
    micCombo_->setMinimumWidth(280);
    micCombo_->setToolTip(QStringLiteral("Microfone usado na chamada."));
    speakerCombo_ = new QComboBox;
    speakerCombo_->setObjectName(QStringLiteral("speakerCombo"));
    speakerCombo_->setMinimumWidth(280);
    speakerCombo_->setToolTip(QStringLiteral("Saída onde a voz dos participantes é tocada."));

    auto* testRow = new QHBoxLayout;
    testMicButton_ = new QPushButton(QStringLiteral("Testar microfone"));
    testMicButton_->setObjectName(QStringLiteral("testMicButton"));
    testMicButton_->setCheckable(true);
    testLevel_ = new QProgressBar;
    testLevel_->setObjectName(QStringLiteral("testLevel"));
    testLevel_->setRange(0, 100);
    testLevel_->setValue(0);
    testLevel_->setTextVisible(false);
    testLevel_->setFixedHeight(10);
    testRow->addWidget(testLevel_, 1);
    testRow->addWidget(testMicButton_);

    testSpeakerButton_ = new QPushButton(QStringLiteral("Testar alto-falante"));
    testSpeakerButton_->setObjectName(QStringLiteral("testSpeakerButton"));
    refreshButton_ = new QPushButton(QStringLiteral("Atualizar lista"));
    refreshButton_->setObjectName(QStringLiteral("refreshDevicesButton"));

    form->addRow(QStringLiteral("Microfone"), micCombo_);
    form->addRow(QString(), testRow);
    form->addRow(QStringLiteral("Alto-falante"), speakerCombo_);
    auto* buttonsRow = new QHBoxLayout;
    buttonsRow->addWidget(testSpeakerButton_);
    buttonsRow->addWidget(refreshButton_);
    buttonsRow->addStretch(1);
    form->addRow(QString(), buttonsRow);
    layout->addWidget(devices);

    auto* levels = new QGroupBox(QStringLiteral("Volumes"), tab);
    auto* levelsForm = new QFormLayout(levels);
    gainSlider_ = new QSlider(Qt::Horizontal);
    gainSlider_->setObjectName(QStringLiteral("gainSlider"));
    gainSlider_->setRange(0, 200);
    gainSlider_->setValue(static_cast<int>(std::lround(settings_.audio.microphoneGain * 100.0F)));
    gainLabel_ = new QLabel;
    gainLabel_->setMinimumWidth(48);
    auto* gainRow = new QHBoxLayout;
    gainRow->addWidget(gainSlider_, 1);
    gainRow->addWidget(gainLabel_);
    masterSlider_ = new QSlider(Qt::Horizontal);
    masterSlider_->setObjectName(QStringLiteral("masterSlider"));
    masterSlider_->setRange(0, 100);
    masterSlider_->setValue(settings_.audio.masterVolume);
    masterLabel_ = new QLabel;
    masterLabel_->setMinimumWidth(48);
    auto* masterRow = new QHBoxLayout;
    masterRow->addWidget(masterSlider_, 1);
    masterRow->addWidget(masterLabel_);
    levelsForm->addRow(QStringLiteral("Ganho do microfone"), gainRow);
    levelsForm->addRow(QStringLiteral("Volume de quem fala"), masterRow);
    shareSystemAudio_ = new QCheckBox(QStringLiteral("Compartilhar o som do computador ao compartilhar a tela"));
    shareSystemAudio_->setObjectName(QStringLiteral("shareSystemAudio"));
    shareSystemAudio_->setChecked(settings_.audio.shareSystemAudio);
    levelsForm->addRow(QString(), shareSystemAudio_);
    layout->addWidget(levels);

    auto* treatment = new QGroupBox(QStringLiteral("Tratamento de voz"), tab);
    auto* treatmentLayout = new QVBoxLayout(treatment);
    treatmentLayout->setSpacing(6);
    echoCancellation_ = new QCheckBox(QStringLiteral("Cancelamento de eco"));
    echoCancellation_->setObjectName(QStringLiteral("echoCancellation"));
    echoCancellation_->setChecked(settings_.audio.echoCancellation);
    echoCancellation_->setToolTip(QStringLiteral("Remove o eco da voz dos outros participantes captado pelo microfone."));
    noiseSuppression_ = new QCheckBox(QStringLiteral("Supressão de ruído"));
    noiseSuppression_->setObjectName(QStringLiteral("noiseSuppression"));
    noiseSuppression_->setChecked(settings_.audio.noiseSuppression);
    noiseSuppression_->setToolTip(QStringLiteral("Reduz teclado, ventilador e ruído de fundo."));
    automaticGain_ = new QCheckBox(QStringLiteral("Controle automático de ganho"));
    automaticGain_->setObjectName(QStringLiteral("automaticGain"));
    automaticGain_->setChecked(settings_.audio.automaticGain);
    automaticGain_->setToolTip(QStringLiteral("Mantém o volume da sua voz constante."));
    voiceActivity_ = new QCheckBox(QStringLiteral("Portão de ruído (detecção de voz)"));
    voiceActivity_->setObjectName(QStringLiteral("voiceActivity"));
    voiceActivity_->setChecked(settings_.audio.voiceActivity);
    voiceActivity_->setToolTip(QStringLiteral("Silencia o microfone nos intervalos entre as falas."));

    vadThresholdSlider_ = new QSlider(Qt::Horizontal);
    vadThresholdSlider_->setObjectName(QStringLiteral("vadThresholdSlider"));
    vadThresholdSlider_->setRange(-60, -6);
    vadThresholdSlider_->setValue(settings_.audio.voiceActivityThresholdDb);
    vadThresholdSlider_->setToolTip(
        QStringLiteral("Nível mínimo para o portão abrir. Valores maiores exigem falar mais alto "
                       "e deixam menos ruído de fundo passar."));
    vadThresholdLabel_ = new QLabel;
    vadThresholdLabel_->setMinimumWidth(64);
    auto* vadRow = new QHBoxLayout;
    vadRow->addWidget(new QLabel(QStringLiteral("Nível mínimo")));
    vadRow->addWidget(vadThresholdSlider_, 1);
    vadRow->addWidget(vadThresholdLabel_);

    noiseLevelSlider_ = new QSlider(Qt::Horizontal);
    noiseLevelSlider_->setObjectName(QStringLiteral("noiseLevelSlider"));
    noiseLevelSlider_->setRange(-60, -6);
    noiseLevelSlider_->setValue(settings_.audio.noiseSuppressionLevel);
    noiseLevelLabel_ = new QLabel;
    noiseLevelLabel_->setMinimumWidth(56);
    auto* noiseRow = new QHBoxLayout;
    noiseRow->addWidget(new QLabel(QStringLiteral("Intensidade")));
    noiseRow->addWidget(noiseLevelSlider_, 1);
    noiseRow->addWidget(noiseLevelLabel_);
    treatmentLayout->addWidget(echoCancellation_);
    treatmentLayout->addWidget(noiseSuppression_);
    treatmentLayout->addLayout(noiseRow);
    treatmentLayout->addWidget(automaticGain_);
    treatmentLayout->addWidget(voiceActivity_);
    treatmentLayout->addLayout(vadRow);
    layout->addWidget(treatment);

    connect(noiseSuppression_, &QCheckBox::toggled, noiseLevelSlider_, &QWidget::setEnabled);
    noiseLevelSlider_->setEnabled(settings_.audio.noiseSuppression);
    connect(noiseLevelSlider_, &QSlider::valueChanged, this, &SettingsDialog::updateNoiseLabel);
    updateNoiseLabel(noiseLevelSlider_->value());
    connect(voiceActivity_, &QCheckBox::toggled, vadThresholdSlider_, &QWidget::setEnabled);
    vadThresholdSlider_->setEnabled(settings_.audio.voiceActivity);
    connect(vadThresholdSlider_, &QSlider::valueChanged, this, &SettingsDialog::updateVadLabel);
    updateVadLabel(vadThresholdSlider_->value());

    testStatus_ = new QLabel;
    testStatus_->setObjectName(QStringLiteral("testStatus"));
    testStatus_->setWordWrap(true);
    layout->addWidget(testStatus_);
    layout->addStretch(1);

    connect(gainSlider_, &QSlider::valueChanged, this, &SettingsDialog::updateGainLabel);
    connect(masterSlider_, &QSlider::valueChanged, this, &SettingsDialog::updateMasterLabel);
    connect(testMicButton_, &QPushButton::toggled, this, &SettingsDialog::toggleMicrophoneTest);
    connect(testSpeakerButton_, &QPushButton::clicked, this, &SettingsDialog::startSpeakerTest);
    connect(refreshButton_, &QPushButton::clicked, this, &SettingsDialog::reloadDevices);
    updateGainLabel(gainSlider_->value());
    updateMasterLabel(masterSlider_->value());
}

void SettingsDialog::buildIdentityTab(QWidget* tab) {
    auto* layout = new QVBoxLayout(tab);
    layout->setContentsMargins(28, 24, 28, 24);
    auto* form = new QFormLayout;
    form->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("Identidade"));
    title->setObjectName(QStringLiteral("settingsTitle"));
    auto* subtitle = new QLabel(QStringLiteral("Como os outros participantes veem você."));
    subtitle->setObjectName(QStringLiteral("hint"));
    layout->addWidget(title);
    layout->addWidget(subtitle);

    nicknameEdit_ = new QLineEdit(settings_.identity.nickname);
    nicknameEdit_->setObjectName(QStringLiteral("nicknameEdit"));
    nicknameEdit_->setMaxLength(32);
    nicknameEdit_->setToolTip(QStringLiteral("O nome é enviado ao servidor ao conectar."));
    hostEdit_ = new QLineEdit(settings_.identity.host);
    hostEdit_->setObjectName(QStringLiteral("hostEdit"));
    hostEdit_->setPlaceholderText(QStringLiteral("Endereço IPv4 do servidor"));
    portSpin_ = new QSpinBox;
    portSpin_->setObjectName(QStringLiteral("portSpin"));
    portSpin_->setRange(1, 65535);
    portSpin_->setValue(settings_.identity.port);

    form->addRow(QStringLiteral("Apelido"), nicknameEdit_);
    form->addRow(QStringLiteral("Servidor padrão"), hostEdit_);
    form->addRow(QStringLiteral("Porta padrão"), portSpin_);
    layout->addLayout(form);

    auto* note = new QLabel(QStringLiteral("O apelido só chega aos outros participantes em uma nova conexão."));
    note->setObjectName(QStringLiteral("hint"));
    note->setWordWrap(true);
    layout->addWidget(note);

    reconnectButton_ = new QPushButton(QStringLiteral("Salvar e reconectar"));
    reconnectButton_->setObjectName(QStringLiteral("reconnectButton"));
    reconnectButton_->setEnabled(connected_);
    if (!connected_) reconnectButton_->setToolTip(QStringLiteral("Disponível quando você está em uma chamada."));
    auto* row = new QHBoxLayout;
    row->addWidget(reconnectButton_);
    row->addStretch(1);
    layout->addLayout(row);
    layout->addStretch(1);

    connect(reconnectButton_, &QPushButton::clicked, this, [this] {
        saveWidgets();
        if (!settings_.identity.nickname.trimmed().isEmpty()) emit reconnectRequested();
        accept();
    });
}

void SettingsDialog::buildVideoTab(QWidget* tab) {
    auto* layout = new QVBoxLayout(tab);
    layout->setContentsMargins(28, 24, 28, 24);
    auto* form = new QFormLayout;
    form->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("Vídeo"));
    title->setObjectName(QStringLiteral("settingsTitle"));
    auto* subtitle = new QLabel(QStringLiteral("Qualidade do compartilhamento de tela e push-to-talk."));
    subtitle->setObjectName(QStringLiteral("hint"));
    layout->addWidget(title);
    layout->addWidget(subtitle);

    fpsSpin_ = new QSpinBox;
    fpsSpin_->setObjectName(QStringLiteral("fpsSpin"));
    fpsSpin_->setRange(1, 60);
    fpsSpin_->setSuffix(QStringLiteral(" fps"));
    fpsSpin_->setValue(settings_.video.fps);
    qualitySpin_ = new QSpinBox;
    qualitySpin_->setObjectName(QStringLiteral("qualitySpin"));
    qualitySpin_->setRange(10, 95);
    qualitySpin_->setSuffix(QStringLiteral(" %"));
    qualitySpin_->setValue(settings_.video.jpegQuality);
    widthSpin_ = new QSpinBox;
    widthSpin_->setObjectName(QStringLiteral("widthSpin"));
    widthSpin_->setRange(320, 3840);
    widthSpin_->setSingleStep(160);
    widthSpin_->setSuffix(QStringLiteral(" px"));
    widthSpin_->setValue(settings_.video.maxWidth);
    bitrateCombo_ = new QComboBox;
    bitrateCombo_->setObjectName(QStringLiteral("bitrateCombo"));
    for (const int rate : {4, 8, 12, 20}) bitrateCombo_->addItem(QStringLiteral("%1 Mbps").arg(rate), rate);
    int bitrateIndex = bitrateCombo_->findData(settings_.video.bitrateMbps);
    bitrateCombo_->setCurrentIndex(bitrateIndex < 0 ? 1 : bitrateIndex);

    form->addRow(QStringLiteral("Quadros por segundo"), fpsSpin_);
    form->addRow(QStringLiteral("Qualidade do JPEG"), qualitySpin_);
    form->addRow(QStringLiteral("Largura máxima"), widthSpin_);
    form->addRow(QStringLiteral("Bitrate"), bitrateCombo_);
    layout->addLayout(form);

    captureGpu_ = new QCheckBox(QStringLiteral("Aceleração de hardware na captura (Windows Graphics Capture)"));
    captureGpu_->setObjectName(QStringLiteral("captureGpuCheck"));
    captureGpu_->setChecked(settings_.video.captureGpu);
    captureGpu_->setToolTip(QStringLiteral(
        "Lê os quadros direto da GPU. Desative para usar a captura GDI, mais lenta, "
        "em computadores com problemas de driver. Compartilhar uma janela específica "
        "sempre usa Windows Graphics Capture."));
    layout->addWidget(captureGpu_);

    preferH264_ = new QCheckBox(QStringLiteral("Usar H.264 com aceleração de hardware quando disponível"));
    preferH264_->setObjectName(QStringLiteral("preferH264Check"));
    preferH264_->setChecked(settings_.video.preferH264);
    preferH264_->setToolTip(QStringLiteral(
        "Codifica a tela em H.264 (NVENC/AMF/QuickSync) com queda automática para JPEG. "
        "Desative para transmitir somente JPEG."));
    layout->addWidget(preferH264_);

    captureCursor_ = new QCheckBox(QStringLiteral("Incluir o cursor do mouse na transmissão"));
    captureCursor_->setObjectName(QStringLiteral("captureCursorCheck"));
    captureCursor_->setChecked(settings_.video.captureCursor);
    layout->addWidget(captureCursor_);

    auto* note = new QLabel(QStringLiteral("Mais qualidade e FPS aumentam o uso de rede. O padrão (10 fps, 55%, 960 px, "
                                           "8 Mbps) funciona bem em LAN."));
    note->setObjectName(QStringLiteral("hint"));
    note->setWordWrap(true);
    layout->addWidget(note);
    layout->addStretch(1);

    pushToTalkCheck_ = new QCheckBox(QStringLiteral("Falar só enquanto seguro a tecla"));
    pushToTalkCheck_->setObjectName(QStringLiteral("pushToTalkCheck"));
    pushToTalkCheck_->setChecked(settings_.pushToTalk.enabled);
    layout->addWidget(pushToTalkCheck_);
    pushToTalkKey_ = new QKeySequenceEdit(QKeySequence(settings_.pushToTalk.shortcut));
    pushToTalkKey_->setObjectName(QStringLiteral("pushToTalkKey"));
    pushToTalkKey_->setEnabled(settings_.pushToTalk.enabled);
    auto* pttRow = new QHBoxLayout;
    pttRow->addWidget(new QLabel(QStringLiteral("Atalho:")));
    pttRow->addWidget(pushToTalkKey_, 1);
    layout->addLayout(pttRow);
    connect(pushToTalkCheck_, &QCheckBox::toggled, pushToTalkKey_, &QWidget::setEnabled);
}

void SettingsDialog::buildUpdatesTab(QWidget* tab) {
    auto* layout = new QVBoxLayout(tab);
    layout->setContentsMargins(28, 24, 28, 24);
    layout->setSpacing(12);

    auto* title = new QLabel(QStringLiteral("Atualizações"));
    title->setObjectName(QStringLiteral("settingsTitle"));
    auto* subtitle = new QLabel(QStringLiteral("O VibeZ baixa e instala novas versões sozinho."));
    subtitle->setObjectName(QStringLiteral("hint"));
    layout->addWidget(title);
    layout->addWidget(subtitle);

    auto* versionBox = new QGroupBox(QStringLiteral("Versão"), tab);
    auto* versionForm = new QFormLayout(versionBox);
    auto* installed = new QLabel(QStringLiteral(VIBEZ_VERSION_STRING));
    installed->setObjectName(QStringLiteral("updateInstalledVersion"));
    versionForm->addRow(QStringLiteral("Instalada"), installed);
    layout->addWidget(versionBox);

    updateCheckOnStartup_ = new QCheckBox(QStringLiteral("Verificar atualizações ao iniciar"));
    updateCheckOnStartup_->setObjectName(QStringLiteral("checkUpdatesOnStartup"));
    updateCheckOnStartup_->setChecked(settings_.updates.checkOnStartup);
    updateCheckOnStartup_->setToolTip(
        QStringLiteral("Consulta o GitHub no máximo uma vez por dia; nada é enviado sobre você."));
    layout->addWidget(updateCheckOnStartup_);

    auto* row = new QHBoxLayout;
    checkUpdatesButton_ = new QPushButton(QStringLiteral("Verificar agora"));
    checkUpdatesButton_->setObjectName(QStringLiteral("checkUpdatesButton"));
    checkUpdatesButton_->setCursor(Qt::PointingHandCursor);
    installUpdateButton_ = new QPushButton(QStringLiteral("Baixar e instalar"));
    installUpdateButton_->setObjectName(QStringLiteral("installUpdateButton"));
    installUpdateButton_->setCursor(Qt::PointingHandCursor);
    installUpdateButton_->setVisible(false);
    auto* openLogsButton = new QPushButton(QStringLiteral("Abrir pasta de logs"));
    openLogsButton->setObjectName(QStringLiteral("openLogsButton"));
    openLogsButton->setCursor(Qt::PointingHandCursor);
    openLogsButton->setToolTip(QStringLiteral("Abre a pasta com o histórico do cliente para enviar em um relato de problema."));
    row->addWidget(checkUpdatesButton_);
    row->addWidget(installUpdateButton_);
    row->addSpacing(8);
    row->addWidget(openLogsButton);
    row->addStretch(1);
    layout->addLayout(row);
    connect(openLogsButton, &QPushButton::clicked, this, [] {
        QDir().mkpath(vibez::ui::LogDirectory());
        QDesktopServices::openUrl(QUrl::fromLocalFile(vibez::ui::LogDirectory()));
    });

    updateStatus_ = new QLabel(QStringLiteral("Ainda não verificado nesta sessão."));
    updateStatus_->setObjectName(QStringLiteral("updateStatus"));
    updateStatus_->setWordWrap(true);
    layout->addWidget(updateStatus_);

    updateNotes_ = new QLabel;
    updateNotes_->setObjectName(QStringLiteral("updateNotes"));
    updateNotes_->setWordWrap(true);
    updateNotes_->setVisible(false);
    layout->addWidget(updateNotes_);

    auto* note = new QLabel(
        QStringLiteral("As atualizações vêm das releases oficiais do GitHub e são conferidas com uma "
                       "assinatura digital antes de qualquer instalação. O cliente fecha, o instalador "
                       "roda em silêncio e o VibeZ abre de novo."));
    note->setObjectName(QStringLiteral("hint"));
    note->setWordWrap(true);
    layout->addWidget(note);
    layout->addStretch(1);

    connect(checkUpdatesButton_, &QPushButton::clicked, this, [this] {
        checkUpdatesButton_->setEnabled(false);
        updateStatus_->setText(QStringLiteral("Consultando atualizações…"));
        emit checkForUpdatesRequested();
    });
    connect(installUpdateButton_, &QPushButton::clicked, this, [this] {
        saveWidgets();
        emit installUpdateRequested();
        // The download and the restart prompt belong to the main window; closing
        // the settings dialog first avoids a second modal window on top of it.
        accept();
    });
}

void SettingsDialog::buildAppearanceTab(QWidget* tab) {
    auto* layout = new QVBoxLayout(tab);
    layout->setContentsMargins(28, 24, 28, 24);
    layout->setSpacing(14);

    auto* title = new QLabel(QStringLiteral("Aparência"));
    title->setObjectName(QStringLiteral("settingsTitle"));
    auto* subtitle = new QLabel(QStringLiteral("Personalize as cores e o tamanho da interface."));
    subtitle->setObjectName(QStringLiteral("hint"));
    layout->addWidget(title);
    layout->addWidget(subtitle);

    auto* card = new QGroupBox(QStringLiteral("Tema"), tab);
    auto* form = new QFormLayout(card);
    form->setSpacing(12);

    themePresetCombo_ = new QComboBox(card);
    themePresetCombo_->setObjectName(QStringLiteral("themePresetCombo"));
    themePresetCombo_->addItem(QStringLiteral("Escuro VibeZ"), QStringLiteral("dark"));
    themePresetCombo_->addItem(QStringLiteral("OLED"), QStringLiteral("oled"));
    themePresetCombo_->addItem(QStringLiteral("Aubergine"), QStringLiteral("aubergine"));
    themePresetCombo_->addItem(QStringLiteral("Claro"), QStringLiteral("light"));
    int presetIndex = themePresetCombo_->findData(settings_.appearance.theme);
    themePresetCombo_->setCurrentIndex(presetIndex < 0 ? 0 : presetIndex);

    accentColor_ = settings_.appearance.accentColor;
    accentColorButton_ = new QPushButton(QStringLiteral("Escolher cor…"), card);
    accentColorButton_->setObjectName(QStringLiteral("accentColorButton"));
    accentColorButton_->setCursor(Qt::PointingHandCursor);
    auto updateAccentButton = [this] {
        const QColor accent(accentColor_);
        accentColorButton_->setStyleSheet(QStringLiteral("QPushButton { background: %1; color: %2; }")
            .arg(accent.name(), accent.lightness() < 135 ? QStringLiteral("white") : QStringLiteral("#202127")));
    };
    updateAccentButton();
    connect(accentColorButton_, &QPushButton::clicked, this, [this, updateAccentButton] {
        const QColor chosen = QColorDialog::getColor(QColor(accentColor_), this,
                                                      QStringLiteral("Cor de destaque"));
        if (!chosen.isValid()) return;
        accentColor_ = chosen.name();
        updateAccentButton();
        emitAppearancePreview();
    });

    uiScaleCombo_ = new QComboBox(card);
    uiScaleCombo_->setObjectName(QStringLiteral("uiScaleCombo"));
    for (const int scale : {90, 100, 110, 120})
        uiScaleCombo_->addItem(QStringLiteral("%1%2").arg(scale).arg(QChar('%')), scale);
    const int scaleIndex = uiScaleCombo_->findData(settings_.appearance.scalePercent);
    uiScaleCombo_->setCurrentIndex(scaleIndex < 0 ? 1 : scaleIndex);

    form->addRow(QStringLiteral("Paleta"), themePresetCombo_);
    form->addRow(QStringLiteral("Cor de destaque"), accentColorButton_);
    form->addRow(QStringLiteral("Escala da interface"), uiScaleCombo_);
    layout->addWidget(card);

    auto* note = new QLabel(QStringLiteral("As alterações aparecem na hora. Se fechar com Cancelar, o tema anterior será restaurado."));
    note->setObjectName(QStringLiteral("hint"));
    note->setWordWrap(true);
    layout->addWidget(note);

    auto* reset = new QPushButton(QStringLiteral("Restaurar aparência padrão"), tab);
    reset->setObjectName(QStringLiteral("ghostButton"));
    reset->setCursor(Qt::PointingHandCursor);
    layout->addWidget(reset, 0, Qt::AlignLeft);
    layout->addStretch(1);

    connect(themePresetCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this] { emitAppearancePreview(); });
    connect(uiScaleCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this] { emitAppearancePreview(); });
    connect(reset, &QPushButton::clicked, this, [this, updateAccentButton] {
        themePresetCombo_->setCurrentIndex(themePresetCombo_->findData(QStringLiteral("dark")));
        accentColor_ = QStringLiteral("#5865f2");
        updateAccentButton();
        uiScaleCombo_->setCurrentIndex(uiScaleCombo_->findData(100));
        emitAppearancePreview();
    });
}

void SettingsDialog::emitAppearancePreview() {
    AppearanceSettings appearance;
    appearance.theme = themePresetCombo_->currentData().toString();
    appearance.accentColor = accentColor_;
    appearance.scalePercent = uiScaleCombo_->currentData().toInt();
    emit appearancePreviewChanged(appearance);
}

void SettingsDialog::setUpdateStatus(const QString& text, const bool busy) {
    if (!updateStatus_) return;
    updateStatus_->setText(text);
    if (checkUpdatesButton_) checkUpdatesButton_->setEnabled(!busy);
    if (installUpdateButton_) installUpdateButton_->setEnabled(!busy);
}

void SettingsDialog::setUpdateAvailable(const QString& version, const QString& notes) {
    if (!updateStatus_ || !installUpdateButton_) return;
    updateStatus_->setText(QStringLiteral("Atualização %1 disponível.").arg(version));
    if (checkUpdatesButton_) checkUpdatesButton_->setEnabled(true);
    installUpdateButton_->setText(QStringLiteral("Baixar e instalar %1").arg(version));
    installUpdateButton_->setEnabled(true);
    installUpdateButton_->setVisible(true);
    if (updateNotes_) {
        updateNotes_->setText(notes.trimmed());
        updateNotes_->setVisible(!notes.trimmed().isEmpty());
    }
}

void SettingsDialog::clearUpdateAvailable() {
    if (installUpdateButton_) installUpdateButton_->setVisible(false);
    if (updateNotes_) updateNotes_->setVisible(false);
}

void SettingsDialog::reloadDevices() {
    const QString micId = micCombo_->count() > 0 ? micCombo_->currentData().toString() : settings_.audio.captureDeviceId;
    const QString speakerId = speakerCombo_->count() > 0 ? speakerCombo_->currentData().toString()
                                                         : settings_.audio.playbackDeviceId;
    const QString micName = settings_.audio.captureDeviceName;
    const QString speakerName = settings_.audio.playbackDeviceName;

    std::wstring error;
    const auto captures = vibez::audio::EnumerateAudioDevices(vibez::audio::AudioDeviceFlow::Capture, &error);
    const auto renders = vibez::audio::EnumerateAudioDevices(vibez::audio::AudioDeviceFlow::Render, &error);

    micCombo_->clear();
    micCombo_->addItem(QStringLiteral("Padrão do Windows (automático)"), QString());
    for (const auto& device : captures) micCombo_->addItem(DeviceLabel(device), QString::fromStdWString(device.id));
    speakerCombo_->clear();
    speakerCombo_->addItem(QStringLiteral("Padrão do Windows (automático)"), QString());
    for (const auto& device : renders) speakerCombo_->addItem(DeviceLabel(device), QString::fromStdWString(device.id));

    SelectDevice(micCombo_, micId, micName);
    SelectDevice(speakerCombo_, speakerId, speakerName);

    if (captures.empty() || renders.empty()) {
        testStatus_->setText(QStringLiteral("Nenhum dispositivo de áudio ativo encontrado. Verifique o Windows."));
    }
}

void SettingsDialog::updateGainLabel(const int value) { gainLabel_->setText(QStringLiteral("%1%").arg(value)); }

void SettingsDialog::updateMasterLabel(const int value) { masterLabel_->setText(QStringLiteral("%1%").arg(value)); }

void SettingsDialog::updateNoiseLabel(const int value) {
    noiseLevelLabel_->setText(QStringLiteral("%1 dB").arg(value));
}

void SettingsDialog::updateVadLabel(const int value) {
    vadThresholdLabel_->setText(QStringLiteral("%1 dBFS").arg(value));
}

void SettingsDialog::toggleMicrophoneTest(const bool active) {
    if (!active) {
        micTesting_ = false;
        micProbe_.reset();
        testLevel_->setValue(0);
        testStatus_->setText(QStringLiteral("Teste encerrado."));
        return;
    }

    micProbe_ = std::make_unique<MicProbe>();
    QString error;
    if (!micProbe_->Start(micCombo_->currentData().toString(), error)) {
        micProbe_.reset();
        {
            const QSignalBlocker blocker(testMicButton_);
            testMicButton_->setChecked(false);
        }
        testStatus_->setText(QStringLiteral("Não foi possível abrir o microfone: ") + error);
        return;
    }
    micTesting_ = true;
    testElapsed_.start();
    testTimer_.start();
    testStatus_->setText(QStringLiteral("Fale algo para ver o nível. O teste para sozinho em %1 s.")
                             .arg(kMicTestMs / 1000));
}

void SettingsDialog::startSpeakerTest() {
    stopTests();
    tone_ = std::make_unique<TonePlayer>();
    QString error;
    if (!tone_->Start(speakerCombo_->currentData().toString(), error)) {
        tone_.reset();
        testStatus_->setText(QStringLiteral("Não foi possível abrir a saída: ") + error);
        return;
    }
    tonePlaying_ = true;
    testElapsed_.start();
    testTimer_.start();
    testStatus_->setText(QStringLiteral("Tocando um tom curto no dispositivo escolhido…"));
}

void SettingsDialog::updateTestLevels() {
    if (micTesting_ && micProbe_) {
        const float level = std::clamp(micProbe_->Level(), 0.0F, 1.0F);
        testLevel_->setValue(static_cast<int>(std::lround(level * 100.0F)));
        // Red meter when the input is close to full scale: the manual gain is
        // the usual culprit and a clipped voice cannot be fixed after Opus.
        const bool clipping = level >= 0.98F;
        if (clipping != micClipping_) {
            micClipping_ = clipping;
            testLevel_->setProperty("clipping", clipping);
            testLevel_->style()->unpolish(testLevel_);
            testLevel_->style()->polish(testLevel_);
            testLevel_->setToolTip(clipping ? QStringLiteral("Sinal alto: reduza o ganho do microfone para evitar distorção.")
                                            : QString());
        }
        if (testElapsed_.elapsed() >= kMicTestMs) {
            testMicButton_->setChecked(false);
        }
    } else {
        testLevel_->setValue(0);
        if (micClipping_) {
            micClipping_ = false;
            testLevel_->setProperty("clipping", false);
            testLevel_->style()->unpolish(testLevel_);
            testLevel_->style()->polish(testLevel_);
        }
    }
    if (tonePlaying_ && testElapsed_.elapsed() >= kToneMs) {
        tonePlaying_ = false;
        tone_.reset();
        testStatus_->setText(QStringLiteral("Tom encerrado. Se ouviu, a saída está correta."));
    }
    if (!micTesting_ && !tonePlaying_) testTimer_.stop();
}

void SettingsDialog::stopTests() {
    micTesting_ = false;
    tonePlaying_ = false;
    testTimer_.stop();
    micProbe_.reset();
    tone_.reset();
}

void SettingsDialog::saveWidgets() {
    settings_.appearance.theme = themePresetCombo_->currentData().toString();
    settings_.appearance.accentColor = accentColor_;
    settings_.appearance.scalePercent = uiScaleCombo_->currentData().toInt();
    const QString nickname = nicknameEdit_->text().trimmed();
    if (!nickname.isEmpty()) settings_.identity.nickname = nickname;
    const QString host = hostEdit_->text().trimmed();
    if (!host.isEmpty()) settings_.identity.host = host;
    settings_.identity.port = static_cast<quint16>(portSpin_->value());

    settings_.audio.captureDeviceId = micCombo_->currentData().toString();
    const int micIndex = micCombo_->currentIndex();
    settings_.audio.captureDeviceName = micIndex > 0
        ? micCombo_->itemText(micIndex).section(QStringLiteral("  ("), 0, 0)
        : QString();
    settings_.audio.playbackDeviceId = speakerCombo_->currentData().toString();
    const int speakerIndex = speakerCombo_->currentIndex();
    settings_.audio.playbackDeviceName = speakerIndex > 0
        ? speakerCombo_->itemText(speakerIndex).section(QStringLiteral("  ("), 0, 0)
        : QString();
    settings_.audio.microphoneGain = static_cast<float>(gainSlider_->value()) / 100.0F;
    settings_.audio.masterVolume = masterSlider_->value();
    settings_.audio.shareSystemAudio = shareSystemAudio_->isChecked();
    settings_.audio.echoCancellation = echoCancellation_->isChecked();
    settings_.audio.noiseSuppression = noiseSuppression_->isChecked();
    settings_.audio.automaticGain = automaticGain_->isChecked();
    settings_.audio.voiceActivity = voiceActivity_->isChecked();
    settings_.audio.voiceActivityThresholdDb = vadThresholdSlider_->value();
    settings_.audio.noiseSuppressionLevel = noiseLevelSlider_->value();

    settings_.video.fps = fpsSpin_->value();
    settings_.video.jpegQuality = qualitySpin_->value();
    settings_.video.maxWidth = widthSpin_->value();
    settings_.video.bitrateMbps = bitrateCombo_->currentData().toInt();
    settings_.video.captureGpu = captureGpu_->isChecked();
    settings_.video.preferH264 = preferH264_->isChecked();
    settings_.video.captureCursor = captureCursor_->isChecked();

    settings_.pushToTalk.enabled = pushToTalkCheck_->isChecked();
    const QKeySequence sequence = pushToTalkKey_->keySequence();
    if (!sequence.isEmpty()) settings_.pushToTalk.shortcut = sequence.toString(QKeySequence::PortableText);

    if (updateCheckOnStartup_) settings_.updates.checkOnStartup = updateCheckOnStartup_->isChecked();
}

void SettingsDialog::accept() {
    stopTests();
    saveWidgets();
    QDialog::accept();
}

void SettingsDialog::reject() {
    stopTests();
    QDialog::reject();
}

} // namespace vibez::ui
