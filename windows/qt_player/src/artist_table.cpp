#include "dusktune/artist_table.hpp"
#include "dusktune/warnings.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QtEndian>

namespace dusktune {

namespace {

constexpr quint32 kMagic = 0x314E4641; // "AFN1"
constexpr int kMaxBits = 24;

quint64 Hash(const QString& key)
{
    return qFromBigEndian<quint64>(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Md5).constData());
}

}

ArtistTable::ArtistTable() = default;
ArtistTable::~ArtistTable() = default;

const ArtistTable* ArtistTable::bundled()
{
    static const std::unique_ptr<ArtistTable> table = [] {
        const QString path = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("data/artists.names"));
        std::unique_ptr<ArtistTable> opened = open(path);
        if (!opened)
        {
            ErrorReporter::logOnly("Couldn't read " + path);
        }
        return opened;
    }();
    return table.get();
}

std::unique_ptr<ArtistTable> ArtistTable::open(const QString& path)
{
    std::unique_ptr<ArtistTable> table(new ArtistTable);
    table->m_file = std::make_unique<QFile>(path);
    if (!table->m_file->open(QIODevice::ReadOnly))
    {
        return nullptr;
    }
    const qint64 size = table->m_file->size();
    const uchar* data = size > 0 ? table->m_file->map(0, size) : nullptr;
    return data && table->read(data, size) ? std::move(table) : nullptr;
}

bool ArtistTable::read(const uchar* data, qint64 size)
{
    if (size < 4 || qFromLittleEndian<quint32>(data) != kMagic)
    {
        return false;
    }
    qint64 at = 4;
    for (Part* part : {&m_names, &m_pairs})
    {
        if (size - at < 8)
        {
            return false;
        }
        part->count = qFromLittleEndian<qint32>(data + at);
        part->bits = qFromLittleEndian<qint32>(data + at + 4);
        if (part->count < 0 || part->bits < 1 || part->bits > kMaxBits)
        {
            return false;
        }
        const qint64 starts = at + 8;
        const qint64 rest = starts + 4 * ((qint64(1) << part->bits) + 1);
        const qint64 values = rest + 2 * part->count;
        at = values + (part == &m_names ? part->count : 0);
        if (at > size)
        {
            return false;
        }
        part->starts = data + starts;
        part->rest = data + rest;
        part->values = data + values;
    }
    return at == size;
}

qint64 ArtistTable::Part::find(quint64 hash) const
{
    const quint64 bucket = hash >> (64 - bits);
    const quint16 wanted = quint16(hash >> (48 - bits));
    qint64 low = qFromLittleEndian<qint32>(starts + 4 * bucket);
    qint64 high = qint64(qFromLittleEndian<qint32>(starts + 4 * bucket + 4)) - 1;
    if (low < 0 || high >= count)
    {
        return -1; // damaged
    }
    while (low <= high)
    {
        const qint64 middle = (low + high) / 2;
        const quint16 found = qFromLittleEndian<quint16>(rest + 2 * middle);
        if (found == wanted)
        {
            return middle;
        }
        found < wanted ? low = middle + 1 : high = middle - 1;
    }
    return -1;
}

int ArtistTable::value(const QString& name) const
{
    const QString by = key(name);
    const qint64 at = by.isEmpty() ? -1 : m_names.find(Hash(by));
    return at < 0 ? 0 : m_names.values[at];
}

int ArtistTable::known(const QString& name) const
{
    return value(name) & 15;
}

int ArtistTable::titled(const QString& name) const
{
    return value(name) >> 4;
}

bool ArtistTable::made(const QString& artist, const QString& title) const
{
    const QString by = key(artist);
    const QString called = key(title);
    return !by.isEmpty() && !called.isEmpty() && m_pairs.find(Hash(by + '\n' + called)) >= 0;
}

QString ArtistTable::key(const QString& name)
{
    QString text;
    for (const char32_t c : name.normalized(QString::NormalizationForm_KD).toUcs4())
    {
        if (QChar::category(c) != QChar::Mark_NonSpacing)
        {
            text += QChar::fromUcs4(c);
        }
    }
    text = text.toLower().replace(QChar(0x03C2), QChar(0x03C3));
    if (text.startsWith(QLatin1String("the ")))
    {
        text.remove(0, 4);
    }
    QString key;
    for (const char32_t c : text.toUcs4())
    {
        if (QChar::isLetter(c) || QChar::category(c) == QChar::Number_DecimalDigit)
        {
            key += QChar::fromUcs4(c);
        }
    }
    return key;
}

}
