#pragma once

#include <QByteArray>
#include <QSize>
#include <QString>

// Covers sent between the devices (9.1, rule 59). Any thread.
namespace dusktune::sync {

// `image` as a JPEG of at most 512 px and 307,200 bytes; empty if it can't be read.
QByteArray CoverToSend(const QByteArray& image);

// The JPEG in an "art" answer; empty unless it's a JPEG of at most 1024 px, by its header.
QByteArray ReadSentCover(const QString& base64);

QSize JpegSize(const QByteArray& data); // from the header, without decoding it

}
