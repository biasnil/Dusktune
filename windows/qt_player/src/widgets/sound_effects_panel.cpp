#include "dusktune/widgets/sound_effects_panel.hpp"

#include "dusktune/app_info.hpp"
#include "dusktune/sound_effects.hpp"
#include "dusktune/widgets/click_seek_slider.hpp"
#include "dusktune/widgets/online_views.hpp"
#include "dusktune/widgets/settings_card.hpp"
#include "dusktune/widgets/toggle_switch.hpp"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace dusktune {

namespace {

constexpr int kDefaultSurroundAmount = 50;
constexpr int kDefaultWidth = 100;
constexpr int kDefaultReverbMix = 30;

// Saved by name, so the order of the buttons can change.
const QStringList kSurroundKeys{"Off", "Room", "Hall", "Stadium"};
const QStringList kReverbKeys{"Off", "SmallRoom", "LargeRoom", "Hall", "Plate"};

// The page is full of sliders: the wheel scrolls it rather than changing the sound on the way.
class PageSlider : public ClickSeekSlider
{
public:
    using ClickSeekSlider::ClickSeekSlider;

protected:
    void wheelEvent(QWheelEvent* event) override { event->ignore(); }
};

}

SoundEffectsPanel::SoundEffectsPanel(EffectsChain& effects, QWidget* parent) : QWidget(parent), m_effects(effects)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(400);
    connect(&m_saveTimer, &QTimer::timeout, this, &SoundEffectsPanel::save);

    const SettingsCard tone = AddSettingsSection(layout, tr("Bass and Volume"));
    m_bass = addSlider(tone, tr("Bass Boost"), tr("Bass Boost"), 0, static_cast<int>(ToneStage::kMaxBassBoostDb), 1);
    m_loudness = new ToggleSwitch();
    m_loudness->setAccessibleName(tr("Loudness"));
    connect(m_loudness, &QAbstractButton::toggled, this, &SoundEffectsPanel::changed);
    AddSettingsRow(tone, MakeSettingsRow(tr("Loudness"), m_loudness));
    AddSettingsFooter(layout, tr(
        "Loudness adds bass and treble when the volume slider is low, so quiet music still sounds full. "
        "Nothing changes at 100% and above."));

    const SettingsCard surround = AddSettingsSection(layout, tr("3D Surround"));
    m_surround = addPresets(surround, tr("3D Surround"), {tr("Off"), tr("Room"), tr("Hall"), tr("Stadium")});
    m_surroundAmount = addSlider(surround, tr("Amount"), tr("3D Surround amount"), 0, 100, 5);
    AddSettingsFooter(layout, tr("Makes headphones sound like the music is playing in a space around you."));

    const SettingsCard width = AddSettingsSection(layout, tr("Stereo Width"));
    m_width = addSlider(width, tr("Width"), tr("Stereo Width"), 0, 200, 5);
    AddSettingsFooter(layout, tr("0% is mono, 100% is the original, 200% is extra wide."));

    const SettingsCard reverb = AddSettingsSection(layout, tr("Reverb"));
    m_reverb = addPresets(reverb, tr("Reverb"),
                          {tr("Off"), tr("Small Room"), tr("Large Room"), tr("Hall"), tr("Plate")});
    m_reverbMix = addSlider(reverb, tr("Mix"), tr("Reverb mix"), 0, 100, 5);

    layout->addSpacing(14);
    auto* resetRow = new QHBoxLayout();
    QPushButton* reset = OnlineButton(tr("Reset Effects"));
    connect(reset, &QPushButton::clicked, this, [this]() {
        resetEffects();
        emit resetClicked();
    });
    resetRow->addWidget(reset);
    resetRow->addStretch();
    layout->addLayout(resetRow);

    const SettingsCard listening = AddSettingsSection(layout, tr("Listening"));
    m_mono = new ToggleSwitch();
    m_mono->setAccessibleName(tr("Mono"));
    connect(m_mono, &QAbstractButton::toggled, this, &SoundEffectsPanel::changed);
    AddSettingsRow(listening, MakeSettingsRow(tr("Mono"), m_mono));
    m_balance = addSlider(listening, tr("Balance"), tr("Balance"), -100, 100, 5);
    m_balance.slider->setObjectName("CenteredSlider");
    AddSettingsFooter(layout, tr(
        "Mono lets both ears hear the whole song. Useful with one earbud, or hearing in one ear. "
        "Reset Effects leaves these two alone."));

    load();
}

SoundEffectsPanel::~SoundEffectsPanel()
{
    if (m_saveTimer.isActive())
    {
        save();
    }
}

SoundEffectsPanel::SliderRow SoundEffectsPanel::addSlider(const SettingsCard& card, const QString& label,
                                                          const QString& accessibleName, int minimum, int maximum,
                                                          int step)
{
    SliderRow result;
    result.row = new QWidget();
    result.row->setMinimumHeight(46);
    auto* layout = new QHBoxLayout(result.row);
    layout->setContentsMargins(16, 8, 16, 8);
    layout->setSpacing(12);
    auto* name = new QLabel(label);
    name->setWordWrap(true);
    name->setFixedWidth(120);
    layout->addWidget(name);

    auto* slider = new PageSlider(Qt::Horizontal);
    slider->setRange(minimum, maximum);
    slider->setSingleStep(step);
    slider->setPageStep(step * 2);
    slider->setFocusPolicy(Qt::NoFocus); // the arrow keys stay the player's shortcuts
    slider->setAccessibleName(accessibleName);
    connect(slider, &QSlider::valueChanged, this, [this, slider, step](int value) {
        const int snapped = qRound(static_cast<double>(value) / step) * step;
        if (snapped != value)
        {
            slider->setValue(snapped); // comes back here
            return;
        }
        changed();
    });
    result.slider = slider;
    layout->addWidget(slider, 1);

    result.value = MakeValueLabel();
    result.value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    result.value->setMinimumWidth(56);
    layout->addWidget(result.value);
    AddSettingsRow(card, result.row);
    return result;
}

QButtonGroup* SoundEffectsPanel::addPresets(const SettingsCard& card, const QString& accessibleName,
                                            const QStringList& names)
{
    auto* row = new QWidget();
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(16, 10, 16, 10);
    layout->setSpacing(6);
    auto* group = new QButtonGroup(row);
    group->setExclusive(true);
    for (const QString& name : names)
    {
        QPushButton* pill = OnlinePill(name);
        pill->setAccessibleName(accessibleName + ": " + name);
        group->addButton(pill, static_cast<int>(group->buttons().size()));
        layout->addWidget(pill);
    }
    layout->addStretch();
    connect(group, &QButtonGroup::idClicked, this, &SoundEffectsPanel::changed);
    AddSettingsRow(card, row);
    return group;
}

void SoundEffectsPanel::load()
{
    m_loading = true;
    const QSettings settings = AppSettings();
    m_bass.slider->setValue(settings.value("bassBoostDb", 0).toInt());
    m_loudness->setChecked(settings.value("loudnessEnabled", false).toBool());
    const qsizetype surround = kSurroundKeys.indexOf(settings.value("surroundPreset").toString());
    m_surround->button(static_cast<int>(qMax<qsizetype>(0, surround)))->setChecked(true);
    m_surroundAmount.slider->setValue(settings.value("surroundAmountPercent", kDefaultSurroundAmount).toInt());
    m_width.slider->setValue(settings.value("stereoWidthPercent", kDefaultWidth).toInt());
    const qsizetype reverb = kReverbKeys.indexOf(settings.value("reverbPreset").toString());
    m_reverb->button(static_cast<int>(qMax<qsizetype>(0, reverb)))->setChecked(true);
    m_reverbMix.slider->setValue(settings.value("reverbMixPercent", kDefaultReverbMix).toInt());
    m_mono->setChecked(settings.value("monoAudio", false).toBool());
    m_balance.slider->setValue(settings.value("balancePercent", 0).toInt());
    m_loading = false;
    changed();
    m_saveTimer.stop(); // nothing new to write
}

void SoundEffectsPanel::save()
{
    m_saveTimer.stop();
    QSettings settings = AppSettings();
    settings.setValue("bassBoostDb", m_bass.slider->value());
    settings.setValue("loudnessEnabled", m_loudness->isChecked());
    settings.setValue("surroundPreset", kSurroundKeys.value(m_surround->checkedId()));
    settings.setValue("surroundAmountPercent", m_surroundAmount.slider->value());
    settings.setValue("stereoWidthPercent", m_width.slider->value());
    settings.setValue("reverbPreset", kReverbKeys.value(m_reverb->checkedId()));
    settings.setValue("reverbMixPercent", m_reverbMix.slider->value());
    settings.setValue("monoAudio", m_mono->isChecked());
    settings.setValue("balancePercent", m_balance.slider->value());
}

void SoundEffectsPanel::changed()
{
    if (m_loading)
    {
        return;
    }
    const int bass = m_bass.slider->value();
    const auto surround = static_cast<SurroundPreset>(m_surround->checkedId());
    const auto reverb = static_cast<ReverbPreset>(m_reverb->checkedId());
    const int balance = m_balance.slider->value();

    m_effects.tone().setBassBoost(static_cast<float>(bass));
    m_effects.tone().setLoudness(m_loudness->isChecked());
    m_effects.spatial().setSurround(surround, m_surroundAmount.slider->value() / 100.0f);
    m_effects.spatial().setWidth(m_width.slider->value() / 100.0f);
    m_effects.spatial().setReverb(reverb, m_reverbMix.slider->value() / 100.0f);
    m_effects.channels().setMono(m_mono->isChecked());
    m_effects.channels().setBalance(balance / 100.0f);

    const auto percent = [](int value) { return QString::number(value) + '%'; };
    m_bass.value->setText(bass == 0 ? tr("Off") : QString("+%1 dB").arg(bass));
    m_surroundAmount.value->setText(percent(m_surroundAmount.slider->value()));
    m_surroundAmount.row->setEnabled(surround != SurroundPreset::Off);
    m_width.value->setText(percent(m_width.slider->value()));
    m_reverbMix.value->setText(percent(m_reverbMix.slider->value()));
    m_reverbMix.row->setEnabled(reverb != ReverbPreset::Off);
    m_balance.value->setText(balance < 0   ? tr("L %1%").arg(-balance)
                             : balance > 0 ? tr("R %1%").arg(balance)
                                           : tr("Centre"));
    m_saveTimer.start();
}

void SoundEffectsPanel::resetEffects()
{
    m_loading = true;
    m_bass.slider->setValue(0);
    m_loudness->setChecked(false);
    m_surround->button(0)->setChecked(true);
    m_surroundAmount.slider->setValue(kDefaultSurroundAmount);
    m_width.slider->setValue(kDefaultWidth);
    m_reverb->button(0)->setChecked(true);
    m_reverbMix.slider->setValue(kDefaultReverbMix);
    m_loading = false;
    changed();
}

}
