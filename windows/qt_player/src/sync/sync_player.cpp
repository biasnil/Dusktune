#include "dusktune/sync/sync_player.hpp"

#include <QJsonArray>

#include <cmath>
#include <limits>
#include <memory>

#include "dusktune/sync/sync_cover.hpp"
#include "dusktune/sync/sync_engine.hpp"
#include "dusktune/sync/sync_link.hpp"
#include "dusktune/sync/sync_store.hpp"
#include "dusktune/sync/sync_wire.hpp"
#include "dusktune/track_metadata.hpp"

namespace dusktune::sync {

namespace {

constexpr int kMaxSongs = 5000;
constexpr int kMaxText = 500;
constexpr int kStateEveryMs = 10000;
constexpr int kStateGapMs = 100;
constexpr int kSliderGapMs = 200; // at most five a second
constexpr int kCoverWaitMs = 300; // Next, Next, Next: only the last one's cover
constexpr int kMaxCoversWaiting = 8;
constexpr int kMaxMessagesWaiting = 200;
constexpr int kClockTries = 5;
constexpr int kLeadMs = 500;     // how far ahead the follower is told to start
constexpr int kGroupGapMs = 40;  // a new song is a jump and a start at once
constexpr int kMaxDriftMs = 2000;
constexpr int kSettleMs = 1000;  // after a song start or a seek both need a moment
constexpr int kMissingWaitMs = 400;
constexpr qint64 kMaxAgeMs = 15000;
constexpr qint64 kMaxLengthMs = 359999000; // 99:59:59, so that its seconds fit in a slider
constexpr qint64 kMaxLateMs = 60000;
constexpr qint64 kMaxAheadMs = 5000;

std::optional<double> Number(const QJsonObject& json, const char* name)
{
    const QJsonValue value = json.value(QLatin1String(name));
    if (!value.isDouble() || !std::isfinite(value.toDouble()))
    {
        return std::nullopt;
    }
    return value.toDouble();
}

// Nothing if it can't be a time; capped, so that adding to it can't overflow.
std::optional<qint64> Millis(const QJsonObject& json, const char* name)
{
    const std::optional<double> value = Number(json, name);
    if (!value || *value < 0)
    {
        return std::nullopt;
    }
    return static_cast<qint64>(qMin(*value, 1e15));
}

// Text for the screen: one line, no direction characters, not endless.
QString ShortText(const QJsonObject& json, const char* name)
{
    return PlainName(json.value(QLatin1String(name)).toString().left(2 * kMaxText), kMaxText);
}

QString Text(ShuffleMode mode)
{
    switch (mode)
    {
        case ShuffleMode::Random: return QStringLiteral("random");
        case ShuffleMode::Smart:  return QStringLiteral("smart");
        case ShuffleMode::Off:    break;
    }
    return QStringLiteral("off");
}

QString Text(RepeatMode mode)
{
    switch (mode)
    {
        case RepeatMode::All: return QStringLiteral("all");
        case RepeatMode::One: return QStringLiteral("one");
        case RepeatMode::Off: break;
    }
    return QStringLiteral("off");
}

std::optional<ShuffleMode> ToShuffle(const QJsonValue& value)
{
    for (ShuffleMode mode : {ShuffleMode::Off, ShuffleMode::Random, ShuffleMode::Smart})
    {
        if (value.toString() == Text(mode))
        {
            return mode;
        }
    }
    return std::nullopt;
}

std::optional<RepeatMode> ToRepeat(const QJsonValue& value)
{
    for (RepeatMode mode : {RepeatMode::Off, RepeatMode::All, RepeatMode::One})
    {
        if (value.toString() == Text(mode))
        {
            return mode;
        }
    }
    return std::nullopt;
}

qint64 Within(qint64 durMs, qint64 positionMs)
{
    return durMs > 0 ? qMin(durMs, positionMs) : positionMs;
}

bool IsError(const QJsonObject& reply)
{
    return reply.value("t").toString() == QLatin1String("error");
}

// Five round trips on the link's thread; the quickest says most about the other clock.
struct ClockTries
{
    SyncLink* link = nullptr;
    int left = kClockTries;
    qint64 best = std::numeric_limits<qint64>::max();
    std::optional<qint64> offset;
    std::function<void(std::optional<qint64>)> done;
};

void AskClock(const std::shared_ptr<ClockTries>& tries)
{
    const qint64 sent = tries->link->clockMs();
    tries->link->request(Channel::Control, {{"t", "ping"}}, tries->link, [tries, sent](const QJsonObject& reply) {
        const qint64 received = tries->link->clockMs();
        const std::optional<qint64> theirs = Millis(reply, "now");
        if (!IsError(reply) && theirs && received - sent < tries->best)
        {
            tries->best = received - sent;
            tries->offset = *theirs - (sent + received) / 2;
        }
        if (!IsError(reply) && --tries->left > 0)
        {
            AskClock(tries);
            return;
        }
        tries->done(tries->offset);
    });
}

}

SyncPlayer::SyncPlayer(SyncLink* link, SyncEngine* engine, SyncStore& store, LocalPlayer& local, Songs songs, QObject* parent)
    : QObject(parent), m_link(link), m_engine(engine), m_store(store), m_local(local), m_songs(std::move(songs)), m_peer(store.peer())
{
    m_coverPool.setMaxThreadCount(1);
    for (QTimer* timer : {&m_coverTimer, &m_stateTimer, &m_beatTimer, &m_sliderTimer, &m_startTimer, &m_missingTimer, &m_groupTimer})
    {
        timer->setSingleShot(true);
    }
    m_startTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_coverTimer, &QTimer::timeout, this, &SyncPlayer::askForCover);
    connect(&m_stateTimer, &QTimer::timeout, this, &SyncPlayer::sendState);
    connect(&m_beatTimer, &QTimer::timeout, this, &SyncPlayer::sendState);
    connect(&m_sliderTimer, &QTimer::timeout, this, &SyncPlayer::sendCommands);
    connect(&m_groupTimer, &QTimer::timeout, this, &SyncPlayer::tellFollower);
    connect(&m_startTimer, &QTimer::timeout, this, &SyncPlayer::playAlong);
    connect(&m_missingTimer, &QTimer::timeout, this, [this]() {
        if (m_toldMissing != m_other.title)
        {
            m_toldMissing = m_other.title;
            emit notice(PlayerNotice::OnlyThere, m_other.title);
        }
    });

    connect(link, &SyncLink::connected, this, &SyncPlayer::onConnected);
    connect(link, &SyncLink::disconnected, this, &SyncPlayer::onDisconnected);
    connect(link, &SyncLink::peerChanged, this, &SyncPlayer::onPeerChanged);
    // Stamped on the link's thread: a busy window mustn't make a message look late.
    connect(link, &SyncLink::playerMessage, link, [this, link](const QJsonObject& message) {
        const qint64 at = link->clockMs();
        if (m_messagesWaiting.load() >= kMaxMessagesWaiting)
        {
            link->answerError(Channel::Control, message, QStringLiteral("busy")); // it sends faster than this PC can act
            return;
        }
        ++m_messagesWaiting;
        QMetaObject::invokeMethod(this, [this, message, at]() {
            --m_messagesWaiting;
            onMessage(message, at);
        }, Qt::QueuedConnection);
    }, Qt::DirectConnection);
    connect(engine, &SyncEngine::singleCopied, this, &SyncPlayer::onSingleCopied);
    connect(engine, &SyncEngine::matchesChanged, this, &SyncPlayer::changed);
}

// The connection

void SyncPlayer::onConnected(const OtherApp& app)
{
    if (m_role != Role::None)
    {
        endGroup(true); // it was replaced: Both ends with the connection it was started on
    }
    m_connected = true;
    ++m_connection;
    m_can = app.can;
    m_commands.clear();
    m_sending.clear();
    m_clockOffset.reset();
    m_roughOffset.reset();
    m_seq = 0;
    m_stateSentAt = 0;
    sendStateSoon();
    emit changed();
}

void SyncPlayer::onDisconnected()
{
    if (!m_connected)
    {
        return;
    }
    m_other.posMs = otherPositionMs();
    m_other.at = m_link->clockMs();
    m_connected = false;
    m_commands.clear(); // too late for them later
    m_sending.clear();
    m_stateTimer.stop();
    m_beatTimer.stop();
    if (m_role != Role::None)
    {
        endGroup(true);
    }
    emit changed();
}

void SyncPlayer::onPeerChanged(const Peer& peer)
{
    const bool same = peer.fingerprint == m_peer.fingerprint;
    m_peer = peer;
    if (!same)
    {
        if (m_role != Role::None)
        {
            endGroup();
        }
        m_missing.reset();
        m_copied.clear();
        m_heard = m_other = {};
        m_cover.clear();
        m_coverEntry.clear();
        m_target = PlayTarget::Here;
        emit coverChanged();
    }
    emit changed();
}

void SyncPlayer::onMessage(const QJsonObject& message, qint64 at)
{
    if (!m_connected)
    {
        return; // the last ones of a connection that is gone
    }
    const QString type = message.value("t").toString();
    if (type == QLatin1String("player.state"))
    {
        heardState(message, at);
    }
    else if (type == QLatin1String("player.do"))
    {
        answer(message, doCommand(message));
    }
    else if (type == QLatin1String("art.get"))
    {
        sendCover(message);
    }
    else if (type == QLatin1String("group.start"))
    {
        answer(message, groupStarted());
    }
    else if (type == QLatin1String("group.play"))
    {
        answer(message, groupPlay(message, at));
    }
    else if (type == QLatin1String("group.pause"))
    {
        groupPaused(message);
        answer(message, {});
    }
    else if (type == QLatin1String("group.stop"))
    {
        endGroup();
        answer(message, {});
    }
    else
    {
        answer(message, QStringLiteral("unknown"));
    }
}

void SyncPlayer::answer(const QJsonObject& request, const QString& error)
{
    if (error.isEmpty())
    {
        m_link->answerOk(Channel::Control, request);
    }
    else
    {
        m_link->answerError(Channel::Control, request, error);
    }
}

// State

void SyncPlayer::localChanged(bool moved)
{
    const LocalState now = m_local.state();
    moved = moved || now.path != m_lastLocal.path || now.playing != m_lastLocal.playing;
    m_lastLocal = now;
    sendStateSoon();
    if (moved && m_role == Role::Leader && !m_groupTimer.isActive())
    {
        m_groupTimer.start(kGroupGapMs);
    }
    // Started on this PC while it only controlled the phone: the music is here now, not on both.
    if (m_role == Role::None && m_target == PlayTarget::There && m_lastLocal.playing && !m_choosing)
    {
        if (m_connected && m_other.playing)
        {
            command("pause");
        }
        setTargetNow(PlayTarget::Here);
    }
}

void SyncPlayer::tick()
{
    if (!m_connected && m_target == PlayTarget::Here)
    {
        return;
    }
    const LocalState now = m_local.state();
    if (now.path != m_lastLocal.path || now.playing != m_lastLocal.playing || now.title != m_lastLocal.title || now.artist != m_lastLocal.artist || now.durMs != m_lastLocal.durMs
        || now.volume != m_lastLocal.volume || now.shuffle != m_lastLocal.shuffle || now.repeat != m_lastLocal.repeat
        || now.hasNext != m_lastLocal.hasNext || now.live != m_lastLocal.live || std::abs(now.rate - m_lastLocal.rate) > 0.01)
    {
        localChanged(false);
    }
}

void SyncPlayer::sendStateSoon()
{
    if (!m_connected || !m_can.contains("player") || m_stateTimer.isActive())
    {
        return;
    }
    const qint64 since = m_link->clockMs() - m_stateSentAt;
    m_stateTimer.start(m_stateSentAt == 0 || since >= kStateGapMs ? 0 : static_cast<int>(kStateGapMs - since));
}

void SyncPlayer::sendState()
{
    if (!m_connected || !m_can.contains("player"))
    {
        return;
    }
    const LocalState now = m_local.state();
    const bool loaded = !now.path.isEmpty();
    m_stateSentAt = m_link->clockMs();
    QJsonObject state{
        {"t", "player.state"},
        {"seq", ++m_seq},
        {"playing", now.playing},
        {"title", now.title.left(kMaxText)},
        {"artist", now.artist.left(kMaxText)},
        {"durMs", now.live ? 0 : now.durMs},
        {"posMs", loaded && !now.live ? m_local.positionMs() : 0},
        {"at", m_stateSentAt},
        {"volume", qBound(0, now.volume, 200)},
        {"shuffle", Text(now.shuffle)},
        {"repeat", Text(now.repeat)},
        {"next", now.hasNext},
        {"prev", loaded && !now.live},
        {"live", now.live},
        {"rate", now.rate},
        {"group", m_role == Role::Leader ? "leader" : m_role == Role::Follower ? "follower" : "none"},
    };
    if (const QString entry = loaded && now.shareable ? m_songs.idOf(now.path) : QString(); !entry.isEmpty())
    {
        state["e"] = entry;
    }
    m_link->send(Channel::Control, state);
    if (now.playing && !now.live)
    {
        m_beatTimer.start(kStateEveryMs);
    }
    else
    {
        m_beatTimer.stop();
    }
}

void SyncPlayer::heardState(const QJsonObject& message, qint64 at)
{
    const std::optional<double> seq = Number(message, "seq");
    if (!seq || (m_heardConnection == m_connection && *seq <= m_heardSeq))
    {
        return;
    }
    m_heardConnection = m_connection;
    m_heardSeq = *seq;

    const std::optional<qint64> theirClock = Millis(message, "at");
    m_roughOffset = theirClock ? std::optional<qint64>(*theirClock - at) : std::nullopt;
    // How long it was on its way, once the clocks have been compared.
    qint64 age = 0;
    if (theirClock && m_clockOffset)
    {
        age = at + *m_clockOffset - *theirClock;
        age = age >= 0 && age <= kMaxAgeMs ? age : 0;
    }

    OtherPlayer now;
    now.playing = message.value("playing").toBool();
    now.e = message.value("e").toString();
    now.e = now.e.size() <= kMaxText ? now.e : QString();
    now.title = ShortText(message, "title");
    now.artist = ShortText(message, "artist");
    now.durMs = qMin(Millis(message, "durMs").value_or(0), kMaxLengthMs);
    now.posMs = qMin(Millis(message, "posMs").value_or(0), kMaxLengthMs);
    now.at = at - age;
    now.rate = Number(message, "rate").value_or(1.0);
    now.rate = now.rate >= 0.1 && now.rate <= 10.0 ? now.rate : 1.0;
    now.volume = static_cast<int>(qBound(0.0, Number(message, "volume").value_or(100.0), 200.0));
    now.shuffle = ToShuffle(message.value("shuffle")).value_or(ShuffleMode::Off);
    now.repeat = ToRepeat(message.value("repeat")).value_or(RepeatMode::Off);
    now.hasNext = message.value("next").toBool();
    now.hasPrevious = message.value("prev").toBool();
    now.live = message.value("live").toBool();
    m_heard = now;
    showHeard();
    if (m_role == Role::Follower)
    {
        correctPosition();
    }
    emit changed();
}

void SyncPlayer::showHeard()
{
    OtherPlayer now = m_heard;
    // What was just asked for isn't in it yet: the sliders and buttons don't jump back meanwhile.
    if (isWaiting("volume"))
    {
        now.volume = m_other.volume;
    }
    if (isWaiting("seek") && now.e == m_other.e)
    {
        now.posMs = m_other.posMs;
        now.at = m_other.at;
    }
    if (isWaiting("play") || isWaiting("pause"))
    {
        now.playing = m_other.playing;
    }
    if (isWaiting("shuffle"))
    {
        now.shuffle = m_other.shuffle;
    }
    if (isWaiting("repeat"))
    {
        now.repeat = m_other.repeat;
    }

    const bool another = now.e != m_coverEntry;
    m_other = now;
    if (another)
    {
        m_coverEntry = now.e;
        m_cover.clear();
        emit coverChanged();
        if (now.e.isEmpty())
        {
            m_coverTimer.stop();
        }
        else
        {
            m_coverTimer.start(kCoverWaitMs);
        }
    }
}

qint64 SyncPlayer::otherPositionMs() const
{
    qint64 position = m_other.posMs;
    if (m_other.playing && !m_other.live && m_connected) // without a connection nobody knows how far it went on
    {
        position += static_cast<qint64>(qMax<qint64>(0, m_link->clockMs() - m_other.at) * m_other.rate);
    }
    return Within(m_other.durMs, position);
}

QString SyncPlayer::otherPath() const
{
    return m_other.live ? QString() : pathOfOther(m_other.e);
}

// Covers

void SyncPlayer::askForCover()
{
    if (!m_connected || m_coverEntry.isEmpty())
    {
        return;
    }
    const QString entry = m_coverEntry;
    m_link->request(Channel::Control, {{"t", "art.get"}, {"e", entry}}, this, [this, entry](const QJsonObject& reply) {
        if (entry != m_coverEntry)
        {
            return;
        }
        m_cover = IsError(reply) ? QByteArray() : ReadSentCover(reply.value("jpeg").toString());
        emit coverChanged();
    });
}

void SyncPlayer::sendCover(const QJsonObject& message)
{
    const QString path = m_songs.pathOf(message.value("e").toString());
    if (path.isEmpty() || m_coversWaiting >= kMaxCoversWaiting)
    {
        answer(message, QStringLiteral("not_found"));
        return;
    }
    ++m_coversWaiting;
    m_coverPool.start([this, message, path]() {
        const QByteArray jpeg = CoverToSend(ReadCoverArt(path));
        const QString text = QString::fromLatin1(jpeg.toBase64());
        QMetaObject::invokeMethod(this, [this, message, text]() {
            --m_coversWaiting;
            if (text.isEmpty())
            {
                answer(message, QStringLiteral("not_found"));
                return;
            }
            m_link->answer(Channel::Control, message, {{"t", "art"}, {"jpeg", text}});
        }, Qt::QueuedConnection);
    });
}

// What the phone asks for

QString SyncPlayer::doCommand(const QJsonObject& message)
{
    if (!m_store.allowControl())
    {
        return QStringLiteral("denied");
    }
    const QString what = message.value("do").toString();
    if (what.isEmpty())
    {
        return QStringLiteral("bad");
    }
    // Here they'd go straight back to the leader, who asks.
    if (m_role == Role::Follower && what != QLatin1String("volume") && what != QLatin1String("open"))
    {
        return QStringLiteral("bad");
    }
    const QJsonValue value = message.value("value");
    if (what == QLatin1String("play"))
    {
        m_local.play();
    }
    else if (what == QLatin1String("pause"))
    {
        m_local.pause();
    }
    else if (what == QLatin1String("next"))
    {
        m_local.next();
    }
    else if (what == QLatin1String("prev"))
    {
        m_local.previous();
    }
    else if (what == QLatin1String("seek"))
    {
        const std::optional<qint64> position = Millis(message, "posMs");
        if (!position)
        {
            return QStringLiteral("bad");
        }
        m_local.seekTo(Within(m_local.state().durMs, *position));
    }
    else if (what == QLatin1String("volume"))
    {
        const std::optional<double> volume = Number(message, "value");
        if (!volume)
        {
            return QStringLiteral("bad");
        }
        m_local.setVolume(static_cast<int>(qBound(0.0, *volume, 100.0))); // never a loud surprise
    }
    else if (what == QLatin1String("shuffle"))
    {
        const std::optional<ShuffleMode> mode = ToShuffle(value);
        if (!mode)
        {
            return QStringLiteral("bad");
        }
        m_local.setShuffle(*mode);
    }
    else if (what == QLatin1String("repeat"))
    {
        const std::optional<RepeatMode> mode = ToRepeat(value);
        if (!mode)
        {
            return QStringLiteral("bad");
        }
        m_local.setRepeat(*mode);
    }
    else if (what == QLatin1String("open"))
    {
        return open(message);
    }
    else
    {
        return QStringLiteral("unknown");
    }
    localChanged(false);
    return {};
}

QString SyncPlayer::open(const QJsonObject& message)
{
    const QJsonArray songs = message.value("songs").toArray();
    const std::optional<qint64> index = Millis(message, "index");
    if (songs.isEmpty() || songs.size() > kMaxSongs || !index || *index >= songs.size())
    {
        return QStringLiteral("bad");
    }
    QStringList paths;
    int current = -1;
    for (int i = 0; i < songs.size(); ++i)
    {
        const QString path = m_songs.pathOf(songs[i].toString());
        if (i == *index)
        {
            // Looked at before anything changes: if it can't play, the music here stays as it is.
            if (path.isEmpty() || !m_local.canOpen(path))
            {
                return QStringLiteral("not_found");
            }
            current = paths.size();
        }
        if (!path.isEmpty())
        {
            paths << path;
        }
    }
    if (m_role == Role::Follower) // from the follower to the leader it's a song chosen for both
    {
        leaveGroup();
    }
    m_local.setShuffle(ShuffleMode::Off); // the songs are in play order already
    if (!m_local.open(paths, current, Millis(message, "posMs").value_or(0), message.value("play").toBool(true)))
    {
        return QStringLiteral("not_found");
    }
    if (m_role == Role::None)
    {
        setTargetNow(PlayTarget::Here);
    }
    localChanged(true);
    return {};
}

// Controlling the phone

void SyncPlayer::command(const QString& name, const QJsonObject& fields)
{
    if (!m_connected)
    {
        emit notice(PlayerNotice::NotConnected, {});
        return;
    }
    QJsonObject message = fields;
    message["t"] = "player.do";
    message["do"] = name;
    const bool slider = name == QLatin1String("volume") || name == QLatin1String("seek");
    if (slider && !m_commands.isEmpty() && m_commands.last().name == name)
    {
        m_commands.removeLast(); // only the last one matters
    }
    m_commands.append({name, message});
    sendCommands();
    emit changed();
}

void SyncPlayer::sendCommands()
{
    if (!m_sending.isEmpty() || m_commands.isEmpty() || !m_connected)
    {
        return;
    }
    const QString name = m_commands.first().name;
    if (name == QLatin1String("volume") || name == QLatin1String("seek"))
    {
        const qint64 wait = m_sliderSentAt == 0 ? 0 : m_sliderSentAt + kSliderGapMs - m_link->clockMs();
        if (wait > 0)
        {
            m_sliderTimer.start(static_cast<int>(wait)); // dragged on meanwhile, maybe
            return;
        }
        m_sliderSentAt = m_link->clockMs();
    }
    m_sending = name;
    const int connection = m_connection;
    m_link->request(Channel::Control, m_commands.takeFirst().message, this, [this, connection](const QJsonObject& reply) {
        if (connection != m_connection || !m_connected)
        {
            return;
        }
        m_sending.clear();
        if (IsError(reply))
        {
            report(reply.value("code").toString());
            sendStateSoon();
            showHeard(); // it didn't happen, and the phone sends no state for that
            emit changed();
        }
        sendCommands();
    });
}

bool SyncPlayer::isWaiting(const QString& name) const
{
    return m_sending == name
        || std::any_of(m_commands.begin(), m_commands.end(), [&name](const Command& waiting) { return waiting.name == name; });
}

void SyncPlayer::report(const QString& code)
{
    emit notice(code == QLatin1String("denied") ? PlayerNotice::NotAllowed
                : code == QLatin1String("lost") ? PlayerNotice::NotConnected
                                                : PlayerNotice::DidNotWork, {});
}

void SyncPlayer::userPlay()
{
    if (m_connected)
    {
        m_other.posMs = otherPositionMs();
        m_other.at = m_link->clockMs();
        m_other.playing = true;
    }
    command("play");
}

void SyncPlayer::userPause()
{
    if (m_connected)
    {
        m_other.posMs = otherPositionMs();
        m_other.at = m_link->clockMs();
        m_other.playing = false;
    }
    command("pause");
}

void SyncPlayer::userToggle()
{
    if (m_other.playing)
    {
        userPause();
    }
    else
    {
        userPlay();
    }
}

void SyncPlayer::userNext()
{
    command("next");
}

void SyncPlayer::userPrevious()
{
    command("prev");
}

void SyncPlayer::userSeek(qint64 positionMs)
{
    const qint64 position = Within(m_other.durMs, qMax<qint64>(0, positionMs));
    if (m_connected)
    {
        m_other.posMs = position;
        m_other.at = m_link->clockMs();
    }
    command("seek", {{"posMs", position}});
}

void SyncPlayer::userVolume(int percent)
{
    const int volume = qBound(0, percent, 100);
    if (m_connected)
    {
        m_other.volume = volume;
    }
    command("volume", {{"value", volume}});
}

void SyncPlayer::userCycleShuffle()
{
    const ShuffleMode next = m_other.shuffle == ShuffleMode::Off      ? ShuffleMode::Random
                             : m_other.shuffle == ShuffleMode::Random ? ShuffleMode::Smart
                                                                      : ShuffleMode::Off;
    if (m_connected)
    {
        m_other.shuffle = next;
    }
    command("shuffle", {{"value", Text(next)}});
}

void SyncPlayer::userCycleRepeat()
{
    const RepeatMode next = m_other.repeat == RepeatMode::Off   ? RepeatMode::All
                            : m_other.repeat == RepeatMode::All ? RepeatMode::One
                                                                : RepeatMode::Off;
    if (m_connected)
    {
        m_other.repeat = next;
    }
    command("repeat", {{"value", Text(next)}});
}

bool SyncPlayer::userChose(const QStringList& paths, int index)
{
    ++m_choiceCount; // a copy still on its way for "Copy it and play" isn't played any more
    m_missing.reset();
    if (m_role != Role::Follower)
    {
        return false;
    }
    if (index < 0 || index >= paths.size() || !m_local.canShare(paths[index]))
    {
        leaveGroup();
        return false;
    }
    choose([this, paths, index]() { openOnLeader(paths, index); });
    return true;
}

bool SyncPlayer::handsOver(const QString& path) const
{
    return m_role == Role::None && m_target == PlayTarget::There && m_connected && m_can.contains("player") && m_local.canShare(path);
}

void SyncPlayer::handOverChosen()
{
    ++m_choiceCount;
    m_missing.reset();
    choose([this]() { handOver(true); });
}

// Play on

void SyncPlayer::setTarget(PlayTarget target)
{
    ++m_choiceCount;
    m_missing.reset();
    choose([this, target]() { move(target); });
}

void SyncPlayer::choose(std::function<void()> change)
{
    m_choices.append(std::move(change));
    nextChoice();
}

void SyncPlayer::nextChoice()
{
    if (m_choosing || m_choices.isEmpty())
    {
        return;
    }
    m_choosing = true;
    const std::function<void()> change = m_choices.takeFirst();
    change();
}

void SyncPlayer::choiceDone()
{
    m_choosing = false;
    localChanged(false);
    emit changed();
    if (!m_choices.isEmpty())
    {
        QTimer::singleShot(0, this, &SyncPlayer::nextChoice);
    }
}

void SyncPlayer::setTargetNow(PlayTarget target)
{
    if (m_target != target)
    {
        m_target = target;
        emit changed();
    }
}

void SyncPlayer::move(PlayTarget target)
{
    switch (target)
    {
        case PlayTarget::Here:
            if (m_role == Role::Leader)
            {
                leaveGroup();
            }
            else if (m_role == Role::Follower || m_target == PlayTarget::There)
            {
                bringBack(true);
            }
            break;
        case PlayTarget::There:
            if (m_role == Role::Follower)
            {
                leaveGroup(); // the phone, which leads, plays on
                setTargetNow(PlayTarget::There);
            }
            else if (m_role == Role::Leader || m_target != PlayTarget::There)
            {
                handOver(false);
                return;
            }
            break;
        case PlayTarget::Both:
            if (m_role == Role::None)
            {
                const bool wasThere = m_target == PlayTarget::There;
                if (wasThere && !bringBack(false))
                {
                    break;
                }
                startGroup([this, wasThere](bool started) {
                    if (!started && wasThere && m_connected)
                    {
                        command("pause"); // the music came here, so it stops there
                    }
                    choiceDone();
                });
                return;
            }
            break;
    }
    choiceDone();
}

void SyncPlayer::handOver(bool playThere)
{
    const auto refuse = [this](PlayerNotice why) {
        emit notice(why, {});
        choiceDone();
    };
    if (!m_connected)
    {
        refuse(PlayerNotice::NotConnected);
        return;
    }
    if (!m_can.contains("player"))
    {
        refuse(PlayerNotice::NeedsUpdate);
        return;
    }
    const LocalState now = m_local.state();
    const bool playing = playThere || now.playing;
    // Nothing plays here: what plays there mustn't be replaced by a list that was left paused (rule 65).
    if (now.path.isEmpty() || (!playing && m_other.playing && m_role != Role::Leader))
    {
        leaveGroup();
        setTargetNow(PlayTarget::There);
        choiceDone();
        return;
    }
    if (!now.shareable)
    {
        refuse(PlayerNotice::MusicOnly);
        return;
    }
    const auto [paths, index] = m_local.playOrder();
    QJsonObject message = openMessage(paths, index);
    if (message.isEmpty())
    {
        songMissing(now.path, [this, playThere]() { handOver(playThere); });
        choiceDone();
        return;
    }
    leaveGroup();
    message["posMs"] = m_local.positionMs();
    message["play"] = playing;
    m_link->request(Channel::Control, message, this, [this, now, playing](const QJsonObject& reply) {
        if (IsError(reply))
        {
            report(reply.value("code").toString()); // the music goes on here
            choiceDone();
            return;
        }
        // Its own state follows; until then, this is what it plays.
        OtherPlayer opened = m_other;
        opened.playing = playing;
        opened.e = partnerOf(now.path);
        opened.title = now.title;
        opened.artist = now.artist;
        opened.durMs = now.durMs;
        opened.posMs = m_local.positionMs();
        opened.at = m_link->clockMs();
        opened.rate = 1.0;
        opened.live = false;
        opened.shuffle = ShuffleMode::Off;
        m_heard = m_other = opened;
        m_local.pause();
        setTargetNow(PlayTarget::There);
        if (m_other.repeat != now.repeat) // the list came along; so does how it repeats
        {
            m_other.repeat = now.repeat;
            command("repeat", {{"value", Text(now.repeat)}});
        }
        choiceDone();
    });
}

bool SyncPlayer::bringBack(bool pauseThere)
{
    const OtherPlayer there = m_other;
    const qint64 position = otherPositionMs();
    const QString path = there.live ? QString() : pathOfOther(there.e);
    leaveGroup();
    if (path.isEmpty())
    {
        setTargetNow(PlayTarget::Here);
        if (there.playing)
        {
            emit notice(PlayerNotice::DidNotWork, {});
        }
        return false;
    }
    m_local.continueWith(path, position, there.playing);
    if (pauseThere && m_connected && there.playing)
    {
        command("pause");
    }
    setTargetNow(PlayTarget::Here);
    return true;
}

void SyncPlayer::openOnLeader(const QStringList& paths, int index)
{
    if (m_role != Role::Follower)
    {
        choiceDone();
        return;
    }
    QJsonObject message = openMessage(paths, index);
    if (message.isEmpty())
    {
        songMissing(paths[index], [this, paths, index]() { openOnLeader(paths, index); });
        choiceDone();
        return;
    }
    message["posMs"] = 0;
    message["play"] = true;
    m_link->request(Channel::Control, message, this, [this](const QJsonObject& reply) {
        if (IsError(reply))
        {
            report(reply.value("code").toString());
        }
        choiceDone();
    });
}

QString SyncPlayer::partnerOf(const QString& path) const
{
    const QString id = m_songs.idOf(path);
    if (id.isEmpty())
    {
        return {};
    }
    const QString there = m_engine->matches()->toPhone.value(id);
    return there.isEmpty() ? m_copied.value(id) : there;
}

QString SyncPlayer::pathOfOther(const QString& id) const
{
    if (id.isEmpty())
    {
        return {};
    }
    const QString here = m_engine->matches()->toPc.value(id);
    return m_songs.pathOf(here.isEmpty() ? m_copied.key(id) : here);
}

QJsonObject SyncPlayer::openMessage(const QStringList& paths, int index) const
{
    const std::shared_ptr<const Matches> matches = m_engine->matches();
    QStringList ids;
    int at = -1;
    for (int i = 0; i < paths.size(); ++i)
    {
        const QString id = m_songs.idOf(paths[i]);
        const QString there = id.isEmpty() ? QString() : matches->toPhone.value(id, m_copied.value(id));
        if (i == index)
        {
            if (there.isEmpty())
            {
                return {};
            }
            at = ids.size();
        }
        if (!there.isEmpty())
        {
            ids << there;
        }
    }
    if (at < 0)
    {
        return {};
    }
    if (ids.size() > kMaxSongs)
    {
        ids = ids.mid(at, kMaxSongs);
        at = 0;
    }
    return {{"t", "player.do"}, {"do", "open"}, {"songs", QJsonArray::fromStringList(ids)}, {"index", at}};
}

void SyncPlayer::songMissing(const QString& path, std::function<void()> again)
{
    m_missing = Missing{path, std::move(again)};
    emit notice(PlayerNotice::SongMissing, path);
}

void SyncPlayer::copyAndPlay()
{
    if (!m_missing)
    {
        return;
    }
    m_copying = m_missing->path;
    m_copyingFor = m_choiceCount;
    m_afterCopy = std::move(m_missing->again);
    m_missing.reset();
    m_engine->copySingle(m_copying);
}

void SyncPlayer::onSingleCopied(const QString& path, const QString& otherId, const QString& error)
{
    if (error.isEmpty() && !otherId.isEmpty())
    {
        m_copied.insert(m_songs.idOf(path), otherId);
    }
    if (path != m_copying)
    {
        return;
    }
    m_copying.clear();
    const std::function<void()> again = std::move(m_afterCopy);
    m_afterCopy = {};
    if (m_copyingFor != m_choiceCount)
    {
        return; // something else was chosen meanwhile
    }
    if (!error.isEmpty() || otherId.isEmpty())
    {
        emit notice(PlayerNotice::CopyFailed, error);
        return;
    }
    choose(again);
}

// Both

void SyncPlayer::endGroup(bool finishSong)
{
    const Role was = m_role;
    if (was == Role::None)
    {
        return;
    }
    m_role = Role::None;
    ++m_groupCount;
    m_startTimer.stop();
    m_missingTimer.stop();
    m_groupTimer.stop();
    m_measuring = m_telling = m_tellAgain = false;
    const bool finish = finishSong && !m_followed.path.isEmpty();
    m_followed = {};
    m_toldMissing.clear();
    m_target = PlayTarget::Here;
    if (was == Role::Leader)
    {
        m_local.setLeading(false);
    }
    else
    {
        m_local.endFollowing(finish);
    }
    sendStateSoon();
    emit changed();
}

void SyncPlayer::leaveGroup()
{
    if (m_role == Role::None)
    {
        return;
    }
    endGroup();
    if (m_connected)
    {
        m_link->send(Channel::Control, {{"t", "group.stop"}});
    }
}

void SyncPlayer::measureClock(const std::function<void()>& done)
{
    auto tries = std::make_shared<ClockTries>();
    tries->link = m_link;
    const int connection = m_connection;
    tries->done = [this, connection, done](std::optional<qint64> offset) {
        QMetaObject::invokeMethod(this, [this, connection, done, offset]() {
            if (connection != m_connection)
            {
                return;
            }
            if (offset)
            {
                m_clockOffset = offset;
            }
            if (done)
            {
                done();
            }
        }, Qt::QueuedConnection);
    };
    QMetaObject::invokeMethod(m_link, [tries]() { AskClock(tries); }, Qt::QueuedConnection);
}

void SyncPlayer::startGroup(const std::function<void(bool started)>& done)
{
    const LocalState now = m_local.state();
    const auto refuse = [this, &done](PlayerNotice why) {
        emit notice(why, {});
        done(false);
    };
    if (!m_connected)
    {
        refuse(PlayerNotice::NotConnected);
        return;
    }
    if (!m_can.contains("both"))
    {
        refuse(PlayerNotice::NeedsUpdate);
        return;
    }
    if (now.path.isEmpty())
    {
        refuse(PlayerNotice::NothingToPlay);
        return;
    }
    if (!now.shareable)
    {
        refuse(PlayerNotice::MusicOnly);
        return;
    }
    if (partnerOf(now.path).isEmpty())
    {
        songMissing(now.path, [this]() { startGroup([this](bool) { choiceDone(); }); });
        done(false);
        return;
    }
    m_starting = true; // if the phone starts it too, the PC leads: groupStarted() says busy
    const int connection = m_connection;
    m_link->request(Channel::Control, {{"t", "group.start"}}, this, [this, connection, done](const QJsonObject& reply) {
        m_starting = false;
        if (IsError(reply) || connection != m_connection || !m_connected)
        {
            if (connection == m_connection)
            {
                report(reply.value("code").toString());
            }
            done(false);
            return;
        }
        m_role = Role::Leader;
        const int group = ++m_groupCount;
        m_toldMissing.clear();
        m_target = PlayTarget::Both;
        m_local.setLeading(true);
        m_measuring = true;
        sendStateSoon();
        measureClock([this, group]() {
            if (group == m_groupCount && m_role == Role::Leader)
            {
                m_measuring = false;
                tellFollower();
            }
        });
        emit changed();
        done(true);
    });
}

// What the follower should do now. Ten quick skips are one or two of these.
void SyncPlayer::tellFollower()
{
    if (m_role != Role::Leader || m_measuring)
    {
        return;
    }
    if (m_telling)
    {
        m_tellAgain = true;
        return;
    }
    const LocalState now = m_local.state();
    if (now.path.isEmpty() || !now.shareable)
    {
        leaveGroup(); // radio, podcasts and audiobooks play on one device
        return;
    }
    if (!now.playing)
    {
        m_link->send(Channel::Control, {{"t", "group.pause"}, {"posMs", m_local.positionMs()}});
        return;
    }
    QJsonObject message{{"t", "group.play"}, {"posMs", Within(now.durMs, m_local.positionMs() + kLeadMs)}};
    if (const QString there = partnerOf(now.path); !there.isEmpty())
    {
        message["e"] = there;
    }
    if (const std::optional<qint64> offset = m_clockOffset ? m_clockOffset : m_roughOffset)
    {
        message["startAt"] = m_link->clockMs() + *offset + kLeadMs;
    }
    m_telling = true;
    const int group = m_groupCount;
    m_link->request(Channel::Control, message, this, [this, group, now](const QJsonObject& reply) {
        if (group != m_groupCount || m_role != Role::Leader)
        {
            return;
        }
        m_telling = false;
        const QString code = IsError(reply) ? reply.value("code").toString() : QString();
        if (code == QLatin1String("not_found"))
        {
            if (m_toldMissing != now.path)
            {
                emit notice(PlayerNotice::OnlyHere, now.title);
            }
            m_toldMissing = now.path;
        }
        else if (!code.isEmpty())
        {
            if (code == QLatin1String("denied"))
            {
                report(code);
            }
            leaveGroup(); // it isn't following any more, or can't be reached
            return;
        }
        else
        {
            m_toldMissing.clear();
        }
        if (m_tellAgain)
        {
            m_tellAgain = false;
            m_groupTimer.start(kGroupGapMs);
        }
    });
}

QString SyncPlayer::groupStarted()
{
    if (!m_store.allowControl())
    {
        return QStringLiteral("denied");
    }
    if (m_starting || m_role == Role::Leader)
    {
        return QStringLiteral("busy"); // both started it at once: the PC leads
    }
    m_role = Role::Follower;
    ++m_groupCount;
    m_followed = {};
    m_missing.reset();
    ++m_choiceCount;
    m_target = PlayTarget::Both;
    m_local.startFollowing();
    m_local.followModes(m_other.shuffle, m_other.repeat);
    sendStateSoon();
    measureClock();
    emit changed();
    return {};
}

QString SyncPlayer::groupPlay(const QJsonObject& message, qint64 at)
{
    if (m_role != Role::Follower)
    {
        return QStringLiteral("bad");
    }
    if (!m_store.allowControl())
    {
        endGroup();
        return QStringLiteral("denied");
    }
    const QString entry = message.value("e").toString();
    std::optional<qint64> startAt = Millis(message, "startAt");
    if (!startAt || *startAt - at < -kMaxLateMs || *startAt - at > kMaxAheadMs)
    {
        startAt = at; // a time that makes no sense counts as now
    }
    QString path = m_songs.pathOf(entry);
    if (!path.isEmpty() && path != m_followed.path && !m_local.canOpen(path))
    {
        path.clear();
    }
    m_startTimer.stop();
    m_missingTimer.stop();
    m_followed.entry = entry;
    m_followed.path = path;
    m_followed.playing = true;
    m_followed.posMs = Millis(message, "posMs").value_or(0);
    m_followed.since = *startAt;
    m_followed.heardAt = at;
    if (path.isEmpty())
    {
        m_local.followPause(std::nullopt);
        m_missingTimer.start(kMissingWaitMs); // the title only comes with the leader's next state
        emit changed();
        return QStringLiteral("not_found");
    }
    m_toldMissing.clear();
    playAlong();
    emit changed();
    return {};
}

void SyncPlayer::playAlong()
{
    if (m_role != Role::Follower || m_followed.path.isEmpty() || !m_followed.playing)
    {
        return;
    }
    const qint64 position = m_followed.positionAt(m_link->clockMs());
    if (position >= 0)
    {
        m_local.followSong(m_followed.path, position, true);
        return;
    }
    // Early: the file is open by the time the leader starts.
    m_local.followSong(m_followed.path, 0, false);
    m_startTimer.start(static_cast<int>(qMax<qint64>(0, -m_followed.positionAt(m_link->clockMs()))));
}

void SyncPlayer::groupPaused(const QJsonObject& message)
{
    if (m_role != Role::Follower)
    {
        return;
    }
    const qint64 now = m_link->clockMs();
    const qint64 position = Millis(message, "posMs").value_or(qMax<qint64>(0, m_followed.positionAt(now)));
    m_followed.playing = false;
    m_followed.posMs = position;
    m_followed.since = now;
    m_startTimer.stop();
    if (!m_followed.path.isEmpty())
    {
        m_local.followPause(position);
    }
}

// Both players keep their own time; this one only jumps when it's far off.
void SyncPlayer::correctPosition()
{
    m_local.followModes(m_other.shuffle, m_other.repeat);
    const qint64 now = m_link->clockMs();
    if (m_followed.entry.isEmpty() || m_other.e.isEmpty() || !m_other.playing || !m_followed.playing || now - m_followed.heardAt < kSettleMs)
    {
        return;
    }
    const std::shared_ptr<const Matches> matches = m_engine->matches();
    if (matches->toPc.value(m_other.e) != m_followed.entry && matches->toPhone.value(m_followed.entry) != m_other.e)
    {
        return; // about another song
    }
    m_followed.posMs = m_other.posMs;
    m_followed.since = m_other.at;
    const LocalState local = m_local.state();
    if (!local.playing || m_followed.path.isEmpty())
    {
        return;
    }
    const qint64 position = m_followed.positionAt(now);
    if (std::abs(position - m_local.positionMs()) <= kMaxDriftMs || (m_other.durMs > 0 && position >= m_other.durMs))
    {
        return;
    }
    m_local.followSong(m_followed.path, position, true);
}

}
