#pragma once

#include <QAbstractButton>

namespace dusktune {

// Drop-in for a QCheckBox. Colours come from the palette.
class ToggleSwitch : public QAbstractButton
{
public:
    explicit ToggleSwitch(QWidget* parent = nullptr);

    QSize sizeHint() const override { return QSize(46, 26); }

protected:
    void paintEvent(QPaintEvent* event) override;
};

}
