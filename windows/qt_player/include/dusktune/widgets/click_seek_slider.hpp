#pragma once

#include <QSlider>

namespace dusktune {

// Clicking the groove jumps to that position; a plain QSlider only moves one page step.
class ClickSeekSlider : public QSlider
{
    Q_OBJECT

public:
    explicit ClickSeekSlider(Qt::Orientation orientation, QWidget* parent = nullptr);

    // A-B repeat, horizontal only: ticks at `a` and `b`, the span between them tinted.
    // b < 0: only A so far; a < 0 clears them.
    void setRangeMarkers(int a, int b, const QColor& color);

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    int m_markerA = -1;
    int m_markerB = -1;
    QColor m_markerColor;
};

}