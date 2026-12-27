#pragma once

#include <QProcess>
#include <QStringList>
#include <QTemporaryDir>

#include <functional>

namespace dusktune {

// Where Dusktune keeps the yt-dlp.exe it downloaded (it may not be there yet).
QString YtDlpPath();

// yt-dlp.exe works in a second process, which QProcess::kill() doesn't reach: a job object ends both.
class YtDlpProcess : public QProcess
{
public:
    using QProcess::QProcess;
    ~YtDlpProcess() override;

    void endWithApp(); // also ends it if the app itself goes away
    void stopAll();
    QString workFolder() const { return m_workFolder.path(); }

private:
    QTemporaryDir m_workFolder; // what it unpacks goes here, so nothing is left behind when it's stopped
#ifdef _WIN32
    void* m_job = nullptr;
#endif
};

// Call start() on it once everything is connected.
YtDlpProcess* NewYtDlp(QObject* parent, const QStringList& arguments);

// YouTube turns fewer downloads away when yt-dlp can run the page's script.
// It only looks for Deno by itself; these count too, if they're installed.
QStringList ScriptRuntimes();

inline constexpr int kCouldNotStart = -1000;

// `then` gets the exit code, or kCouldNotStart.
void WhenDone(QProcess* process, QObject* context, const std::function<void(int)>& then);

// Without yt-dlp's command-line advice.
QString ReadableError(const QByteArray& output);

}
