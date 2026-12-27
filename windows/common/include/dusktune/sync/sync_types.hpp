#pragma once

#include <QHash>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QVector>

#include "dusktune/track_info.hpp"

// Sync links this PC and one phone over Wi-Fi. "(7.2)" and "rule 38" in comments point to the shared SYNC_PROTOCOL.md.
namespace dusktune::sync {

inline constexpr int kProtocolVersion = 1;
inline constexpr quint16 kFindPort = 45832;
inline constexpr quint16 kTlsPort = 45833;
inline constexpr qint64 kKeepFreeBytes = 524288000; // stays free on the receiver's disk (rule 35)

// A song of either device. `path` is set for this PC's own songs only and never goes on the network.
struct Song
{
    QString id; // entry id, 32 hex characters
    QString path;
    QString title;
    QString artist;
    QString album;
    qint64 durMs = 0; // 0 = unknown
    qint64 size = 0;
    QString ext;
    int year = 0;
    int track = 0; // disc x 1000 + track
    bool loved = false;
    bool hidden = false; // counts as present; never copied, shown or played
};

// What this PC has, copied from the UI thread for the network thread.
struct Library
{
    bool readable = false; // false: not scanned yet, or a folder is out of reach (rules 27 and 38)
    QVector<Song> songs;
    QVector<PlaylistData> playlists; // by path; Loved is in the songs
};

// The other device, as remembered at pairing.
struct Peer
{
    QByteArray fingerprint; // SHA-256 of its certificate, 32 bytes; empty = not paired
    QString name;           // at most 40 characters, no control characters; show it as plain text
    QString kind;           // "phone"
    bool isPaired() const { return fingerprint.size() == 32; }
};

enum class LinkState
{
    Off,           // Sync isn't turned on
    NotPaired,
    Waiting,       // paired, listening, the phone isn't connected
    Connected,
    NotPairedAnyMore, // the other side forgot this PC (rule 22)
    UpdateThisApp, // no protocol version in common
    UpdateOtherApp,
    CannotListen,  // no TLS, no port or no certificate
};

struct PairingCode
{
    QString typed;  // "K7QF-2M9X"; empty = no code on screen
    QString qrText; // "AFSYNC:1?..."
    qint64 msLeft = 0;
};

// One song in the plan, seen from this PC.
struct PlanSong
{
    Song song;
    bool toThisPc = false; // else to the phone
    bool check = false;    // "To check": maybe the other device has it. Not ticked at first
};

struct Plan
{
    QVector<PlanSong> songs;
    qint64 freeHere = 0;  // real free space; kKeepFreeBytes isn't taken off
    qint64 freeThere = 0;
    int cannotPlayThere = 0; // songs left out: the phone can't play their format
    int cannotPlayHere = 0;
    bool lists = true; // playlists and loved songs follow
};

struct Progress
{
    int doneHere = 0, failedHere = 0, totalHere = 0; // songs copied to this PC
    int doneThere = 0, failedThere = 0, totalThere = 0;
    qint64 bytesHere = 0, ofHere = 0, bytesThere = 0, ofThere = 0;
    QString titleHere, titleThere;
};

enum class SyncPhase
{
    Idle,
    Preparing, // reading both libraries
    Planning,  // this PC shows its plan
    OtherPlans, // the phone started it and shows its plan
    Copying,
    Lists,
    Paused,    // the connection was lost; goes on by itself for 10 minutes
};

struct SyncResult
{
    Progress songs;
    int lovedAdded = 0;
    int playlistSongsAdded = 0;
    int playlistsAdded = 0;
    QStringList notes;  // "2 songs of Gym aren't on this device", ready to show as plain text
    QString error;      // an error code of 5.3, "lost", or empty; also "folder" (a music folder here can't be
                        // read now) and "space_here" (nothing fitted on this PC)
    bool stopped = false;
};

}

Q_DECLARE_METATYPE(dusktune::sync::Peer)
Q_DECLARE_METATYPE(dusktune::sync::LinkState)
Q_DECLARE_METATYPE(dusktune::sync::PairingCode)
Q_DECLARE_METATYPE(dusktune::sync::Plan)
Q_DECLARE_METATYPE(dusktune::sync::Progress)
Q_DECLARE_METATYPE(dusktune::sync::SyncPhase)
Q_DECLARE_METATYPE(dusktune::sync::SyncResult)
