#pragma once

#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QVector>

#include <functional>
#include <memory>

#include "dusktune/sync/sync_types.hpp"

namespace dusktune::sync {

class SyncStore;

enum class Channel { Control, Transfer };

// What the connected phone said in its hello.
struct OtherApp
{
    QString name;
    QString app; // its version
    QSet<QString> can;
    QSet<QString> exts;
};

// The connection to the phone: listening, UDP answers, pairing, control and transfer connections, hello, ping,
// and matching answers to requests. Lives on Sync's network thread.
class SyncLink : public QObject
{
    Q_OBJECT

public:
    explicit SyncLink(std::shared_ptr<SyncStore> store, QObject* parent = nullptr);
    ~SyncLink() override;

    // From any thread:
    void start(); // listens if the store says Sync is on
    void stop();

    // Shows a pairing code here, a new one every minute until hidden.
    void showCode();
    void hideCode();
    // Joins the phone's pairing. `device` picks one of devicesFound() when several phones show a code.
    void joinQr(const QString& text);
    void joinCode(const QString& typed, const QString& device = QString());
    void cancelJoin();
    void forgetPeer(); // tells it (bye), then forgets
    void tryAgain();   // from the user, or on opening the Sync page (rule 22)

    // Without an answer in 15 s the reply is {"t":"error","code":"timeout"}, on a lost connection {"code":"lost"}.
    // It runs on `context`'s thread, or not at all once `context` is gone. `id` is filled in.
    using Reply = std::function<void(const QJsonObject& reply)>;
    void send(Channel channel, const QJsonObject& message);
    void request(Channel channel, const QJsonObject& message, QObject* context, Reply reply);
    void answer(Channel channel, const QJsonObject& request, const QJsonObject& reply); // sets "re"; no-op without an id
    void answerOk(Channel channel, const QJsonObject& request);
    void answerError(Channel channel, const QJsonObject& request, const QString& code);
    qint64 clockMs() const; // the clock of now / at / startAt; never jumps

    // Only on the link's thread:
    void sendFilePiece(quint32 number, const QByteArray& data);
    qint64 waitingBytes() const; // on the transfer connection, encrypted ones too
    bool isTransferOpen() const;
    void openTransfer(); // asks the phone to open it (transfer.open); transferOpened() follows

signals:
    void stateChanged(dusktune::sync::LinkState state);
    void peerChanged(const dusktune::sync::Peer& peer);
    void codeChanged(const dusktune::sync::PairingCode& code); // each second too
    void devicesFound(const QStringList& names); // joinCode found several phones: ask which
    void paired(const dusktune::sync::Peer& peer);
    void pairingFailed(const QString& code); // an error code of 5.3, or "not_found", "not_dusktune", "update", "no_answer"
    void firewallSuspected(); // 15 s after pairing the phone hasn't connected (10)

    void connected(const dusktune::sync::OtherApp& app); // control is open and both said hello
    void disconnected();
    void transferOpened();
    void transferClosed();

    // Everything the link doesn't handle itself, except answers to a request().
    // libraryMessage: lib, sync, lists, file (also a late error to file.get, rule 44). playerMessage: player, group, art.
    void libraryMessage(dusktune::sync::Channel channel, const QJsonObject& message);
    void playerMessage(const QJsonObject& message);
    void filePiece(quint32 number, const QByteArray& data);
    void fileBytesWritten(); // room to send more

private:
    struct Private;
    std::unique_ptr<Private> d;
};

}

Q_DECLARE_METATYPE(dusktune::sync::Channel)
Q_DECLARE_METATYPE(dusktune::sync::OtherApp)
