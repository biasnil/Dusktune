#pragma once

#include "dusktune/title_cleaner.hpp"

#include <memory>

class QFile;

namespace dusktune {

// data/artists.names, beside the app: hashes of MusicBrainz's artist names and of who made which release.
// scripts/artist_table.py builds it and describes the layout; key() must stay the same as there.
class ArtistTable : public ArtistNames
{
public:
    static const ArtistTable* bundled(); // null when it's missing or damaged: names are then told apart without it
    static std::unique_ptr<ArtistTable> open(const QString& path);
    ~ArtistTable() override;

    int known(const QString& name) const override;
    int titled(const QString& name) const override;
    bool made(const QString& artist, const QString& title) const override;

    static QString key(const QString& name); // no case, accents, spacing or punctuation, no "The"

private:
    // One set of hashes: the first `bits` bits choose a bucket, which holds the next 16, sorted.
    struct Part
    {
        const uchar* starts = nullptr;
        const uchar* rest = nullptr;
        const uchar* values = nullptr;
        qint64 count = 0;
        int bits = 0;

        qint64 find(quint64 hash) const; // or -1
    };

    ArtistTable();
    bool read(const uchar* data, qint64 size);
    int value(const QString& name) const;

    std::unique_ptr<QFile> m_file;
    Part m_names;
    Part m_pairs;
};

}
