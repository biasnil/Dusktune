#include "dusktune/song_data.hpp"
#include "dusktune/app_files.hpp"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QThread>
#include <QTimer>

#include <cmath>

namespace dusktune {

namespace {

// Half the cores, 6 at most: a 10-minute song takes ~30 MB while it's analyzed.
int AnalysisThreads()
{
    return qBound(1, QThread::idealThreadCount() / 2, 6);
}

// Results come in steadily, and every save writes them all: less often than the 2 s of other changes.
constexpr int kResultsSaveMs = 10000;

QJsonObject ToJson(const SongAnalysis& a)
{
    QJsonObject o;
    o["version"] = a.version;
    o["duration"] = a.duration;
    o["bpm"] = a.bpm;
    o["bpmConfidence"] = a.bpmConfidence;
    o["firstBeat"] = a.firstBeat;
    o["keyIndex"] = a.keyIndex;
    o["keyConfidence"] = a.keyConfidence;
    o["audioStart"] = a.audioStart;
    o["audioEnd"] = a.audioEnd;
    o["outroStart"] = a.outroStart;
    return o;
}

const char* const kGenreStatusNames[] = {"OK", "UNKNOWN", "NOT_MUSIC", "TOO_SHORT", "FAILED"}; // Android's names

QJsonObject GenreToJson(const DetectedGenre& g)
{
    QJsonObject o;
    o["model"] = g.model;
    o["duration"] = g.duration;
    o["status"] = QString::fromLatin1(kGenreStatusNames[static_cast<int>(g.status)]);
    if (!g.broad.isEmpty()) o["broad"] = g.broad;
    if (!g.subgenre.isEmpty()) o["subgenre"] = g.subgenre;
    o["confidence"] = g.confidence;
    QJsonArray top;
    for (const auto& [label, score] : g.top)
    {
        top.append(QJsonArray{label, static_cast<double>(score)});
    }
    o["top"] = top;
    return o;
}

std::optional<DetectedGenre> GenreFromJson(const QJsonObject& o)
{
    DetectedGenre g;
    const QString status = o["status"].toString();
    int index = -1;
    for (int i = 0; i < 5; ++i)
    {
        if (status == QLatin1String(kGenreStatusNames[i]))
        {
            index = i;
        }
    }
    if (index < 0)
    {
        return std::nullopt;
    }
    g.status = static_cast<DetectedGenre::Status>(index);
    g.model = o["model"].toString();
    g.duration = o["duration"].toDouble();
    g.broad = o["broad"].toString();
    g.subgenre = o["subgenre"].toString();
    g.confidence = o["confidence"].toDouble();
    for (const QJsonValue& entry : o["top"].toArray())
    {
        const QJsonArray pair = entry.toArray();
        g.top.append({pair.at(0).toString(), static_cast<float>(pair.at(1).toDouble())});
    }
    return g;
}

SongAnalysis FromJson(const QJsonObject& o)
{
    SongAnalysis a;
    a.version = o["version"].toInt();
    a.duration = o["duration"].toDouble();
    a.bpm = o["bpm"].toDouble();
    a.bpmConfidence = o["bpmConfidence"].toDouble();
    a.firstBeat = o["firstBeat"].toDouble();
    a.keyIndex = o["keyIndex"].toInt(-1);
    a.keyConfidence = o["keyConfidence"].toDouble();
    a.audioStart = o["audioStart"].toDouble();
    a.audioEnd = o["audioEnd"].toDouble();
    a.outroStart = o["outroStart"].toDouble();
    return a;
}

}


SongDataStore::SongDataStore(QObject* parent) : QObject(parent)
{
    m_folder = AppDataFolder();


    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    connect(m_saveTimer, &QTimer::timeout, this, &SongDataStore::save);
    m_writer.setMaxThreadCount(1);
}

SongDataStore::~SongDataStore()
{
    saveNow();
}

void SongDataStore::load()
{
    const QJsonObject songs = ReadJsonFile(m_folder + "/analysis.json")["songs"].toObject();
    for (auto it = songs.begin(); it != songs.end(); ++it)
    {
        SongAnalysis a = FromJson(it.value().toObject());
        if (a.version == SongAnalysis::kCurrentVersion)
        {
            m_analysis.insert(it.key(), a);
        }
    }

    const QJsonObject statsFile = ReadJsonFile(m_folder + "/songstats.json");
    const QJsonObject resume = statsFile["resumePositions"].toObject();
    for (auto it = resume.begin(); it != resume.end(); ++it)
    {
        m_resume.insert(it.key(), it.value().toDouble());
    }
    const QJsonObject stats = statsFile["songs"].toObject();
    for (auto it = stats.begin(); it != stats.end(); ++it)
    {
        const QJsonObject o = it.value().toObject();
        SongStats s;
        s.playCount = o["playCount"].toInt();
        s.lastPlayedMs = static_cast<qint64>(o["lastPlayed"].toDouble());
        s.loved = o["loved"].toBool();
        s.lyricsOffsetMs = o["lyricsOffsetMs"].toInt();
        s.played = o["played"].toBool();
        if (!s.isEmpty())
        {
            m_stats.insert(it.key(), s);
        }
    }

    const QJsonObject genres = ReadJsonFile(m_folder + "/genre.json")["songs"].toObject();
    for (auto it = genres.begin(); it != genres.end(); ++it)
    {
        if (std::optional<DetectedGenre> g = GenreFromJson(it.value().toObject()))
        {
            m_genres.insert(it.key(), *g);
        }
    }
}

void SongDataStore::saveNow()
{
    save();
    m_writer.waitForDone();
}

// The hashes are shared, not copied: the writer keeps them as they are now while the UI thread goes on.
void SongDataStore::save()
{
    m_saveTimer->stop();
    if (m_analysisDirty)
    {
        m_analysisDirty = false;
        m_writer.start([path = m_folder + "/analysis.json", analysis = m_analysis]() {
            QJsonObject songs;
            for (auto it = analysis.constBegin(); it != analysis.constEnd(); ++it)
            {
                songs[it.key()] = ToJson(it.value());
            }
            WriteJsonFile(path, QJsonObject{{"songs", songs}});
        });
    }
    if (m_statsDirty)
    {
        m_statsDirty = false;
        m_writer.start([path = m_folder + "/songstats.json", positions = m_resume, stats = m_stats]() {
            QJsonObject resume;
            for (auto it = positions.constBegin(); it != positions.constEnd(); ++it)
            {
                resume[it.key()] = it.value();
            }
            QJsonObject songs;
            for (auto it = stats.constBegin(); it != stats.constEnd(); ++it)
            {
                const SongStats& s = it.value();
                QJsonObject o;
                if (s.playCount > 0) o["playCount"] = s.playCount;
                if (s.lastPlayedMs > 0) o["lastPlayed"] = static_cast<double>(s.lastPlayedMs);
                if (s.loved) o["loved"] = true;
                if (s.lyricsOffsetMs != 0) o["lyricsOffsetMs"] = s.lyricsOffsetMs;
                if (s.played) o["played"] = true;
                songs[it.key()] = o;
            }
            WriteJsonFile(path, QJsonObject{{"resumePositions", resume}, {"songs", songs}});
        });
    }
    if (m_genresDirty)
    {
        m_genresDirty = false;
        m_writer.start([path = m_folder + "/genre.json", genres = m_genres]() {
            QJsonObject songs;
            for (auto it = genres.constBegin(); it != genres.constEnd(); ++it)
            {
                songs[it.key()] = GenreToJson(it.value());
            }
            WriteJsonFile(path, QJsonObject{{"songs", songs}});
        });
    }
}

const DetectedGenre* SongDataStore::genreFor(const TrackInfo& track) const
{
    auto it = m_genres.constFind(track.path);
    if (it == m_genres.constEnd() || it->model != QLatin1String(kGenreModelId))
    {
        return nullptr;
    }
    // Tag edits don't change the audio's length; replacing the file usually does.
    if (track.durationSeconds > 0.0 && it->duration > 0.0 && std::abs(it->duration - track.durationSeconds) > 1.5)
    {
        return nullptr;
    }
    return &it.value();
}

void SongDataStore::storeGenre(const QString& path, const DetectedGenre& genre)
{
    m_genres.insert(path, genre);
    m_genresDirty = true;
    scheduleSave(kResultsSaveMs);
}

int SongDataStore::detectedGenreCount(const QVector<TrackInfo>& tracks) const
{
    int count = 0;
    for (const TrackInfo& t : tracks)
    {
        if (genreFor(t))
        {
            ++count;
        }
    }
    return count;
}

const SongAnalysis* SongDataStore::analysisFor(const TrackInfo& track) const
{
    auto it = m_analysis.constFind(track.path);
    if (it == m_analysis.constEnd())
    {
        return nullptr;
    }
    // Tag edits don't change the audio's length; replacing the file usually does.
    if (track.durationSeconds > 0.0 && std::abs(it->duration - track.durationSeconds) > 1.0)
    {
        return nullptr;
    }
    return &it.value();
}

void SongDataStore::storeAnalysis(const QString& path, const SongAnalysis& analysis)
{
    m_analysis.insert(path, analysis);
    m_analysisDirty = true;
    scheduleSave(kResultsSaveMs);
}

void SongDataStore::forgetAnalysis(const QString& path)
{
    m_analysisDirty |= m_analysis.remove(path) > 0;
    m_genresDirty |= m_genres.remove(path) > 0;
    if (m_analysisDirty || m_genresDirty)
    {
        scheduleSave();
    }
}

int SongDataStore::analyzedCount(const QVector<TrackInfo>& tracks) const
{
    int count = 0;
    for (const TrackInfo& t : tracks)
    {
        if (analysisFor(t))
        {
            ++count;
        }
    }
    return count;
}

void SongDataStore::setResumePosition(const QString& path, double seconds)
{
    const double old = m_resume.value(path, -1.0);
    if (seconds < 0.0)
    {
        if (old < 0.0)
        {
            return;
        }
        m_resume.remove(path);
    }
    else
    {
        if (std::abs(old - seconds) < 0.5)
        {
            return;
        }
        m_resume.insert(path, seconds);
    }
    m_statsDirty = true;
    scheduleSave();
}

void SongDataStore::recordPlay(const QString& path)
{
    SongStats s = m_stats.value(path);
    ++s.playCount;
    s.lastPlayedMs = QDateTime::currentMSecsSinceEpoch();
    setStats(path, s);
}

void SongDataStore::setLoved(const QString& path, bool loved)
{
    SongStats s = m_stats.value(path);
    if (s.loved == loved)
    {
        return;
    }
    s.loved = loved;
    setStats(path, s);
}

void SongDataStore::setLyricsOffset(const QString& path, int offsetMs)
{
    SongStats s = m_stats.value(path);
    if (s.lyricsOffsetMs == offsetMs)
    {
        return;
    }
    s.lyricsOffsetMs = offsetMs;
    setStats(path, s);
}

void SongDataStore::setPlayed(const QString& path, bool played)
{
    if (played)
    {
        setResumePosition(path, -1.0); // listened to: starts from the top next time
    }
    SongStats s = m_stats.value(path);
    if (s.played == played)
    {
        return;
    }
    s.played = played;
    setStats(path, s);
}

void SongDataStore::setStats(const QString& path, const SongStats& stats)
{
    if (stats.isEmpty())
    {
        m_stats.remove(path);
    }
    else
    {
        m_stats.insert(path, stats);
    }
    m_statsDirty = true;
    scheduleSave();
}

void SongDataStore::scheduleSave(int delayMs)
{
    // Never pushed back by further changes: during an analysis run they don't stop coming.
    if (!m_saveTimer->isActive() || m_saveTimer->remainingTime() > delayMs)
    {
        m_saveTimer->start(delayMs);
    }
}

// LibraryAnalyzer

LibraryAnalyzer::LibraryAnalyzer(SongDataStore* store, QObject* parent)
    : QObject(parent), m_store(store), m_pool(new QThreadPool(this))
{
    // So playback never stutters.
    m_pool->setMaxThreadCount(AnalysisThreads());
    m_pool->setThreadPriority(QThread::LowPriority);
}

LibraryAnalyzer::~LibraryAnalyzer()
{
    cancel();
    m_pool->waitForDone(); // workers must not outlive the pool
}

void LibraryAnalyzer::start(const QVector<TrackInfo>& tracks)
{
    if (isRunning())
    {
        return;
    }

    QVector<TrackInfo> todo;
    for (const TrackInfo& t : tracks)
    {
        if (!m_store->analysisFor(t))
        {
            todo << t;
        }
    }
    if (todo.isEmpty())
    {
        emit finished(true);
        return;
    }

    ++m_generation;
    m_cancelled = std::make_shared<std::atomic<bool>>(false);
    m_done = 0;
    m_total = todo.size();
    emit progressChanged(m_done, m_total);

    const int generation = m_generation;
    auto cancelled = m_cancelled;
    for (const TrackInfo& t : todo)
    {
        m_pool->start([this, generation, cancelled, t]() {
            if (cancelled->load())
            {
                return;
            }
            const std::optional<SongAnalysis> result = AnalyzeSongFile(t.path, cancelled.get());
            QMetaObject::invokeMethod(this, [this, generation, t, result]() { onResult(generation, t, result); },
                                      Qt::QueuedConnection);
        });
    }
}

void LibraryAnalyzer::cancel()
{
    if (!isRunning())
    {
        return;
    }
    m_cancelled->store(true);
    m_pool->clear(); // drops the songs that haven't started; the ones in progress stop within a moment
    const bool wasRunning = m_total > 0;
    m_total = 0;
    m_done = 0;
    ++m_generation; // results still in flight are stored, but no longer counted
    m_store->save();
    if (wasRunning)
    {
        emit finished(false);
    }
}

void LibraryAnalyzer::onResult(int generation, const TrackInfo& track, std::optional<SongAnalysis> result)
{
    if (result)
    {
        // analysisFor() compares with the library's length; the decoder counts another one for some files
        // (VBR without a header), and they'd be analyzed again every time.
        if (track.durationSeconds > 0.0)
        {
            result->duration = track.durationSeconds;
        }
        m_store->storeAnalysis(track.path, *result);
    }
    if (generation != m_generation)
    {
        return; // from a cancelled run
    }
    ++m_done;
    emit progressChanged(m_done, m_total);
    if (m_done >= m_total)
    {
        m_total = 0;
        m_done = 0;
        m_store->save();
        emit finished(true);
    }
}

// GenreAnalyzer

GenreAnalyzer::GenreAnalyzer(SongDataStore* store, QObject* parent)
    : QObject(parent), m_store(store), m_pool(new QThreadPool(this))
{
    m_pool->setMaxThreadCount(AnalysisThreads());
    m_pool->setThreadPriority(QThread::LowPriority);
}

GenreAnalyzer::~GenreAnalyzer()
{
    cancel();
    m_pool->waitForDone();
}

void GenreAnalyzer::start(const QVector<TrackInfo>& tracks)
{
    if (isRunning())
    {
        return;
    }
    QVector<TrackInfo> todo;
    for (const TrackInfo& t : tracks)
    {
        if (!m_store->genreFor(t))
        {
            todo << t;
        }
    }
    if (todo.isEmpty())
    {
        emit finished(true);
        return;
    }

    ++m_generation;
    m_cancelled = std::make_shared<std::atomic<bool>>(false);
    m_done = 0;
    m_total = todo.size();
    emit progressChanged(m_done, m_total);

    // One model for the whole run, loaded by the first song on a worker thread and freed with the last.
    auto classifier = std::make_shared<GenreClassifier>();
    const int generation = m_generation;
    auto cancelled = m_cancelled;
    for (const TrackInfo& t : todo)
    {
        const QString path = t.path;
        const double duration = t.durationSeconds;
        m_pool->start([this, generation, cancelled, classifier, path, duration]() {
            if (cancelled->load())
            {
                return;
            }
            const std::optional<DetectedGenre> result = classifier->detect(path, duration, cancelled.get());
            if (!result)
            {
                return;
            }
            QMetaObject::invokeMethod(this, [this, generation, path, result]() { onResult(generation, path, *result); },
                                      Qt::QueuedConnection);
        });
    }
}

void GenreAnalyzer::cancel()
{
    if (!isRunning())
    {
        return;
    }
    m_cancelled->store(true);
    m_pool->clear();
    m_total = 0;
    m_done = 0;
    ++m_generation;
    m_store->save();
    emit finished(false);
}

void GenreAnalyzer::onResult(int generation, const QString& path, const DetectedGenre& result)
{
    m_store->storeGenre(path, result); // kept even from a stopped run
    if (generation != m_generation)
    {
        return;
    }
    ++m_done;
    emit progressChanged(m_done, m_total);
    if (m_done >= m_total)
    {
        m_total = 0;
        m_done = 0;
        m_store->save();
        emit finished(true);
    }
}

}
