#pragma once

#include <QByteArray>
#include <QHostAddress>
#include <QJsonObject>
#include <QPair>
#include <QVector>

#include <optional>

#include "dusktune/sync/sync_types.hpp"

// The exact, stateless parts of the protocol: frames, codes, proofs, QR text, names.
namespace dusktune::sync {

// Frames (5.2)
inline constexpr quint32 kMaxJson = 1024 * 1024;
inline constexpr quint32 kMaxFilePiece = 256 * 1024;
QByteArray JsonFrame(const QJsonObject& message);
QByteArray FileFrame(quint32 number, const QByteArray& data);

// Codes and proofs (4.2, 4.3)
QString MakeTypedCode();             // 8 characters, system random
QString MakeQrSecret();              // 22 characters
QByteArray MakeNonce();              // 16 bytes
QString ShownCode(const QString& code); // "K7QF-2M9X"
std::optional<QString> CleanCode(const QString& typed);
struct Proofs
{
    QByteArray join;
    QByteArray show;
};
// Takes about 0.6 s: on a worker thread.
Proofs MakeProofs(const QString& secret, const QByteArray& fpShow, const QByteArray& fpJoin,
                  const QByteArray& nonceShow, const QByteArray& nonceJoin);
bool SameBytes(const QByteArray& a, const QByteArray& b); // constant time

struct QrCode
{
    int version = 0;
    QString name;
    QString kind;
    QVector<QPair<QHostAddress, quint16>> addresses; // private IPv4 only
    QByteArray fingerprint;
    QString secret;
};
QString QrText(const QrCode& code);
std::optional<QrCode> ReadQrText(const QString& text, bool* isDusktune = nullptr); // version may be one we don't know

// Checks (11)
bool IsPrivateAddress(const QHostAddress& address); // reads ::ffff:a.b.c.d as IPv4
QString PlainName(const QString& text, int maxLength = 40); // no control characters, cut without halving a character
QString SafeFileName(const QString& name); // (7.3) without the ending
bool IsSyncExtension(const QString& ext);  // one of the seven, lower case

}
