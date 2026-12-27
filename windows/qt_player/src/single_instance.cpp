#include "dusktune/single_instance.hpp"
#include "dusktune/warnings.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSettings>
#include <QThread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace dusktune {

namespace {
constexpr int kWaitMs = 15000; // a big library can take a while to save at exit
constexpr char kShow[] = "show\n";
}

SingleInstance::SingleInstance(QObject* parent) : QObject(parent)
{
    // Named after the settings folder: that's what two of them must not share.
    // Always the new name's folder: while the settings move, AppSettings() changes.
    const QString file = QSettings(QSettings::IniFormat, QSettings::UserScope, "Dusktune", "Dusktune").fileName();
    const QByteArray folder = QFileInfo(file).absolutePath().toLower().toUtf8();
    m_name = QStringLiteral("Dusktune-") + QString::fromLatin1(QCryptographicHash::hash(folder, QCryptographicHash::Sha1).toHex().left(16));
}

SingleInstance::~SingleInstance()
{
#ifdef _WIN32
    if (m_mutex)
    {
        CloseHandle(m_mutex);
    }
#endif
}

SingleInstance::Start SingleInstance::start()
{
    QElapsedTimer waited;
    waited.start();
    do
    {
        if (claim())
        {
            listen();
            return Start::First;
        }
        if (callFirst())
        {
            return Start::HandedOver;
        }
        QThread::msleep(100); // it's only just starting, or closing
    } while (waited.elapsed() < kWaitMs);
    return Start::NoAnswer;
}

// Windows lets several servers share one pipe name, so a mutex settles who's first.
// It goes away with the process, also after a crash.
bool SingleInstance::claim()
{
#ifdef _WIN32
    const HANDLE mutex = CreateMutexW(nullptr, FALSE, reinterpret_cast<const wchar_t*>((QStringLiteral("Local\\") + m_name).utf16()));
    if (!mutex)
    {
        return GetLastError() != ERROR_ACCESS_DENIED; // held by one that runs as administrator
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        CloseHandle(mutex);
        return false;
    }
    m_mutex = mutex;
    return true;
#else
    QLocalSocket socket;
    socket.connectToServer(m_name);
    if (socket.waitForConnected(200))
    {
        return false;
    }
    QLocalServer::removeServer(m_name); // left by a crash
    return true;
#endif
}

bool SingleInstance::callFirst()
{
    QLocalSocket socket;
    socket.connectToServer(m_name);
    if (!socket.waitForConnected(500))
    {
        return false;
    }
#ifdef _WIN32
    // Windows only lets the program the user just started bring a window to the front: pass that on.
    ULONG process = 0;
    if (GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(socket.socketDescriptor()), &process))
    {
        AllowSetForegroundWindow(process);
    }
#endif
    socket.write(kShow);
    // Its answer, not just a connection: one that is closing or hangs doesn't show anything.
    return socket.waitForBytesWritten(1000) && socket.waitForReadyRead(3000);
}

void SingleInstance::listen()
{
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server, &QLocalServer::newConnection, this, [this]() {
        while (QLocalSocket* socket = m_server->nextPendingConnection())
        {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            const auto read = [this, socket]() {
                if (socket->canReadLine() && socket->readLine(16) == kShow)
                {
                    socket->write("ok\n");
                    socket->flush();
                    emit showRequested();
                }
            };
            connect(socket, &QLocalSocket::readyRead, this, read);
            read(); // it may be here already
        }
    });
    if (!m_server->listen(m_name))
    {
        ErrorReporter::logOnly(QStringLiteral("A second start can't reach this Dusktune: ") + m_server->errorString());
    }
}

}
