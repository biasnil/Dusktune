#include "dusktune/sync/sync_store.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSysInfo>

#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include <algorithm>

#include "dusktune/app_info.hpp"
#include "dusktune/secret_store.hpp"
#include "dusktune/sync/sync_wire.hpp"

namespace dusktune::sync {

namespace {

constexpr int kCertificateDays = 25 * 365 + 6;
constexpr int kPartDays = 7;
constexpr int kMaxRemembered = 300000; // against a device that never stops sending

using KeyPtr = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using CertificatePtr = std::unique_ptr<X509, decltype(&X509_free)>;
using BioPtr = std::unique_ptr<BIO, decltype(&BIO_free)>;

struct Identity
{
    QByteArray certificate; // DER
    QByteArray key;         // PEM
    QByteArray secret;      // 32 bytes, for the entry ids
    QByteArray fingerprint() const { return QCryptographicHash::hash(certificate, QCryptographicHash::Sha256); }
};

bool Matches(const QByteArray& certificate, const QByteArray& key)
{
    const auto* der = reinterpret_cast<const unsigned char*>(certificate.constData());
    const CertificatePtr x509(d2i_X509(nullptr, &der, long(certificate.size())), X509_free);
    const BioPtr bio(BIO_new_mem_buf(key.constData(), int(key.size())), BIO_free);
    const KeyPtr pkey(bio ? PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr, nullptr) : nullptr, EVP_PKEY_free);
    return x509 && pkey && X509_check_private_key(x509.get(), pkey.get()) == 1;
}

std::optional<Identity> MakeIdentity()
{
    const KeyPtr key(EVP_EC_gen("P-256"), EVP_PKEY_free);
    const CertificatePtr x509(X509_new(), X509_free);
    if (!key || !x509)
    {
        return std::nullopt;
    }
    ASN1_INTEGER_set_uint64(X509_get_serialNumber(x509.get()), QRandomGenerator::system()->generate64() >> 1);
    // A day early, as the other device's clock may be behind.
    const bool dated = X509_time_adj_ex(X509_getm_notBefore(x509.get()), -1, 0, nullptr)
        && X509_time_adj_ex(X509_getm_notAfter(x509.get()), kCertificateDays, 0, nullptr);
    X509_NAME* name = X509_get_subject_name(x509.get());
    if (!dated || X509_set_version(x509.get(), X509_VERSION_3) != 1
        || X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("AudioForge"), -1, -1, 0) != 1
        || X509_set_issuer_name(x509.get(), name) != 1 || X509_set_pubkey(x509.get(), key.get()) != 1
        || X509_sign(x509.get(), key.get(), EVP_sha256()) <= 0)
    {
        return std::nullopt;
    }

    Identity identity;
    const int size = i2d_X509(x509.get(), nullptr);
    if (size <= 0)
    {
        return std::nullopt;
    }
    identity.certificate.resize(size);
    auto* der = reinterpret_cast<unsigned char*>(identity.certificate.data());
    i2d_X509(x509.get(), &der);

    const BioPtr bio(BIO_new(BIO_s_mem()), BIO_free);
    if (!bio || PEM_write_bio_PrivateKey(bio.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) != 1)
    {
        return std::nullopt;
    }
    char* text = nullptr;
    const long length = BIO_get_mem_data(bio.get(), &text);
    identity.key = QByteArray(text, length);
    OPENSSL_cleanse(text, size_t(length));

    identity.secret.resize(32);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32*>(identity.secret.data()), 8);
    return identity;
}

QString Hex(const QByteArray& bytes)
{
    return QString::fromLatin1(bytes.toHex());
}

QByteArray FingerprintFrom(const QJsonValue& value)
{
    const QByteArray bytes = QByteArray::fromHex(value.toString().toLatin1());
    return bytes.size() == 32 ? bytes : QByteArray();
}

enum class Read
{
    Missing,
    Unreachable, // there, but it can't be opened now
    Damaged,
    Good,
};

Read ReadJson(const QString& path, QJsonObject& object)
{
    QFile file(path);
    if (!file.exists())
    {
        return Read::Missing;
    }
    if (!file.open(QIODevice::ReadOnly))
    {
        return Read::Unreachable;
    }
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    object = document.object();
    return document.isObject() ? Read::Good : Read::Damaged;
}

bool WriteBytes(const QString& path, const QByteArray& bytes)
{
    QSaveFile file(path);
    return QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

bool WriteJson(const QString& path, const QJsonObject& object)
{
    return WriteBytes(path, QJsonDocument(object).toJson(QJsonDocument::Compact));
}

// Only characters that go into JSON as they are.
bool IsPlainId(const QString& id)
{
    return !id.isEmpty() && std::all_of(id.begin(), id.end(), [](QChar c) {
        return (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z');
    });
}

QString Protected(const QByteArray& secret)
{
    const QString result = ProtectSecret(QString::fromLatin1(secret));
#ifdef _WIN32
    // ProtectSecret() returns the plain text when protection fails; never save that.
    return result.startsWith(QLatin1String("dpapi:")) ? result : QString();
#else
    return result;
#endif
}

}

struct SyncStore::Data
{
    QDir folder;
    bool on = false;
    bool lists = true;
    bool control = true;

    Read identityRead = Read::Missing;
    std::optional<Identity> identity;
    Peer peer;
    // Of the paired phone. Kept when it's forgotten, in case it comes back.
    QByteArray pairsOf;
    QVector<QPair<QString, QString>> pairs;
    QSet<QPair<QString, QString>> knownPairs;
    QSet<QString> skipped;

    QString path(const char* name) const { return folder.filePath(QString::fromLatin1(name)); }

    void readSettings()
    {
        QJsonObject json;
        ReadJson(path("settings.json"), json);
        on = json.value(QLatin1String("on")).toBool(false);
        lists = json.value(QLatin1String("lists")).toBool(true);
        control = json.value(QLatin1String("control")).toBool(true);
    }

    void writeSettings() const
    {
        WriteJson(path("settings.json"), {{QStringLiteral("on"), on}, {QStringLiteral("lists"), lists}, {QStringLiteral("control"), control}});
    }

    void readIdentity()
    {
        QJsonObject json;
        identity.reset();
        identityRead = ReadJson(path("identity.json"), json);
        if (identityRead != Read::Good)
        {
            return;
        }
        Identity read;
        read.certificate = QByteArray::fromBase64(json.value(QLatin1String("certificate")).toString().toLatin1());
        read.key = UnprotectSecret(json.value(QLatin1String("key")).toString()).toLatin1();
        read.secret = QByteArray::fromHex(UnprotectSecret(json.value(QLatin1String("secret")).toString()).toLatin1());
        if (read.secret.size() != 32 || !Matches(read.certificate, read.key))
        {
            identityRead = Read::Damaged;
            return;
        }
        identity = read;
    }

    bool writeIdentity(const Identity& made) const
    {
        const QString key = Protected(made.key);
        const QString secret = Protected(made.secret.toHex());
        return !key.isEmpty() && !secret.isEmpty()
            && WriteJson(path("identity.json"), {{QStringLiteral("certificate"), QString::fromLatin1(made.certificate.toBase64())},
                                                 {QStringLiteral("key"), key}, {QStringLiteral("secret"), secret}});
    }

    void readPeer()
    {
        peer = Peer();
        QJsonObject json;
        // The phone knows this PC by its certificate, so with another one it isn't paired any more.
        if (!identity || ReadJson(path("paired.json"), json) != Read::Good
            || FingerprintFrom(json.value(QLatin1String("own"))) != identity->fingerprint())
        {
            return;
        }
        peer.fingerprint = FingerprintFrom(json.value(QLatin1String("fingerprint")));
        peer.name = PlainName(json.value(QLatin1String("name")).toString());
        peer.kind = json.value(QLatin1String("kind")).toString();
    }

    void readSongs()
    {
        QJsonObject json;
        ReadJson(path("songs.json"), json);
        pairsOf = FingerprintFrom(json.value(QLatin1String("fingerprint")));
        for (const QJsonValue& value : json.value(QLatin1String("pairs")).toArray())
        {
            const QJsonArray pair = value.toArray();
            addPair({pair.at(0).toString(), pair.at(1).toString()});
        }
        for (const QJsonValue& value : json.value(QLatin1String("skipped")).toArray())
        {
            addSkipped(value.toString());
        }
    }

    bool writeSongs() const
    {
        QByteArray json = QJsonDocument(QJsonObject{
            {QStringLiteral("fingerprint"), Hex(pairsOf)},
            {QStringLiteral("skipped"), QJsonArray::fromStringList(QStringList(skipped.begin(), skipped.end()))},
        }).toJson(QJsonDocument::Compact);
        json.chop(1); // the closing brace
        // By hand: all pairs are saved with each song that arrives, and QJsonArray took 0.1 s for 40,000 of them.
        json.reserve(json.size() + pairs.size() * 72 + 20);
        json += ",\"pairs\":[";
        for (qsizetype i = 0; i < pairs.size(); ++i)
        {
            json += i == 0 ? "[\"" : ",[\"";
            json += pairs.at(i).first.toLatin1();
            json += "\",\"";
            json += pairs.at(i).second.toLatin1();
            json += "\"]";
        }
        json += "]}";
        return WriteBytes(path("songs.json"), json);
    }

    bool addPair(const QPair<QString, QString>& pair)
    {
        if (!IsPlainId(pair.first) || !IsPlainId(pair.second) || pairs.size() >= kMaxRemembered || knownPairs.contains(pair))
        {
            return false;
        }
        knownPairs.insert(pair);
        pairs.append(pair);
        return true;
    }

    bool addSkipped(const QString& id)
    {
        if (id.isEmpty() || skipped.size() >= kMaxRemembered || skipped.contains(id))
        {
            return false;
        }
        skipped.insert(id);
        return true;
    }

    void forgetSongs()
    {
        pairs.clear();
        knownPairs.clear();
        skipped.clear();
    }

    bool knowsSongs() const { return peer.isPaired() && pairsOf == peer.fingerprint; }

    // After a damaged or lost file, starts again with nothing.
    void rememberFromNowOn()
    {
        if (peer.isPaired() && !knowsSongs())
        {
            pairsOf = peer.fingerprint;
            forgetSongs();
        }
    }

    void deleteOldParts() const
    {
        const QDateTime oldest = QDateTime::currentDateTime().addDays(-kPartDays);
        const QFileInfoList parts = QDir(path("parts")).entryInfoList(QDir::Files | QDir::Hidden | QDir::NoSymLinks);
        for (const QFileInfo& part : parts)
        {
            if (part.lastModified() < oldest)
            {
                QFile::remove(part.filePath());
            }
        }
    }
};

SyncStore::SyncStore() : m_data(std::make_shared<Data>())
{
    m_data->folder.setPath(QFileInfo(AppSettings().fileName()).dir().filePath(QStringLiteral("sync")));
    if (!m_data->folder.exists())
    {
        return; // Sync was never opened
    }
    m_data->readSettings();
    m_data->readIdentity();
    m_data->readPeer();
    m_data->readSongs();
    m_data->deleteOldParts();
}

bool SyncStore::isOn() const
{
    const QMutexLocker lock(&m_mutex);
    return m_data->on;
}

void SyncStore::setOn(bool on)
{
    const QMutexLocker lock(&m_mutex);
    m_data->on = on;
    m_data->writeSettings();
}

bool SyncStore::syncLists() const
{
    const QMutexLocker lock(&m_mutex);
    return m_data->lists;
}

void SyncStore::setSyncLists(bool on)
{
    const QMutexLocker lock(&m_mutex);
    m_data->lists = on;
    m_data->writeSettings();
}

bool SyncStore::allowControl() const
{
    const QMutexLocker lock(&m_mutex);
    return m_data->control;
}

void SyncStore::setAllowControl(bool on)
{
    const QMutexLocker lock(&m_mutex);
    m_data->control = on;
    m_data->writeSettings();
}

bool SyncStore::ensureIdentity()
{
    const QMutexLocker lock(&m_mutex);
    if (m_data->identity)
    {
        return true;
    }
    m_data->readIdentity();
    if (m_data->identity)
    {
        m_data->readPeer();
        return true;
    }
    if (m_data->identityRead == Read::Unreachable)
    {
        return false; // another program holds it: a new identity would end the pairing for nothing
    }
    const std::optional<Identity> made = MakeIdentity();
    if (!made)
    {
        return false;
    }
    if (m_data->identityRead == Read::Damaged)
    {
        const QString aside = m_data->path("identity.damaged.json");
        QFile::remove(aside);
        QFile::copy(m_data->path("identity.json"), aside);
    }
    if (!m_data->writeIdentity(*made))
    {
        return false;
    }
    m_data->identityRead = Read::Good;
    m_data->identity = made;
    m_data->readPeer(); // none: it was paired with the old certificate
    return true;
}

QSslCertificate SyncStore::certificate() const
{
    const QMutexLocker lock(&m_mutex);
    return m_data->identity ? QSslCertificate(m_data->identity->certificate, QSsl::Der) : QSslCertificate();
}

QSslKey SyncStore::privateKey() const
{
    const QMutexLocker lock(&m_mutex);
    return m_data->identity ? QSslKey(m_data->identity->key, QSsl::Ec) : QSslKey();
}

QByteArray SyncStore::fingerprint() const
{
    const QMutexLocker lock(&m_mutex);
    return m_data->identity ? m_data->identity->fingerprint() : QByteArray();
}

QString SyncStore::deviceName() const
{
    const QString name = PlainName(QSysInfo::machineHostName());
    return name.isEmpty() ? QStringLiteral("PC") : name;
}

Peer SyncStore::peer() const
{
    const QMutexLocker lock(&m_mutex);
    return m_data->peer;
}

bool SyncStore::setPeer(const Peer& peer)
{
    const QMutexLocker lock(&m_mutex);
    if (!peer.isPaired() || !m_data->identity)
    {
        return false;
    }
    Peer kept = peer;
    kept.name = PlainName(peer.name);
    if (!WriteJson(m_data->path("paired.json"), {{QStringLiteral("fingerprint"), Hex(kept.fingerprint)},
                                                 {QStringLiteral("own"), Hex(m_data->identity->fingerprint())},
                                                 {QStringLiteral("name"), kept.name}, {QStringLiteral("kind"), kept.kind}}))
    {
        return false;
    }
    m_data->peer = kept;
    if (m_data->pairsOf != kept.fingerprint)
    {
        m_data->pairsOf = kept.fingerprint;
        m_data->forgetSongs();
        m_data->writeSongs();
    }
    return true;
}

void SyncStore::forgetPeer()
{
    const QMutexLocker lock(&m_mutex);
    m_data->peer = Peer();
    const QString path = m_data->path("paired.json");
    if (QFile::exists(path) && !QFile::remove(path))
    {
        WriteJson(path, {});
    }
    // The copy CarryOverSettings() made of the pairing.
    QDir(m_data->folder.filePath(QStringLiteral("../before-dusktune/sync"))).removeRecursively();
}

QString SyncStore::entryId(const QString& path) const
{
    const QMutexLocker lock(&m_mutex);
    if (!m_data->identity)
    {
        return QString();
    }
    const QByteArray plain = QDir::cleanPath(QDir::fromNativeSeparators(path)).toUtf8();
    return Hex(QMessageAuthenticationCode::hash(plain, m_data->identity->secret, QCryptographicHash::Sha256).left(16));
}

QVector<QPair<QString, QString>> SyncStore::pairs() const
{
    const QMutexLocker lock(&m_mutex);
    return m_data->knowsSongs() ? m_data->pairs : QVector<QPair<QString, QString>>();
}

void SyncStore::addPairs(const QVector<QPair<QString, QString>>& pairs)
{
    const QMutexLocker lock(&m_mutex);
    m_data->rememberFromNowOn();
    bool changed = false;
    for (const auto& pair : m_data->knowsSongs() ? pairs : QVector<QPair<QString, QString>>())
    {
        changed = m_data->addPair(pair) || changed;
    }
    if (changed)
    {
        m_data->writeSongs();
    }
}

QSet<QString> SyncStore::skipped() const
{
    const QMutexLocker lock(&m_mutex);
    return m_data->knowsSongs() ? m_data->skipped : QSet<QString>();
}

void SyncStore::addSkipped(const QSet<QString>& ids)
{
    const QMutexLocker lock(&m_mutex);
    m_data->rememberFromNowOn();
    bool changed = false;
    for (const QString& id : m_data->knowsSongs() ? ids : QSet<QString>())
    {
        changed = m_data->addSkipped(id) || changed;
    }
    if (changed)
    {
        m_data->writeSongs();
    }
}

QString SyncStore::partsFolder() const
{
    const QMutexLocker lock(&m_mutex);
    const QString parts = m_data->path("parts");
    QDir().mkpath(parts);
    return parts;
}

}
