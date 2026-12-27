#pragma once

#include <QTimer>
#include <QWidget>

class QAbstractButton;
class QButtonGroup;
class QLabel;
class QSlider;
class QVBoxLayout;

namespace dusktune {

class EffectsChain;
struct SettingsCard;

// Loads its own settings, applies them to the chain as they change, and saves them.
class SoundEffectsPanel : public QWidget
{
    Q_OBJECT

public:
    explicit SoundEffectsPanel(EffectsChain& effects, QWidget* parent = nullptr);
    ~SoundEffectsPanel() override;

public slots:
    // Everything but mono and balance: those are about the listener's ears, not the sound.
    void resetEffects();

signals:
    void resetClicked(); // for other effects on the page that "Reset Effects" should cover too

private:
    struct SliderRow
    {
        QWidget* row = nullptr;
        QSlider* slider = nullptr;
        QLabel* value = nullptr;
    };

    SliderRow addSlider(const SettingsCard& card, const QString& label, const QString& accessibleName, int minimum,
                        int maximum, int step);
    QButtonGroup* addPresets(const SettingsCard& card, const QString& accessibleName, const QStringList& names);
    void load();
    void save();
    void changed(); // applies the controls to the chain, updates the labels, saves soon

    EffectsChain& m_effects;
    QTimer m_saveTimer; // a dragged slider is written once it rests
    bool m_loading = false;

    SliderRow m_bass;
    QAbstractButton* m_loudness = nullptr;
    QButtonGroup* m_surround = nullptr;
    SliderRow m_surroundAmount;
    SliderRow m_width;
    QButtonGroup* m_reverb = nullptr;
    SliderRow m_reverbMix;
    QAbstractButton* m_mono = nullptr;
    SliderRow m_balance;
};

}
