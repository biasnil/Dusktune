#include "dusktune/yt_dlp.hpp"
#include "dusktune/app_files.hpp"

#include <QDir>
#include <QRegularExpression>
#include <QThread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace dusktune {

QString YtDlpPath()
{
    return QDir(AppDataFolder()).filePath(QStringLiteral("tools/yt-dlp.exe"));
}

YtDlpProcess::~YtDlpProcess()
{
#ifdef _WIN32
    if (m_job)
    {
        CloseHandle(m_job);
    }
#endif
}

void YtDlpProcess::endWithApp()
{
#ifdef _WIN32
    connect(this, &QProcess::started, this, [this]() {
        const HANDLE process = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(processId()));
        m_job = CreateJobObjectW(nullptr, nullptr);
        if (process && m_job)
        {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
            limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(m_job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
            AssignProcessToJobObject(m_job, process);
        }
        if (process)
        {
            CloseHandle(process);
        }
    });
#endif
}

void YtDlpProcess::stopAll()
{
#ifdef _WIN32
    if (m_job)
    {
        TerminateJobObject(m_job, 1);
        // Gone a moment later; its files can be deleted then.
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION counts = {};
        for (int i = 0; i < 100; ++i)
        {
            if (!QueryInformationJobObject(m_job, JobObjectBasicAccountingInformation, &counts, sizeof(counts), nullptr)
                || counts.ActiveProcesses == 0)
            {
                break;
            }
            QThread::msleep(20);
        }
    }
#endif
    kill();
    waitForFinished(2000);
}

YtDlpProcess* NewYtDlp(QObject* parent, const QStringList& arguments)
{
    auto* process = new YtDlpProcess(parent);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert("PYTHONIOENCODING", "utf-8");
    environment.insert("PYTHONUTF8", "1");
    environment.insert("TEMP", QDir::toNativeSeparators(process->workFolder()));
    environment.insert("TMP", QDir::toNativeSeparators(process->workFolder()));
    process->setProcessEnvironment(environment);
    process->setProgram(YtDlpPath());
    process->setArguments(QStringList{"--ignore-config", "--no-warnings"} + arguments);
    return process;
}

QStringList ScriptRuntimes()
{
    return {"--js-runtimes", "node", "--js-runtimes", "quickjs", "--js-runtimes", "bun"};
}

void WhenDone(QProcess* process, QObject* context, const std::function<void(int)>& then)
{
    QObject::connect(process, &QProcess::finished, context, [process, then](int code, QProcess::ExitStatus status) {
        process->deleteLater();
        then(status == QProcess::NormalExit ? code : 1);
    });
    QObject::connect(process, &QProcess::errorOccurred, context, [process, then](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
        {
            process->deleteLater();
            then(kCouldNotStart);
        }
    }, Qt::QueuedConnection);
}

QString ReadableError(const QByteArray& output)
{
    QString error = QString::fromUtf8(output).trimmed().section('\n', -1).trimmed();
    static const QRegularExpression kOffline(QStringLiteral("getaddrinfo failed|Failed to resolve|Failed to establish a new connection|timed out"),
                                             QRegularExpression::CaseInsensitiveOption);
    if (kOffline.match(error).hasMatch())
    {
        return QObject::tr("the site can't be reached. Check the link and your internet connection.");
    }
    error.remove(QRegularExpression(QStringLiteral("^ERROR:\\s*")));
    error.remove(QRegularExpression(QStringLiteral("^\\[[^\\]]+\\]\\s*(?:\\S+:\\s)?")));                   // "[youtube] dQw4w9WgXcQ: "
    error.remove(QRegularExpression(QStringLiteral("\\s*(?:Use --|See\\s+https?://|\\(caused by|; please report).*$"))); // "Use --cookies..."
    return error;
}

}
