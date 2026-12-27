#include "dusktune/discord_presence.hpp"
#include "dusktune/warnings.hpp"

#include <QLocalSocket>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCoreApplication>
#include <QDateTime>
#include <QUuid>
#include <cstring>

namespace dusktune {

namespace {
constexpr int kOpHandshake = 0;
constexpr int kOpFrame = 1;
constexpr int kReconnectIntervalMs = 15000; // Discord isn't running yet, or was closed
}

DiscordPresence::DiscordPresence(QObject* parent) : QObject(parent)
{
    m_socket = new QLocalSocket(this);
    connect(m_socket, &QLocalSocket::connected, this, &DiscordPresence::onConnected);
    connect(m_socket, &QLocalSocket::disconnected, this, &DiscordPresence::onDisconnected);
    connect(m_socket, &QLocalSocket::readyRead, this, &DiscordPresence::onReadyRead);
    // Failing is normal while Discord isn't running; the reconnect timer tries again.
    connect(m_socket, &QLocalSocket::errorOccurred, this, [](QLocalSocket::LocalSocketError) {});

    m_reconnectTimer = new QTimer(this);
    m_reconnectTimer->setInterval(kReconnectIntervalMs);
    connect(m_reconnectTimer, &QTimer::timeout, this, &DiscordPresence::attemptConnect);
}

DiscordPresence::~DiscordPresence()
{
    clearPresence();
}

void DiscordPresence::init(const QString& clientId)
{
    if (m_clientId == clientId)
    {
        return;
    }
    m_clientId = clientId;

    if (m_enabled)
    {
        // Discord takes the name and icon from the ID at handshake time, so a new ID needs a new connection.
        m_socket->abort();
        resetConnectionState();
        attemptConnect();
    }
}

void DiscordPresence::setEnabled(bool enabled)
{
    if (m_enabled == enabled)
    {
        return;
    }
    m_enabled = enabled;

    if (!enabled)
    {
        clearPresence(); // harmless if not connected
        m_reconnectTimer->stop();
        m_socket->abort();
        resetConnectionState();
    }
    else
    {
        m_reconnectTimer->start();
        attemptConnect();
    }
}

void DiscordPresence::resetConnectionState()
{
    m_connected = false;
    m_handshakeComplete = false;
    m_readBuffer.clear();
}

void DiscordPresence::attemptConnect()
{
    if (!m_enabled || m_clientId.isEmpty())
    {
        return;
    }
    if (m_socket->state() != QLocalSocket::UnconnectedState)
    {
        return; // connected, or trying to
    }

#ifdef Q_OS_WIN
    // QLocalSocket turns this into \\.\pipe\discord-ipc-0, where Discord listens.
    m_socket->connectToServer(QStringLiteral("discord-ipc-0"));
#else
    // Discord's socket is in one of these folders, not where Qt would look, so give the full path.
    // Only slot 0 is tried: enough for one running Discord.
    QString base = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (base.isEmpty()) base = qEnvironmentVariable("TMPDIR");
    if (base.isEmpty()) base = qEnvironmentVariable("TMP");
    if (base.isEmpty()) base = qEnvironmentVariable("TEMP");
    if (base.isEmpty()) base = QStringLiteral("/tmp");
    m_socket->connectToServer(base + QStringLiteral("/discord-ipc-0"));
#endif
}

void DiscordPresence::onConnected()
{
    m_connected = true;
    m_handshakeComplete = false;
    sendHandshake();
}

void DiscordPresence::onDisconnected()
{
    resetConnectionState();
    // The reconnect timer, still running if enabled, tries again.
}

void DiscordPresence::onReadyRead()
{
    m_readBuffer.append(m_socket->readAll());

    // A frame is a uint32 opcode and a uint32 length, both little-endian, then that many bytes of UTF-8 JSON.
    while (m_readBuffer.size() >= 8)
    {
        quint32 opcode = 0;
        quint32 length = 0;
        std::memcpy(&opcode, m_readBuffer.constData(), 4);
        std::memcpy(&length, m_readBuffer.constData() + 4, 4);

        if (m_readBuffer.size() < static_cast<int>(8 + length))
        {
            break; // rest of this frame hasn't arrived yet
        }

        QByteArray payload = m_readBuffer.mid(8, static_cast<int>(length));
        m_readBuffer.remove(0, static_cast<int>(8 + length));

        if (!m_handshakeComplete)
        {
            QJsonObject obj = QJsonDocument::fromJson(payload).object();
            const QString evt = obj.value(QStringLiteral("evt")).toString();
            if (evt == QStringLiteral("READY"))
            {
                m_handshakeComplete = true;
                if (m_hasPendingActivity)
                {
                    sendActivity();
                }
            }
            else if (evt == QStringLiteral("ERROR"))
            {
                // Usually a bad client ID; Discord's own message says so.
                const QString errMsg = obj.value(QStringLiteral("data")).toObject()
                                           .value(QStringLiteral("message")).toString();
                ErrorReporter::logOnly("DiscordPresence: handshake rejected by Discord -- " + errMsg);
            }
        }
    }
}

void DiscordPresence::sendFrame(int opcode, const QByteArray& jsonPayload)
{
    QByteArray header;
    header.reserve(8);
    quint32 op = static_cast<quint32>(opcode);
    quint32 len = static_cast<quint32>(jsonPayload.size());
    header.append(reinterpret_cast<const char*>(&op), 4);
    header.append(reinterpret_cast<const char*>(&len), 4);
    m_socket->write(header);
    m_socket->write(jsonPayload);
}

void DiscordPresence::sendHandshake()
{
    QJsonObject obj;
    obj[QStringLiteral("v")] = 1;
    obj[QStringLiteral("client_id")] = m_clientId;
    sendFrame(kOpHandshake, QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

void DiscordPresence::setNowPlaying(const QString& title, const QString& artist, int elapsedSeconds, int totalSeconds)
{
    m_title = title;
    m_artist = artist;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    m_startEpochSeconds = now - elapsedSeconds;
    m_endEpochSeconds = totalSeconds > 0 ? m_startEpochSeconds + totalSeconds : 0;
    m_hasPendingActivity = true;

    if (!m_enabled)
    {
        return;
    }
    if (m_connected && m_handshakeComplete)
    {
        sendActivity();
    }
    else
    {
        attemptConnect(); // Discord may have just started
    }
}

void DiscordPresence::sendActivity()
{
    QJsonObject timestamps;
    timestamps[QStringLiteral("start")] = m_startEpochSeconds;
    if (m_endEpochSeconds > 0)
    {
        timestamps[QStringLiteral("end")] = m_endEpochSeconds;
    }

    QJsonObject activity;
    activity[QStringLiteral("details")] = m_title;
    activity[QStringLiteral("state")] = m_artist.isEmpty() ? QStringLiteral("Unknown artist") : m_artist;
    activity[QStringLiteral("timestamps")] = timestamps;

    // The asset key from the Discord Developer Portal (Rich Presence > Art Assets); case-sensitive.
    QJsonObject assets;
    assets[QStringLiteral("large_image")] = QStringLiteral("audioforge_logo");
    assets[QStringLiteral("large_text")] = QStringLiteral("Dusktune");
    activity[QStringLiteral("assets")] = assets;

    QJsonObject args;
    args[QStringLiteral("pid")] = QCoreApplication::applicationPid();
    args[QStringLiteral("activity")] = activity;

    QJsonObject frame;
    frame[QStringLiteral("cmd")] = QStringLiteral("SET_ACTIVITY");
    frame[QStringLiteral("args")] = args;
    frame[QStringLiteral("nonce")] = QUuid::createUuid().toString(QUuid::WithoutBraces);

    sendFrame(kOpFrame, QJsonDocument(frame).toJson(QJsonDocument::Compact));
    m_hasPendingActivity = false;
}

void DiscordPresence::clearPresence()
{
    m_hasPendingActivity = false;
    if (!m_enabled || !m_connected || !m_handshakeComplete)
    {
        return;
    }

    QJsonObject args;
    args[QStringLiteral("pid")] = QCoreApplication::applicationPid();
    // Leaving out "activity" clears the current one.

    QJsonObject frame;
    frame[QStringLiteral("cmd")] = QStringLiteral("SET_ACTIVITY");
    frame[QStringLiteral("args")] = args;
    frame[QStringLiteral("nonce")] = QUuid::createUuid().toString(QUuid::WithoutBraces);

    sendFrame(kOpFrame, QJsonDocument(frame).toJson(QJsonDocument::Compact));
}

}