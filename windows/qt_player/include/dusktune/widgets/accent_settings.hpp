#pragma once

#include <QAbstractButton>
#include <QColor>
#include <QObject>
#include <QVector>

class QComboBox;
class QWidget;

namespace dusktune {

struct SettingsCard;
class ToggleSwitch;
class WindowsAccent;

// Ticked while it's the chosen colour.
class ColorSwatch : public QAbstractButton
{
public:
    explicit ColorSwatch(const QColor& color, QWidget* parent = nullptr);

    void setColor(const QColor& color); // invalid: a "+", for picking one
    QColor color() const { return m_color; }

    QSize sizeHint() const override { return QSize(32, 32); }

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override; // Enter: Space is play / pause

private:
    QColor m_color;
};

// Settings > Appearance: loads and saves "Pure black" and the accent, and gives them to theme::setLook().
class AccentSettings : public QObject
{
    Q_OBJECT

public:
    explicit AccentSettings(QWidget* window);

    void addRows(const SettingsCard& card);
    void setThemeMode(int mode); // 0 = System, 1 = Light, 2 = Dark: Light has no pure black

signals:
    void lookChanged(); // theme::look() is new: the app should repaint

private:
    enum Source { Default, Windows, Custom }; // stored as numbers

    void apply();
    void choose(const QColor& color);
    void pickColor();
    void updateRows();

    QWidget* m_window;
    WindowsAccent* m_windowsAccent;
    bool m_pureBlack = false;
    Source m_source = Default;
    QColor m_custom;

    QWidget* m_blackRow = nullptr;
    QComboBox* m_sourceCombo = nullptr;
    QWidget* m_swatchRow = nullptr;
    QVector<ColorSwatch*> m_swatches;
    ColorSwatch* m_ownSwatch = nullptr; // a picked colour that isn't one of the others
};

}
