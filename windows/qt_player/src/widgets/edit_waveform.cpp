#include "dusktune/widgets/edit_waveform.hpp"
#include "dusktune/track_info.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QWheelEvent>

#include <cmath>

namespace dusktune {

namespace {

constexpr int kBarWidth = 3;    // a bar and the gap after it
constexpr int kEdgeTouch = 7;   // how near counts as on an edge or a marker
constexpr int kRulerHeight = 22;

QColor WithAlpha(QColor color, int alpha)
{
    color.setAlpha(alpha);
    return color;
}

// A tick every 80 pixels or so, on a round number.
qint64 RulerStepMs(double msPerPixel)
{
    static const qint64 kSteps[] = {50, 100, 200, 500, 1000, 2000, 5000, 10000, 15000, 30000, 60000, 120000, 300000, 600000, 1800000, 3600000};
    for (qint64 step : kSteps)
    {
        if (step / msPerPixel >= 80.0)
        {
            return step;
        }
    }
    return 7200000;
}

void DrawBars(QPainter& p, const QVector<float>& bars, const QRectF& area, const QColor& color)
{
    const double middle = area.center().y();
    const double half = area.height() / 2.0;
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    for (int i = 0; i < bars.size(); ++i)
    {
        const double h = qMax(0.5, qMin(1.0f, bars[i]) * half);
        p.drawRect(QRectF(area.left() + i * kBarWidth, middle - h, kBarWidth - 1, h * 2));
    }
}

}

QString FormatPrecise(qint64 ms)
{
    const qint64 centis = qMax<qint64>(0, ms) / 10;
    return QStringLiteral("%1:%2.%3").arg(centis / 6000).arg(centis / 100 % 60, 2, 10, QLatin1Char('0'))
        .arg(centis % 100, 2, 10, QLatin1Char('0'));
}

// EditWaveform

EditWaveform::EditWaveform(const theme::Tokens& tokens, QWidget* parent) : QWidget(parent), m_t(tokens)
{
    setMouseTracking(true); // the cursor shows where an edge can be dragged
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent, false);
    m_edgeScroll = new QTimer(this);
    m_edgeScroll->setInterval(30);
    connect(m_edgeScroll, &QTimer::timeout, this, [this]() {
        const double past = m_lastX < 0 ? m_lastX : m_lastX > width() ? m_lastX - width() : 0.0;
        if (past != 0.0)
        {
            emit viewChanged(m_view.scrolled(static_cast<qint64>(past / qMax(1, width()) * m_view.frames * 0.4)));
            dragTo(m_lastX);
        }
    });
}

void EditWaveform::setSource(std::shared_ptr<EditSource> source)
{
    m_source = std::move(source);
    m_barsStale = true;
    update();
}

void EditWaveform::setEdit(const AudioEdit& edit)
{
    m_edit = edit;
    m_gaps = m_source ? edit.gaps(m_source->frames()) : QVector<EditGap>();
    m_barsStale = true;
    update();
}

void EditWaveform::setView(const WaveView& view)
{
    if (view.start != m_view.start || view.frames != m_view.frames)
    {
        m_barsStale = true;
    }
    m_view = view;
    update();
}

void EditWaveform::setPlayhead(qint64 position)
{
    if (position != m_playhead)
    {
        m_playhead = position;
        updateAccessibleText();
        update();
    }
}

void EditWaveform::setSelection(const std::optional<EditSpan>& selection)
{
    m_selection = selection;
    updateAccessibleText();
    update();
}

void EditWaveform::setPickedGap(const std::optional<EditGap>& gap)
{
    m_pickedGap = gap;
    update();
}

void EditWaveform::setMarkers(const QVector<qint64>& positions, int current)
{
    if (positions != m_markers || current != m_currentMarker)
    {
        m_markers = positions;
        m_currentMarker = current;
        update();
    }
}

void EditWaveform::updateAccessibleText()
{
    if (!m_source)
    {
        return;
    }
    QString text = tr("Playhead at %1.").arg(FormatPrecise(m_source->toMs(m_playhead)));
    if (m_selection)
    {
        text += ' ' + tr("Selected %1 to %2.").arg(FormatPrecise(m_source->toMs(m_selection->start)), FormatPrecise(m_source->toMs(m_selection->end)));
    }
    setAccessibleDescription(text);
}

double EditWaveform::xOf(qint64 position) const
{
    return static_cast<double>(position - m_view.start) / m_view.frames * width();
}

qint64 EditWaveform::positionAt(double x) const
{
    return qBound<qint64>(0, m_view.start + std::llround(x / qMax(1, width()) * m_view.frames), m_view.total);
}

int EditWaveform::edgeAt(double x) const
{
    if (!m_selection || !m_selectable)
    {
        return 0;
    }
    const double toStart = std::abs(x - xOf(m_selection->start));
    const double toEnd = std::abs(x - xOf(m_selection->end));
    if (qMin(toStart, toEnd) > kEdgeTouch)
    {
        return 0;
    }
    return toStart < toEnd ? 1 : 2;
}

std::optional<EditGap> EditWaveform::gapAt(const QPointF& point) const
{
    if (!m_selectable)
    {
        return std::nullopt;
    }
    std::optional<EditGap> nearest;
    double distance = kEdgeTouch;
    for (const EditGap& gap : m_gaps)
    {
        // Markers at the very ends are drawn just inside.
        const double x = qBound(6.0, xOf(gap.position), width() - 6.0);
        const bool shown = gap.position >= m_view.start && gap.position <= m_view.end();
        if (shown && std::abs(point.x() - x) <= distance)
        {
            distance = std::abs(point.x() - x);
            nearest = gap;
        }
    }
    return nearest;
}

void EditWaveform::wheelEvent(QWheelEvent* event)
{
    event->accept();
    if (!m_source || !m_selectable)
    {
        event->ignore();
        return;
    }
    const QPoint delta = event->angleDelta();
    if (event->modifiers() & Qt::ShiftModifier || std::abs(delta.x()) > std::abs(delta.y()))
    {
        const int along = std::abs(delta.x()) > std::abs(delta.y()) ? delta.x() : delta.y();
        emit viewChanged(m_view.scrolled(static_cast<qint64>(-along / 120.0 * m_view.frames / 10.0)));
        return;
    }
    emit viewChanged(m_view.zoomed(std::pow(1.3, delta.y() / 120.0), positionAt(event->position().x())));
}

void EditWaveform::mousePressEvent(QMouseEvent* event)
{
    if (!m_source)
    {
        return;
    }
    const double x = event->position().x();
    m_pressX = m_lastX = x;
    if (event->button() == Qt::MiddleButton && m_selectable)
    {
        m_drag = Drag::Pan;
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (event->button() != Qt::LeftButton)
    {
        return;
    }
    if (!m_selectable)
    {
        m_drag = Drag::Seek;
        emit clicked(positionAt(x));
        return;
    }
    if (const int edge = edgeAt(x))
    {
        m_anchor = edge == 1 ? m_selection->end : m_selection->start;
        m_drag = Drag::Select;
        m_edgeScroll->start();
        return;
    }
    m_anchor = positionAt(x);
    m_drag = Drag::Pressed;
}

void EditWaveform::dragTo(double x)
{
    const qint64 now = positionAt(qBound(0.0, x, static_cast<double>(width())));
    emit selectionChanged(qMin(m_anchor, now), qMax(m_anchor, now));
}

void EditWaveform::mouseMoveEvent(QMouseEvent* event)
{
    const double x = event->position().x();
    switch (m_drag)
    {
        case Drag::None:
            if (m_source && m_selectable)
            {
                setCursor(edgeAt(x) ? Qt::SizeHorCursor : gapAt(event->position()) ? Qt::PointingHandCursor : Qt::IBeamCursor);
            }
            break;
        case Drag::Pressed:
            if (std::abs(x - m_pressX) < 4)
            {
                break; // still a click
            }
            m_drag = Drag::Select;
            m_edgeScroll->start();
            [[fallthrough]];
        case Drag::Select:
            m_lastX = x;
            dragTo(x);
            break;
        case Drag::Seek:
            break;
        case Drag::Pan:
            emit viewChanged(m_view.scrolled(static_cast<qint64>((m_lastX - x) / qMax(1, width()) * m_view.frames)));
            m_lastX = x;
            break;
    }
}

void EditWaveform::mouseReleaseEvent(QMouseEvent* event)
{
    const Drag was = m_drag;
    m_drag = Drag::None;
    m_edgeScroll->stop();
    if (was == Drag::Pressed)
    {
        if (const std::optional<EditGap> gap = gapAt(event->position()))
        {
            emit gapClicked(*gap);
        }
        else
        {
            emit clicked(m_anchor);
        }
    }
    mouseMoveEvent(event); // the right cursor again
}

void EditWaveform::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath shape;
    shape.addRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 12, 12);
    p.setPen(hasFocus() && m_selectable ? QPen(WithAlpha(m_t.accent, 140), 1) : QPen(m_t.border, 1));
    p.setBrush(m_t.surface);
    p.drawPath(shape);
    if (!m_source)
    {
        return;
    }
    p.setClipPath(shape);

    const double msPerPixel = static_cast<double>(m_view.frames) * 1000.0 / m_source->sampleRate() / qMax(1, width());
    const qint64 step = RulerStepMs(msPerPixel);
    QFont small = font();
    small.setPixelSize(10);
    p.setFont(small);
    const qint64 firstMs = m_source->toMs(m_view.start) / step * step;
    const qint64 lastMs = m_source->toMs(m_view.end());
    for (qint64 ms = firstMs; ms <= lastMs; ms += step)
    {
        const double x = xOf(m_source->fromMs(ms));
        p.setPen(m_t.border);
        p.drawLine(QPointF(x, 0), QPointF(x, kRulerHeight - 6));
        p.setPen(m_t.muted);
        p.drawText(QPointF(x + 4, 13), step >= 1000 ? FormatDuration(static_cast<int>(ms / 1000)) : FormatPrecise(ms));
    }

    if (m_selection)
    {
        const double left = xOf(m_selection->start);
        p.fillRect(QRectF(left, 0, xOf(m_selection->end) - left, height()), WithAlpha(m_t.accent, 46));
    }

    if (m_barsStale || m_bars.size() != (width() + kBarWidth - 1) / kBarWidth)
    {
        const int count = (width() + kBarWidth - 1) / kBarWidth;
        const qint64 perView = m_view.start + static_cast<qint64>(static_cast<double>(count) * kBarWidth / qMax(1, width()) * m_view.frames);
        m_bars = m_source->levels(m_edit, m_view.start, perView, count);
        const float gain = GainFactor(m_edit.gainDb);
        for (float& level : m_bars)
        {
            level *= gain; // louder looks louder, and what clips touches the top
        }
        m_barsStale = false;
    }
    p.setRenderHint(QPainter::Antialiasing, false);
    const QRectF area(0, kRulerHeight, width(), height() - kRulerHeight - 8);
    DrawBars(p, m_bars, area, WithAlpha(m_t.accent, 215));
    p.setRenderHint(QPainter::Antialiasing);

    if (m_selection)
    {
        p.setPen(QPen(m_t.accent, 2));
        for (qint64 edge : {m_selection->start, m_selection->end})
        {
            const double x = xOf(edge);
            p.drawLine(QPointF(x, 0), QPointF(x, height()));
            p.setBrush(m_t.accent);
            p.drawRoundedRect(QRectF(x - 3, height() / 2.0 - 14, 6, 28), 3, 3); // a grip
        }
    }

    for (int i = 0; i < m_markers.size(); ++i)
    {
        const double x = xOf(m_markers[i]);
        if (x >= 0 && x <= width())
        {
            p.setPen(QPen(i == m_currentMarker ? m_t.text : m_t.muted, i == m_currentMarker ? 2 : 1, Qt::DashLine));
            p.drawLine(QPointF(x, kRulerHeight), QPointF(x, height()));
        }
    }

    // Where something was cut: a dashed line with scissors-like blades, filled when picked.
    for (const EditGap& gap : m_selectable ? m_gaps : QVector<EditGap>())
    {
        if (gap.position < m_view.start || gap.position > m_view.end())
        {
            continue;
        }
        const double x = qBound(6.0, xOf(gap.position), width() - 6.0);
        const bool picked = m_pickedGap && *m_pickedGap == gap;
        p.setPen(QPen(m_t.text, picked ? 2 : 1, Qt::DashLine));
        p.drawLine(QPointF(x, kRulerHeight), QPointF(x, height()));
        p.setPen(QPen(m_t.text, 1.5));
        p.setBrush(picked ? m_t.text : m_t.surfaceHi);
        QPainterPath flag; // two triangles meeting: the gap that closed
        flag.moveTo(x - 6, height() - 14);
        flag.lineTo(x, height() - 8);
        flag.lineTo(x - 6, height() - 2);
        flag.closeSubpath();
        flag.moveTo(x + 6, height() - 14);
        flag.lineTo(x, height() - 8);
        flag.lineTo(x + 6, height() - 2);
        flag.closeSubpath();
        p.drawPath(flag);
    }

    if (m_playhead >= m_view.start && m_playhead <= m_view.end())
    {
        const double x = xOf(m_playhead);
        p.setPen(QPen(m_t.text, 2));
        p.drawLine(QPointF(x, 0), QPointF(x, height()));
        p.setBrush(m_t.text);
        p.setPen(Qt::NoPen);
        p.drawPolygon(QPolygonF({QPointF(x - 5, 0), QPointF(x + 5, 0), QPointF(x, 7)}));
    }
}

// EditOverview

EditOverview::EditOverview(const theme::Tokens& tokens, QWidget* parent) : QWidget(parent), m_t(tokens)
{
    setFixedHeight(40);
    setCursor(Qt::PointingHandCursor);
}

void EditOverview::setSource(std::shared_ptr<EditSource> source)
{
    m_source = std::move(source);
    m_barsStale = true;
    update();
}

void EditOverview::setEdit(const AudioEdit& edit)
{
    m_edit = edit;
    m_barsStale = true;
    update();
}

void EditOverview::setView(const WaveView& view)
{
    m_view = view;
    update();
}

void EditOverview::setPlayhead(qint64 position)
{
    m_playhead = position;
    update();
}

void EditOverview::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton)
    {
        emit jumped(static_cast<qint64>(event->position().x() / qMax(1, width()) * m_view.total));
    }
}

void EditOverview::mouseMoveEvent(QMouseEvent* event)
{
    if (event->buttons() & Qt::LeftButton)
    {
        emit jumped(static_cast<qint64>(event->position().x() / qMax(1, width()) * m_view.total));
    }
}

void EditOverview::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath shape;
    shape.addRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
    p.setPen(m_t.border);
    p.setBrush(m_t.surface);
    p.drawPath(shape);
    if (!m_source || m_edit.length() <= 0)
    {
        return;
    }
    p.setClipPath(shape);
    const int count = (width() + kBarWidth - 1) / kBarWidth;
    if (m_barsStale || m_bars.size() != count)
    {
        m_bars = m_source->levels(m_edit, 0, m_edit.length(), count);
        m_barsStale = false;
    }
    const double left = static_cast<double>(m_view.start) / m_view.total * width();
    const double right = static_cast<double>(m_view.end()) / m_view.total * width();
    const QRectF shown(left, 0, qMax(3.0, right - left), height());
    p.fillRect(shown, WithAlpha(m_t.accent, 40));
    p.setRenderHint(QPainter::Antialiasing, false);
    DrawBars(p, m_bars, QRectF(rect()).adjusted(0, 4, 0, -4), WithAlpha(m_t.muted, 200));
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(m_t.accent, 1.5));
    p.drawRoundedRect(shown.adjusted(1, 1, -1, -1), 6, 6);
    const double x = static_cast<double>(m_playhead) / m_view.total * width();
    p.setPen(QPen(m_t.text, 1.5));
    p.drawLine(QPointF(x, 0), QPointF(x, height()));
}

}
