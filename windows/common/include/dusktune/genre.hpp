#pragma once

#include <QHash>
#include <QPair>
#include <QString>
#include <QVector>

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>

namespace dusktune {

// Genre detection, the same as the Android app's: YAMNet's label scores for 30 s of a song become a broad genre
// and maybe a subgenre. It runs on this PC; nothing is uploaded.

// The same id as Android's, for the same model and table. Change it when either changes,
// so every song is detected again once.
inline constexpr const char* kGenreModelId = "yamnet-1/map-1";

struct DetectedGenre
{
    enum class Status { Ok, Unknown, NotMusic, TooShort, Failed };

    double duration = 0.0; // the file's length when analyzed; another length means another file
    Status status = Status::Failed;
    // English data names (they can go into the GENRE tag), never translated.
    QString broad;
    QString subgenre;
    double confidence = 0.0;           // the broad genre's share of all genre evidence, 0..1
    QVector<QPair<QString, float>> top; // the model's top labels and scores, for checking and tuning
    QString model = QString::fromLatin1(kGenreModelId);

    // "Electronic · House", or just "Electronic"; empty without a genre.
    QString label() const;
};

// Not a real genre: YouTube's video categories ("Music", "People & Blogs"), which download tools write
// into files, and filler like "Unknown".
bool IsPlaceholderGenre(const QString& tagGenre);

// The file's own GENRE tag, or the detected genre if that is empty or a placeholder.
QString ShownGenre(const QString& tagGenre, const DetectedGenre* detected);

// `scores`: YAMNet's label -> score, averaged over the song's frames.
DetectedGenre DecideGenre(const QHash<QString, float>& scores, double durationSeconds);

// Loading the model takes a moment and about 100 MB, so share one between threads:
// detect() may be called from several at once.
class GenreClassifier
{
public:
    GenreClassifier();
    ~GenreClassifier();

    // Never throws; problems come back as Status::Failed (and in warnings.log).
    // Null if `cancelled` was set before the song was done.
    std::optional<DetectedGenre> detect(const QString& path, double durationSeconds, const std::atomic<bool>* cancelled = nullptr);

private:
    struct Model;
    bool loadModel();
    std::unique_ptr<Model> m_model;
    bool m_loadFailed = false;
    std::mutex m_loading; // the first song loads the model; the others wait for it
};

}
