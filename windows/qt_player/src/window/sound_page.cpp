#include "dusktune/player_window.hpp"
#include "window_parts.hpp"

#include "dusktune/device_sound.hpp"
#include "dusktune/device_sound_controller.hpp"
#include "dusktune/headphone_profiles.hpp"
#include "dusktune/limiter_settings.hpp"
#include "dusktune/output_device_monitor.hpp"
#include "dusktune/widgets/headphone_section.hpp"
#include "dusktune/widgets/karaoke_card.hpp"
#include "dusktune/widgets/online_views.hpp"
#include "dusktune/widgets/sound_effects_panel.hpp"

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

// Sound page: equalizer, effects, headphones, a sound per output device
namespace dusktune {

namespace {

// dB for 31/62/125/250/500/1K/2K/4K/8K/16K: the usual genre shapes, nothing measured.
const QVector<QPair<QString, QVector<float>>>& EqPresets()
{
    static const QVector<QPair<QString, QVector<float>>> presets = {
        {QT_TR_NOOP("Rock"),         {5, 4, 3, 0, -2, -1, 0, 2, 3, 4}},
        {QT_TR_NOOP("Pop"),          {-1, 1, 3, 4, 3, 0, -1, -1, -1, -1}},
        {QT_TR_NOOP("Jazz"),         {3, 2, 1, 2, -1, -1, 0, 1, 2, 3}},
        {QT_TR_NOOP("Classical"),    {4, 3, 2, 1, -1, -2, -2, 0, 2, 3}},
        {QT_TR_NOOP("Dance"),        {6, 5, 2, 0, 0, -3, -3, 0, 3, 4}},
        {QT_TR_NOOP("Hip-Hop"),      {6, 5, 3, 1, -1, -1, 0, 1, 2, 3}},
        {QT_TR_NOOP("Blues"),        {3, 2, 0, -1, 0, 1, 2, 2, 1, 1}},
        {QT_TR_NOOP("Vocal Boost"),  {-2, -2, -1, 1, 3, 4, 3, 1, 0, -1}},
    };
    return presets;
}

// Settings-style cards in one readable column. `column` is where they go.
QScrollArea* MakeCardPage(QVBoxLayout** column)
{
    auto* content = new QWidget();
    auto* row = new QHBoxLayout(content);
    row->setContentsMargins(0, 0, 12, 24);
    auto* cards = new QWidget();
    cards->setMaximumWidth(760);
    *column = new QVBoxLayout(cards);
    (*column)->setContentsMargins(0, 0, 0, 0);
    (*column)->setSpacing(0);
    row->addWidget(cards, 1);
    row->addStretch(0);
    return MakePageScroll(content);
}

} // namespace

QWidget* PlayerWindow::buildSoundTab()
{
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(14);
    auto* pills = new QHBoxLayout();
    pills->setSpacing(6);
    layout->addLayout(pills);
    m_soundPages = new QStackedWidget();
    layout->addWidget(m_soundPages, 1);
    m_soundModes = new QButtonGroup(page);
    m_soundModes->setExclusive(true);
    auto addPage = [&](const QString& name, QWidget* content) {
        QPushButton* pill = OnlinePill(name);
        m_soundModes->addButton(pill, m_soundPages->count());
        pills->addWidget(pill);
        m_soundPages->addWidget(content);
    };
    addPage(tr("Equalizer"), buildEqualizerTab());
    addPage(tr("Effects"), buildEffectsPage());
    addPage(tr("Headphones"), buildHeadphonesPage());
    pills->addStretch();
    m_soundModes->button(0)->setChecked(true);
    connect(m_soundModes, &QButtonGroup::idClicked, m_soundPages, &QStackedWidget::setCurrentIndex);
    return page;
}

QWidget* PlayerWindow::buildEffectsPage()
{
    QVBoxLayout* column = nullptr;
    QScrollArea* page = MakeCardPage(&column);

    auto* effects = new SoundEffectsPanel(m_engine.effects());
    column->addWidget(effects);
    AddLimiterCard(column, m_engine.effects().limiter());
    const std::function<void()> resetKaraoke = AddKaraokeCard(column, m_engine.effects().karaoke());
    connect(effects, &SoundEffectsPanel::resetClicked, this, resetKaraoke);
    addSkipSilenceCard(column);

    column->addStretch();
    return page;
}

QWidget* PlayerWindow::buildHeadphonesPage()
{
    QVBoxLayout* column = nullptr;
    QScrollArea* page = MakeCardPage(&column);

    m_headphoneSection = new HeadphoneSection();
    column->addWidget(m_headphoneSection);
    auto applyCorrection = [this]() {
        ApplyHeadphoneProfile(m_engine.effects().headphones(), m_headphoneSection->profileId());
        if (m_deviceSound)
        {
            m_deviceSound->headphoneProfileChanged();
        }
    };
    connect(m_headphoneSection, &HeadphoneSection::profileChanged, this, applyCorrection);
    applyCorrection();

    setupDeviceSound(column);

    column->addStretch();
    return page;
}

QWidget* PlayerWindow::buildEqualizerTab()
{
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(buildEqualizerSection());
    return scroll;
}

QWidget* PlayerWindow::buildEqualizerSection()
{
    auto* section = new QWidget();
    auto* sectionLayout = new QVBoxLayout(section);
    sectionLayout->setContentsMargins(16, 16, 16, 16);

    auto* headerRow = new QHBoxLayout();
    headerRow->addWidget(sectionHeader(tr("Equalizer")));
    headerRow->addStretch();
    m_eqEnabledCheckbox = new QCheckBox(tr("Enabled"));
    connect(m_eqEnabledCheckbox, &QCheckBox::toggled, this, &PlayerWindow::onEqEnabledToggled);
    headerRow->addWidget(m_eqEnabledCheckbox);
    sectionLayout->addLayout(headerRow);

    if (!m_engine.isEqualizerAvailable())
    {
        sectionLayout->addWidget(new QLabel(tr("Equalizer unavailable -- the audio engine couldn't set it up.")));
        m_eqEnabledCheckbox->setEnabled(false);
        sectionLayout->addStretch();
        return section;
    }

    sectionLayout->addSpacing(12);

    auto* bandsRow = new QHBoxLayout();
    bandsRow->setSpacing(24);
    for (int i = 0; i < AudioEngine::kEqBandCount; ++i)
    {
        auto* bandColumn = new QVBoxLayout();
        bandColumn->setSpacing(8);

        // Above the slider: over the handle, the text sat on the slider's line.
        auto* valueLabel = new QLabel("0.0");
        valueLabel->setObjectName("EqValue");
        valueLabel->setAlignment(Qt::AlignCenter);
        valueLabel->setMinimumWidth(40);
        m_eqBandValueLabels << valueLabel;
        bandColumn->addWidget(valueLabel, 0, Qt::AlignHCenter);

        auto* slider = new QSlider(Qt::Vertical);
        slider->setRange(-150, 150); // tenths of a dB: -15.0..+15.0
        slider->setValue(0);
        slider->setMinimumHeight(220);
        int bandIndex = i;
        connect(slider, &QSlider::valueChanged, this, [this, bandIndex](int value) { onEqBandChanged(bandIndex, value); });
        m_eqBandSliders << slider;

        bandColumn->addWidget(slider, 1, Qt::AlignHCenter);

        float freq = AudioEngine::equalizerBandFrequency(i);
        QString freqText = freq >= 1000.0f ? QString("%1K").arg(freq / 1000.0f, 0, 'g', 2) : QString::number(static_cast<int>(freq));
        auto* freqLabel = new QLabel(freqText);
        freqLabel->setObjectName("MutedLabel");
        freqLabel->setAlignment(Qt::AlignCenter);
        bandColumn->addWidget(freqLabel);

        bandsRow->addLayout(bandColumn);
    }
    sectionLayout->addLayout(bandsRow);

    sectionLayout->addSpacing(16);

    auto* presetRow = new QHBoxLayout();
    presetRow->addWidget(new QLabel(tr("Preset")));
    m_eqPresetCombo = new QComboBox();
    m_eqPresetCombo->addItem(tr("Custom"));
    for (const auto& preset : EqPresets())
    {
        m_eqPresetCombo->addItem(tr(preset.first.toUtf8().constData()));
    }
    connect(m_eqPresetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &PlayerWindow::applyEqPreset);
    presetRow->addWidget(m_eqPresetCombo, 1);
    sectionLayout->addLayout(presetRow);

    sectionLayout->addSpacing(16);

    auto* postGainRow = new QHBoxLayout();
    postGainRow->addWidget(new QLabel(tr("Post-gain")));
    m_eqPostGainValueLabel = new QLabel("0.0dB");
    postGainRow->addWidget(m_eqPostGainValueLabel);
    sectionLayout->addLayout(postGainRow);

    m_eqPostGainSlider = new QSlider(Qt::Horizontal);
    m_eqPostGainSlider->setRange(-150, 150);
    m_eqPostGainSlider->setValue(0);
    connect(m_eqPostGainSlider, &QSlider::valueChanged, this, &PlayerWindow::onEqPostGainChanged);
    sectionLayout->addWidget(m_eqPostGainSlider);

    auto* resetButton = new QPushButton(tr("Reset Equalizer"));
    connect(resetButton, &QPushButton::clicked, this, &PlayerWindow::resetEqualizer);
    sectionLayout->addWidget(resetButton);

    sectionLayout->addStretch();

    return section;
}

void PlayerWindow::applyEqPreset(int index)
{
    const auto& presets = EqPresets();
    if (index <= 0 || index > presets.size())
    {
        return; // "Custom": nothing to apply
    }

    const QVector<float>& gains = presets[index - 1].second;
    for (int i = 0; i < m_eqBandSliders.size() && i < gains.size(); ++i)
    {
        m_eqBandSliders[i]->setValue(static_cast<int>(gains[i] * 10.0f)); // fires onEqBandChanged
    }
}

void PlayerWindow::onEqEnabledToggled(bool checked)
{
    m_engine.setEqualizerEnabled(checked);
    for (QSlider* slider : m_eqBandSliders)
    {
        slider->setEnabled(checked);
    }
    if (m_eqPostGainSlider)
    {
        m_eqPostGainSlider->setEnabled(checked);
    }
}

void PlayerWindow::onEqBandChanged(int bandIndex, int sliderValue)
{
    float gainDb = sliderValue / 10.0f;
    m_engine.setEqualizerBandGain(bandIndex, gainDb);
    m_eqBandValueLabels[bandIndex]->setText(QString("%1%2").arg(gainDb > 0.0f ? "+" : "").arg(gainDb, 0, 'f', 1));
}

void PlayerWindow::onEqPostGainChanged(int sliderValue)
{
    m_eqPostGainDb = sliderValue / 10.0f;
    m_eqPostGainValueLabel->setText(QString("%1dB").arg(m_eqPostGainDb, 0, 'f', 1));
    applyVolume(); // part of the volume, see baseVolumeFor()
}

void PlayerWindow::resetEqualizer()
{
    if (m_eqPresetCombo)
    {
        m_eqPresetCombo->setCurrentIndex(0); // "Custom": doesn't change any gains
    }
    for (QSlider* slider : m_eqBandSliders)
    {
        slider->setValue(0); // onEqBandChanged updates the engine and the label
    }
    if (m_eqPostGainSlider)
    {
        m_eqPostGainSlider->setValue(0); // triggers onEqPostGainChanged
    }
}

// The equalizer page and the headphone correction have to exist already.
void PlayerWindow::setupDeviceSound(QVBoxLayout* page)
{
    m_deviceSound = new DeviceSoundController(this);
    m_deviceSound->readEq = [this](DeviceSound& sound) { readEqInto(sound); };
    m_deviceSound->applyEq = [this](const DeviceSound& sound) { applyEqFrom(sound); };
    m_deviceSound->headphoneProfileId = [this]() { return m_headphoneSection->profileId(); };
    m_deviceSound->setHeadphoneProfileId = [this](const QString& id) { m_headphoneSection->setProfileId(id); };
    m_deviceSound->headphoneProfileName = [](const QString& id) {
        const auto profile = ParseHeadphoneProfile(id);
        return profile ? profile->name : QString();
    };
    m_deviceSound->addCard(page);
    connect(m_deviceSound, &DeviceSoundController::enabledChanged, this, [this](bool on) { m_engine.setHoldAfterReroute(on); });
    m_engine.setHoldAfterReroute(m_deviceSound->isEnabled());

    if (m_eqPostGainSlider) // there's an equalizer
    {
        connect(m_eqEnabledCheckbox, &QCheckBox::toggled, m_deviceSound, &DeviceSoundController::eqChanged);
        for (QSlider* slider : m_eqBandSliders)
        {
            connect(slider, &QSlider::valueChanged, m_deviceSound, &DeviceSoundController::eqChanged);
        }
        connect(m_eqPostGainSlider, &QSlider::valueChanged, m_deviceSound, &DeviceSoundController::eqChanged);
    }

    m_outputMonitor = new OutputDeviceMonitor(this);
    connect(m_outputMonitor, &OutputDeviceMonitor::changed, this, [this]() { m_deviceSound->setDevice(m_outputMonitor->device()); });
    m_outputCheckTimer = new QTimer(this);
    m_outputCheckTimer->setSingleShot(true);
    connect(m_outputCheckTimer, &QTimer::timeout, this, &PlayerWindow::checkOutput);
    connect(m_outputMonitor, &OutputDeviceMonitor::refreshed, this, [this]() {
        m_outputChecksLeft = 5;
        m_outputCheckTimer->start(300); // the engine moves by itself; this is for when it couldn't
    });
}

void PlayerWindow::checkOutput()
{
    if (m_outputMonitor->device() && !m_engine.ensureOutputRunning() && --m_outputChecksLeft > 0)
    {
        m_outputCheckTimer->start(1000); // a Bluetooth device can take a while to be ready
    }
}

void PlayerWindow::readEqInto(DeviceSound& sound) const
{
    if (!m_eqPostGainSlider)
    {
        return;
    }
    sound.eqEnabled = m_eqEnabledCheckbox->isChecked();
    sound.eqBands.clear();
    for (const QSlider* slider : m_eqBandSliders)
    {
        sound.eqBands << slider->value();
    }
    sound.eqPostGain = m_eqPostGainSlider->value();
}

void PlayerWindow::applyEqFrom(const DeviceSound& sound)
{
    if (!m_eqPostGainSlider)
    {
        return;
    }
    // Off first or on last, so a half-moved curve isn't heard.
    if (!sound.eqEnabled)
    {
        m_eqEnabledCheckbox->setChecked(false);
    }
    for (int i = 0; i < m_eqBandSliders.size(); ++i)
    {
        m_eqBandSliders[i]->setValue(sound.eqBands.value(i, 0));
    }
    m_eqPostGainSlider->setValue(sound.eqPostGain);
    m_eqEnabledCheckbox->setChecked(sound.eqEnabled);

    // The preset this curve is, or Custom, not the last device's.
    const auto& presets = EqPresets();
    int shown = 0;
    for (int i = 0; i < presets.size() && shown == 0; ++i)
    {
        bool same = true;
        for (int band = 0; band < m_eqBandSliders.size(); ++band)
        {
            same = same && m_eqBandSliders[band]->value() == static_cast<int>(presets[i].second.value(band) * 10.0f);
        }
        shown = same ? i + 1 : 0;
    }
    const QSignalBlocker blocker(m_eqPresetCombo);
    m_eqPresetCombo->setCurrentIndex(shown);
}

} // namespace dusktune
