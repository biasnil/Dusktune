#pragma once

#include "dusktune/yt_dlp.hpp"

#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <functional>

class QCheckBox;
class QImage;
class QLabel;
class QNetworkAccessManager;
class QNetworkReply;
class QProgressBar;
class QPushButton;

namespace dusktune {

class StreamSound;

// The ticked search result's picture, name and about 25 seconds of its sound, streamed.
// It uses the HLS stream: YouTube slows down or refuses a player that reads the whole-file ones.
class LinkPreview : public QWidget
{
    Q_OBJECT

public:
    struct Video
    {
        QString url;
        QString title;
        QString artist;
        QString thumbnail;
        int seconds = 0;
    };

    explicit LinkPreview(QNetworkAccessManager* network, QWidget* parent = nullptr);
    ~LinkPreview() override;

    std::function<float()> volume; // 0..1

    void preview(const Video& video); // shows it, and plays it if the user wants that
    void dismiss();                   // stops it and hides the strip
    void stop();
    void updateVolume();
    QWidget* playOnTickBox() const;

signals:
    void soundingChanged(bool sounding); // stays true from one preview into the next

protected:
    void hideEvent(QHideEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    enum class State { Stopped, Loading, Playing };

    void play();
    void findSound(bool runScripts); // runScripts: slower, but turned away less
    void openSound();
    void followSound();
    void soundFailed();
    void fail(const QString& text);
    void endWork(); // the process, the sound and the timers
    void setState(State state);
    void setSounding(bool sounding);
    void fetchPicture();
    void showPicture(const QImage& picture);
    void refreshIcons();
    double startSeconds() const;

    QNetworkAccessManager* m_network;
    QLabel* m_picture;
    QLabel* m_title;
    QLabel* m_details; // the artist, or what's going on
    QProgressBar* m_progress;
    QCheckBox* m_playOnTick;
    QPushButton* m_playButton;

    Video m_video;
    QString m_message; // instead of the artist: why it doesn't play
    QString m_address; // the shown video's sound, once it's known
    State m_state = State::Stopped;
    bool m_sounding = false;
    bool m_triedScripts = false;
    QTimer m_wait;    // so ticks in quick succession only fetch the last one
    QTimer m_timeout; // while loading, or when the sound stands still
    QTimer m_follow;  // while it sounds
    double m_played = 0.0;
    QPointer<YtDlpProcess> m_process;
    QPointer<QNetworkReply> m_pictureReply;
    StreamSound* m_sound;
};

}
