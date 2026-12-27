#pragma once

#include <QGraphicsScene>
#include <QGraphicsView>

class QGraphicsVideoItem;
class QMediaPlayer;
class QAudioOutput;

namespace dusktune {

// The live wallpaper: muted, looping, filled and cropped.
// A QVideoWidget can't crop, so it's a QGraphicsVideoItem with its own transform.
class VideoBackgroundWidget : public QGraphicsView
{
    Q_OBJECT

public:
    explicit VideoBackgroundWidget(QWidget* parent = nullptr);

    // Empty: stops playback and clears the item.
    void setVideoPath(const QString& path);

    // For PlayerWindow's minimize / restore handling.
    void setPaused(bool paused);

    // 0.0 (invisible) to 1.0; playback isn't touched.
    void setOpacity(qreal opacity);

protected:
    void resizeEvent(QResizeEvent* event) override;

private slots:
    // The native size is known only once decoding starts, which can be after the first resizeEvent.
    void onVideoNativeSizeChanged();

private:
    void createPlayer(); // on the first video: loading Qt Multimedia takes over a second
    void updateTransform();

    QGraphicsScene m_scene;
    QGraphicsVideoItem* m_videoItem = nullptr;
    QMediaPlayer* m_player = nullptr;
    qreal m_opacity = 1.0;
    bool m_paused = false; // a new video waits while paused (page not visible / minimized)
    QAudioOutput* m_audioOutput = nullptr; // muted, but QMediaPlayer wants an output
};

}