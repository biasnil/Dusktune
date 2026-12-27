#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <memory>

class QWidget;

namespace dusktune {

// Windows' media controls (overlay, lock screen, media keys in the background), and the taskbar's
// thumbnail buttons and progress. Elsewhere everything here does nothing.
class WindowsMediaControls : public QObject
{
    Q_OBJECT

public:
    explicit WindowsMediaControls(QWidget* window);
    ~WindowsMediaControls() override;

    void setTrack(const QString& title, const QString& artist, const QString& album, const QByteArray& cover);
    void setPlaybackState(bool hasTrack, bool playing);
    void setProgress(double positionSeconds, double lengthSeconds); // taskbar icon; cheap to call often

    // The taskbar's "button created" message and its thumbnail buttons' clicks. True when handled.
    bool handleNativeEvent(void* message, qintptr* result);

signals:
    void playPauseRequested();
    void playRequested();
    void pauseRequested();
    void nextRequested();
    void previousRequested();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

}
