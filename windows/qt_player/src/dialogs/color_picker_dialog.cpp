#include "dusktune/dialogs/color_picker_dialog.hpp"
#include "dusktune/theme.hpp"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

#include <functional>

namespace dusktune {

namespace {

constexpr qreal kKnob = 7.0; // radius; also the margin that keeps it inside the widget

void DrawKnob(QPainter& p, const QPointF& at, const QColor& fill)
{
    p.setPen(QPen(QColor(0, 0, 0, 120), 1));
    p.setBrush(Qt::white);
    p.drawEllipse(at, kKnob, kKnob);
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawEllipse(at, kKnob - 2.5, kKnob - 2.5);
}

}

// Saturation across, brightness up. Arrow keys move it too.
class ShadeField : public QWidget
{
public:
    std::function<void()> onMoved;

    ShadeField()
    {
        setMinimumSize(260, 170);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::CrossCursor);
    }

    int hue = 0;           // 0..359
    qreal saturation = 0;  // 0..1
    qreal value = 0;       // 0..1

    QColor color() const { return QColor::fromHsvF(hue / 360.0, saturation, value).toRgb(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF r = area();
        QPainterPath shape;
        shape.addRoundedRect(r, 8, 8);
        QLinearGradient across(r.topLeft(), r.topRight());
        across.setColorAt(0, Qt::white);
        across.setColorAt(1, QColor::fromHsv(hue, 255, 255));
        p.fillPath(shape, across);
        QLinearGradient down(r.topLeft(), r.bottomLeft());
        down.setColorAt(0, QColor(0, 0, 0, 0));
        down.setColorAt(1, Qt::black);
        p.fillPath(shape, down);
        p.setPen(QPen(palette().color(hasFocus() ? QPalette::WindowText : QPalette::AlternateBase), hasFocus() ? 2 : 1));
        p.setBrush(Qt::NoBrush);
        p.drawPath(shape);
        DrawKnob(p, QPointF(r.left() + saturation * r.width(), r.bottom() - value * r.height()), color());
    }

    void mousePressEvent(QMouseEvent* event) override { moveTo(event->position()); }
    void mouseMoveEvent(QMouseEvent* event) override { moveTo(event->position()); }

    void keyPressEvent(QKeyEvent* event) override
    {
        const qreal step = event->modifiers() & Qt::ShiftModifier ? 0.1 : 0.01;
        switch (event->key())
        {
            case Qt::Key_Left:  moveBy(-step, 0); break;
            case Qt::Key_Right: moveBy(step, 0); break;
            case Qt::Key_Up:    moveBy(0, step); break;
            case Qt::Key_Down:  moveBy(0, -step); break;
            default: QWidget::keyPressEvent(event);
        }
    }

private:
    QRectF area() const { return QRectF(rect()).adjusted(kKnob, kKnob, -kKnob, -kKnob); }

    void moveTo(const QPointF& at)
    {
        const QRectF r = area();
        saturation = qBound(0.0, (at.x() - r.left()) / r.width(), 1.0);
        value = qBound(0.0, (r.bottom() - at.y()) / r.height(), 1.0);
        update();
        onMoved();
    }

    void moveBy(qreal ds, qreal dv)
    {
        saturation = qBound(0.0, saturation + ds, 1.0);
        value = qBound(0.0, value + dv, 1.0);
        update();
        onMoved();
    }
};

class HueBar : public QWidget
{
public:
    std::function<void()> onMoved;

    HueBar()
    {
        setFixedHeight(26);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
    }

    int hue = 0;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF bar(kKnob, height() / 2.0 - 5, width() - 2 * kKnob, 10);
        QLinearGradient rainbow(bar.topLeft(), bar.topRight());
        for (int i = 0; i <= 6; ++i)
        {
            rainbow.setColorAt(i / 6.0, QColor::fromHsv(qMin(i * 60, 359), 255, 255));
        }
        p.setPen(hasFocus() ? QPen(palette().color(QPalette::WindowText), 2) : QPen(Qt::NoPen));
        p.setBrush(rainbow);
        p.drawRoundedRect(bar, 5, 5);
        DrawKnob(p, QPointF(bar.left() + hue / 359.0 * bar.width(), bar.center().y()), QColor::fromHsv(hue, 255, 255));
    }

    void mousePressEvent(QMouseEvent* event) override { moveTo(event->position().x()); }
    void mouseMoveEvent(QMouseEvent* event) override { moveTo(event->position().x()); }

    void keyPressEvent(QKeyEvent* event) override
    {
        const int step = event->modifiers() & Qt::ShiftModifier ? 15 : 1;
        if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Down)
        {
            set(hue - step);
        }
        else if (event->key() == Qt::Key_Right || event->key() == Qt::Key_Up)
        {
            set(hue + step);
        }
        else
        {
            QWidget::keyPressEvent(event);
        }
    }

private:
    void moveTo(qreal x) { set(qRound((x - kKnob) / (width() - 2 * kKnob) * 359)); }

    void set(int value)
    {
        hue = qBound(0, value, 359);
        update();
        onMoved();
    }
};

ColorPickerDialog::ColorPickerDialog(const QColor& start, QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("Pick a colour"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18, 18, 18, 16);
    layout->setSpacing(10);

    m_shades = new ShadeField();
    m_shades->setAccessibleName(tr("Shade"));
    m_shades->onMoved = [this]() { setColor(m_shades->color(), false); };
    layout->addWidget(m_shades, 1);

    m_hue = new HueBar();
    m_hue->setAccessibleName(tr("Hue"));
    m_hue->onMoved = [this]() {
        m_shades->hue = m_hue->hue;
        m_shades->update();
        setColor(m_shades->color(), false);
    };
    layout->addWidget(m_hue);

    auto* row = new QHBoxLayout();
    row->setSpacing(10);
    m_hex = new QLineEdit();
    m_hex->setAccessibleName(tr("Colour code"));
    m_hex->setMaxLength(7);
    m_hex->setFixedWidth(100);
    connect(m_hex, &QLineEdit::textEdited, this, [this](const QString& text) {
        static const QRegularExpression kHex(QStringLiteral("^#?([0-9a-fA-F]{6})$"));
        const QRegularExpressionMatch match = kHex.match(text.trimmed());
        m_useButton->setEnabled(match.hasMatch()); // half a code would quietly keep the colour before it
        if (match.hasMatch())
        {
            setColor(QColor("#" + match.captured(1)), true);
        }
    });
    row->addWidget(m_hex);
    for (QLabel*& sample : m_samples)
    {
        sample = new QLabel();
        sample->setAlignment(Qt::AlignCenter);
        sample->setMinimumHeight(38);
        row->addWidget(sample, 1);
    }
    layout->addLayout(row);

    auto* note = new QLabel(tr("The colour is made lighter or darker where needed, so text stays readable."));
    note->setObjectName("SettingsSubtitle");
    note->setWordWrap(true);
    layout->addWidget(note);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    m_useButton = buttons->button(QDialogButtonBox::Ok);
    m_useButton->setText(tr("Use colour"));
    m_useButton->setObjectName("PrimaryButton");
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("Cancel"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    setColor(start, true);
    m_hex->setText(m_color.name().toUpper());
    resize(380, 400);
}

void ColorPickerDialog::setColor(const QColor& color, bool fromHexField)
{
    m_color = color;
    if (fromHexField)
    {
        // A grey has no hue: the bar stays where it is.
        if (color.hsvHue() >= 0)
        {
            m_hue->hue = m_shades->hue = color.hsvHue();
        }
        m_shades->saturation = color.hsvSaturationF();
        m_shades->value = color.valueF();
        m_shades->update();
        m_hue->update();
    }
    else
    {
        m_hex->setText(color.name().toUpper());
        m_useButton->setEnabled(true);
    }
    updateSamples();
}

void ColorPickerDialog::updateSamples()
{
    const QString names[2] = {tr("Dark"), tr("Light")};
    for (int i = 0; i < 2; ++i)
    {
        const theme::Tokens t = theme::tokensWith(i == 0, {theme::look().pureBlack, m_color});
        m_samples[i]->setText(QStringLiteral("<span style='color:%1; background-color:%2'>&nbsp;Aa&nbsp;</span>&nbsp;&nbsp;%3")
                                  .arg(t.accentText.name(), t.accent.name(), names[i].toHtmlEscaped()));
        m_samples[i]->setStyleSheet(QStringLiteral("QLabel { background: %1; color: %2; border: 1px solid %3; border-radius: 10px; font-weight: 600; }")
                                        .arg(t.surface.name(), t.accent.name(), t.border.name()));
    }
}

}
