#pragma once

#include <QColor>
#include <QString>
#include <QVector>

#include <initializer_list>

// The accent colours of Settings > Appearance, kept readable by WCAG contrast rules.
namespace dusktune::theme {

struct AccentSwatch
{
    QColor color;
    QString name; // translated; what a screen reader says
};

QVector<AccentSwatch> accentSwatches();

// A chosen accent, made to work in dark or light mode.
struct AccentTones
{
    QColor accent;
    QColor accentHover;
    QColor accentText; // text and icons on top of the accent
};

// `seed` itself if it has 4.5:1 (WCAG AA) as text on every one of `backgrounds` and under accentText.
// Otherwise the same hue, made lighter (dark mode) or darker (light mode) until it has.
AccentTones accentTones(const QColor& seed, bool dark, std::initializer_list<QColor> backgrounds);

// WCAG contrast ratio of two opaque colours, 1..21.
double contrastRatio(const QColor& a, const QColor& b);

// Black or white, whichever reads better on `background`.
QColor readableOn(const QColor& background);

}
