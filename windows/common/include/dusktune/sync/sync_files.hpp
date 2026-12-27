#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QQueue>
#include <QThreadPool>
#include <QTimer>

#include <functional>
#include <memory>

#include "dusktune/sync/sync_types.hpp"

// Copying files (7.2), one at a time in each direction. Both classes live on Sync's network thread;
// disk work and checksums run on workers, so Pause and ping never wait for a disk.
namespace dusktune::sync {

class SyncLink;
class SyncStore;

class FileSender
{
public:
    FileSender(SyncLink* link, QObject* context);
    ~FileSender();

    void get(const QJsonObject& request, const Song* song); // null = no such song
    void cancel(const QJsonObject& message);
    void sendMore(); // there is room on the connection
    void stop();

private:
    struct Job;
    static void read(const std::shared_ptr<Job>& job, const std::function<void(std::function<void()>)>& post, FileSender* self);
    void begin(const std::shared_ptr<Job>& job, bool opened, qint64 size, const QString& version);

    SyncLink* m_link;
    QObject* m_context;
    QThreadPool m_pool;
    std::shared_ptr<Job> m_job;
    quint32 m_number = 0; // goes up for as long as the app runs: none comes twice on a connection
};

// Fetches songs from the phone into SyncMusicFolder().
class FileReceiver
{
public:
    // `code` empty: the song is at `path` and its pair is stored. "space": no room here.
    // "no_transfer": nothing comes through although the phone is there. Anything else: why this song failed.
    using Done = std::function<void(const Song& song, const QString& path, const QString& code)>;

    FileReceiver(SyncLink* link, std::shared_ptr<SyncStore> store, QObject* context, Done done);
    ~FileReceiver();

    void fetch(const Song& song); // one at a time
    // What has come stays, to go on with later. Done isn't called any more, unless isFinishing():
    // then the song is complete and being put in place.
    void stop();
    bool isFinishing() const { return m_state == State::Finishing; }
    bool isStopped() const { return m_isStopped; } // stop() came while finishing: a song that came wrong wasn't tried again
    qint64 received() const { return m_state == State::Idle ? 0 : m_length; }

    void message(const QJsonObject& message); // file.end, or an error after file.begin (rule 44)
    void piece(quint32 number, const QByteArray& data);
    void transferOpened();
    void transferClosed();

private:
    enum class State { Idle, Preparing, Opening, Asking, Receiving, Finishing, Waiting };
    struct Part;

    void attempt();
    void prepared(qint64 at, const QString& version);
    void ask();
    void begin(const QJsonObject& answer);
    void failed(const QString& code);
    void finish(const QString& path, const QString& code);
    void leavePart(bool remove);
    void inWriter(std::function<void(Part&)> work);
    void post(int attempt, std::function<void()> work); // back from the writer, if it's still about this attempt

    SyncLink* m_link;
    std::shared_ptr<SyncStore> m_store;
    QObject* m_context;
    Done m_done;
    QThreadPool m_writer; // one thread: everything about the part, in order
    QTimer m_timer;
    std::shared_ptr<Part> m_part;
    State m_state = State::Idle;
    Song m_song;
    int m_attempt = 0;
    int m_wrong = 0;  // came through, but not the right bytes
    int m_silent = 0; // nothing came through
    bool m_isStopped = false; // stop() came while it was finishing
    qint64 m_at = 0;
    qint64 m_length = 0;
    qint64 m_size = 0;
    QString m_version;
    QString m_name;
    qint64 m_request = -1;
    qint64 m_number = -1;
};

}
