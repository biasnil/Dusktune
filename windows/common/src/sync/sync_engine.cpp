#include "dusktune/sync/sync_engine.hpp"

#include "dusktune/sync/sync_files.hpp"
#include "dusktune/sync/sync_folder.hpp"
#include "dusktune/sync/sync_link.hpp"
#include "dusktune/sync/sync_store.hpp"
#include "dusktune/sync/sync_wire.hpp"
#include "dusktune/translations.hpp"

#include <QCryptographicHash>
#include <QDataStream>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QMutex>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace dusktune::sync {

namespace {

constexpr int kMaxSongs = 100000;
constexpr int kMaxText = 500;
constexpr int kPageSongs = 500;
constexpr int kPageBytes = 900 * 1024;
constexpr int kMaxIds = 20000;  // in one sync.want or lists message
constexpr int kMaxPairs = 5000; // in one sync.pairs
constexpr int kMaxPlaylists = 1000; // here; with more, the phone's new ones are left out, as each costs a picture
constexpr int kIdBytes = 35;    // an id in JSON, with quotes and comma
constexpr int kLostMs = 10 * 60 * 1000;
constexpr int kReadyMs = 9000;  // sync.ready must come within 10 s, even if the scan takes longer
constexpr int kChangedMs = 5000;
constexpr int kProgressMs = 500;
constexpr int kRetryMs = 2000;
constexpr int kMaxTries = 5;

QString Cut(const QString& text, int length)
{
    if (text.size() <= length)
    {
        return text;
    }
    return text.left(text.at(length - 1).isHighSurrogate() ? length - 1 : length);
}

bool IsEntryId(const QString& text)
{
    return text.size() == 32 && std::all_of(text.begin(), text.end(), [](QChar c) { return (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f'); });
}

QString Type(const QJsonObject& message)
{
    return message.value(QLatin1String("t")).toString();
}

// Empty = no error.
QString ErrorOf(const QJsonObject& reply)
{
    if (Type(reply) != QLatin1String("error"))
    {
        return {};
    }
    const QString code = reply.value(QLatin1String("code")).toString();
    return code.isEmpty() || code.size() > 40 ? QStringLiteral("bad") : code;
}

int Count(const QJsonObject& message, const char* name)
{
    return static_cast<int>(qBound(0.0, message.value(QLatin1String(name)).toDouble(0), static_cast<double>(kMaxSongs)));
}

qint64 Bytes(const QJsonObject& message, const char* name)
{
    return static_cast<qint64>(qBound(0.0, message.value(QLatin1String(name)).toDouble(0), 1e15));
}

QString PathKey(const QString& path)
{
    return path.toLower(); // Windows paths ignore case
}

QString NameKey(const QString& name)
{
    return name.trimmed().toLower();
}

QJsonObject SongJson(const Song& song)
{
    return {
        {QStringLiteral("e"), song.id},
        {QStringLiteral("title"), song.title},
        {QStringLiteral("artist"), song.artist},
        {QStringLiteral("album"), song.album},
        {QStringLiteral("durMs"), song.durMs},
        {QStringLiteral("size"), song.size},
        {QStringLiteral("ext"), song.ext},
        {QStringLiteral("year"), song.year},
        {QStringLiteral("track"), song.track},
        {QStringLiteral("loved"), song.loved},
        {QStringLiteral("hidden"), song.hidden},
    };
}

Song ReadSong(const QJsonObject& json)
{
    Song song;
    song.id = json.value(QLatin1String("e")).toString();
    song.title = Cut(json.value(QLatin1String("title")).toString(), kMaxText);
    song.artist = Cut(json.value(QLatin1String("artist")).toString(), kMaxText);
    song.album = Cut(json.value(QLatin1String("album")).toString(), kMaxText);
    song.durMs = Bytes(json, "durMs");
    song.size = Bytes(json, "size");
    song.ext = json.value(QLatin1String("ext")).toString().left(10);
    song.year = json.value(QLatin1String("year")).toInt();
    song.track = json.value(QLatin1String("track")).toInt();
    song.loved = json.value(QLatin1String("loved")).toBool();
    song.hidden = json.value(QLatin1String("hidden")).toBool();
    return song;
}

struct Mine
{
    Library library;
    QString rev;
    QHash<QString, int> byId;
    QHash<QString, int> byPath;

    const Song* find(const QString& id) const
    {
        const auto it = byId.constFind(id);
        return it == byId.constEnd() ? nullptr : &library.songs.at(it.value());
    }
    const Song* at(const QString& path) const
    {
        const auto it = byPath.constFind(PathKey(path));
        return it == byPath.constEnd() ? nullptr : &library.songs.at(it.value());
    }
};

// The phone's songs, as read on one connection.
struct Theirs
{
    int connection = 0;
    QString rev;
    QVector<Song> songs;
    QHash<QString, int> byId;

    const Song* find(const QString& id) const
    {
        const auto it = byId.constFind(id);
        return it == byId.constEnd() ? nullptr : &songs.at(it.value());
    }
};

std::shared_ptr<const Mine> Prepare(const Library& library)
{
    auto mine = std::make_shared<Mine>();
    mine->library = library;
    QVector<Song>& songs = mine->library.songs;
    songs.clear();
    songs.reserve(qMin<qsizetype>(library.songs.size(), kMaxSongs));
    QByteArray text;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const Song& from : library.songs)
    {
        if (songs.size() == kMaxSongs)
        {
            break;
        }
        if (from.id.isEmpty() || mine->byId.contains(from.id))
        {
            continue;
        }
        Song song = from;
        song.title = Cut(song.title, kMaxText);
        song.artist = Cut(song.artist, kMaxText);
        song.album = Cut(song.album, kMaxText);
        mine->byId.insert(song.id, static_cast<int>(songs.size()));
        mine->byPath.insert(PathKey(song.path), static_cast<int>(songs.size()));
        text.clear();
        QDataStream out(&text, QIODevice::WriteOnly);
        out << song.id << song.title << song.artist << song.album << song.durMs << song.size << song.ext << song.year << song.track
            << song.loved << song.hidden;
        hash.addData(text);
        songs << song;
    }
    mine->rev = QString::fromLatin1(hash.result().toHex().left(16));
    return mine;
}

// Playlists and loved songs, in as many messages as they need (rule 55). `next` counts ids.
QVector<QJsonObject> ListPages(const Mine* mine)
{
    QVector<QJsonObject> pages;
    QJsonArray loved;
    QJsonArray playlists;
    int count = 0;
    int bytes = 0;
    int total = 0;
    const auto finish = [&](bool last) {
        QJsonObject page{{QStringLiteral("loved"), loved}, {QStringLiteral("playlists"), playlists}};
        total += count;
        if (!last)
        {
            page.insert(QStringLiteral("next"), total);
        }
        pages << page;
        loved = {};
        playlists = {};
        count = 0;
        bytes = 0;
    };
    const auto room = [&](int needed) { return count < kMaxIds && bytes + needed <= kPageBytes; };
    if (mine)
    {
        for (const Song& song : mine->library.songs)
        {
            if (!song.loved || song.hidden)
            {
                continue;
            }
            if (!room(kIdBytes))
            {
                finish(false);
            }
            loved << song.id;
            ++count;
            bytes += kIdBytes;
        }
        for (const PlaylistData& playlist : mine->library.playlists)
        {
            const QString name = Cut(playlist.name, 300);
            const int head = static_cast<int>(name.toUtf8().size()) * 2 + 30; // twice: escaped quotes
            QJsonArray ids;
            const auto put = [&]() {
                playlists << QJsonObject{{QStringLiteral("name"), name}, {QStringLiteral("songs"), ids}};
                ids = {};
            };
            const auto start = [&]() {
                if (!room(head + kIdBytes))
                {
                    finish(false);
                }
                bytes += head;
            };
            start();
            for (const QString& path : playlist.trackPaths)
            {
                const Song* song = mine->at(path);
                if (!song || song->hidden)
                {
                    continue; // radio, podcasts and missing files aren't in the list the phone knows
                }
                if (!room(kIdBytes))
                {
                    put();
                    finish(false);
                    start();
                }
                ids << song->id;
                ++count;
                bytes += kIdBytes;
            }
            if (ids.isEmpty())
            {
                ++count; // or a page could hold any number of empty playlists
            }
            put();
        }
    }
    finish(true);
    return pages;
}

QJsonObject Message(const char* type, QJsonObject fields = {})
{
    fields.insert(QStringLiteral("t"), QLatin1String(type));
    return fields;
}

// One Sync, from sync.start to its end.
struct Session
{
    bool driver = false;
    bool lists = false;
    QString single;     // copySingle: only this path is copied
    QString singleId;

    bool started = false;     // the other side said yes, or started it
    bool copying = false;     // past the plan
    bool needResume = false;  // the connection it was agreed on is gone
    int round = 0;            // goes up with each resume and sync.want; answers about an older one don't count
    int tries = 0;            // on one connection
    std::function<void()> closeWhenPlaced;

    Plan plan;
    bool planned = false;
    QStringList there; // the driver's own ids, for sync.want

    // This PC's part
    QVector<Song> want;
    int index = 0;
    QHash<QString, QString> copied; // the phone's id -> the new song's path
    QHash<QString, QString> copiedIds; // the phone's id -> the new song's id
    int kept = 0;                   // how many of them the library knows
    QSet<QString> failed;
    bool noMore = false;
    bool noSpace = false;
    bool partRunning = false;
    bool partDone = false;
    Progress progress;
    qint64 settled = 0; // bytes of the songs that are done
    QJsonObject told;   // the last sync.progress

    // The other side's part
    bool theirDone = false; // ever, for this plan (rule 42)
    QHash<QString, QString> theirCopies;
    QStringList wantParts;
    QStringList wanted; // the whole last sync.want; one shared copy, as each may wait 15 s for the phone's list

    bool inLists = false;
    bool listsRead = false; // `playlists` is filled
    QVector<PlaylistData> playlists; // with what was merged so far
    QSet<QString> newlyLoved;
    QVector<QPair<QString, int>> missing; // per playlist: songs that aren't here
    QVector<QJsonObject> pages;
    int lovedAdded = 0;
    int playlistSongsAdded = 0;
    int playlistsAdded = 0;
};

using SessionPtr = std::shared_ptr<Session>;

}

struct SyncEngine::Private
{
    SyncEngine* q;
    std::shared_ptr<SyncStore> store;
    SyncLink* link;
    FileSender sender;
    FileReceiver receiver;
    QThreadPool work; // one thread, so each step sees what the one before saved

    // Shared with other threads
    mutable QMutex mutex;
    std::shared_ptr<const Matches> matches = std::make_shared<Matches>();
    std::shared_ptr<const Theirs> theirs;

    // Network thread only
    std::shared_ptr<const Mine> mine;
    OtherApp app;
    QByteArray peer;
    bool isConnected = false;
    int connection = 0;
    SyncPhase phase = SyncPhase::Idle;
    SessionPtr session;

    int lookCounter = 0;
    QMap<int, std::function<void()>> looks; // what goes on when that scan is done
    int listLook = 0;                       // lib.get waits for this one (rule 38)
    QVector<QJsonObject> waitingPages;

    QString toldRev; // the revision the phone read or was told last
    QTimer changedTimer;
    bool isHeld = false; // while files are copied, both lists change all the time

    using Read = std::function<void(const QString& error)>;
    QVector<Read> readers;
    std::shared_ptr<Theirs> reading;
    int readTries = 0;
    int keepUpTries = 0;

    QVector<std::function<void()>> matchers;
    bool isMatching = false;
    int matchedOn = 0; // the connection the pairs are from
    QVector<QPair<QString, QString>> newPairs; // PC id, phone id: not in `matches` and not saved yet

    QTimer progressTimer;
    QTimer lostTimer;
    QTimer pairsTimer;

    Private(SyncEngine* engine, std::shared_ptr<SyncStore> memory, SyncLink* connectionLink)
        : q(engine), store(memory), link(connectionLink), sender(connectionLink, engine),
          receiver(connectionLink, memory, engine, [this](const Song& song, const QString& path, const QString& code) { fetched(song, path, code); }),
          changedTimer(engine), progressTimer(engine), lostTimer(engine), pairsTimer(engine)
    {
        work.setMaxThreadCount(1);
    }

    void later(int ms, std::function<void()> what) { QTimer::singleShot(ms, q, std::move(what)); }
    void send(const char* type, const QJsonObject& fields = {}) { link->send(Channel::Control, Message(type, fields)); }

    // The answer is dropped if its Sync has moved on by then.
    void ask(const SessionPtr& s, const char* type, const QJsonObject& fields, std::function<void(const QJsonObject&)> reply)
    {
        link->request(Channel::Control, Message(type, fields), q, [this, s, round = s->round, reply = std::move(reply)](const QJsonObject& answer) {
            if (session == s && s->round == round && !s->closeWhenPlaced)
            {
                reply(answer);
            }
        });
    }

    // Runs `job` on the worker, then `after` with its result on this thread.
    template <typename Job, typename After>
    void onWorker(Job job, After after)
    {
        work.start([this, job, after]() {
            auto result = job();
            QMetaObject::invokeMethod(q, [after, result]() { after(result); }, Qt::QueuedConnection);
        });
    }

    void setPhase(SyncPhase next)
    {
        if (phase != next)
        {
            phase = next;
            emit q->phaseChanged(next);
        }
    }

    bool canPlayThere(const QString& ext) const { return IsSyncExtension(ext) && app.exts.contains(ext); }

    // This PC's songs

    void applyLibrary(std::shared_ptr<const Mine> next, int look)
    {
        const bool changed = !mine || mine->rev != next->rev;
        mine = std::move(next);
        tellChanged();
        QVector<std::function<void()>> ready;
        while (look > 0 && !looks.isEmpty() && looks.firstKey() <= look)
        {
            ready << looks.take(looks.firstKey());
        }
        if (listLook != 0 && look >= listLook)
        {
            answerWaitingPages();
        }
        for (const auto& goOn : std::as_const(ready))
        {
            goOn();
        }
        if (changed && !isHeld && theirs)
        {
            match({});
        }
    }

    // Has the music folders scanned again; `next` runs with the new list.
    int look(const QStringList& arrived, std::function<void()> next)
    {
        const int number = ++lookCounter;
        looks.insert(number, std::move(next));
        if (arrived.isEmpty())
        {
            emit q->lookAgain(number);
        }
        else
        {
            emit q->songsArrived(arrived, number);
        }
        return number;
    }

    void tellChanged()
    {
        if (!isConnected || !mine || !mine->library.readable || mine->rev == toldRev || changedTimer.isActive())
        {
            return;
        }
        toldRev = mine->rev;
        send("lib.changed", {{QStringLiteral("rev"), mine->rev}});
        changedTimer.start(kChangedMs); // at most once in that time; tellChanged() runs again after it
    }

    void answerWaitingPages()
    {
        listLook = 0;
        const QVector<QJsonObject> waiting = std::exchange(waitingPages, {});
        for (const QJsonObject& request : waiting)
        {
            answerPage(request);
        }
    }

    void answerPage(const QJsonObject& request)
    {
        if (listLook != 0)
        {
            if (waitingPages.size() < 16)
            {
                waitingPages << request;
            }
            return;
        }
        const double from = request.value(QLatin1String("from")).toDouble(0);
        // Never an empty list while the music can't be read, or everything would be copied again (rule 27).
        if (!mine || !mine->library.readable || from < 0 || from > mine->library.songs.size())
        {
            link->answerError(Channel::Control, request, QStringLiteral("bad"));
            return;
        }
        const QVector<Song>& songs = mine->library.songs;
        const int first = static_cast<int>(from);
        QJsonArray page;
        int next = first;
        qsizetype bytes = 0;
        while (next < songs.size() && next - first < kPageSongs)
        {
            const QJsonObject song = SongJson(songs.at(next));
            bytes += QJsonDocument(song).toJson(QJsonDocument::Compact).size() + 1;
            if (bytes > kPageBytes)
            {
                break; // one song always fits: the texts are cut
            }
            page << song;
            ++next;
        }
        QJsonObject answer = Message("lib.page", {
            {QStringLiteral("rev"), mine->rev},
            {QStringLiteral("from"), first},
            {QStringLiteral("total"), songs.size()},
            {QStringLiteral("songs"), page},
        });
        if (next < songs.size())
        {
            answer.insert(QStringLiteral("next"), next);
        }
        toldRev = mine->rev;
        link->answer(Channel::Control, request, answer);
    }

    // The phone's songs

    void readTheirs(Read done)
    {
        if (!isConnected)
        {
            done(QStringLiteral("lost"));
            return;
        }
        readers << std::move(done);
        if (readers.size() == 1)
        {
            readTries = 0;
            readFrom(0);
        }
    }

    void readDone(const QString& error)
    {
        reading.reset();
        const QVector<Read> waiting = std::exchange(readers, {});
        for (const Read& reader : waiting)
        {
            reader(error);
        }
    }

    void readFrom(int from)
    {
        if (from == 0)
        {
            reading = std::make_shared<Theirs>();
            reading->connection = connection;
        }
        link->request(Channel::Control, Message("lib.get", {{QStringLiteral("from"), from}}), q, [this, from, list = reading](const QJsonObject& page) {
            if (reading == list && list)
            {
                readPage(from, page);
            }
        });
    }

    void readPage(int from, const QJsonObject& page)
    {
        const QString error = ErrorOf(page);
        if (!error.isEmpty())
        {
            // From lib.get, open_app means the phone may not read its music (rule 27).
            readDone(error == QLatin1String("timeout") ? QStringLiteral("lost")
                     : error == QLatin1String("open_app") ? QStringLiteral("open_app_music") : error);
            return;
        }
        const QString rev = page.value(QLatin1String("rev")).toString();
        const QJsonValue songs = page.value(QLatin1String("songs"));
        if (!songs.isArray())
        {
            readDone(QStringLiteral("bad"));
            return;
        }
        if (from == 0)
        {
            if (theirs && theirs->connection == connection && theirs->rev == rev)
            {
                readDone({});
                return;
            }
            reading->rev = rev;
        }
        else if (reading->rev != rev)
        {
            // The list changed while it was read.
            if (++readTries >= kMaxTries)
            {
                readDone(QStringLiteral("changed"));
                return;
            }
            later(kRetryMs, [this, list = reading]() {
                if (reading == list && list)
                {
                    readFrom(0);
                }
            });
            return;
        }
        const QJsonArray array = songs.toArray();
        for (const QJsonValue& value : array)
        {
            const Song song = ReadSong(value.toObject());
            if (IsEntryId(song.id) && !reading->byId.contains(song.id))
            {
                reading->byId.insert(song.id, static_cast<int>(reading->songs.size()));
                reading->songs << song;
            }
        }
        const QJsonValue next = page.value(QLatin1String("next"));
        if (reading->songs.size() > kMaxSongs)
        {
            readDone(QStringLiteral("bad"));
        }
        else if (next.isUndefined())
        {
            {
                QMutexLocker lock(&mutex);
                theirs = reading;
            }
            readDone({});
        }
        else if (next.toInt(-1) <= from || next.toInt(-1) > kMaxSongs || array.isEmpty())
        {
            readDone(QStringLiteral("bad"));
        }
        else
        {
            readFrom(next.toInt());
        }
    }

    // Pairs

    void setMatches(std::shared_ptr<const Matches> next)
    {
        bool changed;
        {
            QMutexLocker lock(&mutex);
            changed = matches->toPhone != next->toPhone || matches->toPc != next->toPc || matches->missingOnPhone != next->missingOnPhone
                || matches->missingOnPc != next->missingOnPc;
            matches = std::move(next);
        }
        if (changed)
        {
            emit q->matchesChanged();
        }
    }

    // Compares both lists as last read. `done` runs after a comparison that began after this call.
    void match(std::function<void()> done)
    {
        if (done)
        {
            matchers << std::move(done);
        }
        else if (matchers.isEmpty())
        {
            matchers << []() {};
        }
        if (!isMatching)
        {
            runMatch();
        }
    }

    void runMatch()
    {
        const QVector<std::function<void()>> waiting = std::exchange(matchers, {});
        if (!mine || !theirs)
        {
            for (const auto& done : waiting)
            {
                done();
            }
            return;
        }
        flushPairs();
        isMatching = true;
        onWorker([mine = mine, theirs = theirs, store = store]() {
            return std::shared_ptr<const Matches>(std::make_shared<Matches>(FindMatches(mine->library.songs, theirs->songs, store->pairs())));
        }, [this, waiting, from = theirs](const std::shared_ptr<const Matches>& result) {
            isMatching = false;
            if (isConnected && from->connection == connection)
            {
                setMatches(result);
                matchedOn = connection;
                if (session) // this Sync's copies may be in neither list yet
                {
                    QVector<QPair<QString, QString>> pairs;
                    for (auto it = session->copiedIds.constBegin(); it != session->copiedIds.constEnd(); ++it)
                    {
                        pairs.append({it.value(), it.key()});
                    }
                    for (auto it = session->theirCopies.constBegin(); it != session->theirCopies.constEnd(); ++it)
                    {
                        pairs.append({it.key(), it.value()});
                    }
                    applyPairs(pairs);
                }
            }
            for (const auto& done : waiting)
            {
                done();
            }
            if (!matchers.isEmpty() && !isMatching)
            {
                runMatch();
            }
        });
    }

    // A copy just made counts as the same song at once, before the lists are read again (rule 31).
    void addPair(const QString& pcId, const QString& phoneId)
    {
        newPairs.append({pcId, phoneId});
        if (!pairsTimer.isActive())
        {
            pairsTimer.start(1000);
        }
    }

    void flushPairs()
    {
        pairsTimer.stop();
        if (newPairs.isEmpty())
        {
            return;
        }
        const QVector<QPair<QString, QString>> pairs = std::exchange(newPairs, {});
        work.start([store = store, pairs]() { store->addPairs(pairs); });
        applyPairs(pairs);
    }

    void applyPairs(const QVector<QPair<QString, QString>>& pairs)
    {
        if (!isConnected || pairs.isEmpty())
        {
            return;
        }
        auto next = std::make_shared<Matches>(*q->matches());
        for (const auto& [pc, phone] : pairs)
        {
            next->missingOnPhone.remove(pc);
            next->missingOnPc.remove(phone);
            next->checkOnPhone.remove(pc);
            next->checkOnPc.remove(phone);
            const Song* here = mine ? mine->find(pc) : nullptr;
            const Song* there = theirs ? theirs->find(phone) : nullptr;
            if ((here && here->hidden) || (there && there->hidden))
            {
                continue;
            }
            if (!next->toPhone.contains(pc))
            {
                next->toPhone.insert(pc, phone);
            }
            if (!next->toPc.contains(phone))
            {
                next->toPc.insert(phone, pc);
            }
        }
        setMatches(next);
    }

    // After hello and each lib.changed (8).
    void keepUp()
    {
        // Even when held, a new connection needs its first pairs, or the phone knows no song here.
        if ((isHeld && matchedOn == connection) || !isConnected || !app.can.contains(QStringLiteral("library")))
        {
            return;
        }
        readTheirs([this, on = connection](const QString& error) {
            if (on != connection || (isHeld && matchedOn == connection))
            {
                return;
            }
            if (error.isEmpty())
            {
                keepUpTries = 0;
                match({});
            }
            else if (++keepUpTries < 3)
            {
                later(kRetryMs, [this, on]() {
                    if (on == connection)
                    {
                        keepUp();
                    }
                });
            }
        });
    }

    void release()
    {
        if (!session)
        {
            isHeld = false;
            keepUpTries = 0;
            keepUp();
            if (theirs)
            {
                match({});
            }
        }
    }

    // Driver

    SessionPtr newSession(bool driver, bool lists)
    {
        auto s = std::make_shared<Session>();
        s->driver = driver;
        s->lists = lists;
        session = s;
        isHeld = true;
        return s;
    }

    void start()
    {
        if (session)
        {
            return;
        }
        if (!isConnected || !app.can.contains(QStringLiteral("sync")) || !app.can.contains(QStringLiteral("library")))
        {
            SyncResult result;
            result.error = isConnected ? QStringLiteral("unknown") : QStringLiteral("lost");
            emit q->finished(result);
            return;
        }
        const SessionPtr s = newSession(true, store->syncLists() && app.can.contains(QStringLiteral("lists")));
        setPhase(SyncPhase::Preparing);
        greet(s);
    }

    void greet(const SessionPtr& s)
    {
        ask(s, "sync.start", {{QStringLiteral("lists"), s->lists}}, [this, s](const QJsonObject& answer) {
            const QString error = ErrorOf(answer);
            if (!error.isEmpty())
            {
                fail(s, error);
                return;
            }
            s->started = true;
            s->plan = {};
            s->plan.lists = s->lists;
            s->plan.freeThere = Bytes(answer, "free");
            if (!s->single.isEmpty())
            {
                copyOne(s);
                return;
            }
            // Songs added or removed since the last scan would be copied twice, or missed (rule 38).
            look({}, [this, s, round = s->round]() {
                if (session == s && s->round == round)
                {
                    readForPlan(s);
                }
            });
        });
    }

    void readForPlan(const SessionPtr& s)
    {
        if (!mine->library.readable)
        {
            fail(s, QStringLiteral("folder"));
            return;
        }
        readTheirs([this, s, round = s->round](const QString& error) {
            if (session != s || s->round != round)
            {
                return;
            }
            if (!error.isEmpty())
            {
                fail(s, error);
                return;
            }
            match([this, s, round]() {
                if (session == s && s->round == round)
                {
                    onWorker([]() { return FreeBytes(SyncMusicFolder()); }, [this, s, round](qint64 free) {
                        if (session == s && s->round == round)
                        {
                            s->plan.freeHere = qMax<qint64>(0, free);
                            makePlan(s);
                        }
                    });
                }
            });
        });
    }

    void makePlan(const SessionPtr& s)
    {
        const std::shared_ptr<const Matches> found = q->matches();
        const QSet<QString> skipped = store->skipped();
        const QStringList playable = PlayableExtensions();
        s->plan.songs.clear();
        s->plan.cannotPlayHere = 0;
        s->plan.cannotPlayThere = 0;
        const auto offer = [&](const QVector<Song>& songs, bool toThisPc, const QSet<QString>& missing, const QSet<QString>& check, int& cannotPlay) {
            for (const Song& song : songs)
            {
                const bool isMissing = missing.contains(song.id);
                if (song.hidden || (!isMissing && !check.contains(song.id)))
                {
                    continue;
                }
                if (toThisPc ? !playable.contains(song.ext) : !canPlayThere(song.ext))
                {
                    cannotPlay += isMissing;
                }
                else if (!skipped.contains(song.id))
                {
                    s->plan.songs.append({song, toThisPc, !isMissing});
                }
            }
        };
        offer(theirs->songs, true, found->missingOnPc, found->checkOnPc, s->plan.cannotPlayHere);
        offer(mine->library.songs, false, found->missingOnPhone, found->checkOnPhone, s->plan.cannotPlayThere);
        s->planned = true;
        setPhase(SyncPhase::Planning);
        emit q->planReady(s->plan);
    }

    void copy(const QSet<QString>& ids)
    {
        const SessionPtr s = session;
        if (!s || !s->driver || !s->planned || s->copying)
        {
            return;
        }
        s->want.clear();
        s->there.clear();
        for (const PlanSong& song : std::as_const(s->plan.songs)) // only what the plan offered
        {
            if (ids.contains(song.song.id))
            {
                if (song.toThisPc)
                {
                    s->want << song.song;
                }
                else
                {
                    s->there << song.song.id;
                }
            }
        }
        s->copying = true;
        s->tries = 0;
        countWant(s);
        s->progress.totalThere = static_cast<int>(s->there.size());
        if (s->needResume)
        {
            setPhase(SyncPhase::Paused);
            if (isConnected)
            {
                resume(s);
            }
            return;
        }
        setPhase(SyncPhase::Copying);
        round(s);
    }

    void copyOne(const SessionPtr& s)
    {
        const Song* song = mine ? mine->find(s->singleId) : nullptr;
        if (!song || s->plan.freeThere - song->size < kKeepFreeBytes)
        {
            fail(s, song ? QStringLiteral("space") : QStringLiteral("not_found"));
            return;
        }
        s->there = QStringList{s->singleId};
        s->progress.totalThere = 1;
        s->copying = true;
        setPhase(SyncPhase::Copying);
        round(s);
    }

    // Everything after the plan, on one connection; starts over after a resume.
    void round(const SessionPtr& s)
    {
        ++s->round;
        s->inLists = false;
        s->partDone = false;
        sendWant(s, 0);
    }

    void sendWant(const SessionPtr& s, int from)
    {
        const int to = static_cast<int>(qMin<qsizetype>(s->there.size(), from + kMaxIds));
        QJsonObject fields{{QStringLiteral("songs"), QJsonArray::fromStringList(s->there.mid(from, to - from))}};
        if (to < s->there.size())
        {
            fields.insert(QStringLiteral("more"), true);
        }
        ask(s, "sync.want", fields, [this, s, to](const QJsonObject& answer) {
            const QString error = ErrorOf(answer);
            if (error == QLatin1String("not_found"))
            {
                startOver(s);
            }
            else if (!error.isEmpty())
            {
                failOrRetry(s, error);
            }
            else if (to < s->there.size())
            {
                sendWant(s, to);
            }
            else
            {
                runPart(s);
            }
        });
    }

    // The other side no longer has this Sync: make a new plan, without what has arrived.
    void startOver(const SessionPtr& s)
    {
        ++s->round;
        receiver.stop();
        stopPart(s);
        keep(s, [this, s]() {
            s->copying = false;
            s->planned = false;
            s->needResume = false;
            s->theirDone = false;
            s->inLists = false;
            s->failed.clear();
            s->noMore = false;
            s->noSpace = false;
            s->want.clear();
            s->there.clear();
            s->progress = {};
            setPhase(SyncPhase::Preparing);
            greet(s);
        });
    }

    void resume(const SessionPtr& s)
    {
        ++s->round;
        ask(s, "sync.start", {{QStringLiteral("lists"), s->lists}, {QStringLiteral("resume"), true}}, [this, s](const QJsonObject& answer) {
            const QString error = ErrorOf(answer);
            if (error == QLatin1String("not_found"))
            {
                lostTimer.stop();
                startOver(s);
            }
            else if (!error.isEmpty())
            {
                failOrRetry(s, error);
            }
            else
            {
                lostTimer.stop();
                s->needResume = false;
                if (s->copying) // else the plan is still on screen
                {
                    setPhase(SyncPhase::Copying);
                    round(s);
                }
            }
        });
    }

    // A late answer isn't a lost connection: try again after a moment.
    void failOrRetry(const SessionPtr& s, const QString& error)
    {
        if (error == QLatin1String("lost"))
        {
            return; // disconnected() reports it too
        }
        if (error != QLatin1String("timeout") || !s->single.isEmpty() || ++s->tries >= kMaxTries)
        {
            fail(s, error);
            return;
        }
        ++s->round;
        receiver.stop();
        stopPart(s);
        s->needResume = true;
        later(kRetryMs, [this, s, round = s->round]() {
            if (session == s && s->round == round && isConnected && s->needResume)
            {
                resume(s);
            }
        });
    }

    // Step 7, once both parts are done.
    void afterParts(const SessionPtr& s)
    {
        if (!s->driver || !s->partDone || !s->theirDone || s->inLists)
        {
            return;
        }
        if (!s->lists)
        {
            finish(s);
            return;
        }
        s->inLists = true;
        setPhase(SyncPhase::Lists);
        withMatches(s, [this, s](bool ok) {
            if (!ok)
            {
                failOrRetry(s, QStringLiteral("timeout"));
                return;
            }
            s->missing.clear();
            s->pages = ListPages(mine.get());
            putLists(s, 0);
        });
    }

    void finish(const SessionPtr& s)
    {
        send("sync.end");
        close(s, true, false, {});
    }

    // The pairs from this connection, with every copy included.
    void withMatches(const SessionPtr& s, std::function<void(bool)> next)
    {
        flushPairs();
        if (matchedOn == connection && theirs)
        {
            next(true);
            return;
        }
        readTheirs([this, s, round = s->round, next = std::move(next)](const QString& error) {
            if (session != s || s->round != round)
            {
                return;
            }
            if (!error.isEmpty())
            {
                next(false);
                return;
            }
            match([this, s, round, next]() {
                if (session == s && s->round == round)
                {
                    flushPairs();
                    next(true);
                }
            });
        });
    }

    void putLists(const SessionPtr& s, int index)
    {
        QJsonObject page = s->pages.at(index);
        page.remove(QStringLiteral("next"));
        if (index + 1 < s->pages.size())
        {
            page.insert(QStringLiteral("more"), true);
        }
        ask(s, "lists.put", page, [this, s, index](const QJsonObject& answer) {
            const QString error = ErrorOf(answer);
            if (!error.isEmpty())
            {
                failOrRetry(s, error);
            }
            else if (index + 1 < s->pages.size())
            {
                putLists(s, index + 1);
            }
            else
            {
                getLists(s, 0);
            }
        });
    }

    void getLists(const SessionPtr& s, qint64 from)
    {
        ask(s, "lists.get", {{QStringLiteral("from"), from}}, [this, s, from](const QJsonObject& page) {
            const QString error = ErrorOf(page);
            if (!error.isEmpty())
            {
                failOrRetry(s, error);
                return;
            }
            merge(s, page);
            const QJsonValue next = page.value(QLatin1String("next"));
            if (next.isUndefined())
            {
                finish(s);
            }
            else if (next.toInteger(-1) <= from)
            {
                fail(s, QStringLiteral("bad"));
            }
            else
            {
                getLists(s, next.toInteger());
            }
        });
    }

    // Both sides

    // Adds what the phone sent; never removes anything (7.4).
    void merge(const SessionPtr& s, const QJsonObject& lists)
    {
        if (!mine)
        {
            return;
        }
        if (!s->listsRead)
        {
            s->listsRead = true;
            s->playlists = mine->library.playlists;
        }
        const std::shared_ptr<const Matches> found = q->matches();
        const auto here = [&](const QString& id) -> const Song* {
            const Song* song = mine->find(found->toPc.value(id));
            return song && !song->hidden ? song : nullptr;
        };
        QStringList loved;
        const QJsonArray sentLoved = lists.value(QLatin1String("loved")).toArray();
        for (const QJsonValue& id : sentLoved)
        {
            const Song* song = here(id.toString());
            if (song && !song->loved && !s->newlyLoved.contains(song->id))
            {
                s->newlyLoved.insert(song->id);
                loved << song->path;
                ++s->lovedAdded;
            }
        }
        QVector<PlaylistData> additions;
        QHash<QString, int> byName; // the first with each name
        for (int i = static_cast<int>(s->playlists.size()) - 1; i >= 0; --i)
        {
            byName.insert(NameKey(s->playlists.at(i).name), i);
        }
        struct Holds
        {
            QSet<QString> have;
            QSet<QString> haveThere; // the phone knows one of two copies here; the playlist may hold the other
        };
        QHash<int, Holds> looked; // the same playlist can come many times
        const QJsonArray sentPlaylists = lists.value(QLatin1String("playlists")).toArray();
        for (const QJsonValue& value : sentPlaylists)
        {
            const QJsonObject sent = value.toObject();
            const QString name = PlainName(sent.value(QLatin1String("name")).toString(), 300).trimmed();
            if (name.isEmpty())
            {
                continue;
            }
            const int at = byName.value(NameKey(name), static_cast<int>(s->playlists.size()));
            const bool isNew = at == s->playlists.size();
            if (isNew && at >= kMaxPlaylists)
            {
                continue;
            }
            if (!looked.contains(at))
            {
                Holds& holds = looked[at];
                for (const QString& path : isNew ? QStringList() : s->playlists.at(at).trackPaths)
                {
                    holds.have.insert(PathKey(path));
                    if (const Song* song = mine->at(path))
                    {
                        holds.haveThere.insert(found->toPhone.value(song->id));
                    }
                }
            }
            auto& [have, haveThere] = looked[at];
            PlaylistData added{isNew ? name : s->playlists.at(at).name, {}};
            int lacking = 0;
            const QJsonArray ids = sent.value(QLatin1String("songs")).toArray();
            for (const QJsonValue& id : ids)
            {
                const Song* song = here(id.toString());
                if (!song)
                {
                    ++lacking;
                }
                else if (!haveThere.contains(id.toString()) && !have.contains(PathKey(song->path)))
                {
                    have.insert(PathKey(song->path));
                    haveThere.insert(id.toString());
                    added.trackPaths << song->path;
                }
            }
            if (lacking > 0)
            {
                auto known = std::find_if(s->missing.begin(), s->missing.end(), [&name](const auto& entry) { return entry.first == name; });
                if (known == s->missing.end())
                {
                    s->missing.append({name, lacking});
                }
                else
                {
                    known->second += lacking;
                }
            }
            s->playlistSongsAdded += static_cast<int>(added.trackPaths.size());
            if (isNew)
            {
                ++s->playlistsAdded;
                byName.insert(NameKey(name), at);
                s->playlists << added;
                additions << added;
            }
            else if (!added.trackPaths.isEmpty())
            {
                s->playlists[at].trackPaths << added.trackPaths;
                additions << added;
            }
        }
        if (!loved.isEmpty() || !additions.isEmpty())
        {
            emit q->listsArrived(loved, additions);
        }
    }

    void countWant(const SessionPtr& s)
    {
        Progress& p = s->progress;
        p.doneHere = 0;
        p.failedHere = 0;
        p.totalHere = static_cast<int>(s->want.size());
        p.ofHere = 0;
        s->settled = 0;
        for (const Song& song : std::as_const(s->want))
        {
            const bool isCopied = s->copied.contains(song.id);
            const bool isFailed = s->failed.contains(song.id);
            p.doneHere += isCopied;
            p.failedHere += isFailed;
            p.ofHere += song.size;
            s->settled += isCopied || isFailed ? song.size : 0;
        }
        p.bytesHere = s->settled;
    }

    void runPart(const SessionPtr& s)
    {
        s->partRunning = true;
        s->partDone = false;
        s->index = 0;
        s->told = {};
        countWant(s);
        showProgress(s);
        progressTimer.start(kProgressMs);
        nextSong(s);
    }

    void stopPart(const SessionPtr& s)
    {
        s->partRunning = false;
        progressTimer.stop();
    }

    void nextSong(const SessionPtr& s)
    {
        while (s->index < s->want.size())
        {
            const Song& song = s->want.at(s->index);
            if (s->copied.contains(song.id) || s->failed.contains(song.id))
            {
                ++s->index;
            }
            else if (s->noMore || song.hidden || !IsSyncExtension(song.ext))
            {
                songFailed(s, song);
                ++s->index;
            }
            else if (receiver.isFinishing())
            {
                return; // from the round before; fetched() goes on
            }
            else
            {
                s->progress.titleHere = PlainName(song.title, 300);
                receiver.fetch(song);
                return;
            }
        }
        s->progress.titleHere.clear();
        keep(s, [this, s]() {
            stopPart(s);
            showProgress(s);
            tellProgress(s);
            sendDone(s);
            s->partDone = true;
            afterParts(s);
        });
    }

    void songFailed(const SessionPtr& s, const Song& song)
    {
        s->failed.insert(song.id);
        ++s->progress.failedHere;
        s->settled += song.size;
    }

    void fetched(const Song& song, const QString& path, const QString& code)
    {
        const SessionPtr s = session;
        if (!s) // can't happen: a Sync only ends once its last song is in place
        {
            return;
        }
        if (code.isEmpty())
        {
            const QString id = store->entryId(path);
            s->copied.insert(song.id, path);
            s->copiedIds.insert(song.id, id);
            ++s->progress.doneHere;
            s->settled += song.size;
            addPair(id, song.id);
            if (isConnected) // now, as after a Stop the code below isn't reached
            {
                sendPairs({qMakePair(song.id, id)});
            }
        }
        else if (!receiver.isStopped()) // a stopped one is asked for again if this Sync goes on
        {
            s->noSpace = s->noSpace || code == QLatin1String("space");
            s->noMore = s->noMore || s->noSpace || code == QLatin1String("no_transfer");
            songFailed(s, song);
        }
        if (s->closeWhenPlaced)
        {
            const auto end = std::exchange(s->closeWhenPlaced, {});
            end();
            return;
        }
        if (s->partRunning)
        {
            // Not from inside the receiver's own call.
            later(0, [this, s, round = s->round]() {
                if (session == s && s->round == round && s->partRunning)
                {
                    nextSong(s);
                }
            });
        }
    }

    // Has the new songs added to the library, and learns their ids there.
    void keep(const SessionPtr& s, std::function<void()> next)
    {
        if (s->kept == s->copied.size())
        {
            next();
            return;
        }
        const int count = static_cast<int>(s->copied.size());
        look(s->copied.values(), [this, s, count, next = std::move(next), round = s->round]() {
            s->kept = count;
            learnIds(s);
            if (session == s && s->round == round)
            {
                next();
            }
        });
    }

    // The library may spell a path differently from SyncMusicFolder() ("c:/music"), which gives it another id.
    void learnIds(const SessionPtr& s)
    {
        for (auto it = s->copied.constBegin(); it != s->copied.constEnd(); ++it)
        {
            const Song* song = mine ? mine->at(it.value()) : nullptr;
            if (song && song->id != s->copiedIds.value(it.key()))
            {
                s->copiedIds.insert(it.key(), song->id);
                addPair(song->id, it.key());
            }
        }
        flushPairs();
    }

    void sendPairs(const QVector<QPair<QString, QString>>& pairs)
    {
        for (qsizetype from = 0; from < pairs.size(); from += kMaxPairs)
        {
            QJsonArray some;
            for (qsizetype i = from; i < qMin<qsizetype>(pairs.size(), from + kMaxPairs); ++i)
            {
                some << QJsonArray{pairs.at(i).first, pairs.at(i).second};
            }
            send("sync.pairs", {{QStringLiteral("pairs"), some}});
        }
    }

    void sendDone(const SessionPtr& s)
    {
        QVector<QPair<QString, QString>> pairs;
        for (auto it = s->copiedIds.constBegin(); it != s->copiedIds.constEnd(); ++it)
        {
            pairs.append({it.key(), it.value()});
        }
        sendPairs(pairs);
        send("sync.done", {{QStringLiteral("copied"), s->copied.size()}, {QStringLiteral("failed"), s->failed.size()}});
    }

    void tellProgress(const SessionPtr& s)
    {
        const Progress& p = s->progress;
        const QJsonObject now{
            {QStringLiteral("done"), p.doneHere},
            {QStringLiteral("failed"), p.failedHere},
            {QStringLiteral("total"), p.totalHere},
            {QStringLiteral("bytes"), p.bytesHere},
            {QStringLiteral("of"), p.ofHere},
            {QStringLiteral("title"), p.titleHere},
        };
        if (now != s->told)
        {
            s->told = now;
            send("sync.progress", now);
        }
    }

    void showProgress(const SessionPtr& s)
    {
        s->progress.bytesHere = qMin(s->progress.ofHere, s->settled + (s->partRunning ? receiver.received() : 0));
        emit q->progressChanged(s->progress);
    }

    // Leaves the plan, or ends the Sync. `shown`: with a result.
    void close(const SessionPtr& s, bool shown, bool stopped, const QString& error)
    {
        if (s->closeWhenPlaced)
        {
            return;
        }
        ++s->round;
        receiver.stop();
        stopPart(s);
        lostTimer.stop();
        const auto end = [this, s, shown, stopped, error]() {
            session.reset();
            if (listLook != 0)
            {
                answerWaitingPages();
            }
            SyncResult result;
            result.songs = s->progress;
            result.songs.doneHere = static_cast<int>(s->copied.size());
            result.songs.titleHere.clear();
            result.songs.titleThere.clear();
            result.lovedAdded = s->lovedAdded;
            result.playlistSongsAdded = s->playlistSongsAdded;
            result.playlistsAdded = s->playlistsAdded;
            result.stopped = stopped;
            result.error = error;
            if (error.isEmpty() && s->noSpace)
            {
                if (s->copied.isEmpty() && s->progress.doneThere == 0)
                {
                    result.error = QStringLiteral("space_here");
                }
                else
                {
                    result.notes << Tr("There isn't enough space on this PC for the rest.");
                }
            }
            for (const auto& [name, count] : std::as_const(s->missing))
            {
                result.notes << (count == 1 ? Tr("1 song of the playlist %1 isn't on this PC.").arg(name)
                                            : Tr("%1 songs of the playlist %2 aren't on this PC.").arg(QString::number(count), name));
            }
            setPhase(SyncPhase::Idle);
            if (!s->single.isEmpty())
            {
                const QString copy = s->theirCopies.value(s->singleId);
                emit q->singleCopied(s->single, copy, !copy.isEmpty() ? QString() : !error.isEmpty() ? error : QStringLiteral("bad"));
            }
            else if (shown)
            {
                emit q->finished(result);
            }
            // Not waited for: a scan can take a while.
            if (s->kept != s->copied.size())
            {
                look(s->copied.values(), [this, s]() {
                    learnIds(s);
                    release();
                });
            }
            else
            {
                flushPairs();
                release();
            }
        };
        if (receiver.isFinishing())
        {
            s->closeWhenPlaced = end; // a song that is there but not known here would come twice
        }
        else
        {
            end();
        }
    }

    void fail(const SessionPtr& s, const QString& error)
    {
        if (isConnected && (s->started || error == QLatin1String("timeout")))
        {
            send(s->copying ? "sync.stop" : "sync.end");
        }
        close(s, true, false, error == QLatin1String("timeout") ? QStringLiteral("lost") : error);
    }

    void stop()
    {
        const SessionPtr s = session;
        if (!s || s->closeWhenPlaced)
        {
            return;
        }
        if (isConnected)
        {
            send(s->driver && !s->copying ? "sync.end" : "sync.stop");
        }
        close(s, s->copying, true, {});
    }

    // The other side

    void onStart(const QJsonObject& request)
    {
        const SessionPtr old = session;
        if (request.value(QLatin1String("resume")).toBool())
        {
            if (!old || old->driver || old->closeWhenPlaced)
            {
                link->answerError(Channel::Control, request, QStringLiteral("not_found"));
                return;
            }
            ++old->round;
            receiver.stop();
            stopPart(old);
            lostTimer.stop();
            old->needResume = false;
            old->wantParts.clear();
            setPhase(old->copying ? SyncPhase::Copying : SyncPhase::OtherPlans);
            sayReady(old, request);
            return;
        }
        // If both tapped, the PC goes first: the phone never throws out a Sync this PC began.
        if (old && (old->driver || old->closeWhenPlaced))
        {
            link->answerError(Channel::Control, request, QStringLiteral("busy"));
            return;
        }
        if (old)
        {
            close(old, false, false, {});
            if (session) // its last song is still being saved
            {
                link->answerError(Channel::Control, request, QStringLiteral("busy"));
                return;
            }
        }
        const SessionPtr s = newSession(false, request.value(QLatin1String("lists")).toBool());
        s->started = true;
        setPhase(SyncPhase::OtherPlans);
        // This PC scans its music before it answers. If that is slow, the phone's lib.get waits instead (rule 38).
        auto answered = std::make_shared<bool>(false);
        const auto current = [this, s, answered, round = s->round]() { return !*answered && session == s && s->round == round; };
        listLook = look({}, [this, s, request, answered, current]() {
            if (!current())
            {
                return;
            }
            *answered = true;
            if (mine->library.readable)
            {
                sayReady(s, request);
            }
            else
            {
                link->answerError(Channel::Control, request, QStringLiteral("bad"));
                close(s, false, false, {});
            }
        });
        later(kReadyMs, [this, s, request, answered, current]() {
            if (current())
            {
                *answered = true;
                sayReady(s, request);
            }
        });
    }

    void sayReady(const SessionPtr& s, const QJsonObject& request)
    {
        onWorker([]() { return FreeBytes(SyncMusicFolder()); }, [this, s, request](qint64 free) {
            if (session == s)
            {
                link->answer(Channel::Control, request, Message("sync.ready", {{QStringLiteral("free"), qMax<qint64>(0, free)}}));
            }
        });
    }

    void onWant(const QJsonObject& request)
    {
        const SessionPtr s = session;
        if (!s || s->driver || s->closeWhenPlaced)
        {
            link->answerError(Channel::Control, request, QStringLiteral("not_found"));
            return;
        }
        const QJsonArray ids = request.value(QLatin1String("songs")).toArray();
        if (!request.value(QLatin1String("songs")).isArray() || ids.size() > kMaxIds || s->wantParts.size() + ids.size() > kMaxSongs)
        {
            s->wantParts.clear();
            link->answerError(Channel::Control, request, QStringLiteral("bad"));
            return;
        }
        for (const QJsonValue& id : ids)
        {
            s->wantParts << id.toString();
        }
        link->answerOk(Channel::Control, request);
        if (request.value(QLatin1String("more")).toBool())
        {
            return;
        }
        QStringList all = std::exchange(s->wantParts, {});
        all.removeDuplicates();
        ++s->round;
        receiver.stop();
        stopPart(s);
        lostTimer.stop();
        s->needResume = false;
        s->copying = true;
        s->inLists = false;
        s->partDone = false;
        s->missing.clear(); // after a resume the lists come again (rule 57)
        setPhase(SyncPhase::Copying);
        s->wanted = all;
        readForPart(s, 0);
    }

    // Reads the phone's list again if it changed (rule 40), and makes the pairs the lists need (rule 52).
    void readForPart(const SessionPtr& s, int tries)
    {
        const auto go = [this, s](bool known) {
            s->want.clear();
            for (const QString& id : std::as_const(s->wanted))
            {
                const Song* song = known && theirs ? theirs->find(id) : nullptr;
                Song unknown; // has no ending, so it is refused
                unknown.id = id;
                s->want << (song ? *song : unknown);
            }
            runPart(s);
        };
        if (s->wanted.isEmpty() && !s->lists)
        {
            go(false);
            return;
        }
        readTheirs([this, s, tries, go, round = s->round](const QString& error) {
            if (session != s || s->round != round || !isConnected)
            {
                return;
            }
            if (error.isEmpty())
            {
                match([this, s, go, round]() {
                    if (session == s && s->round == round)
                    {
                        go(true);
                    }
                });
            }
            else if (tries < 2)
            {
                later(kRetryMs, [this, s, tries, round]() {
                    if (session == s && s->round == round && isConnected)
                    {
                        readForPart(s, tries + 1);
                    }
                });
            }
            else
            {
                go(false); // every song counts as failed, so the phone isn't kept waiting
            }
        });
    }

    void onPairs(const QJsonObject& message)
    {
        const SessionPtr s = session;
        const QJsonArray pairs = message.value(QLatin1String("pairs")).toArray();
        if (!s || !mine)
        {
            return;
        }
        for (qsizetype i = 0; i < qMin<qsizetype>(pairs.size(), kMaxPairs); ++i)
        {
            // The first id is where the file came from: this PC.
            const QString own = pairs.at(i).toArray().at(0).toString();
            const QString copy = pairs.at(i).toArray().at(1).toString();
            if (IsEntryId(copy) && mine->find(own) && s->theirCopies.value(own) != copy)
            {
                s->theirCopies.insert(own, copy);
                addPair(own, copy);
            }
        }
    }

    void onLists(const QJsonObject& request)
    {
        const SessionPtr s = session;
        const bool put = Type(request) == QLatin1String("lists.put");
        if (!s || s->driver || s->closeWhenPlaced)
        {
            link->answerError(Channel::Control, request, QStringLiteral("bad"));
            return;
        }
        const bool on = store->syncLists(); // when off here, nothing is taken or given (rule 51)
        if (put)
        {
            if (!on)
            {
                link->answerOk(Channel::Control, request);
                return;
            }
            s->inLists = true;
            setPhase(SyncPhase::Lists);
            // After a resume the lists can come before the pairs (rule 42); without them every song counts as missing.
            withMatches(s, [this, s, request](bool ok) {
                if (!ok)
                {
                    link->answerError(Channel::Control, request, QStringLiteral("bad"));
                    return;
                }
                merge(s, request);
                link->answerOk(Channel::Control, request);
            });
            return;
        }
        const qint64 from = request.value(QLatin1String("from")).toInteger(0);
        if (from == 0)
        {
            s->pages = ListPages(on ? mine.get() : nullptr);
        }
        int index = from == 0 ? 0 : -1;
        for (int i = 0; from != 0 && i + 1 < s->pages.size(); ++i)
        {
            if (s->pages.at(i).value(QLatin1String("next")).toInteger(-1) == from)
            {
                index = i + 1;
            }
        }
        if (index < 0)
        {
            link->answerError(Channel::Control, request, QStringLiteral("bad"));
            return;
        }
        link->answer(Channel::Control, request, Message("lists", s->pages.at(index)));
    }

    // The connection

    void onMessage(Channel channel, const QJsonObject& message)
    {
        const QString type = Type(message);
        if (type == QLatin1String("lib.get"))
        {
            answerPage(message);
        }
        else if (type == QLatin1String("lib.changed"))
        {
            keepUpTries = 0;
            keepUp();
        }
        else if (type == QLatin1String("sync.start"))
        {
            onStart(message);
        }
        else if (type == QLatin1String("sync.want"))
        {
            onWant(message);
        }
        else if (type == QLatin1String("sync.pairs"))
        {
            onPairs(message);
        }
        else if (type == QLatin1String("lists.put") || type == QLatin1String("lists.get"))
        {
            onLists(message);
        }
        else if (type == QLatin1String("file.get"))
        {
            sender.get(message, mine ? mine->find(message.value(QLatin1String("e")).toString()) : nullptr);
        }
        else if (type == QLatin1String("file.cancel"))
        {
            sender.cancel(message);
        }
        else if (type == QLatin1String("file.end") || type == QLatin1String("error"))
        {
            receiver.message(message);
        }
        else if (!onSession(type, message))
        {
            link->answerError(channel, message, QStringLiteral("unknown"));
        }
    }

    // Messages that need a running Sync and get no answer.
    bool onSession(const QString& type, const QJsonObject& message)
    {
        const SessionPtr s = session;
        const bool open = s && !s->closeWhenPlaced;
        if (type == QLatin1String("sync.progress"))
        {
            if (open)
            {
                Progress& p = s->progress;
                p.doneThere = Count(message, "done");
                p.failedThere = Count(message, "failed");
                p.totalThere = Count(message, "total");
                p.bytesThere = Bytes(message, "bytes");
                p.ofThere = Bytes(message, "of");
                p.titleThere = PlainName(message.value(QLatin1String("title")).toString(), 300);
                if (s->copying)
                {
                    showProgress(s);
                }
            }
        }
        else if (type == QLatin1String("sync.done"))
        {
            if (open)
            {
                Progress& p = s->progress;
                p.doneThere = Count(message, "copied");
                p.failedThere = Count(message, "failed");
                p.totalThere = p.doneThere + p.failedThere;
                p.bytesThere = p.ofThere;
                p.titleThere.clear();
                s->theirDone = true;
                if (s->copying)
                {
                    showProgress(s);
                }
                afterParts(s);
            }
        }
        else if (type == QLatin1String("sync.end"))
        {
            if (open && !s->driver)
            {
                close(s, s->copying, false, {});
            }
        }
        else if (type == QLatin1String("sync.stop"))
        {
            if (open)
            {
                close(s, s->driver || s->copying, true, {});
            }
        }
        else
        {
            return false;
        }
        return true;
    }

    void onConnected(const OtherApp& other)
    {
        if (isConnected)
        {
            onDisconnected(); // replaced by a new connection
        }
        app = other;
        isConnected = true;
        ++connection;
        keepUpTries = 0;
        toldRev.clear();
        if (session)
        {
            session->tries = 0;
            if (session->driver && session->needResume)
            {
                resume(session);
            }
        }
        keepUp();
    }

    void onDisconnected()
    {
        if (!isConnected)
        {
            return;
        }
        isConnected = false;
        sender.stop();
        receiver.stop();
        waitingPages.clear();
        readDone(QStringLiteral("lost"));
        flushPairs();
        setMatches(std::make_shared<Matches>());
        {
            QMutexLocker lock(&mutex);
            theirs.reset();
        }
        const SessionPtr s = session;
        if (!s || s->closeWhenPlaced)
        {
            return;
        }
        ++s->round;
        stopPart(s);
        s->needResume = true;
        if (s->driver && ((!s->copying && !s->planned) || !s->single.isEmpty()))
        {
            fail(s, QStringLiteral("lost"));
            return;
        }
        if (!s->driver || s->copying) // a plan on screen stays there
        {
            setPhase(SyncPhase::Paused);
        }
        lostTimer.start(kLostMs);
    }

    void onPeer(const Peer& next)
    {
        if (next.fingerprint == peer)
        {
            return;
        }
        peer = next.fingerprint;
        if (session && !session->closeWhenPlaced)
        {
            close(session, session->copying, true, {}); // it was with the other phone
        }
    }

    // The phone forgot this PC: no waiting for it, as there is after a lost connection.
    void onLinkState(LinkState state)
    {
        if (state == LinkState::NotPairedAnyMore && session && !session->closeWhenPlaced)
        {
            close(session, session->driver || session->copying, true, {});
        }
    }

    void copySingle(const QString& path)
    {
        const Song* song = mine ? mine->at(path) : nullptr;
        const QString known = song ? q->matches()->toPhone.value(song->id) : QString();
        const QString problem = !isConnected ? QStringLiteral("lost")
            : !song || song->hidden ? QStringLiteral("not_found")
            : session ? QStringLiteral("busy")
            : !canPlayThere(song->ext) || !app.can.contains(QStringLiteral("sync")) ? QStringLiteral("bad") : QString();
        if (!known.isEmpty() || !problem.isEmpty())
        {
            emit q->singleCopied(path, known, known.isEmpty() ? problem : QString());
            return;
        }
        const SessionPtr s = newSession(true, false);
        s->single = path;
        s->singleId = song->id;
        setPhase(SyncPhase::Copying);
        greet(s);
    }

    void skip(const QSet<QString>& ids)
    {
        if (!session || !session->planned || session->copying)
        {
            return;
        }
        QSet<QString> offered;
        session->plan.songs.removeIf([&](const PlanSong& song) {
            if (!ids.contains(song.song.id))
            {
                return false;
            }
            offered.insert(song.song.id);
            return true;
        });
        store->addSkipped(offered);
    }
};

SyncEngine::SyncEngine(std::shared_ptr<SyncStore> store, SyncLink* link, QObject* parent)
    : QObject(parent), d(std::make_unique<Private>(this, std::move(store), link))
{
    d->peer = d->store->peer().fingerprint;
    for (QTimer* timer : {&d->changedTimer, &d->lostTimer, &d->pairsTimer})
    {
        timer->setSingleShot(true);
    }
    connect(&d->changedTimer, &QTimer::timeout, this, [this]() { d->tellChanged(); });
    connect(&d->pairsTimer, &QTimer::timeout, this, [this]() { d->flushPairs(); });
    connect(&d->progressTimer, &QTimer::timeout, this, [this]() {
        if (const SessionPtr s = d->session)
        {
            d->showProgress(s);
            d->tellProgress(s);
        }
    });
    connect(&d->lostTimer, &QTimer::timeout, this, [this]() {
        if (const SessionPtr s = d->session)
        {
            d->close(s, s->driver || s->copying, false, QStringLiteral("lost"));
        }
    });
    connect(link, &SyncLink::connected, this, [this](const OtherApp& app) { d->onConnected(app); });
    connect(link, &SyncLink::disconnected, this, [this]() { d->onDisconnected(); });
    connect(link, &SyncLink::peerChanged, this, [this](const Peer& peer) { d->onPeer(peer); });
    connect(link, &SyncLink::stateChanged, this, [this](LinkState state) { d->onLinkState(state); });
    connect(link, &SyncLink::libraryMessage, this, [this](Channel channel, const QJsonObject& message) { d->onMessage(channel, message); });
    connect(link, &SyncLink::filePiece, this, [this](quint32 number, const QByteArray& data) { d->receiver.piece(number, data); });
    connect(link, &SyncLink::fileBytesWritten, this, [this]() { d->sender.sendMore(); });
    connect(link, &SyncLink::transferOpened, this, [this]() { d->receiver.transferOpened(); });
    connect(link, &SyncLink::transferClosed, this, [this]() {
        d->sender.stop();
        d->receiver.transferClosed();
    });
}

SyncEngine::~SyncEngine()
{
    d->work.waitForDone();
}

void SyncEngine::setLibrary(const Library& library, int look)
{
    QMetaObject::invokeMethod(this, [this, mine = Prepare(library), look]() { d->applyLibrary(mine, look); }, Qt::QueuedConnection);
}

void SyncEngine::startSync()
{
    QMetaObject::invokeMethod(this, [this]() { d->start(); }, Qt::QueuedConnection);
}

void SyncEngine::copy(const QSet<QString>& ids)
{
    QMetaObject::invokeMethod(this, [this, ids]() { d->copy(ids); }, Qt::QueuedConnection);
}

void SyncEngine::skip(const QSet<QString>& ids)
{
    QMetaObject::invokeMethod(this, [this, ids]() { d->skip(ids); }, Qt::QueuedConnection);
}

void SyncEngine::stopSync()
{
    QMetaObject::invokeMethod(this, [this]() { d->stop(); }, Qt::QueuedConnection);
}

void SyncEngine::copySingle(const QString& path)
{
    QMetaObject::invokeMethod(this, [this, path]() { d->copySingle(path); }, Qt::QueuedConnection);
}

std::shared_ptr<const Matches> SyncEngine::matches() const
{
    QMutexLocker lock(&d->mutex);
    return d->matches;
}

Song SyncEngine::otherSong(const QString& id) const
{
    std::shared_ptr<const Theirs> theirs;
    {
        QMutexLocker lock(&d->mutex);
        theirs = d->theirs;
    }
    const Song* song = theirs ? theirs->find(id) : nullptr;
    return song ? *song : Song();
}

}
