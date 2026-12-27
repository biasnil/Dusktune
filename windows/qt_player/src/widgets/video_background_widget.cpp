#include "dusktune/widgets/video_background_widget.hpp"

#include <QAudioOutput>
#include <QGraphicsVideoItem>
#include <QMediaPlayer>
#include <QResizeEvent>
#include <QUrl>

namespace dusktune {

VideoBackgroundWidget::VideoBackgroundWidget(QWidget* parent) : QGraphicsView(parent)
{
    setStyleSheet("border: none; background: transparent;");
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setRenderHint(QPainter::SmoothPixmapTransform);

    setScene(&m_scene);
}

void VideoBackgroundWidget::createPlayer()
{
    m_videoItem = new QGraphicsVideoItem();
    m_videoItem->setOpacity(m_opacity);
    m_scene.addItem(m_videoItem); // the scene takes ownership

    m_player = new QMediaPlayer(this);
    m_audioOutput = new QAudioOutput(this);
    m_audioOutput->setVolume(0.0f); // never audible
    m_player->setAudioOutput(m_audioOutput);
    m_player->setVideoOutput(m_videoItem);
    m_player->setLoops(QMediaPlayer::Infinite);

    connect(m_videoItem, &QGraphicsVideoItem::nativeSizeChanged,
            this, &VideoBackgroundWidget::onVideoNativeSizeChanged);
}

void VideoBackgroundWidget::setVideoPath(const QString& path)
{
    if (path.isEmpty())
    {
        if (m_player)
        {
            m_player->stop();
            m_player->setSource(QUrl());
        }
        return;
    }
    if (!m_player)
    {
        createPlayer();
    }

    m_player->setSource(QUrl::fromLocalFile(path));
    if (!m_paused)
    {
        m_player->play();
    }
}

void VideoBackgroundWidget::setPaused(bool paused)
{
    m_paused = paused;
    if (!m_player)
    {
        return;
    }
    if (paused)
    {
        m_player->pause();
    }
    else if (m_player->mediaStatus() != QMediaPlayer::NoMedia)
    {
        m_player->play();
    }
}

void VideoBackgroundWidget::setOpacity(qreal opacity)
{
    m_opacity = opacity;
    if (m_videoItem)
    {
        m_videoItem->setOpacity(opacity);
    }
}

void VideoBackgroundWidget::resizeEvent(QResizeEvent* event)
{
    QGraphicsView::resizeEvent(event);
    m_scene.setSceneRect(0, 0, width(), height());
    updateTransform();
}

void VideoBackgroundWidget::onVideoNativeSizeChanged()
{
    updateTransform();
}

void VideoBackgroundWidget::updateTransform()
{
    if (!m_videoItem)
    {
        return;
    }
    QSizeF nativeSize = m_videoItem->nativeSize();
    if (nativeSize.isEmpty() || width() <= 0 || height() <= 0)
    {
        return;
    }

    // The item stays 320x240 until setSize(); it doesn't follow nativeSize() by itself.
    m_videoItem->setSize(nativeSize);

    // Fill and crop: the axis that has to grow more sets the scale.
    qreal scale = qMax(width() / nativeSize.width(), height() / nativeSize.height());
    m_videoItem->setScale(scale);

    // Centered, so the view crops both sides alike.
    qreal scaledWidth = nativeSize.width() * scale;
    qreal scaledHeight = nativeSize.height() * scale;
    m_videoItem->setPos((width() - scaledWidth) / 2.0, (height() - scaledHeight) / 2.0);
}

}