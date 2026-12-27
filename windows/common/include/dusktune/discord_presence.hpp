#pragma once

#include <QObject>
#include <QString>
#include <QByteArray>

class QLocalSocket;
class QTimer;

namespace dusktune {

// Shows "Listening to <title>" on the user's Discord profile, over the desktop client's own IPC socket.
// Does nothing until enabled with an Application client ID from https://discord.com/developers/applications.
class DiscordPresence : public QObject
{
    Q_OBJECT

public:
    explicit DiscordPresence(QObject* parent = nullptr);
    ~DiscordPresence() override;

    DiscordPresence(const DiscordPresence&) = delete;
    DiscordPresence& operator=(const DiscordPresence&) = delete;

    // Reconnects at once if the ID changed while enabled.
    void init(const QString& clientId);

    // Turning it off clears the shown activity and stops retrying.
    void setEnabled(bool enabled);

    // Call again whenever the track or position jumps. Without a connection the latest call is kept and sent later.
    // totalSeconds <= 0 counts up instead of showing the time left.
    void setNowPlaying(const QString& title, const QString& artist, int elapsedSeconds, int totalSeconds);

    void clearPresence();

private slots:
    void attemptConnect();
    void onConnected();
    void onDisconnected();
    void onReadyRead();

private:
    void resetConnectionState();
    void sendFrame(int opcode, const QByteArray& jsonPayload);
    void sendHandshake();
    void sendActivity();

    QString m_clientId;
    bool m_enabled = false;

    QLocalSocket* m_socket = nullptr;
    QTimer* m_reconnectTimer = nullptr;
    QByteArray m_readBuffer;
    bool m_connected = false;
    bool m_handshakeComplete = false;

    QString m_title;
    QString m_artist;
    qint64 m_startEpochSeconds = 0;
    qint64 m_endEpochSeconds = 0; // 0 = no "ends at" timestamp
    bool m_hasPendingActivity = false;
};

}
