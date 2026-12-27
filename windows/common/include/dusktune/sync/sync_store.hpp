#pragma once

#include <QMutex>
#include <QPair>
#include <QSet>
#include <QSslCertificate>
#include <QSslKey>

#include <memory>

#include "dusktune/sync/sync_types.hpp"

namespace dusktune::sync {

// What Sync remembers, in the folder "sync" next to Dusktune.ini; the key goes through ProtectSecret.
// Every change is on disk when the call returns. Thread-safe.
class SyncStore
{
public:
    SyncStore();

    bool isOn() const; // the PC listens while the app runs
    void setOn(bool on);
    bool syncLists() const; // "Also sync playlists and loved songs", on by default
    void setSyncLists(bool on);
    bool allowControl() const; // "Allow control from the other device", on by default
    void setAllowControl(bool on);

    // Makes the certificate, key and device secret the first time. False if they couldn't be made or kept safely;
    // then nothing is saved.
    bool ensureIdentity();
    QSslCertificate certificate() const;
    QSslKey privateKey() const;
    QByteArray fingerprint() const;
    QString deviceName() const; // at most 40 characters

    Peer peer() const;
    bool setPeer(const Peer& peer); // replaces the old one, and drops its pairs and "Don't ask again"
    void forgetPeer();

    QString entryId(const QString& path) const; // (6)

    QVector<QPair<QString, QString>> pairs() const; // PC id, phone id
    void addPairs(const QVector<QPair<QString, QString>>& pairs);
    QSet<QString> skipped() const; // ids of either device not to offer again
    void addSkipped(const QSet<QString>& ids);
    QString partsFolder() const; // half-copied files; older than 7 days are deleted at start

private:
    struct Data;
    mutable QMutex m_mutex;
    std::shared_ptr<Data> m_data;
};

}
