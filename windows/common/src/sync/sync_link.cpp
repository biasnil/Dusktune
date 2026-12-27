#include "dusktune/sync/sync_link.hpp"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QPointer>
#include <QSslCipher>
#include <QSslConfiguration>
#include <QSslError>
#include <QSslSocket>
#include <QTcpServer>
#include <QThreadPool>
#include <QTimer>
#include <QUdpSocket>
#include <QtEndian>

#include <openssl/evp.h>
#include <openssl/x509.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <iphlpapi.h>
#else
#include <sys/socket.h>
#endif

#include "dusktune/app_info.hpp"
#include "dusktune/sync/sync_folder.hpp"
#include "dusktune/sync/sync_store.hpp"
#include "dusktune/sync/sync_wire.hpp"

namespace dusktune::sync {

namespace {

// All in ms.
constexpr qint64 kAnswerTime = 15000;
constexpr qint64 kPingTime = 10000;
constexpr qint64 kSilence = 25000;
constexpr qint64 kStrangerSilence = 10000;
constexpr qint64 kStrangerTotal = 30000;
constexpr qint64 kLeaveTime = 2000;
constexpr qint64 kConnectTime = 5000;
constexpr qint64 kPairingTime = 30000;
constexpr qint64 kPairDoneTime = 10000;
constexpr qint64 kCodeLife = 60000;
constexpr qint64 kFirewallTime = 15000;
constexpr qint64 kFindTime = 4500;
constexpr qint64 kMoreAnswersTime = 1200;
constexpr qint64 kFoundLife = 60000;

constexpr int kMaxWrong = 50;
constexpr int kStrangersEach = 3;
constexpr int kStrangers = 12;
constexpr int kMaxStrangerJson = 4096;
constexpr int kMaxLeftovers = 64 * 1024;
constexpr int kMaxPacket = 512;
constexpr int kMaxAnswers = 16;
constexpr int kAnswersASecond = 5;
constexpr qint64 kStrangerBuffer = 8 * 1024;
constexpr qint64 kOpenBuffer = 1024 * 1024 + 64 * 1024;
constexpr int kMaxASecond = 1000; // messages; a phone in use sends a few
constexpr qint64 kMaxWaiting = 64 * 1024 * 1024; // a phone that keeps asking but reads nothing

// Marks which connection a request came on. The phone can't set it.
const QString kFrom = QStringLiteral("_connection");

QString Type(const QJsonObject& message)
{
    return message.value(QLatin1String("t")).toString();
}

QJsonObject Error(const QString& code)
{
    return {{QStringLiteral("t"), QStringLiteral("error")}, {QStringLiteral("code"), code}};
}

QJsonObject Bye()
{
    return {{QStringLiteral("t"), QStringLiteral("bye")}, {QStringLiteral("why"), QStringLiteral("not_paired")}};
}

// A whole number, or `missing` if there is none.
int WholeNumber(const QJsonValue& value, int missing)
{
    const double number = value.toDouble(0.5);
    return number == std::floor(number) && std::abs(number) <= 2147483647.0 ? int(number) : missing;
}

QByteArray HexBytes(const QJsonValue& value, int size)
{
    const QString text = value.toString();
    const bool isHex = text.size() == size * 2
        && std::all_of(text.begin(), text.end(), [](QChar c) { return (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f'); });
    return isHex ? QByteArray::fromHex(text.toLatin1()) : QByteArray();
}

QString NameOr(const QString& name, const QString& other)
{
    const QString plain = PlainName(name);
    return plain.isEmpty() ? other : plain;
}

QString PhoneName(const QJsonObject& message)
{
    return NameOr(message.value(QLatin1String("name")).toString(), QStringLiteral("Dusktune"));
}

bool IsP256(const QSslCertificate& certificate)
{
    const QByteArray der = certificate.toDer();
    const auto* bytes = reinterpret_cast<const unsigned char*>(der.constData());
    X509* x509 = der.isEmpty() ? nullptr : d2i_X509(nullptr, &bytes, long(der.size()));
    EVP_PKEY* key = x509 ? X509_get0_pubkey(x509) : nullptr;
    char group[32] = "";
    size_t length = 0;
    const bool isP256 = key && EVP_PKEY_is_a(key, "EC") == 1 && EVP_PKEY_get_group_name(key, group, sizeof(group), &length) == 1
        && qstrcmp(group, "prime256v1") == 0;
    X509_free(x509);
    return isP256;
}


QHostAddress ListenAddress()
{
    return QHostAddress(QHostAddress::AnyIPv4);
}

// The interfaces that lead to a router.
QSet<int> WithGateway()
{
    QSet<int> indexes;
#ifdef _WIN32
    ULONG size = 32 * 1024;
    std::vector<quint64> buffer;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    IP_ADAPTER_ADDRESSES* first = nullptr;
    for (int i = 0; i < 3 && result == ERROR_BUFFER_OVERFLOW; ++i)
    {
        buffer.resize(size / sizeof(quint64) + 1);
        first = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        result = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                      nullptr, first, &size);
    }
    for (const IP_ADAPTER_ADDRESSES* adapter = result == NO_ERROR ? first : nullptr; adapter; adapter = adapter->Next)
    {
        if (adapter->FirstGatewayAddress)
        {
            indexes.insert(int(adapter->IfIndex));
        }
    }
#endif
    return indexes;
}

struct OwnAddress
{
    QHostAddress address;
    QHostAddress broadcast;
    bool hasGateway = false;
};

// Addresses in home networks, those with a gateway first.
QVector<OwnAddress> OwnAddresses()
{
    const QSet<int> gateways = WithGateway();
    QVector<OwnAddress> own;
    const QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface& network : interfaces)
    {
        const auto flags = network.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) || flags.testFlag(QNetworkInterface::IsLoopBack))
        {
            continue;
        }
        const QList<QNetworkAddressEntry> entries = network.addressEntries();
        for (const QNetworkAddressEntry& entry : entries)
        {
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol && IsPrivateAddress(entry.ip()))
            {
                own.append({entry.ip(), entry.broadcast(), gateways.contains(network.index())});
            }
        }
    }
    std::stable_partition(own.begin(), own.end(), [](const OwnAddress& address) { return address.hasGateway; });
    return own;
}

QVector<QHostAddress> ShownAddresses()
{
    QVector<QHostAddress> shown;
    for (const OwnAddress& own : OwnAddresses())
    {
        if (shown.size() < 4 && !shown.contains(own.address))
        {
            shown.append(own.address);
        }
    }
    return shown;
}

QJsonArray AddressArray()
{
    QJsonArray array;
    for (const QHostAddress& address : ShownAddresses())
    {
        array.append(address.toString());
    }
    return array;
}

bool IsKnownType(const QString& type, bool& isPlayer)
{
    static const QSet<QString> library = {
        QStringLiteral("lib.get"), QStringLiteral("lib.changed"), QStringLiteral("sync.start"), QStringLiteral("sync.want"),
        QStringLiteral("sync.progress"), QStringLiteral("sync.pairs"), QStringLiteral("sync.done"), QStringLiteral("sync.end"),
        QStringLiteral("sync.stop"), QStringLiteral("lists.get"), QStringLiteral("lists.put"), QStringLiteral("file.get"),
        QStringLiteral("file.end"), QStringLiteral("file.cancel")};
    static const QSet<QString> player = {
        QStringLiteral("player.state"), QStringLiteral("player.do"), QStringLiteral("group.start"), QStringLiteral("group.play"),
        QStringLiteral("group.pause"), QStringLiteral("group.stop"), QStringLiteral("art.get")};
    isPlayer = player.contains(type);
    return isPlayer || library.contains(type);
}

// Sees every new connection before anything is read from it.
class Listener : public QTcpServer
{
public:
    explicit Listener(std::function<void(qintptr)> onNew) : m_onNew(std::move(onNew)) { setProxy(QNetworkProxy::NoProxy); }

protected:
    void incomingConnection(qintptr handle) override { m_onNew(handle); }

private:
    std::function<void(qintptr)> m_onNew;
};

struct ShownSecrets
{
    QString typed = MakeTypedCode();
    QString qr = MakeQrSecret();
    qint64 endsAt = 0;
    int wrong = 0;
    bool used = false;
    const QString& of(const QString& how) const { return how == QLatin1String("qr") ? qr : typed; }
};

using SecretsPtr = std::shared_ptr<ShownSecrets>;

struct FoundPhone
{
    QHostAddress address;
    quint16 port = 0;
    QString name;
};

}

// Carries an answer to the asker's thread. A signal, because it is safe to send to an object that is just being
// deleted on another thread, and a direct call isn't.
class ReplyCarrier : public QObject
{
    Q_OBJECT

signals:
    void answered(const QJsonObject& reply);
};

namespace {

using CarrierPtr = std::shared_ptr<ReplyCarrier>;

struct Waiting
{
    CarrierPtr carrier;
    qint64 until = 0;
};

enum class Stage
{
    Connecting, // TCP and TLS
    First,      // the listening side waits for the first message
    Showing,    // pairing, this PC shows the code
    Joining,    // pairing, the phone shows it
    Open,
    Leaving,    // the last message is on its way
    Closed,
};

struct Connection : QObject
{
    QSslSocket* socket = nullptr;
    int number = 0;
    bool isIncoming = false;
    Stage stage = Stage::Connecting;
    Channel channel = Channel::Control;
    QHostAddress address;
    quint16 port = 0;
    QByteArray fingerprint;
    bool isRemembered = false; // its certificate is the paired phone's
    QByteArray frame;          // the one coming in
    qint64 born = 0;
    qint64 lastGot = 0;
    qint64 lastSent = 0;

    qint64 leavingSince = 0;
    qint64 leftovers = 0;
    bool isHalfClosed = false;

    QHash<int, Waiting> waiting;
    int lastId = 0;
    qint64 countedFrom = 0;
    int counted = 0; // messages in the second since then

    // Pairing
    SecretsPtr code;
    SecretsPtr codeBefore;
    QString how;
    QString secret; // on the joining side
    QString name;
    QByteArray nonceShow;
    QByteArray nonceJoin;
    QByteArray proof; // from the other side
    Proofs proofs;
    std::shared_ptr<std::atomic<bool>> isOver = std::make_shared<std::atomic<bool>>(false); // nobody waits for the proofs any more
    bool isOkSent = false;
    bool isProofSent = false;
    qint64 pairingUntil = 0;
};

}

struct SyncLink::Private
{
    SyncLink* q;
    std::shared_ptr<SyncStore> store;
    QElapsedTimer clock;
    QTimer* tick = nullptr;
    qint64 lastTick = 0;
    QThreadPool workers;

    bool isRunning = false;
    std::unique_ptr<Listener> listener;
    std::unique_ptr<QUdpSocket> answerer;
    QVector<qint64> answeredAt;
    qint64 nextUdpTry = 0;
    std::optional<QSslConfiguration> tls; // made when Sync is on: it loads Qt's TLS plugins
    QByteArray ownFingerprint;

    QVector<Connection*> connections;
    int lastNumber = 0;
    Connection* control = nullptr;
    Connection* transfer = nullptr;
    bool isOpeningTransfer = false;

    LinkState state = LinkState::Off;
    std::optional<LinkState> problem; // why the phone isn't connected, if it said so
    qint64 firewallAt = 0;

    bool isShowing = false;
    SecretsPtr code;
    SecretsPtr codeBefore;
    QString qrText;
    qint64 nextAddressLook = 0;

    // Joining the phone's code
    int joinRun = 0; // 0 = not joining; callbacks of an old run see another number
    int lastJoinRun = 0;
    QString joinHow;
    QString joinSecret;
    QByteArray joinFingerprint;
    QString joinDevice;
    QVector<FoundPhone> joinNext;
    QString joinFailure;
    std::unique_ptr<QUdpSocket> finder;
    QVector<FoundPhone> found;
    qint64 foundAt = 0;
    bool isAnswerWaited = false;
    bool isAddingTries = false;

    explicit Private(SyncLink* link) : q(link) { workers.setMaxThreadCount(2); }

    qint64 now() const { return clock.elapsed(); }

    // Listening

    bool useOpenSsl()
    {
        // Schannel can't use a key from memory, and can't show both certificates the same way.
        const QString name = QStringLiteral("openssl");
        return QSslSocket::activeBackend() == name || (QSslSocket::availableBackends().contains(name) && QSslSocket::setActiveBackend(name));
    }

    bool isReady() const
    {
        return isRunning && listener;
    }
    quint16 port() const { return listener ? listener->serverPort() : kTlsPort; }

    void begin()
    {
        if (!store->isOn())
        {
            end();
            return;
        }
        isRunning = true;
        if (!isReady())
        {
            listen();
        }
        openAnswerer();
        updateTick();
    }

    void listen()
    {
        if (!useOpenSsl() || !QSslSocket::supportsSsl() || !store->ensureIdentity())
        {
            return;
        }
        const QSslCertificate certificate = store->certificate();
        const QSslKey key = store->privateKey();
        if (certificate.isNull() || key.isNull())
        {
            return;
        }
        ownFingerprint = store->fingerprint();
        QSslConfiguration setUp;
        setUp.setLocalCertificate(certificate);
        setUp.setPrivateKey(key);
        setUp.setCaCertificates({}); // and don't look for one at Microsoft
        setUp.setProtocol(QSsl::TlsV1_2OrLater);
        setUp.setPeerVerifyMode(QSslSocket::VerifyPeer);
        setUp.setSslOption(QSsl::SslOptionDisableSessionTickets, true);
        setUp.setSslOption(QSsl::SslOptionDisableSessionSharing, true);
        setUp.setSslOption(QSsl::SslOptionDisableSessionPersistence, true);
        tls = setUp;

        auto server = std::make_unique<Listener>([this](qintptr handle) { accept(handle); });
        if (server->listen(ListenAddress(), kTlsPort) || server->listen(ListenAddress(), 0))
        {
            listener = std::move(server);
        }
    }

    void end()
    {
        cancelJoin();
        hideCode();
        isRunning = false;
        listener.reset();
        answerer.reset();
        firewallAt = 0;
        problem.reset();
        const QVector<Connection*> all = connections;
        for (Connection* connection : all)
        {
            drop(connection);
        }
        updateTick();
    }

    void updateTick()
    {
        if (!isRunning)
        {
            tick->stop();
            return;
        }
        const bool isBusy = !connections.isEmpty() || isShowing || joinRun || firewallAt;
        const int interval = isBusy ? 1000 : 10000;
        if (!tick->isActive() || tick->interval() != interval)
        {
            lastTick = now();
            tick->start(interval);
        }
    }

    void updateState(bool always = false)
    {
        const LinkState current = !isRunning ? LinkState::Off
            : !isReady()                     ? LinkState::CannotListen
            : !store->peer().isPaired()      ? LinkState::NotPaired
            : control                        ? LinkState::Connected
                                             : problem.value_or(LinkState::Waiting);
        if (always || current != state)
        {
            state = current;
            emit q->stateChanged(state);
        }
    }

    void onTick()
    {
        const qint64 time = now();
        // This thread was held up or the PC slept, so what came meanwhile is still unread.
        const bool wasAway = time - lastTick > tick->interval() + 5000;
        lastTick = time;

        const QVector<Connection*> all = connections;
        for (Connection* connection : all)
        {
            if (connection->stage == Stage::Closed)
            {
                continue;
            }
            if (wasAway)
            {
                connection->lastGot = std::max(connection->lastGot, time - 5000);
            }
            check(connection, time);
        }
        if (isShowing)
        {
            if (!code->used && time >= code->endsAt)
            {
                newCode();
            }
            else
            {
                if (time >= nextAddressLook)
                {
                    makeQrText();
                }
                tellCode();
            }
        }
        if (firewallAt && time >= firewallAt)
        {
            firewallAt = 0;
            emit q->firewallSuspected();
        }
        if (isRunning && !isReady())
        {
            listen();
            updateState();
        }
        openAnswerer();
        updateTick();
    }

    // UDP (3)

    void openAnswerer()
    {
        // It hears every network, also one that comes later.
        if (!listener || (answerer && answerer->state() == QAbstractSocket::BoundState) || now() < nextUdpTry)
        {
            return;
        }
        nextUdpTry = now() + 5000;
        answerer = std::make_unique<QUdpSocket>();
        answerer->setProxy(QNetworkProxy::NoProxy);
        QObject::connect(answerer.get(), &QUdpSocket::readyRead, q, [this]() { answerAsks(); });
        if (!answerer->bind(ListenAddress(), kFindPort, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint))
        {
            answerer.reset(); // the QR code works without it
        }
    }

    void answerAsks()
    {
        while (answerer && answerer->hasPendingDatagrams())
        {
            const QNetworkDatagram packet = answerer->receiveDatagram(kMaxPacket + 1);
            if (!packet.isValid() || packet.data().size() > kMaxPacket || !IsPrivateAddress(packet.senderAddress()))
            {
                continue;
            }
            const QJsonObject ask = QJsonDocument::fromJson(packet.data()).object();
            if (ask.size() != 2 || ask.value(QLatin1String("af")) != QLatin1String("find") || ask.value(QLatin1String("v")) != QJsonValue(1))
            {
                continue;
            }
            const qint64 time = now();
            answeredAt.erase(std::remove_if(answeredAt.begin(), answeredAt.end(), [time](qint64 at) { return time - at >= 1000; }), answeredAt.end());
            if (answeredAt.size() >= kAnswersASecond)
            {
                continue;
            }
            answeredAt.append(time);
            const QJsonObject here{{QStringLiteral("af"), QStringLiteral("here")}, {QStringLiteral("v"), 1}, {QStringLiteral("kind"), QStringLiteral("pc")},
                                   {QStringLiteral("name"), store->deviceName()}, {QStringLiteral("port"), port()},
                                   {QStringLiteral("key"), QString::fromLatin1(ownFingerprint.toHex().left(8))},
                                   {QStringLiteral("pairing"), isShowing && !code->used}};
            answerer->writeDatagram(QJsonDocument(here).toJson(QJsonDocument::Compact), packet.senderAddress(), quint16(packet.senderPort()));
        }
    }

    // Connections

    Connection* add(bool isIncoming)
    {
        auto* connection = new Connection;
        connection->number = ++lastNumber;
        connection->isIncoming = isIncoming;
        connection->born = connection->lastGot = connection->lastSent = now();
        auto* socket = new QSslSocket(connection);
        connection->socket = socket;
        socket->setProxy(QNetworkProxy::NoProxy);
        socket->setSslConfiguration(tls.value_or(QSslConfiguration()));
        socket->setReadBufferSize(kStrangerBuffer);
        connections.append(connection);

        // Only lets the handshake finish; onEncrypted() decides who it is.
        QObject::connect(socket, &QSslSocket::sslErrors, connection, [socket]() {
            if (IsP256(socket->peerCertificate()))
            {
                socket->ignoreSslErrors();
            }
        }, Qt::DirectConnection);
        QObject::connect(socket, &QSslSocket::encrypted, connection, [this, connection]() { onEncrypted(connection); });
        QObject::connect(socket, &QSslSocket::readyRead, connection, [this, connection]() { read(connection); });
        QObject::connect(socket, &QSslSocket::encryptedBytesWritten, connection, [this, connection]() {
            if (connection->stage == Stage::Leaving)
            {
                closeSending(connection);
            }
            else if (connection == transfer)
            {
                emit q->fileBytesWritten();
            }
        });
        QObject::connect(socket, &QSslSocket::disconnected, connection, [this, connection]() { onLost(connection); });
        QObject::connect(socket, &QSslSocket::errorOccurred, connection, [this, connection](QAbstractSocket::SocketError error) {
            // After RemoteHostClosedError the last data and disconnected() still come.
            if (error != QAbstractSocket::RemoteHostClosedError || connection->socket->state() == QAbstractSocket::UnconnectedState)
            {
                onLost(connection);
            }
        });
        updateTick();
        return connection;
    }

    void accept(qintptr handle)
    {
        Connection* connection = add(true);
        QSslSocket* socket = connection->socket;
        if (!socket->setSocketDescriptor(handle))
        {
            drop(connection);
            return;
        }
        connection->address = QHostAddress(socket->peerAddress().toIPv4Address());
        int fromThere = 0;
        int strangers = 0;
        for (const Connection* other : std::as_const(connections))
        {
            if (other->isIncoming && other->stage != Stage::Open)
            {
                ++strangers;
                fromThere += other->address == connection->address ? 1 : 0;
            }
        }
        if (!IsPrivateAddress(socket->peerAddress()) || !IsPrivateAddress(socket->localAddress()) || strangers > kStrangers || fromThere > kStrangersEach)
        {
            drop(connection);
            return;
        }
        socket->setSocketOption(QAbstractSocket::LowDelayOption, 1); // no batching, so Pause goes out at once
        socket->startServerEncryption();
    }

    // The only place that decides who the other side is, before anything is read.
    // Every connection comes through here, in both directions.
    void onEncrypted(Connection* connection)
    {
        const QSslCertificate certificate = connection->socket->peerCertificate();
        if (connection->stage != Stage::Connecting || !IsP256(certificate))
        {
            drop(connection);
            return;
        }
        connection->fingerprint = certificate.digest(QCryptographicHash::Sha256);
        connection->isRemembered = SameBytes(connection->fingerprint, store->peer().fingerprint);
        if (!connection->isIncoming)
        {
            if (joinHow == QLatin1String("qr") && !SameBytes(connection->fingerprint, joinFingerprint))
            {
                drop(connection);
                return;
            }
            startJoining(connection);
            return;
        }
        if (!connection->isRemembered && !isShowing)
        {
            leave(connection, Bye());
            return;
        }
        connection->stage = Stage::First;
        read(connection);
    }

    void onLost(Connection* connection)
    {
        if (connection->stage == Stage::Closed)
        {
            return;
        }
        if (connection->stage != Stage::First)
        {
            read(connection); // a last message, such as bye
        }
        drop(connection);
    }

    // Closes at once, without a message.
    void drop(Connection* connection)
    {
        if (connection->stage == Stage::Closed)
        {
            return;
        }
        const Stage stage = connection->stage;
        connection->stage = Stage::Closed;
        connection->isOver->store(true);
        connections.removeOne(connection);
        QObject::disconnect(connection->socket, nullptr, connection, nullptr);
        connection->socket->abort();
        connection->deleteLater();
        detach(connection);
        if (stage == Stage::Showing && connection->isOkSent)
        {
            endPairing(connection); // paired all the same (rule 12)
        }
        else if (!connection->isIncoming && (stage == Stage::Connecting || stage == Stage::Joining))
        {
            joinLost(stage == Stage::Connecting ? QStringLiteral("not_found") : QStringLiteral("no_answer"));
        }
        updateTick();
    }

    // Sends a last message, and closes once the other side has had time to read it (rule 21).
    void leave(Connection* connection, const QJsonObject& last)
    {
        const bool wasShown = connection->stage == Stage::Showing && connection->isOkSent;
        connection->stage = Stage::Leaving;
        connection->isOver->store(true);
        connection->leavingSince = now();
        write(connection, last);
        connection->socket->flush();
        detach(connection); // after it: a phone that sees the transfer break first only learns it when it is back
        closeSending(connection);
        if (wasShown)
        {
            endPairing(connection);
        }
    }

    void closeSending(Connection* connection)
    {
        QSslSocket* socket = connection->socket;
        if (connection->isHalfClosed || socket->bytesToWrite() > 0 || socket->encryptedBytesToWrite() > 0)
        {
            return;
        }
        connection->isHalfClosed = true;
        // Qt can only close both directions, and unread data would then destroy the message.
#ifdef _WIN32
        ::shutdown(SOCKET(socket->socketDescriptor()), SD_SEND);
#else
        ::shutdown(int(socket->socketDescriptor()), SHUT_WR);
#endif
    }

    // Stops being the control or transfer connection, whatever else becomes of it.
    void detach(Connection* connection)
    {
        const bool wasControl = connection == control;
        const bool wasTransfer = connection == transfer;
        if (wasControl)
        {
            control = nullptr;
            isOpeningTransfer = false;
        }
        if (wasTransfer)
        {
            transfer = nullptr;
        }
        const QHash<int, Waiting> waiting = std::exchange(connection->waiting, {});
        if (wasControl && transfer)
        {
            drop(transfer);
        }
        for (const Waiting& request : waiting)
        {
            emit request.carrier->answered(Error(QStringLiteral("lost")));
        }
        if (wasTransfer)
        {
            emit q->transferClosed();
        }
        if (wasControl)
        {
            emit q->disconnected();
            updateState();
        }
    }

    void check(Connection* connection, qint64 time)
    {
        switch (connection->stage)
        {
        case Stage::Leaving:
            if (time - connection->leavingSince >= kLeaveTime)
            {
                drop(connection);
            }
            return;
        case Stage::Joining:
            if (time >= connection->pairingUntil || (connection->nonceShow.isEmpty() && time - connection->lastGot >= kStrangerSilence))
            {
                drop(connection);
            }
            return;
        case Stage::Connecting:
            if (!connection->isIncoming && connection->socket->state() != QAbstractSocket::ConnectedState && time - connection->born >= kConnectTime)
            {
                drop(connection);
                return;
            }
            [[fallthrough]];
        case Stage::First:
        case Stage::Showing:
            // Once let in, waiting for pair.done has the same 10 seconds.
            if (time - connection->lastGot >= std::min(kStrangerSilence, kPairDoneTime) || time - connection->born >= kStrangerTotal)
            {
                drop(connection);
            }
            return;
        case Stage::Open:
            break;
        case Stage::Closed:
            return;
        }
        if (time - connection->lastGot >= kSilence)
        {
            drop(connection);
            return;
        }
        QVector<CarrierPtr> late;
        for (auto request = connection->waiting.begin(); request != connection->waiting.end();)
        {
            if (time >= request->until)
            {
                late.append(request->carrier);
                request = connection->waiting.erase(request);
            }
            else
            {
                ++request;
            }
        }
        for (const CarrierPtr& carrier : std::as_const(late))
        {
            emit carrier->answered(Error(QStringLiteral("timeout")));
        }
        if (connection->stage == Stage::Open && time - connection->lastSent >= kPingTime)
        {
            // Nobody waits for the pong; that it comes is enough.
            write(connection, {{QStringLiteral("t"), QStringLiteral("ping")}, {QStringLiteral("id"), ++connection->lastId}});
        }
    }

    // Frames (5.2)

    void read(Connection* connection)
    {
        QSslSocket* socket = connection->socket;
        if (socket->bytesAvailable() > 0 && connection->stage != Stage::First && connection->stage != Stage::Showing)
        {
            connection->lastGot = now(); // a stranger has to send whole messages
        }
        while (connection->stage != Stage::Closed && connection->stage != Stage::Connecting)
        {
            if (connection->stage == Stage::Leaving)
            {
                connection->leftovers += socket->readAll().size();
                if (connection->leftovers > kMaxLeftovers)
                {
                    drop(connection);
                }
                return;
            }
            constexpr qsizetype header = 5;
            QByteArray& frame = connection->frame;
            if (frame.size() < header)
            {
                frame += socket->read(header - frame.size());
                if (frame.size() < header)
                {
                    return;
                }
                // Before any memory is reserved for it.
                if (!isGoodHeader(connection))
                {
                    drop(connection);
                    return;
                }
            }
            const qsizetype size = 4 + qsizetype(qFromBigEndian<quint32>(frame.constData()));
            if (frame.size() < size)
            {
                frame += socket->read(size - frame.size());
                if (frame.size() < size)
                {
                    return;
                }
            }
            connection->lastGot = now();
            handle(connection, std::exchange(frame, QByteArray()));
        }
    }

    bool isGoodHeader(const Connection* connection) const
    {
        const quint32 length = qFromBigEndian<quint32>(connection->frame.constData());
        const bool isOpen = connection->stage == Stage::Open;
        switch (connection->frame[4])
        {
        case 1:
            return length > 1 && length - 1 <= (isOpen ? kMaxJson : quint32(kMaxStrangerJson));
        case 2:
            return isOpen && connection->channel == Channel::Transfer && length >= 5 && length - 5 <= kMaxFilePiece;
        default:
            return false;
        }
    }

    void handle(Connection* connection, const QByteArray& frame)
    {
        if (frame[4] == 2)
        {
            emit q->filePiece(qFromBigEndian<quint32>(frame.constData() + 5), frame.mid(9));
            return;
        }
        const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromRawData(frame.constData() + 5, frame.size() - 5));
        if (!document.isObject())
        {
            drop(connection);
            return;
        }
        const QJsonObject message = document.object();
        switch (connection->stage)
        {
        case Stage::First:
            onFirst(connection, message);
            break;
        case Stage::Showing:
            onShowing(connection, message);
            break;
        case Stage::Joining:
            onJoining(connection, message);
            break;
        case Stage::Open:
            onMessage(connection, message);
            break;
        default:
            break;
        }
    }

    // False: too long to send.
    bool write(Connection* connection, const QJsonObject& message)
    {
        const QByteArray frame = JsonFrame(message);
        if (frame.size() - 5 > qsizetype(kMaxJson))
        {
            return false;
        }
        writeFrame(connection, frame);
        return true;
    }

    void writeFrame(Connection* connection, const QByteArray& frame)
    {
        connection->socket->write(frame);
        connection->lastSent = now();
        if (connection->stage == Stage::Open && waitingBytes(connection) > kMaxWaiting)
        {
            // Queued, as the caller may still be busy with the connection.
            QMetaObject::invokeMethod(connection, [this, connection]() { drop(connection); }, Qt::QueuedConnection);
        }
    }

    static qint64 waitingBytes(const Connection* connection)
    {
        return connection->socket->bytesToWrite() + connection->socket->encryptedBytesToWrite();
    }

    // After the first message

    void onFirst(Connection* connection, const QJsonObject& message)
    {
        const QString type = Type(message);
        if (type == QLatin1String("pair.start") && isShowing)
        {
            startShowing(connection, message);
        }
        else if (!connection->isRemembered || !SameBytes(connection->fingerprint, store->peer().fingerprint))
        {
            leave(connection, Bye());
        }
        else if (type == QLatin1String("pair.start"))
        {
            leave(connection, Error(QStringLiteral("expired")));
        }
        else if (type == QLatin1String("hello"))
        {
            onHello(connection, message);
        }
        else
        {
            drop(connection);
        }
    }

    QJsonObject hello() const
    {
        return {{QStringLiteral("t"), QStringLiteral("hello")}, {QStringLiteral("v"), kProtocolVersion}, {QStringLiteral("min"), kProtocolVersion},
                {QStringLiteral("app"), app::Version()}, {QStringLiteral("name"), store->deviceName()}, {QStringLiteral("kind"), QStringLiteral("pc")},
                {QStringLiteral("can"), QJsonArray{QStringLiteral("library"), QStringLiteral("sync"), QStringLiteral("player"), QStringLiteral("both"), QStringLiteral("lists")}},
                {QStringLiteral("exts"), QJsonArray::fromStringList(PlayableExtensions())}};
    }

    static QSet<QString> texts(const QJsonValue& value)
    {
        QSet<QString> set;
        for (const QJsonValue& entry : value.toArray())
        {
            if (entry.isString() && entry.toString().size() <= 40 && set.size() < 100)
            {
                set.insert(entry.toString());
            }
        }
        return set;
    }

    void onHello(Connection* connection, const QJsonObject& message)
    {
        const int newest = WholeNumber(message.value(QLatin1String("v")), 0);
        const int oldest = WholeNumber(message.value(QLatin1String("min")), newest);
        const QString channel = message.value(QLatin1String("channel")).toString();
        if (newest < kProtocolVersion || oldest > kProtocolVersion)
        {
            problem = newest < kProtocolVersion ? LinkState::UpdateOtherApp : LinkState::UpdateThisApp;
            leave(connection, hello()); // so both sides know which app is too old
            updateState();
            return;
        }
        const bool isTransfer = channel == QLatin1String("transfer");
        if ((!isTransfer && channel != QLatin1String("control")) || (isTransfer && !control))
        {
            drop(connection);
            return;
        }
        if (Connection* old = isTransfer ? transfer : control)
        {
            drop(old);
        }
        write(connection, hello());
        connection->stage = Stage::Open;
        connection->channel = isTransfer ? Channel::Transfer : Channel::Control;
        connection->socket->setReadBufferSize(kOpenBuffer);
        if (isTransfer)
        {
            transfer = connection;
            isOpeningTransfer = false;
            emit q->transferOpened();
            return;
        }
        control = connection;
        problem.reset();
        firewallAt = 0;
        OtherApp other;
        other.name = PhoneName(message);
        other.app = PlainName(message.value(QLatin1String("app")).toString());
        other.can = texts(message.value(QLatin1String("can")))
            & texts(hello().value(QLatin1String("can"))); // only what both can do counts
        for (const QString& ext : texts(message.value(QLatin1String("exts"))))
        {
            if (IsSyncExtension(ext))
            {
                other.exts.insert(ext);
            }
        }
        if (Peer peer = store->peer(); peer.name != other.name && !PlainName(message.value(QLatin1String("name")).toString()).isEmpty())
        {
            peer.name = other.name; // the user may have renamed the phone
            if (store->setPeer(peer))
            {
                emit q->peerChanged(store->peer());
            }
        }
        updateState();
        emit q->connected(other);
    }

    void onMessage(Connection* connection, const QJsonObject& message)
    {
        if (now() - connection->countedFrom >= 1000)
        {
            connection->countedFrom = now();
            connection->counted = 0;
        }
        if (++connection->counted > kMaxASecond)
        {
            drop(connection); // the UI can't keep up, and what waits for it would fill the memory
            return;
        }
        const QString type = Type(message);
        if (type == QLatin1String("bye"))
        {
            if (message.value(QLatin1String("why")) == QLatin1String("not_paired"))
            {
                problem = LinkState::NotPairedAnyMore;
                Connection* main = control;
                drop(connection);
                if (main && main != connection)
                {
                    drop(main);
                }
                updateState();
                return;
            }
            drop(connection);
            return;
        }
        if (message.contains(QLatin1String("re")))
        {
            const Waiting request = connection->waiting.take(WholeNumber(message.value(QLatin1String("re")), -1));
            if (request.carrier)
            {
                emit request.carrier->answered(message);
            }
            else if (connection->channel == Channel::Transfer)
            {
                emit q->libraryMessage(connection->channel, message); // file.begin, then an error (rule 44)
            }
            return;
        }
        const bool isRequest = message.contains(QLatin1String("id"));
        QJsonObject request = message;
        if (isRequest)
        {
            request.insert(kFrom, connection->number);
        }
        else
        {
            request.remove(kFrom);
        }
        const auto refuse = [&](const char* code) {
            if (isRequest)
            {
                reply(connection, request, Error(QString::fromLatin1(code)));
            }
        };
        if (type == QLatin1String("ping"))
        {
            if (isRequest)
            {
                reply(connection, request, {{QStringLiteral("t"), QStringLiteral("pong")}, {QStringLiteral("now"), now()}});
            }
            return;
        }
        bool isPlayer = false;
        if (!IsKnownType(type, isPlayer))
        {
            refuse("unknown");
        }
        else if (type.startsWith(QLatin1String("file.")) != (connection->channel == Channel::Transfer))
        {
            refuse("bad");
        }
        else if (isPlayer)
        {
            emit q->playerMessage(request);
        }
        else
        {
            emit q->libraryMessage(connection->channel, request);
        }
    }

    void reply(Connection* connection, const QJsonObject& request, QJsonObject message)
    {
        const QJsonValue id = request.value(QLatin1String("id"));
        message.insert(QStringLiteral("re"), id);
        if (!write(connection, message))
        {
            QJsonObject error = Error(QStringLiteral("bad"));
            error.insert(QStringLiteral("re"), id);
            write(connection, error);
        }
    }

    Connection* openOn(Channel channel) const { return channel == Channel::Control ? control : transfer; }

    void request(Channel channel, QJsonObject message, const CarrierPtr& carrier)
    {
        Connection* connection = openOn(channel);
        const int id = connection ? ++connection->lastId : 0;
        message.insert(QStringLiteral("id"), id);
        if (connection && write(connection, message))
        {
            connection->waiting.insert(id, {carrier, now() + kAnswerTime});
            return;
        }
        // Never before request() has returned.
        const QJsonObject error = Error(connection ? QStringLiteral("bad") : QStringLiteral("lost"));
        QMetaObject::invokeMethod(q, [carrier, error]() { emit carrier->answered(error); }, Qt::QueuedConnection);
    }

    // Showing a code (4.2, 4.3)

    void showCode()
    {
        if (isShowing)
        {
            return;
        }
        begin();
        updateState(!isReady()); // tell it again: the page waiting for the code may be new
        if (!isReady())
        {
            emit q->codeChanged(PairingCode());
            return;
        }
        cancelJoin();
        isShowing = true;
        newCode();
        updateTick();
    }

    void hideCode()
    {
        if (!isShowing)
        {
            return;
        }
        isShowing = false;
        code.reset();
        codeBefore.reset();
        qrText.clear();
        emit q->codeChanged(PairingCode());
        updateTick();
    }

    void newCode()
    {
        codeBefore = code;
        code = std::make_shared<ShownSecrets>();
        code->endsAt = now() + kCodeLife;
        makeQrText();
        tellCode();
    }

    void makeQrText()
    {
        nextAddressLook = now() + 3000;
        QrCode qr;
        qr.name = store->deviceName();
        qr.kind = QStringLiteral("pc");
        qr.fingerprint = ownFingerprint;
        qr.secret = code->qr;
        for (const QHostAddress& address : ShownAddresses())
        {
            qr.addresses.append({address, port()});
        }
        qrText = qr.addresses.isEmpty() ? QString() : QrText(qr); // without a network there is nothing to scan
    }

    void tellCode()
    {
        if (!code->used)
        {
            emit q->codeChanged({ShownCode(code->typed), qrText, std::max<qint64>(code->endsAt - now(), 0)});
        }
    }

    void startShowing(Connection* connection, const QJsonObject& message)
    {
        const QString how = message.value(QLatin1String("how")).toString();
        connection->nonceJoin = HexBytes(message.value(QLatin1String("nonce")), 16);
        if (WholeNumber(message.value(QLatin1String("v")), 0) < 1 || connection->nonceJoin.isEmpty() || !message.value(QLatin1String("name")).isString()
            || message.value(QLatin1String("kind")) != QLatin1String("phone") || (how != QLatin1String("qr") && how != QLatin1String("code")))
        {
            leave(connection, Error(QStringLiteral("bad")));
            return;
        }
        connection->stage = Stage::Showing;
        connection->how = how;
        connection->name = PhoneName(message);
        connection->code = code;
        connection->codeBefore = codeBefore;
        connection->nonceShow = MakeNonce();
        write(connection, {{QStringLiteral("t"), QStringLiteral("pair.nonce")}, {QStringLiteral("v"), kProtocolVersion},
                           {QStringLiteral("name"), store->deviceName()}, {QStringLiteral("kind"), QStringLiteral("pc")},
                           {QStringLiteral("nonce"), QString::fromLatin1(connection->nonceShow.toHex())}});
        prove(connection, code->of(how), ownFingerprint, connection->fingerprint, [this](Connection* connection, const Proofs& proofs) {
            connection->proofs = proofs;
            checkProof(connection);
        });
    }

    // Works out the proofs on another thread.
    void prove(Connection* connection, const QString& secret, const QByteArray& show, const QByteArray& join,
               std::function<void(Connection*, const Proofs&)> then)
    {
        workers.start([this, number = connection->number, secret, show, join, nonceShow = connection->nonceShow,
                       nonceJoin = connection->nonceJoin, isOver = connection->isOver, then = std::move(then)]() {
            if (isOver->load())
            {
                return; // or someone who connects again and again would keep the real phone waiting
            }
            const Proofs proofs = MakeProofs(secret, show, join, nonceShow, nonceJoin);
            QMetaObject::invokeMethod(q, [this, number, proofs, then]() {
                for (Connection* connection : std::as_const(connections))
                {
                    if (connection->number == number && (connection->stage == Stage::Showing || connection->stage == Stage::Joining))
                    {
                        then(connection, proofs);
                        return;
                    }
                }
            }, Qt::QueuedConnection);
        });
    }

    void onShowing(Connection* connection, const QJsonObject& message)
    {
        const QString type = Type(message);
        if (connection->isOkSent)
        {
            drop(connection); // pair.done or anything else: it is over
            return;
        }
        const QByteArray proof = HexBytes(message.value(QLatin1String("proof")), 32);
        if (type == QLatin1String("error"))
        {
            drop(connection);
        }
        else if (type != QLatin1String("pair.proof") || proof.isEmpty() || !connection->proof.isEmpty())
        {
            leave(connection, Error(QStringLiteral("bad")));
        }
        else
        {
            connection->proof = proof;
            checkProof(connection);
        }
    }

    void checkProof(Connection* connection)
    {
        if (connection->proof.isEmpty() || connection->proofs.join.isEmpty())
        {
            return;
        }
        const bool isRight = SameBytes(connection->proof, connection->proofs.join);
        if (isRight || !connection->codeBefore)
        {
            decide(connection, isRight);
            return;
        }
        // Read off the screen just before the code changed, so an old code, not a wrong one (rule 5).
        prove(connection, connection->codeBefore->of(connection->how), ownFingerprint, connection->fingerprint,
              [this](Connection* connection, const Proofs& before) {
                  if (SameBytes(connection->proof, before.join))
                  {
                      leave(connection, Error(QStringLiteral("expired")));
                      return;
                  }
                  decide(connection, false);
              });
    }

    void decide(Connection* connection, bool isRight)
    {
        const SecretsPtr used = connection->code;
        if (!isShowing || used != code || used->used || now() >= used->endsAt)
        {
            leave(connection, Error(QStringLiteral("expired")));
            return;
        }
        if (!isRight)
        {
            if (connection->how == QLatin1String("code") && ++used->wrong >= kMaxWrong)
            {
                newCode();
            }
            leave(connection, Error(QStringLiteral("wrong_code")));
            return;
        }
        used->used = true;
        if (!remember({connection->fingerprint, connection->name, QStringLiteral("phone")}))
        {
            newCode();
            leave(connection, Error(QStringLiteral("bad")));
            return;
        }
        connection->isOkSent = true;
        connection->lastGot = now();
        write(connection, {{QStringLiteral("t"), QStringLiteral("pair.ok")}, {QStringLiteral("proof"), QString::fromLatin1(connection->proofs.show.toHex())},
                           {QStringLiteral("port"), port()}, {QStringLiteral("addresses"), AddressArray()}});
    }

    // The phone was told, or can't be any more, so the page may say "Paired" (rule 4).
    void endPairing(Connection* connection)
    {
        if (connection->code == code)
        {
            hideCode();
        }
        pairedNow();
    }

    // Saves the new pairing and drops the old one.
    bool remember(const Peer& peer)
    {
        const Peer old = store->peer();
        if (!store->setPeer(peer))
        {
            return false;
        }
        problem.reset();
        if (control)
        {
            if (SameBytes(old.fingerprint, peer.fingerprint))
            {
                drop(control); // the same phone comes back in a moment
            }
            else
            {
                leave(control, Bye());
            }
        }
        emit q->peerChanged(store->peer());
        updateState();
        return true;
    }

    void pairedNow()
    {
        if (!control)
        {
            firewallAt = now() + kFirewallTime;
        }
        updateTick();
        emit q->paired(store->peer());
    }

    // Joining the phone's code (4.4)

    // False if this PC can't; the failure is already reported.
    bool startJoin(const QString& how, const QString& secret)
    {
        cancelJoin();
        hideCode();
        begin();
        updateState(!isReady());
        if (!isReady())
        {
            emit q->pairingFailed(QStringLiteral("bad"));
            return false;
        }
        joinRun = ++lastJoinRun;
        joinHow = how;
        joinSecret = secret;
        updateTick();
        return true;
    }

    void cancelJoin()
    {
        joinRun = 0;
        joinHow.clear();
        joinSecret.clear();
        joinFingerprint.clear();
        joinDevice.clear();
        joinFailure.clear();
        joinNext.clear();
        finder.reset();
        dropJoining(nullptr);
    }

    void dropJoining(const Connection* but)
    {
        const QVector<Connection*> all = connections;
        for (Connection* connection : all)
        {
            if (!connection->isIncoming && connection != but && connection->stage != Stage::Leaving)
            {
                drop(connection);
            }
        }
    }

    void joinFailed(const QString& why)
    {
        cancelJoin();
        updateTick();
        emit q->pairingFailed(why);
    }

    void connectTo(const QHostAddress& address, quint16 toPort)
    {
        Connection* connection = add(false);
        connection->address = address;
        connection->port = toPort;
        QObject::connect(connection->socket, &QSslSocket::connected, connection, [connection]() {
            connection->socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        });
        connection->socket->connectToHostEncrypted(address.toString(), toPort);
    }

    void joinQr(const QString& text)
    {
        bool isOurs = false;
        const std::optional<QrCode> qr = ReadQrText(text.trimmed(), &isOurs);
        if (!qr)
        {
            joinFailed(QStringLiteral("not_dusktune"));
            return;
        }
        if (qr->version > kProtocolVersion)
        {
            joinFailed(QStringLiteral("update"));
            return;
        }
        if (qr->kind != QLatin1String("phone"))
        {
            joinFailed(QStringLiteral("not_found")); // a PC's code: two PCs can't pair
            return;
        }
        if (!startJoin(QStringLiteral("qr"), qr->secret))
        {
            return;
        }
        joinFingerprint = qr->fingerprint;
        isAddingTries = true; // one that fails at once isn't the end
        for (const auto& [address, toPort] : qr->addresses)
        {
            connectTo(address, toPort);
        }
        isAddingTries = false;
        joinLost(QStringLiteral("not_found"));
    }

    void joinCode(const QString& typed, const QString& device)
    {
        const std::optional<QString> clean = CleanCode(typed);
        if (!clean)
        {
            joinFailed(QStringLiteral("wrong_code"));
            return;
        }
        if (!startJoin(QStringLiteral("code"), *clean))
        {
            return;
        }
        joinDevice = device;
        const bool isChosen = !device.isEmpty() && now() - foundAt < kFoundLife
            && std::any_of(found.begin(), found.end(), [&](const FoundPhone& phone) { return phone.name == device; });
        if (isChosen)
        {
            useFound();
            return;
        }
        find();
    }

    void find()
    {
        found.clear();
        isAnswerWaited = false;
        finder = std::make_unique<QUdpSocket>();
        finder->setProxy(QNetworkProxy::NoProxy);
        QObject::connect(finder.get(), &QUdpSocket::readyRead, q, [this]() { readAnswers(); });
        if (!finder->bind(ListenAddress(), 0))
        {
            joinFailed(QStringLiteral("not_found"));
            return;
        }
        const int run = joinRun;
        for (const int at : {0, 1000, 3000})
        {
            QTimer::singleShot(at, q, [this, run]() {
                if (run == joinRun && finder)
                {
                    ask();
                }
            });
        }
        QTimer::singleShot(int(kFindTime), q, [this, run]() { endFind(run); });
    }

    void ask()
    {
        QVector<QHostAddress> targets;
        for (const OwnAddress& own : OwnAddresses())
        {
            if (!own.broadcast.isNull())
            {
                targets.append(own.broadcast);
            }
        }
        targets.append(QHostAddress(QHostAddress::Broadcast));
        for (const QHostAddress& target : std::as_const(targets))
        {
            finder->writeDatagram(QByteArrayLiteral("{\"af\":\"find\",\"v\":1}"), target, kFindPort);
        }
    }

    void readAnswers()
    {
        while (finder && finder->hasPendingDatagrams())
        {
            const QNetworkDatagram packet = finder->receiveDatagram(kMaxPacket + 1);
            if (!packet.isValid() || packet.data().size() > kMaxPacket || !IsPrivateAddress(packet.senderAddress()))
            {
                continue;
            }
            const QJsonObject answer = QJsonDocument::fromJson(packet.data()).object();
            FoundPhone phone;
            phone.address = QHostAddress(packet.senderAddress().toIPv4Address());
            const int toPort = WholeNumber(answer.value(QLatin1String("port")), 0);
            phone.port = quint16(toPort);
            phone.name = PhoneName(answer);
            if (answer.value(QLatin1String("af")) != QLatin1String("here") || answer.value(QLatin1String("v")) != QJsonValue(1)
                || answer.value(QLatin1String("kind")) != QLatin1String("phone") || answer.value(QLatin1String("pairing")) != QJsonValue(true)
                || toPort < 1 || toPort > 65535)
            {
                continue;
            }
            const auto same = std::find_if(found.begin(), found.end(), [&](const FoundPhone& other) { return other.address == phone.address; });
            if (same != found.end())
            {
                *same = phone;
            }
            else if (found.size() < kMaxAnswers)
            {
                found.append(phone);
            }
            if (!isAnswerWaited)
            {
                isAnswerWaited = true; // more may come
                QTimer::singleShot(int(kMoreAnswersTime), q, [this, run = joinRun]() { endFind(run); });
            }
        }
    }

    void endFind(int run)
    {
        if (run == joinRun && finder)
        {
            finder.reset();
            foundAt = now();
            useFound();
        }
    }

    void useFound()
    {
        QStringList names;
        for (const FoundPhone& phone : std::as_const(found))
        {
            if (joinDevice.isEmpty() && !names.contains(phone.name))
            {
                names.append(phone.name);
            }
        }
        if (names.size() > 1)
        {
            cancelJoin();
            updateTick();
            emit q->devicesFound(names);
            return;
        }
        // Every phone with that name, as a false answer can carry any name (rule 16).
        const QString name = joinDevice.isEmpty() ? names.value(0) : joinDevice;
        for (const FoundPhone& phone : std::as_const(found))
        {
            if (phone.name == name)
            {
                joinNext.append(phone);
            }
        }
        joinLost(QStringLiteral("not_found"));
    }

    // After a failed try, or before the first: makes the next one, or gives up.
    void joinLost(const QString& why)
    {
        if (!joinRun || isAddingTries)
        {
            return;
        }
        if (joinFailure.isEmpty() || joinFailure == QLatin1String("not_found") || why == QLatin1String("wrong_code"))
        {
            joinFailure = why;
        }
        for (const Connection* connection : std::as_const(connections))
        {
            if (!connection->isIncoming && (connection->stage == Stage::Connecting || connection->stage == Stage::Joining))
            {
                return; // another address may still answer
            }
        }
        if (joinNext.isEmpty())
        {
            joinFailed(QString(joinFailure));
            return;
        }
        const FoundPhone next = joinNext.takeFirst();
        connectTo(next.address, next.port);
    }

    void startJoining(Connection* connection)
    {
        connection->stage = Stage::Joining; // first, so that dropJoining() spares this one
        dropJoining(connection);
        connection->lastGot = now();
        connection->pairingUntil = now() + kPairingTime;
        connection->secret = joinSecret;
        connection->nonceJoin = MakeNonce();
        write(connection, {{QStringLiteral("t"), QStringLiteral("pair.start")}, {QStringLiteral("v"), kProtocolVersion},
                           {QStringLiteral("name"), store->deviceName()}, {QStringLiteral("kind"), QStringLiteral("pc")},
                           {QStringLiteral("nonce"), QString::fromLatin1(connection->nonceJoin.toHex())}, {QStringLiteral("how"), joinHow},
                           {QStringLiteral("port"), port()}, {QStringLiteral("addresses"), AddressArray()}});
        read(connection);
    }

    void refuseJoin(Connection* connection, const QString& why)
    {
        connection->stage = Stage::Leaving; // so drop() doesn't report a reason of its own
        drop(connection);
        joinLost(why);
    }

    void onJoining(Connection* connection, const QJsonObject& message)
    {
        const QString type = Type(message);
        if (type == QLatin1String("bye"))
        {
            refuseJoin(connection, QStringLiteral("expired")); // no code on screen any more (rule 10)
        }
        else if (type == QLatin1String("error"))
        {
            static const QSet<QString> known = {QStringLiteral("wrong_code"), QStringLiteral("expired"), QStringLiteral("unknown"), QStringLiteral("denied")};
            const QString code = message.value(QLatin1String("code")).toString();
            refuseJoin(connection, known.contains(code) ? code : QStringLiteral("bad"));
        }
        else if (type == QLatin1String("pair.nonce") && connection->nonceShow.isEmpty())
        {
            const QByteArray nonce = HexBytes(message.value(QLatin1String("nonce")), 16);
            if (WholeNumber(message.value(QLatin1String("v")), 0) != kProtocolVersion)
            {
                refuseJoin(connection, QStringLiteral("update"));
                return;
            }
            if (nonce.isEmpty() || message.value(QLatin1String("kind")) != QLatin1String("phone"))
            {
                refuseJoin(connection, QStringLiteral("bad"));
                return;
            }
            connection->nonceShow = nonce;
            connection->name = PhoneName(message);
            prove(connection, connection->secret, connection->fingerprint, ownFingerprint, [this](Connection* connection, const Proofs& proofs) {
                connection->proofs = proofs;
                connection->isProofSent = true;
                write(connection, {{QStringLiteral("t"), QStringLiteral("pair.proof")}, {QStringLiteral("proof"), QString::fromLatin1(proofs.join.toHex())}});
            });
        }
        else if (type == QLatin1String("pair.ok") && connection->isProofSent)
        {
            if (!SameBytes(HexBytes(message.value(QLatin1String("proof")), 32), connection->proofs.show))
            {
                refuseJoin(connection, QStringLiteral("wrong_code"));
                return;
            }
            // Its port and addresses mean nothing: the phone no longer listens (rule 13).
            if (!remember({connection->fingerprint, connection->name, QStringLiteral("phone")}))
            {
                refuseJoin(connection, QStringLiteral("bad"));
                return;
            }
            leave(connection, {{QStringLiteral("t"), QStringLiteral("pair.done")}});
            cancelJoin();
            pairedNow();
        }
        else
        {
            refuseJoin(connection, QStringLiteral("bad"));
        }
    }
};

SyncLink::SyncLink(std::shared_ptr<SyncStore> store, QObject* parent) : QObject(parent), d(std::make_unique<Private>(this))
{
    d->store = std::move(store);
    d->clock.start();
    d->tick = new QTimer(this); // moves to the link's thread with this object
    connect(d->tick, &QTimer::timeout, this, [this]() { d->onTick(); });
}

SyncLink::~SyncLink()
{
    d->workers.clear();
    d->workers.waitForDone();
    blockSignals(true);
    d->end();
}

void SyncLink::start()
{
    QMetaObject::invokeMethod(this, [this]() {
        d->begin();
        emit peerChanged(d->store->peer());
        d->updateState(true);
    });
}

void SyncLink::stop()
{
    QMetaObject::invokeMethod(this, [this]() {
        d->end();
        d->updateState();
    });
}

void SyncLink::showCode()
{
    QMetaObject::invokeMethod(this, [this]() { d->showCode(); });
}

void SyncLink::hideCode()
{
    QMetaObject::invokeMethod(this, [this]() { d->hideCode(); });
}

void SyncLink::joinQr(const QString& text)
{
    QMetaObject::invokeMethod(this, [this, text]() { d->joinQr(text); });
}

void SyncLink::joinCode(const QString& typed, const QString& device)
{
    QMetaObject::invokeMethod(this, [this, typed, device]() { d->joinCode(typed, device); });
}

void SyncLink::cancelJoin()
{
    QMetaObject::invokeMethod(this, [this]() {
        d->cancelJoin();
        d->updateTick();
    });
}

void SyncLink::forgetPeer()
{
    QMetaObject::invokeMethod(this, [this]() {
        d->store->forgetPeer();
        d->problem.reset();
        d->firewallAt = 0;
        if (d->control)
        {
            d->leave(d->control, Bye());
        }
        emit peerChanged(Peer());
        d->updateState();
    });
}

void SyncLink::tryAgain()
{
    QMetaObject::invokeMethod(this, [this]() {
        d->problem.reset();
        d->begin();
        d->updateState();
    });
}

void SyncLink::send(Channel channel, const QJsonObject& message)
{
    QMetaObject::invokeMethod(this, [this, channel, message]() {
        if (Connection* connection = d->openOn(channel))
        {
            d->write(connection, message);
        }
    });
}

void SyncLink::request(Channel channel, const QJsonObject& message, QObject* context, Reply reply)
{
    const CarrierPtr carrier(new ReplyCarrier, [](ReplyCarrier* old) { old->deleteLater(); });
    connect(carrier.get(), &ReplyCarrier::answered, context ? context : carrier.get(), std::move(reply));
    carrier->moveToThread(thread());
    QMetaObject::invokeMethod(this, [this, channel, message, carrier]() { d->request(channel, message, carrier); });
}

void SyncLink::answer(Channel channel, const QJsonObject& request, const QJsonObject& reply)
{
    if (!request.contains(QLatin1String("id")))
    {
        return;
    }
    QMetaObject::invokeMethod(this, [this, channel, request, reply]() {
        Connection* connection = d->openOn(channel);
        // Not on a later connection, where the number may belong to another request.
        if (connection && request.value(kFrom).toInt() == connection->number)
        {
            d->reply(connection, request, reply);
        }
    });
}

void SyncLink::answerOk(Channel channel, const QJsonObject& request)
{
    answer(channel, request, {{QStringLiteral("t"), QStringLiteral("ok")}});
}

void SyncLink::answerError(Channel channel, const QJsonObject& request, const QString& code)
{
    answer(channel, request, Error(code));
}

qint64 SyncLink::clockMs() const
{
    return d->now();
}

void SyncLink::sendFilePiece(quint32 number, const QByteArray& data)
{
    if (d->transfer && data.size() <= qsizetype(kMaxFilePiece))
    {
        d->writeFrame(d->transfer, FileFrame(number, data));
    }
}

qint64 SyncLink::waitingBytes() const
{
    return d->transfer ? Private::waitingBytes(d->transfer) : 0;
}

bool SyncLink::isTransferOpen() const
{
    return d->transfer != nullptr;
}

void SyncLink::openTransfer()
{
    if (d->isOpeningTransfer)
    {
        return;
    }
    if (d->transfer)
    {
        QMetaObject::invokeMethod(this, &SyncLink::transferOpened, Qt::QueuedConnection);
        return;
    }
    d->isOpeningTransfer = true;
    request(Channel::Control, {{QStringLiteral("t"), QStringLiteral("transfer.open")}}, this, [this](const QJsonObject& reply) {
        if (d->transfer || !d->isOpeningTransfer)
        {
            return;
        }
        if (Type(reply) == QLatin1String("error"))
        {
            d->isOpeningTransfer = false;
            emit transferClosed();
            return;
        }
        // It said yes, and now has as long again to do it.
        QTimer::singleShot(int(kAnswerTime), this, [this, control = d->control]() {
            if (d->isOpeningTransfer && d->control == control)
            {
                d->isOpeningTransfer = false;
                emit transferClosed();
            }
        });
    });
}

}

#include "sync_link.moc"
