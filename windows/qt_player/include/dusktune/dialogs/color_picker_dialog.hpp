#pragma once

#include <QColor>
#include <QDialog>

class QLabel;
class QLineEdit;
class QPushButton;

namespace dusktune {

class ShadeField;
class HueBar;

// The sample shows both modes, as either may make the colour more readable.
class ColorPickerDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ColorPickerDialog(const QColor& start, QWidget* parent = nullptr);

    QColor color() const { return m_color; }

private:
    void setColor(const QColor& color, bool fromHexField);
    void updateSamples();

    QColor m_color;
    ShadeField* m_shades = nullptr;
    HueBar* m_hue = nullptr;
    QLineEdit* m_hex = nullptr;
    QPushButton* m_useButton = nullptr;
    QLabel* m_samples[2] = {}; // dark, light
};

}
