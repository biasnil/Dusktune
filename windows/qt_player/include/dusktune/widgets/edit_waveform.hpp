#pragma once

#include "dusktune/audio_edit.hpp"
#include "dusktune/theme.hpp"

#include <QWidget>

#include <memory>
#include <optional>

class QTimer;

namespace dusktune {

// The wheel zooms at the mouse, Shift+wheel or the middle button scrolls, a drag selects.
// It only draws and reports: the owner keeps the edit, playhead, view and selection.
class EditWaveform : public QWidget
{
    Q_OBJECT

public:
    explicit EditWaveform(const theme::Tokens& tokens, QWidget* parent = nullptr);

    void setSource(std::shared_ptr<EditSource> source);
    void setEdit(const AudioEdit& edit);
    void setView(const WaveView& view);
    void setPlayhead(qint64 position);
    void setSelection(const std::optional<EditSpan>& selection); // on the edited timeline
    void setPickedGap(const std::optional<EditGap>& gap);
    void setMarkers(const QVector<qint64>& positions, int current); // the lyric lines' starts
    void setSelectable(bool selectable) { m_selectable = selectable; } // off: clicks and drags only move the playhead

    QSize sizeHint() const override { return QSize(900, 260); }

signals:
    void viewChanged(const WaveView& view);
    void clicked(qint64 position);
    void selectionChanged(qint64 from, qint64 to);
    void gapClicked(const EditGap& gap);

protected:
    void paintEvent(QPaintEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    double xOf(qint64 position) const;
    qint64 positionAt(double x) const;
    int edgeAt(double x) const; // 0 none, 1 the selection's start, 2 its end
    std::optional<EditGap> gapAt(const QPointF& point) const;
    void dragTo(double x);
    void updateAccessibleText();

    enum class Drag { None, Pressed, Select, Seek, Pan };

    theme::Tokens m_t;
    std::shared_ptr<EditSource> m_source;
    AudioEdit m_edit;
    WaveView m_view;
    qint64 m_playhead = 0;
    std::optional<EditSpan> m_selection;
    QVector<EditGap> m_gaps;
    std::optional<EditGap> m_pickedGap;
    QVector<qint64> m_markers;
    int m_currentMarker = -1;
    bool m_selectable = true;

    QVector<float> m_bars; // of the view, worked out again when m_barsStale
    bool m_barsStale = true;

    Drag m_drag = Drag::None;
    double m_pressX = 0.0;
    double m_lastX = 0.0;
    qint64 m_anchor = 0;       // the end of the selection that stays put
    QTimer* m_edgeScroll;      // while selecting past the side of the widget
};

// The whole song, with the part on screen marked: click or drag to go there.
class EditOverview : public QWidget
{
    Q_OBJECT

public:
    explicit EditOverview(const theme::Tokens& tokens, QWidget* parent = nullptr);

    void setSource(std::shared_ptr<EditSource> source);
    void setEdit(const AudioEdit& edit);
    void setView(const WaveView& view);
    void setPlayhead(qint64 position);

signals:
    void jumped(qint64 position); // the middle of the view should be here

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    theme::Tokens m_t;
    std::shared_ptr<EditSource> m_source;
    AudioEdit m_edit;
    WaveView m_view;
    qint64 m_playhead = 0;
    QVector<float> m_bars;
    bool m_barsStale = true;
};

QString FormatPrecise(qint64 ms); // "1:02.35"

}
