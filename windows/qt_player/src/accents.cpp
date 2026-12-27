#include "dusktune/accents.hpp"

#include <QCoreApplication>

#include <algorithm>
#include <cmath>

namespace dusktune::theme {

namespace {

constexpr double kMinContrast = 4.5;

double Luminance(const QColor& color)
{
    auto channel = [](int value) {
        const double c = value / 255.0;
        return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * channel(color.red()) + 0.7152 * channel(color.green()) + 0.0722 * channel(color.blue());
}

struct Hsl
{
    double h = 0.0; // 0..360
    double s = 0.0; // 0..1
    double l = 0.0; // 0..1
};

Hsl ToHsl(const QColor& color)
{
    const double r = color.red() / 255.0;
    const double g = color.green() / 255.0;
    const double b = color.blue() / 255.0;
    const double high = std::max({r, g, b});
    const double low = std::min({r, g, b});
    const double d = high - low;
    Hsl out;
    out.l = (high + low) / 2;
    // Near black or white the formula calls almost-grey fully saturated: #050304 would turn bright pink.
    if (d < 0.04)
    {
        return out;
    }
    out.s = out.l > 0.5 ? d / (2 - high - low) : d / (high + low);
    if (high == r)
    {
        out.h = (g - b) / d + (g < b ? 6 : 0);
    }
    else if (high == g)
    {
        out.h = (b - r) / d + 2;
    }
    else
    {
        out.h = (r - g) / d + 4;
    }
    out.h *= 60;
    return out;
}

QColor FromHsl(double h, double s, double l)
{
    const double c = (1 - std::abs(2 * l - 1)) * s;
    const double x = c * (1 - std::abs(std::fmod(h / 60, 2.0) - 1));
    const double m = l - c / 2;
    double r = c, g = 0, b = x;
    if (h < 60)       { r = c; g = x; b = 0; }
    else if (h < 120) { r = x; g = c; b = 0; }
    else if (h < 180) { r = 0; g = c; b = x; }
    else if (h < 240) { r = 0; g = x; b = c; }
    else if (h < 300) { r = x; g = 0; b = c; }
    auto byte = [m](double v) { return std::clamp(static_cast<int>(std::lround((v + m) * 255)), 0, 255); };
    return QColor(byte(r), byte(g), byte(b));
}

}

double contrastRatio(const QColor& a, const QColor& b)
{
    const double la = Luminance(a);
    const double lb = Luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

QColor readableOn(const QColor& background)
{
    const QColor white(255, 255, 255);
    const QColor black(0, 0, 0);
    return contrastRatio(background, white) >= contrastRatio(background, black) ? white : black;
}

AccentTones accentTones(const QColor& seed, bool dark, std::initializer_list<QColor> backgrounds)
{
    const Hsl hsl = ToHsl(seed);
    AccentTones tones;
    tones.accentText = dark ? FromHsl(hsl.h, hsl.s, 0.12) : QColor(255, 255, 255);

    auto readable = [&](const QColor& accent) {
        return contrastRatio(accent, tones.accentText) >= kMinContrast
            && std::all_of(backgrounds.begin(), backgrounds.end(),
                           [&](const QColor& background) { return contrastRatio(accent, background) >= kMinContrast; });
    };

    double l = hsl.l;
    tones.accent = QColor(seed.red(), seed.green(), seed.blue());
    if (!readable(tones.accent))
    {
        l = dark ? 0.70 : 0.45;
        tones.accent = FromHsl(hsl.h, hsl.s, l);
        while (!readable(tones.accent) && l > 0.02 && l < 0.98)
        {
            l += dark ? 0.01 : -0.01;
            tones.accent = FromHsl(hsl.h, hsl.s, l);
        }
    }
    // Hovering moves further from the background, so it never loses contrast.
    tones.accentHover = FromHsl(hsl.h, hsl.s, dark ? std::min(1.0, l + 0.06) : std::max(0.0, l - 0.06));
    return tones;
}

QVector<AccentSwatch> accentSwatches()
{
    auto tr = [](const char* text) { return QCoreApplication::translate("AccentSwatches", text); };
    return {
        {QColor(0x0A, 0x84, 0xFF), tr("Blue")},
        {QColor(0x39, 0x49, 0xAB), tr("Indigo")},
        {QColor(0x7E, 0x57, 0xC2), tr("Purple")},
        {QColor(0xE9, 0x1E, 0x63), tr("Pink")},
        {QColor(0xE5, 0x39, 0x35), tr("Red")},
        {QColor(0xFB, 0x8C, 0x00), tr("Orange")},
        {QColor(0xFF, 0xB3, 0x00), tr("Amber")},
        {QColor(0x43, 0xA0, 0x47), tr("Green")},
        {QColor(0x00, 0x89, 0x7B), tr("Teal")},
        {QColor(0x00, 0xAC, 0xC1), tr("Cyan")},
    };
}

}
