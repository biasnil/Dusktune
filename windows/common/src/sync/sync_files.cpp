#include "dusktune/sync/sync_files.hpp"

#include "dusktune/sync/sync_folder.hpp"
#include "dusktune/sync/sync_link.hpp"
#include "dusktune/sync/sync_store.hpp"
#include "dusktune/sync/sync_wire.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMutex>
#include <QSemaphore>
#include <QWaitCondition>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace dusktune::sync {

namespace {

constexpr qint64 kMaxFile = 2LL * 1024 * 1024 * 1024;
constexpr qint64 kMaxWaiting = 4 * 1024 * 1024; // in the socket
constexpr int kReadAhead = 8;                   // pieces
constexpr qint64 kMaxUnwritten = 16 * 1024 * 1024;
constexpr int kStallMs = 60000;
constexpr int kRetryMs = 2000;
constexpr int kOpenMs = 15000;
constexpr int kMaxSilent = 5;
constexpr qint64 kKeepPartMs = 7LL * 24 * 60 * 60 * 1000;

QString VersionOf(const QString& path, qint64* size = nullptr)
{
    const QFileInfo file(path);
    if (!file.isFile())
    {
        return {};
    }
    if (size)
    {
        *size = file.size();
    }
    return QStringLiteral("%1-%2").arg(file.size()).arg(file.lastModified().toMSecsSinceEpoch());
}

// Lets Edit This Song replace the file while it's being sent, which QFile::open(path) would block.
bool OpenShared(QFile& file, const QString& path)
{
#ifdef _WIN32
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    const HANDLE handle = CreateFileW(native.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    const int descriptor = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (descriptor < 0)
    {
        CloseHandle(handle);
        return false;
    }
    if (!file.open(descriptor, QIODevice::ReadOnly | QIODevice::Unbuffered, QFileDevice::AutoCloseHandle))
    {
        _close(descriptor);
        return false;
    }
    return true;
#else
    file.setFileName(path);
    return file.open(QIODevice::ReadOnly | QIODevice::Unbuffered);
#endif
}

}

// Sending

struct FileSender::Job
{
    QJsonObject request;
    Song song;
    qint64 at = 0;
    QString asked; // the version the phone's part is from
    quint32 number = 0;

    // Shared with the reading thread
    std::atomic<bool> cancelled{false};
    QSemaphore begun;           // file.begin is sent, so read now (rule 45)
    QSemaphore room{kReadAhead};

    // Network thread only
    QQueue<QByteArray> ready;
    bool atEnd = false;
    QString error;
    QByteArray sha;

    void cancel()
    {
        cancelled.store(true);
        begun.release();
        room.release(kReadAhead);
    }
};

FileSender::FileSender(SyncLink* link, QObject* context) : m_link(link), m_context(context)
{
    m_pool.setMaxThreadCount(4); // one that was given up may still be in a slow read
}

FileSender::~FileSender()
{
    stop();
    m_pool.waitForDone();
}

void FileSender::stop()
{
    if (m_job)
    {
        m_job->cancel();
        m_job.reset();
    }
}

void FileSender::get(const QJsonObject& request, const Song* song)
{
    if (m_job && m_job->number == 0)
    {
        m_link->answerError(Channel::Transfer, m_job->request, QStringLiteral("busy")); // the phone still waits for this answer
    }
    stop(); // a new request means the one before was given up (rule 47)
    if (!song || song->hidden || !IsSyncExtension(song->ext))
    {
        m_link->answerError(Channel::Transfer, request, QStringLiteral("not_found"));
        return;
    }
    const double at = request.value(QLatin1String("at")).toDouble(0);
    const QString asked = request.value(QLatin1String("ver")).toString();
    if (at < 0 || at > 1e15 || (at > 0 && asked.isEmpty()))
    {
        m_link->answerError(Channel::Transfer, request, QStringLiteral("bad"));
        return;
    }
    auto job = std::make_shared<Job>();
    job->request = request;
    job->song = *song;
    job->at = static_cast<qint64>(at);
    job->asked = asked;
    m_job = job;
    m_pool.start([this, job, context = m_context]() {
        read(job, [context](std::function<void()> work) { QMetaObject::invokeMethod(context, std::move(work), Qt::QueuedConnection); }, this);
    });
}

void FileSender::read(const std::shared_ptr<Job>& job, const std::function<void(std::function<void()>)>& post, FileSender* self)
{
    QFile file;
    qint64 size = 0;
    const bool opened = OpenShared(file, job->song.path);
    const QString version = opened ? VersionOf(job->song.path, &size) : QString();
    post([self, job, opened, size, version]() { self->begin(job, opened && !version.isEmpty(), size, version); });
    job->begun.acquire();

    QCryptographicHash hash(QCryptographicHash::Sha256);
    QString error;
    qint64 done = 0;
    while (done < size && error.isEmpty())
    {
        if (done >= job->at)
        {
            job->room.acquire();
        }
        if (job->cancelled.load())
        {
            return;
        }
        // Up to `at` it is only read for the checksum.
        const qint64 until = done < job->at ? job->at : size;
        const QByteArray data = file.read(qMin<qint64>(kMaxFilePiece, until - done));
        if (data.isEmpty())
        {
            error = file.error() == QFileDevice::NoError ? QStringLiteral("changed") : QStringLiteral("not_found");
            break;
        }
        hash.addData(data);
        if (done >= job->at)
        {
            post([self, job, data]() {
                job->ready.enqueue(data);
                if (self->m_job == job)
                {
                    self->sendMore();
                }
            });
        }
        done += data.size();
    }
    if (job->cancelled.load())
    {
        return;
    }
    if (error.isEmpty() && VersionOf(job->song.path) != version)
    {
        error = QStringLiteral("changed");
    }
    const QByteArray sha = hash.result().toHex();
    post([self, job, error, sha]() {
        job->atEnd = true;
        job->error = error;
        job->sha = sha;
        if (self->m_job == job)
        {
            self->sendMore();
        }
    });
}

void FileSender::begin(const std::shared_ptr<Job>& job, bool opened, qint64 size, const QString& version)
{
    if (m_job != job)
    {
        return;
    }
    const QString refused = !opened ? QStringLiteral("not_found")
        : (!job->asked.isEmpty() && job->asked != version) || job->at > size ? QStringLiteral("changed") : QString();
    if (!refused.isEmpty())
    {
        stop();
        m_link->answerError(Channel::Transfer, job->request, refused);
        return;
    }
    // Both tags, or the file name (rule 49). A title that equals the file name is no tag.
    const Song& song = job->song;
    const QString base = QFileInfo(song.path).completeBaseName();
    const QString name = song.artist.isEmpty() || song.title.isEmpty() || song.title == base ? base : song.artist + QStringLiteral(" - ") + song.title;
    job->number = ++m_number;
    m_link->answer(Channel::Transfer, job->request, {
        {QStringLiteral("t"), QStringLiteral("file.begin")},
        {QStringLiteral("n"), static_cast<qint64>(job->number)},
        {QStringLiteral("size"), size},
        {QStringLiteral("ver"), version},
        {QStringLiteral("ext"), song.ext},
        {QStringLiteral("name"), PlainName(name, 500)},
    });
    job->begun.release();
}

void FileSender::cancel(const QJsonObject& message)
{
    if (m_job && m_job->number != 0 && message.value(QLatin1String("n")).toInteger(-1) == m_job->number)
    {
        stop();
    }
}

void FileSender::sendMore()
{
    if (!m_job)
    {
        return;
    }
    const std::shared_ptr<Job> job = m_job;
    while (!job->ready.isEmpty() && m_link->waitingBytes() + kMaxFilePiece <= kMaxWaiting)
    {
        const QByteArray data = job->ready.dequeue();
        job->room.release();
        m_link->sendFilePiece(job->number, data);
        if (m_job != job)
        {
            return; // the connection went while sending
        }
    }
    if (!job->atEnd || !job->ready.isEmpty())
    {
        return;
    }
    m_job.reset();
    if (!job->error.isEmpty())
    {
        m_link->answerError(Channel::Transfer, job->request, job->error);
        return;
    }
    m_link->send(Channel::Transfer, {
        {QStringLiteral("t"), QStringLiteral("file.end")},
        {QStringLiteral("n"), static_cast<qint64>(job->number)},
        {QStringLiteral("sha256"), QString::fromLatin1(job->sha)},
    });
}

// Receiving

// The half-copied file. Writer thread only, except where marked.
struct FileReceiver::Part
{
    QString path;
    QString info; // file that says which version of the song this is
    QFile file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    bool failed = false;

    // Any thread
    std::atomic<bool> cancelled{false};
    QMutex mutex;
    QWaitCondition written;
    qint64 unwritten = 0;
};

FileReceiver::FileReceiver(SyncLink* link, std::shared_ptr<SyncStore> store, QObject* context, Done done)
    : m_link(link), m_store(std::move(store)), m_context(context), m_done(std::move(done)), m_timer(context)
{
    m_writer.setMaxThreadCount(1);
    m_timer.setSingleShot(true);
    QObject::connect(&m_timer, &QTimer::timeout, context, [this]() {
        if (m_state == State::Waiting)
        {
            attempt();
        }
        else
        {
            failed(QStringLiteral("timeout"));
        }
    });
}

FileReceiver::~FileReceiver()
{
    if (m_part)
    {
        m_part->cancelled.store(true);
    }
    m_writer.waitForDone();
}

void FileReceiver::inWriter(std::function<void(Part&)> work)
{
    m_writer.start([part = m_part, work = std::move(work)]() { work(*part); });
}

void FileReceiver::post(int attempt, std::function<void()> work)
{
    QMetaObject::invokeMethod(m_context, [this, attempt, work = std::move(work)]() {
        if (attempt == m_attempt)
        {
            work();
        }
    }, Qt::QueuedConnection);
}

void FileReceiver::fetch(const Song& song)
{
    m_song = song;
    m_wrong = 0;
    m_silent = 0;
    m_isStopped = false;
    m_length = 0;
    attempt();
}

void FileReceiver::attempt()
{
    const int attempt = ++m_attempt;
    m_state = State::Preparing;
    m_request = -1;
    m_number = -1;
    m_part = std::make_shared<Part>();
    const QDir folder(m_store->partsFolder());
    m_part->path = folder.filePath(m_song.id + QStringLiteral(".part"));
    m_part->info = folder.filePath(m_song.id + QStringLiteral(".json"));
    inWriter([this, attempt](Part& part) {
        // Continue what is there from before, if it can be used.
        QString version;
        QFile info(part.info);
        const QFileInfo old(part.path);
        if (old.size() > 0 && old.lastModified().msecsTo(QDateTime::currentDateTime()) < kKeepPartMs && info.open(QIODevice::ReadOnly))
        {
            version = QJsonDocument::fromJson(info.readAll()).object().value(QLatin1String("ver")).toString();
        }
        info.close();
        qint64 at = 0;
        part.file.setFileName(part.path);
        if (!version.isEmpty() && part.file.open(QIODevice::ReadOnly))
        {
            while (!part.file.atEnd() && !part.cancelled.load())
            {
                const QByteArray data = part.file.read(1024 * 1024);
                if (data.isEmpty())
                {
                    break;
                }
                part.hash.addData(data);
                at += data.size();
            }
            part.file.close();
        }
        if (part.cancelled.load())
        {
            return;
        }
        if (at == 0 || at != old.size())
        {
            at = 0;
            version.clear();
            part.hash.reset();
            QFile::remove(part.path);
            QFile::remove(part.info);
        }
        post(attempt, [this, at, version]() { prepared(at, version); });
    });
}

void FileReceiver::prepared(qint64 at, const QString& version)
{
    m_at = at;
    m_length = at;
    m_version = version;
    if (m_link->isTransferOpen())
    {
        ask();
        return;
    }
    m_state = State::Opening;
    m_timer.start(kOpenMs);
    m_link->openTransfer();
}

void FileReceiver::transferOpened()
{
    if (m_state == State::Opening)
    {
        ask();
    }
}

void FileReceiver::ask()
{
    m_state = State::Asking;
    m_timer.start(kStallMs);
    QJsonObject request{{QStringLiteral("t"), QStringLiteral("file.get")}, {QStringLiteral("e"), m_song.id}, {QStringLiteral("at"), m_at}};
    if (m_at > 0)
    {
        request.insert(QStringLiteral("ver"), m_version);
    }
    m_link->request(Channel::Transfer, request, m_context, [this, attempt = m_attempt](const QJsonObject& reply) {
        const bool error = reply.value(QLatin1String("t")).toString() == QLatin1String("error");
        if (attempt != m_attempt || m_state != State::Asking)
        {
            if (!error) // begun too late: nobody wants it any more
            {
                m_link->send(Channel::Transfer, {{QStringLiteral("t"), QStringLiteral("file.cancel")}, {QStringLiteral("n"), reply.value(QLatin1String("n"))}});
            }
        }
        else if (error)
        {
            failed(reply.value(QLatin1String("code")).toString());
        }
        else
        {
            begin(reply);
        }
    });
}

void FileReceiver::begin(const QJsonObject& answer)
{
    m_state = State::Receiving;
    m_timer.start(kStallMs);
    m_request = answer.value(QLatin1String("re")).toInteger(-1);
    m_number = answer.value(QLatin1String("n")).toInteger(-1);
    m_size = answer.value(QLatin1String("size")).toInteger(-1);
    m_name = answer.value(QLatin1String("name")).toString();
    const QString version = answer.value(QLatin1String("ver")).toString();
    if (m_number < 0 || m_number > 0xffffffffLL || m_size <= 0 || m_size > kMaxFile || version.isEmpty() || version.size() > 200
        || (m_song.size > 0 && m_size > m_song.size + m_song.size / 10) || answer.value(QLatin1String("ext")).toString() != m_song.ext)
    {
        failed(QStringLiteral("bad"));
        return;
    }
    if (m_at > 0 && (version != m_version || m_at > m_size))
    {
        failed(QStringLiteral("changed"));
        return;
    }
    m_version = version;
    inWriter([this, attempt = m_attempt, size = m_size, at = m_at, version, id = m_song.id](Part& part) {
        const QString parts = QFileInfo(part.path).path();
        QDir().mkpath(parts);
        const qint64 music = FreeBytes(SyncMusicFolder());
        const qint64 here = FreeBytes(parts);
        QString code;
        // Checked before copying, or a whole library could be copied for nothing.
        // On another disk than the music, the part is only there for a moment.
        if (music < 0 || here < 0 || !CanAddFiles(SyncMusicFolder(), id))
        {
            code = QStringLiteral("disk");
        }
        else if (music - (size - at) < kKeepFreeBytes || here - (size - at) < kKeepFreeBytes / 10)
        {
            code = QStringLiteral("space");
        }
        else
        {
            QFile info(part.info);
            const QByteArray json = QJsonDocument(QJsonObject{{QStringLiteral("ver"), version}}).toJson(QJsonDocument::Compact);
            if (!info.open(QIODevice::WriteOnly) || info.write(json) != json.size()
                || !part.file.open(at > 0 ? QIODevice::WriteOnly | QIODevice::Append : QIODevice::WriteOnly | QIODevice::Truncate))
            {
                code = QStringLiteral("disk");
            }
        }
        if (!code.isEmpty())
        {
            part.failed = true;
            post(attempt, [this, code]() { failed(code); });
        }
    });
}

void FileReceiver::piece(quint32 number, const QByteArray& data)
{
    if (m_state != State::Receiving || number != m_number)
    {
        return;
    }
    m_length += data.size();
    if (m_length > m_size)
    {
        failed(QStringLiteral("bad"));
        return;
    }
    m_timer.start(kStallMs);
    {
        // If the disk is slower than the network, wait a little so memory doesn't fill up.
        QMutexLocker lock(&m_part->mutex);
        if (m_part->unwritten > kMaxUnwritten)
        {
            m_part->written.wait(&m_part->mutex, 500);
        }
        m_part->unwritten += data.size();
    }
    inWriter([this, attempt = m_attempt, data](Part& part) {
        if (!part.failed && !part.cancelled.load())
        {
            if (part.file.write(data) == data.size())
            {
                part.hash.addData(data);
            }
            else
            {
                part.failed = true;
                const QString code = FreeBytes(QFileInfo(part.path).path()) < kKeepFreeBytes / 10 ? QStringLiteral("space") : QStringLiteral("disk");
                post(attempt, [this, code]() { failed(code); });
            }
        }
        QMutexLocker lock(&part.mutex);
        part.unwritten -= data.size();
        part.written.wakeAll();
    });
}

void FileReceiver::message(const QJsonObject& message)
{
    if (m_state != State::Receiving)
    {
        return;
    }
    if (message.value(QLatin1String("t")).toString() == QLatin1String("error"))
    {
        if (message.value(QLatin1String("re")).toInteger(-1) == m_request)
        {
            m_number = -1; // the sender has stopped by itself
            failed(message.value(QLatin1String("code")).toString());
        }
        return;
    }
    if (message.value(QLatin1String("n")).toInteger(-1) != m_number)
    {
        return;
    }
    m_timer.stop();
    m_number = -1;
    m_state = State::Finishing;
    const QByteArray sha = message.value(QLatin1String("sha256")).toString().toLatin1().toLower();
    inWriter([this, attempt = m_attempt, whole = m_length == m_size, sha, song = m_song, name = m_name](Part& part) {
        QString code;
        QString path;
        if (part.failed)
        {
            return; // already reported
        }
        const bool kept = part.file.flush();
        part.file.close();
        if (!whole || part.hash.result().toHex() != sha)
        {
            code = QStringLiteral("checksum");
        }
        else if (!kept)
        {
            code = QStringLiteral("disk");
        }
        else
        {
            path = SaveSong(part.path, SyncMusicFolder(), name, song.ext, song.id, part.cancelled);
            if (path.isEmpty())
            {
                code = FreeBytes(SyncMusicFolder()) < kKeepFreeBytes ? QStringLiteral("space") : QStringLiteral("disk");
            }
            else
            {
                QFile::remove(part.info);
                // At once: the app may be closed before the last song is here.
                m_store->addPairs({{m_store->entryId(path), song.id}});
            }
        }
        post(attempt, [this, path, code]() {
            if (code.isEmpty())
            {
                finish(path, {});
            }
            else
            {
                failed(code);
            }
        });
    });
}

void FileReceiver::leavePart(bool remove)
{
    if (!m_part)
    {
        return;
    }
    m_part->cancelled.store(true);
    inWriter([remove](Part& part) {
        part.file.close();
        if (remove)
        {
            QFile::remove(part.path);
            QFile::remove(part.info);
        }
    });
    m_part.reset();
}

void FileReceiver::failed(const QString& code)
{
    m_timer.stop();
    if (m_number >= 0)
    {
        m_link->send(Channel::Transfer, {{QStringLiteral("t"), QStringLiteral("file.cancel")}, {QStringLiteral("n"), m_number}});
        m_number = -1;
    }
    const bool silent = code == QLatin1String("timeout") || code == QLatin1String("lost") || code == QLatin1String("busy");
    leavePart(!silent);
    ++m_attempt; // whatever still comes belongs to the old one
    if (silent)
    {
        if (++m_silent > kMaxSilent)
        {
            finish({}, QStringLiteral("no_transfer"));
            return;
        }
        m_state = State::Waiting;
        m_timer.start(kRetryMs);
        return;
    }
    // Another version than the part's doesn't count as a try.
    const bool again = (code == QLatin1String("changed") && m_at > 0)
        || ((code == QLatin1String("changed") || code == QLatin1String("checksum")) && ++m_wrong < 2);
    if (again && !m_isStopped) // after Stop, don't fetch it again
    {
        attempt();
    }
    else
    {
        finish({}, code.isEmpty() ? QStringLiteral("bad") : code);
    }
}

void FileReceiver::finish(const QString& path, const QString& code)
{
    m_timer.stop();
    ++m_attempt;
    m_part.reset();
    m_state = State::Idle;
    const Song song = m_song;
    m_done(song, path, code);
}

void FileReceiver::transferClosed()
{
    if (m_state == State::Asking || m_state == State::Receiving)
    {
        m_number = -1;
        failed(QStringLiteral("lost"));
    }
}

void FileReceiver::stop()
{
    if (m_state == State::Idle || m_state == State::Finishing)
    {
        m_isStopped = true;
        return;
    }
    m_timer.stop();
    if (m_number >= 0)
    {
        m_link->send(Channel::Transfer, {{QStringLiteral("t"), QStringLiteral("file.cancel")}, {QStringLiteral("n"), m_number}});
        m_number = -1;
    }
    leavePart(false);
    ++m_attempt;
    m_state = State::Idle;
}

}
