#include "dusktune/sync/sync_wire.hpp"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <QtEndian>

#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace dusktune::sync {

namespace {

constexpr int kRounds = 600000;
const QLatin1String kCodeLetters("0123456789ABCDEFGHJKMNPQRSTVWXYZ"); // no I, L, O, U
const QLatin1String kQrPrefix("AFSYNC:");
constexpr int kMaxQrText = 1000;
constexpr int kMaxQrAddresses = 4;

QByteArray Frame(char type, const QByteArray& start, const QByteArray& payload)
{
    QByteArray frame(5, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(1 + start.size() + payload.size()), frame.data());
    frame[4] = type;
    frame.reserve(5 + start.size() + payload.size());
    frame += start;
    frame += payload;
    return frame;
}

QByteArray RandomBytes(int count)
{
    QByteArray bytes(count, Qt::Uninitialized);
    for (char& byte : bytes)
    {
        byte = char(QRandomGenerator::system()->bounded(256));
    }
    return bytes;
}

// QHostAddress would also take "10.1" and "0x0a.0.0.1".
std::optional<QHostAddress> ReadIpv4(const QString& text)
{
    const QStringList parts = text.split(u'.');
    if (parts.size() != 4)
    {
        return std::nullopt;
    }
    quint32 value = 0;
    for (const QString& part : parts)
    {
        const bool digits = std::all_of(part.begin(), part.end(), [](QChar c) { return c >= u'0' && c <= u'9'; });
        if (part.isEmpty() || part.size() > 3 || !digits || part.toInt() > 255)
        {
            return std::nullopt;
        }
        value = value << 8 | quint32(part.toInt());
    }
    return QHostAddress(value);
}

std::optional<QString> PercentDecoded(const QString& text)
{
    QByteArray encoded = text.toUtf8();
    encoded.replace('+', ' ');
    for (qsizetype i = 0; i < encoded.size(); ++i)
    {
        if (encoded[i] != '%')
        {
            continue;
        }
        if (i + 2 >= encoded.size() || !std::isxdigit(uchar(encoded[i + 1])) || !std::isxdigit(uchar(encoded[i + 2])))
        {
            return std::nullopt;
        }
        i += 2;
    }
    return QString::fromUtf8(QByteArray::fromPercentEncoding(encoded));
}

// Calls add(code point) for each whole character and skips lone surrogates.
template <typename Add>
void ForEachCharacter(const QString& text, Add add)
{
    for (qsizetype i = 0; i < text.size(); ++i)
    {
        const QChar c = text[i];
        if (!c.isSurrogate())
        {
            add(char32_t(c.unicode()));
        }
        else if (c.isHighSurrogate() && i + 1 < text.size() && text[i + 1].isLowSurrogate())
        {
            add(QChar::surrogateToUcs4(c, text[++i]));
        }
    }
}

// Control characters, line separators and invisible ones that can turn text around.
// The two joiners stay: Persian, Indic scripts and emoji need them.
bool IsUnseen(char32_t c)
{
    switch (QChar::category(c))
    {
    case QChar::Other_Control:
    case QChar::Separator_Line:
    case QChar::Separator_Paragraph:
        return true;
    case QChar::Other_Format:
        return c != 0x200C && c != 0x200D;
    default:
        return false;
    }
}

bool IsReservedOnWindows(const QString& name)
{
    const QString start = name.section(u'.', 0, 0).trimmed().toUpper();
    if (start == QLatin1String("CON") || start == QLatin1String("PRN") || start == QLatin1String("AUX") || start == QLatin1String("NUL"))
    {
        return true;
    }
    // Windows also counts superscript 1, 2 and 3.
    static const QString numbers = QStringLiteral("123456789\u00b9\u00b2\u00b3");
    return start.size() == 4 && (start.startsWith(QLatin1String("COM")) || start.startsWith(QLatin1String("LPT")))
        && numbers.contains(start[3]);
}

QString CutFileName(const QString& name)
{
    QString cut;
    int bytes = 0;
    bool full = false;
    ForEachCharacter(name, [&](char32_t c) {
        const int size = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        const int units = QChar::requiresSurrogates(c) ? 2 : 1;
        full = full || cut.size() + units > 120 || bytes + size > 200;
        if (!full)
        {
            cut += QString::fromUcs4(&c, 1);
            bytes += size;
        }
    });
    while (cut.endsWith(u' ') || cut.endsWith(u'.') || cut.endsWith(QChar(0xA0)))
    {
        cut.chop(1);
    }
    return cut;
}

}

QByteArray JsonFrame(const QJsonObject& message)
{
    return Frame(1, QByteArray(), QJsonDocument(message).toJson(QJsonDocument::Compact));
}

QByteArray FileFrame(quint32 number, const QByteArray& data)
{
    QByteArray start(4, Qt::Uninitialized);
    qToBigEndian<quint32>(number, start.data());
    return Frame(2, start, data);
}

QString MakeTypedCode()
{
    QString code;
    for (int i = 0; i < 8; ++i)
    {
        code += kCodeLetters[int(QRandomGenerator::system()->bounded(int(kCodeLetters.size())))];
    }
    return code;
}

QString MakeQrSecret()
{
    return QString::fromLatin1(RandomBytes(16).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QByteArray MakeNonce()
{
    return RandomBytes(16);
}

QString ShownCode(const QString& code)
{
    return code.left(4) + u'-' + code.mid(4);
}

std::optional<QString> CleanCode(const QString& typed)
{
    QString code;
    for (QChar c : typed)
    {
        if (c == u' ' || c == u'-')
        {
            continue;
        }
        if (c >= u'a' && c <= u'z')
        {
            c = QChar(c.unicode() - 32);
        }
        c = c == u'O' ? QChar(u'0') : c == u'I' || c == u'L' ? QChar(u'1') : c;
        if (!kCodeLetters.contains(c) || code.size() == 8)
        {
            return std::nullopt;
        }
        code += c;
    }
    return code.size() == 8 ? std::optional(code) : std::nullopt;
}

Proofs MakeProofs(const QString& secret, const QByteArray& fpShow, const QByteArray& fpJoin,
                  const QByteArray& nonceShow, const QByteArray& nonceJoin)
{
    const QByteArray transcript = QCryptographicHash::hash(
        QByteArrayLiteral("audioforge-pair-v1") + fpShow + fpJoin + nonceShow + nonceJoin, QCryptographicHash::Sha256);
    QByteArray password = secret.toLatin1();
    const QByteArray salt = nonceShow + nonceJoin;
    QByteArray key(32, '\0');
    const int made = PKCS5_PBKDF2_HMAC(password.constData(), int(password.size()), reinterpret_cast<const unsigned char*>(salt.constData()),
                                       int(salt.size()), kRounds, EVP_sha256(), int(key.size()), reinterpret_cast<unsigned char*>(key.data()));
    Proofs proofs;
    if (made == 1)
    {
        const auto proof = [&](const char* label) {
            return QMessageAuthenticationCode::hash(label + transcript, key, QCryptographicHash::Sha256);
        };
        proofs.join = proof("join");
        proofs.show = proof("show");
    }
    OPENSSL_cleanse(password.data(), size_t(password.size()));
    OPENSSL_cleanse(key.data(), size_t(key.size()));
    return proofs;
}

bool SameBytes(const QByteArray& a, const QByteArray& b)
{
    // Two missing values are never the same.
    return !a.isEmpty() && a.size() == b.size() && CRYPTO_memcmp(a.constData(), b.constData(), size_t(a.size())) == 0;
}

QString QrText(const QrCode& code)
{
    QStringList addresses;
    for (const auto& [address, port] : code.addresses)
    {
        if (IsPrivateAddress(address) && addresses.size() < kMaxQrAddresses)
        {
            addresses += QHostAddress(address.toIPv4Address()).toString() + u':' + QString::number(port);
        }
    }
    const auto encoded = [](const QString& text) { return QString::fromLatin1(QUrl::toPercentEncoding(text)); };
    return kQrPrefix + QStringLiteral("1?n=") + encoded(code.name) + QStringLiteral("&k=") + encoded(code.kind)
        + QStringLiteral("&a=") + addresses.join(u',') + QStringLiteral("&f=")
        + QString::fromLatin1(code.fingerprint.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals))
        + QStringLiteral("&s=") + code.secret;
}

std::optional<QrCode> ReadQrText(const QString& text, bool* isDusktune)
{
    const bool ours = text.startsWith(kQrPrefix);
    if (isDusktune)
    {
        *isDusktune = ours;
    }
    if (!ours || text.size() > kMaxQrText)
    {
        return std::nullopt;
    }
    const qsizetype question = text.indexOf(u'?');
    const QString version = text.mid(kQrPrefix.size(), question < 0 ? -1 : question - kQrPrefix.size());
    const bool digits = std::all_of(version.begin(), version.end(), [](QChar c) { return c >= u'0' && c <= u'9'; });
    bool isNumber = false;
    QrCode code;
    code.version = version.toInt(&isNumber);
    if (!digits || !isNumber || code.version < 1)
    {
        return std::nullopt;
    }
    if (code.version > kProtocolVersion)
    {
        return code; // the other fields may mean something else
    }
    if (question < 0)
    {
        return std::nullopt;
    }

    QHash<QString, QString> fields;
    for (const QString& field : text.mid(question + 1).split(u'&'))
    {
        const qsizetype equals = field.indexOf(u'=');
        const auto value = PercentDecoded(equals < 0 ? QString() : field.mid(equals + 1));
        if (!value)
        {
            return std::nullopt;
        }
        fields.insert(field.left(equals), *value);
    }

    code.name = PlainName(fields.value(QStringLiteral("n")));
    code.kind = fields.value(QStringLiteral("k"));
    for (const QString& part : fields.value(QStringLiteral("a")).split(u','))
    {
        const qsizetype colon = part.lastIndexOf(u':');
        const auto address = ReadIpv4(part.left(colon));
        bool isPort = false;
        const quint16 port = part.mid(colon + 1).toUShort(&isPort);
        if (colon > 0 && address && isPort && port > 0 && IsPrivateAddress(*address) && code.addresses.size() < kMaxQrAddresses)
        {
            code.addresses.append({*address, port});
        }
    }
    const auto fingerprint = QByteArray::fromBase64Encoding(fields.value(QStringLiteral("f")).toUtf8(),
        QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals | QByteArray::AbortOnBase64DecodingErrors);
    code.secret = fields.value(QStringLiteral("s"));
    const bool goodSecret = code.secret.size() == 22 && std::all_of(code.secret.begin(), code.secret.end(), [](QChar c) {
        return c.unicode() < 128 && (c.isLetterOrNumber() || c == u'-' || c == u'_');
    });
    if (fingerprint.decodingStatus != QByteArray::Base64DecodingStatus::Ok || fingerprint.decoded.size() != 32 || !goodSecret
        || code.addresses.isEmpty() || (code.kind != QLatin1String("pc") && code.kind != QLatin1String("phone")))
    {
        return std::nullopt;
    }
    code.fingerprint = fingerprint.decoded;
    return code;
}

bool IsPrivateAddress(const QHostAddress& address)
{
    quint32 ip = 0;
    if (address.protocol() == QAbstractSocket::IPv4Protocol)
    {
        ip = address.toIPv4Address();
    }
    else if (address.protocol() == QAbstractSocket::IPv6Protocol)
    {
        const Q_IPV6ADDR bytes = address.toIPv6Address();
        static constexpr quint8 mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        if (std::memcmp(bytes.c, mapped, sizeof(mapped)) != 0)
        {
            return false;
        }
        ip = qFromBigEndian<quint32>(bytes.c + 12);
    }
    else
    {
        return false;
    }
    return ip >> 24 == 10 || ip >> 20 == (172 << 4 | 1) || ip >> 16 == (192 << 8 | 168) || ip >> 16 == (169 << 8 | 254);
}

QString PlainName(const QString& text, int maxLength)
{
    QString plain;
    ForEachCharacter(text, [&](char32_t c) {
        if (!IsUnseen(c))
        {
            plain += QString::fromUcs4(&c, 1);
        }
    });
    plain = plain.trimmed();
    if (plain.size() > maxLength)
    {
        const bool halved = maxLength > 0 && plain[maxLength - 1].isHighSurrogate();
        plain = plain.left(halved ? maxLength - 1 : maxLength).trimmed();
    }
    return plain;
}

QString SafeFileName(const QString& name)
{
    static const QString refused = QStringLiteral("\\/:*?\"<>|");
    QString safe;
    ForEachCharacter(name, [&](char32_t c) {
        const bool isEdge = c == U' ' || c == U'.' || c == 0xA0;
        if (!IsUnseen(c) && !(c < 128 && refused.contains(QChar(char16_t(c)))) && !(isEdge && safe.isEmpty()))
        {
            safe += QString::fromUcs4(&c, 1);
        }
    });
    safe = CutFileName(safe);
    if (IsReservedOnWindows(safe))
    {
        safe = CutFileName(u'_' + safe);
    }
    return safe.isEmpty() ? QStringLiteral("Song") : safe;
}

bool IsSyncExtension(const QString& ext)
{
    static const QSet<QString> known = {QStringLiteral("mp3"), QStringLiteral("m4a"), QStringLiteral("aac"), QStringLiteral("flac"),
                                        QStringLiteral("ogg"), QStringLiteral("opus"), QStringLiteral("wav")};
    return known.contains(ext);
}

}
