#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <optional>

class QNetworkAccessManager;
class QTimer;

namespace dusktune {

// Asks GitHub whether a newer desktop release is out; never downloads or installs anything.
// The automatic check is off by default and runs at most once every 24 hours.
class UpdateChecker : public QObject
{
    Q_OBJECT

public:
    enum class State
    {
        Idle,
        Checking,
        UpToDate,
        Available, // availableVersion() / releaseUrl() say which
        Failed,    // offline, rate-limited, bad reply
    };

    explicit UpdateChecker(QNetworkAccessManager* network, QObject* parent = nullptr);

    State state() const { return m_state; }
    QString availableVersion() const { return m_availableVersion; }
    QString releaseUrl() const { return m_releaseUrl; }

    bool autoCheckEnabled() const;
    void setAutoCheckEnabled(bool enabled); // checks at once if one is due

    void check(); // now, from the Version row

signals:
    void stateChanged();
    // The automatic check found a version it hasn't told about before.
    void updateNoticed(const QString& version, const QString& url);

private:
    void checkIfDue();
    void runCheck(bool automatic);
    void setState(State state);

    QNetworkAccessManager* m_network;
    QTimer* m_dueTimer;
    State m_state = State::Idle;
    QString m_availableVersion;
    QString m_releaseUrl;
};

struct ReleaseInfo
{
    QString version; // "1.5.0"
    QString url;     // its GitHub release page
};

// The newest desktop release in GitHub's release list, if newer than `current`. Desktop tags are plain versions
// ("1.4.0"); "Androidv1.4.0", drafts and prereleases are skipped. `valid` tells whether `json` was a release list.
std::optional<ReleaseInfo> NewestDesktopRelease(const QByteArray& json, const QString& current, bool* valid = nullptr);

// Positive if `a` is newer than `b`, 0 if the same, nullopt if either isn't a version.
std::optional<int> CompareVersions(const QString& a, const QString& b);

}
