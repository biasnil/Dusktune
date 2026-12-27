#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>

#include <atomic>
#include <functional>
#include <optional>

#include "dusktune/playback_queue.hpp"
#include "dusktune/sync/sync_types.hpp"

namespace dusktune::sync {

class SyncEngine;
class SyncLink;
class SyncStore;
struct OtherApp;

// This PC's player, as far as the phone has to know.
struct LocalState
{
    QString path;  // the loaded song or station; empty = none
    QString title; // a station: the song it says is playing, if any
    QString artist;
    bool playing = false;
    bool live = false;     // radio
    bool shareable = true; // false for radio, podcasts and audiobooks: they stay on one device
    qint64 durMs = 0;
    int volume = 100;
    ShuffleMode shuffle = ShuffleMode::Off;
    RepeatMode repeat = RepeatMode::Off;
    double rate = 1.0;
    bool hasNext = false;
};

// This PC's player as SyncPlayer uses it (PlayerWindow, or a made-up one in tests). Songs are file paths.
// None of these ever opens a dialog or goes back to the phone.
class LocalPlayer
{
public:
    virtual ~LocalPlayer() = default;

    virtual LocalState state() const = 0;
    virtual qint64 positionMs() const = 0;
    virtual void play() = 0;
    virtual void pause() = 0;
    virtual void next() = 0;
    virtual void previous() = 0; // more than 3 s in: back to the start
    virtual void seekTo(qint64 positionMs) = 0;
    virtual void setVolume(int percent) = 0;
    virtual void setShuffle(ShuffleMode mode) = 0;
    virtual void setRepeat(RepeatMode mode) = 0;

    virtual bool canShare(const QString& path) const = 0;
    virtual bool canOpen(const QString& path) const = 0; // the file is there and can be decoded
    // Replaces the queue, Playing Next too, and plays it in the order given.
    virtual bool open(const QStringList& paths, int index, qint64 positionMs, bool play) = 0;
    virtual QPair<QStringList, int> playOrder() const = 0; // the queue in play order, and the current song's place
    // Goes to the song in the queue; plays it alone if it isn't in it.
    virtual void continueWith(const QString& path, qint64 positionMs, bool play) = 0;

    virtual void setLeading(bool on) = 0; // on both, as the leader: normal speed only

    // On both, as the follower: the user's own queue is put aside.
    virtual void startFollowing() = 0;
    virtual void followSong(const QString& path, qint64 positionMs, bool play) = 0;
    virtual void followPause(std::optional<qint64> positionMs) = 0;
    virtual void followModes(ShuffleMode shuffle, RepeatMode repeat) = 0;
    // The user's queue comes back, paused where it was; with `finishSong`, once this song has ended.
    virtual void endFollowing(bool finishSong) = 0;
};

// As last heard.
struct OtherPlayer
{
    bool playing = false;
    QString e; // its entry id; empty = nothing, or something without one
    QString title;
    QString artist;
    qint64 durMs = 0;
    qint64 posMs = 0; // at `at`, on this PC's clock
    qint64 at = 0;
    double rate = 1.0;
    int volume = 100;
    ShuffleMode shuffle = ShuffleMode::Off;
    RepeatMode repeat = RepeatMode::Off;
    bool hasNext = false;
    bool hasPrevious = false;
    bool live = false;
};

enum class PlayTarget { Here, There, Both };

enum class PlayerNotice
{
    DidNotWork,
    NotAllowed,  // "Allow control" is off on the phone
    NotConnected,
    NothingToPlay,
    MusicOnly,   // podcasts, audiobooks and radio play on this PC only
    NeedsUpdate,
    SongMissing, // the phone doesn't have it: copyAndPlay() copies it and goes on
    CopyFailed,
    OnlyHere,    // on both, the phone doesn't have this song
    OnlyThere,   // on both, this PC doesn't have the song
};

// Playing across the two devices (section 9, rules 58-79): remote control both ways, and "Both" together.
// UI thread only. It must outlive the link, whose thread hands messages to it, and isn't used after that.
class SyncPlayer : public QObject
{
    Q_OBJECT

public:
    // Entry ids of the songs that are shown; empty for all others.
    struct Songs
    {
        std::function<QString(const QString& path)> idOf;
        std::function<QString(const QString& id)> pathOf;
    };

    SyncPlayer(SyncLink* link, SyncEngine* engine, SyncStore& store, LocalPlayer& local, Songs songs, QObject* parent = nullptr);

    bool isPaired() const { return m_peer.isPaired(); }
    bool isConnected() const { return m_connected; }
    QString phoneName() const { return m_peer.name; }

    PlayTarget target() const { return m_target; }
    void setTarget(PlayTarget target);
    void copyAndPlay(); // the answer to SongMissing

    // The phone's player; stays as last heard when the connection goes.
    const OtherPlayer& other() const { return m_other; }
    qint64 otherPositionMs() const;
    QByteArray otherCover() const { return m_cover; } // a checked JPEG; empty = none
    QString otherPath() const; // this PC's copy of the phone's song, if it has one

    bool isFollowing() const { return m_role == Role::Follower; }
    // On both, but this PC doesn't have the song (or doesn't know it yet).
    bool isQuietFollower() const { return m_role == Role::Follower && m_followed.path.isEmpty(); }

    // Buttons, keys and songs chosen on this PC go to the phone while this is true.
    bool sendsButtons() const { return m_role == Role::Follower || m_target == PlayTarget::There; }
    void userPlay();
    void userPause();
    void userToggle();
    void userNext();
    void userPrevious();
    void userSeek(qint64 positionMs);
    void userVolume(int percent); // the phone's; only while it's the target
    void userCycleShuffle();
    void userCycleRepeat();
    // The follower's: true if the song goes to the leader, false if it plays here (Both has ended then).
    bool userChose(const QStringList& paths, int index);
    // While the phone is the target: a chosen song is loaded here, paused, and then handed over.
    bool handsOver(const QString& path) const;
    void handOverChosen();

    // The local player changed; `moved`: another song, a jump, play or pause.
    void localChanged(bool moved);
    void tick(); // a few times a second: finds the changes nobody told about

signals:
    void changed(); // anything the player bar shows about the phone
    void coverChanged();
    // `text`: the song's title; for SongMissing its path, for CopyFailed the error code.
    void notice(dusktune::sync::PlayerNotice what, const QString& text);

private:
    enum class Role { None, Leader, Follower };

    struct Command
    {
        QString name;
        QJsonObject message;
    };

    // As last heard.
    struct Followed
    {
        QString entry; // this PC's id, as sent
        QString path;  // empty: this PC doesn't have it, and stays quiet
        bool playing = false;
        qint64 posMs = 0; // where the leader was at `since`
        qint64 since = 0;
        qint64 heardAt = 0; // when the last group.play came
        qint64 positionAt(qint64 now) const { return playing ? posMs + (now - since) : posMs; }
    };

    struct Missing
    {
        QString path;
        std::function<void()> again;
    };

    void onConnected(const OtherApp& app);
    void onDisconnected();
    void onPeerChanged(const Peer& peer);
    void onMessage(const QJsonObject& message, qint64 at);
    void onSingleCopied(const QString& path, const QString& otherId, const QString& error);

    void sendStateSoon();
    void sendState();
    void showHeard();
    void heardState(const QJsonObject& message, qint64 at);
    void askForCover();
    void sendCover(const QJsonObject& message);

    QString doCommand(const QJsonObject& message); // an error code; empty = ok
    QString open(const QJsonObject& message);
    void answer(const QJsonObject& request, const QString& error);

    void command(const QString& name, const QJsonObject& fields = {});
    void sendCommands();
    bool isWaiting(const QString& name) const; // sent or about to be: the phone's state doesn't know it yet
    void report(const QString& code);

    void choose(std::function<void()> change); // one after the other; each ends with choiceDone()
    void nextChoice();
    void choiceDone();
    void move(PlayTarget target);
    void setTargetNow(PlayTarget target);
    void handOver(bool playThere);
    bool bringBack(bool pauseThere);
    void openOnLeader(const QStringList& paths, int index);
    void songMissing(const QString& path, std::function<void()> again);
    QString partnerOf(const QString& path) const;
    QString pathOfOther(const QString& id) const;
    QJsonObject openMessage(const QStringList& paths, int index) const; // empty: the phone lacks that song

    void startGroup(const std::function<void(bool started)>& done);
    void endGroup(bool finishSong = false);
    void leaveGroup(); // endGroup(), and tells the phone
    void measureClock(const std::function<void()>& done = {});
    void tellFollower();
    QString groupStarted();
    QString groupPlay(const QJsonObject& message, qint64 at);
    void groupPaused(const QJsonObject& message);
    void playAlong();
    void correctPosition();

    SyncLink* m_link;
    SyncEngine* m_engine;
    SyncStore& m_store;
    LocalPlayer& m_local;
    Songs m_songs;

    Peer m_peer;
    bool m_connected = false;
    int m_connection = 0; // counts them, so that late answers are known as such
    QSet<QString> m_can;

    OtherPlayer m_heard; // as the phone said it
    OtherPlayer m_other; // with what was asked for since, to show at once
    int m_heardConnection = 0;
    double m_heardSeq = 0;
    std::optional<qint64> m_clockOffset; // the phone's clock minus this one, measured
    std::optional<qint64> m_roughOffset; // the same from its last state: off by the time that took
    QByteArray m_cover;
    QString m_coverEntry;
    QTimer m_coverTimer;
    QThreadPool m_coverPool; // one cover at a time
    std::atomic<int> m_messagesWaiting{0}; // on their way from the link's thread
    int m_coversWaiting = 0;

    QTimer m_stateTimer;
    QTimer m_beatTimer; // every 10 s while playing
    qint64 m_stateSentAt = 0;
    qint64 m_seq = 0;
    LocalState m_lastLocal;

    QList<Command> m_commands;
    QString m_sending; // the command waiting for its answer
    qint64 m_sliderSentAt = 0;
    QTimer m_sliderTimer;

    PlayTarget m_target = PlayTarget::Here;
    QList<std::function<void()>> m_choices;
    bool m_choosing = false;
    int m_choiceCount = 0; // so that a copy that took long doesn't undo a later choice
    std::optional<Missing> m_missing;
    QString m_copying;
    int m_copyingFor = 0;
    std::function<void()> m_afterCopy;
    QHash<QString, QString> m_copied; // from copySingle(), until the matches have them

    Role m_role = Role::None;
    bool m_starting = false; // group.start is on its way
    int m_groupCount = 0;
    Followed m_followed;
    QTimer m_startTimer;
    QTimer m_missingTimer;
    QString m_toldMissing;
    QTimer m_groupTimer;
    bool m_measuring = false;
    bool m_telling = false;
    bool m_tellAgain = false;
};

}
