#include "dusktune/widgets/karaoke_card.hpp"
#include "dusktune/app_info.hpp"
#include "dusktune/karaoke.hpp"
#include "dusktune/translations.hpp"
#include "dusktune/widgets/click_seek_slider.hpp"
#include "dusktune/widgets/online_views.hpp"
#include "dusktune/widgets/settings_card.hpp"
#include "dusktune/widgets/toggle_switch.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace dusktune {

namespace {

constexpr char kVocalsKey[] = "karaokeRemoveVocals";
constexpr char kStrengthKey[] = "karaokeVocalStrength";
constexpr char kSemitonesKey[] = "karaokeKey";

// The wheel over a slider scrolls the page: it must not change the song's key.
class PageSlider : public ClickSeekSlider
{
public:
    using ClickSeekSlider::ClickSeekSlider;

protected:
    void wheelEvent(QWheelEvent* event) override { event->ignore(); }
};

void Save(const char* key, const QVariant& value)
{
    QSettings settings = AppSettings();
    settings.setValue(key, value);
}

// `changed` runs at every step; the setting is only written once the mouse lets go.
template <typename Changed>
void ConnectSlider(QSlider* slider, const char* key, Changed changed)
{
    QObject::connect(slider, &QSlider::valueChanged, slider, [slider, key, changed](int value) {
        changed(value);
        if (!slider->isSliderDown())
        {
            Save(key, value);
        }
    });
    QObject::connect(slider, &QSlider::sliderReleased, slider, [slider, key]() { Save(key, slider->value()); });
}

QString KeyText(int semitones)
{
    return semitones > 0 ? QString("+%1").arg(semitones)
        : semitones < 0  ? QString(QChar(0x2212)) + QString::number(-semitones)
                         : QString("0");
}

}

std::function<void()> AddKaraokeCard(QVBoxLayout* page, KaraokeStage& stage)
{
    const QSettings settings = AppSettings();
    const bool remove = settings.value(kVocalsKey, false).toBool();
    const int strength = qBound(0, settings.value(kStrengthKey, 100).toInt(), 100);
    const int semitones = qBound(-KaraokeStage::kMaxKey, settings.value(kSemitonesKey, 0).toInt(), KaraokeStage::kMaxKey);

    const SettingsCard card = AddSettingsSection(page, Tr("Karaoke"));

    auto* vocals = new ToggleSwitch();
    vocals->setChecked(remove);
    vocals->setAccessibleName(Tr("Remove vocals"));
    AddSettingsRow(card, MakeSettingsRow(Tr("Remove vocals"), vocals));

    auto sliderRow = [&card](const QString& name, int minimum, int maximum, int value, QHBoxLayout** top) {
        auto* row = new QWidget();
        auto* layout = new QVBoxLayout(row);
        layout->setContentsMargins(16, 10, 16, 12);
        layout->setSpacing(8);
        *top = new QHBoxLayout();
        (*top)->setSpacing(12);
        (*top)->addWidget(new QLabel(name), 1);
        layout->addLayout(*top);
        auto* slider = new PageSlider(Qt::Horizontal);
        slider->setRange(minimum, maximum);
        slider->setValue(value);
        slider->setAccessibleName(name);
        slider->setFocusPolicy(Qt::NoFocus); // the arrow keys stay the player's shortcuts
        layout->addWidget(slider);
        AddSettingsRow(card, row);
        return slider;
    };

    QHBoxLayout* top = nullptr;
    QSlider* strengthSlider = sliderRow(Tr("Vocal removal strength"), 0, 100, strength, &top);
    strengthSlider->setEnabled(remove);
    QLabel* strengthValue = MakeValueLabel();
    strengthValue->setText(QString("%1%").arg(strength));
    top->addWidget(strengthValue);

    QSlider* keySlider = sliderRow(Tr("Key"), -KaraokeStage::kMaxKey, KaraokeStage::kMaxKey, semitones, &top);
    keySlider->setPageStep(1);
    auto* resetKey = OnlineButton(Tr("Reset"), "LinkButton");
    resetKey->setAccessibleName(Tr("Reset key"));
    resetKey->setEnabled(semitones != 0);
    top->addWidget(resetKey);
    QLabel* keyValue = MakeValueLabel();
    keyValue->setText(KeyText(semitones));
    keyValue->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    keyValue->setMinimumWidth(28); // "-12" and "0" leave the button where it is
    top->addWidget(keyValue);

    AddSettingsFooter(page, Tr(
        "Takes out the voice in the middle of a stereo song, so you can sing along. Works best on studio songs; a "
        "little of the voice, or its echo, may remain. Mono songs play as they are. Key moves the music up or down "
        "in semitones without changing its speed."));

    KaraokeStage* karaoke = &stage;
    auto applyVocals = [karaoke, vocals, strengthSlider]() {
        karaoke->setVocalRemoval(vocals->isChecked() ? strengthSlider->value() / 100.0f : 0.0f);
    };
    QObject::connect(vocals, &QAbstractButton::toggled, vocals, [applyVocals, strengthSlider](bool on) {
        strengthSlider->setEnabled(on);
        applyVocals();
        Save(kVocalsKey, on);
    });
    ConnectSlider(strengthSlider, kStrengthKey, [applyVocals, strengthValue](int value) {
        strengthValue->setText(QString("%1%").arg(value));
        applyVocals();
    });
    ConnectSlider(keySlider, kSemitonesKey, [karaoke, keyValue, resetKey](int value) {
        keyValue->setText(KeyText(value));
        resetKey->setEnabled(value != 0);
        karaoke->setKey(value);
    });
    QObject::connect(resetKey, &QPushButton::clicked, keySlider, [keySlider]() { keySlider->setValue(0); });

    applyVocals();
    karaoke->setKey(semitones);
    return [vocals, keySlider]() {
        vocals->setChecked(false);
        keySlider->setValue(0);
    };
}

}
