#pragma once

#include "dusktune/audio_edit.hpp"
#include "dusktune/edit_preview.hpp"
#include "dusktune/lyrics_editing.hpp"
#include "dusktune/theme.hpp"
#include "dusktune/track_info.hpp"

#include <QDialog>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

class QButtonGroup;
class QHBoxLayout;
class QLabel;
class QNetworkAccessManager;
class QProgressBar;
class QPushButton;
class QSlider;
class QStackedWidget;
class QTableWidget;
class QThread;
class QTimer;

namespace dusktune {

class EditOverview;
class EditWaveform;

// "Edit This Song": the audio (cut, trim, volume) and the lyrics' times.
// Nothing touches the file before a copy is saved or the original replaced.
class SongEditorDialog : public QDialog
{
    Q_OBJECT

public:
    // `volume` (0..1): how loud the preview plays.
    SongEditorDialog(const TrackInfo& track, int lyricsOffsetMs, float volume, const theme::Tokens& tokens,
                     QNetworkAccessManager* network, QWidget* parent = nullptr);
    ~SongEditorDialog() override;

    // Runs `swap` with the player's hold on the file released, then refreshes what shows the song.
    std::function<bool(const EditSource& source, const AudioEdit& edit, const std::function<bool()>& swap)> replaceSong;
    std::function<void(const QString& path)> copySaved;
    std::function<void()> lyricsSaved; // the new times already include the song's timing offset

    void reject() override; // asks first when something isn't saved

signals:
    void workProgress(double done); // from the worker thread

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QWidget* buildLoadingPage();
    QWidget* buildAudioPage();
    QWidget* buildLyricsPage();
    void showPage(int index); // 0 Audio, 1 Lyrics
    void runWorker(const std::function<void()>& work, const std::function<void()>& done);
    void openSong();
    bool isWorking() const { return m_worker != nullptr; }
    bool handleKey(QKeyEvent* event);

    // Playback
    void togglePlay();
    void seek(qint64 position); // stays playing
    void onTick();
    void updatePlayhead();

    // Audio
    const AudioEdit& edit() const { return m_history[m_step]; }
    void change(const AudioEdit& next, const QString& said, qint64 playhead);
    void goToStep(int step);
    void onVolumeChanged(int halfDecibels);
    void setView(const WaveView& view);
    void setSelection(std::optional<EditSpan> selection);
    void pickGap(const std::optional<EditGap>& gap);
    void cutSelection();
    void trimToSelection();
    void selectFrom(bool start); // Start here / End here
    void movePlayhead(double seconds, bool select);
    void updateAudioPage();
    QString seconds(qint64 frames) const;
    void askSave();
    void save(bool replace);
    void onRendered(const QString& rendered, const QString& error, bool replace);

    // Lyrics
    void loadLyrics();
    void findLyricsOnline();
    void setLyrics(const LyricsResult& lyrics, int offsetMs);
    void updateLyricsPage(); // times and buttons
    void updateLyricsPlayhead();
    void setLineToNow();
    void nudge(qint64 ms, bool all);
    void saveLyrics();
    void exportLrc();

    TrackInfo m_track;
    int m_lyricsOffsetMs;
    float m_volume;
    theme::Tokens m_t;
    QNetworkAccessManager* m_network;

    std::shared_ptr<EditSource> m_source;
    std::unique_ptr<EditPreview> m_preview;
    QThread* m_worker = nullptr;
    std::atomic<bool> m_cancel{false};
    bool m_closing = false;
    QTimer* m_tick;

    QButtonGroup* m_modes = nullptr;
    QStackedWidget* m_stack = nullptr; // loading, audio, lyrics
    QLabel* m_loadingLabel = nullptr;
    QProgressBar* m_loadingBar = nullptr;

    // Every edit is kept; m_step is the one in use.
    QVector<AudioEdit> m_history{AudioEdit{}};
    int m_step = 0;
    bool m_volumeStepOpen = false; // the volume is being moved: one undo step, not one per notch
    AudioEdit m_savedEdit;         // already saved as a copy: closing doesn't ask
    WaveView m_view;
    std::optional<EditSpan> m_selection;
    std::optional<EditGap> m_gap;
    qint64 m_selectAnchor = 0; // Shift+arrows

    EditOverview* m_overview = nullptr;
    EditWaveform* m_wave = nullptr;
    QLabel* m_timeLabel = nullptr;
    QLabel* m_infoLabel = nullptr;
    QLabel* m_statusLabel = nullptr;
    QLabel* m_gainLabel = nullptr;
    QWidget* m_tools = nullptr;
    QPushButton* m_playButton = nullptr;
    QPushButton* m_cutButton = nullptr;
    QPushButton* m_trimButton = nullptr;
    QPushButton* m_undoButton = nullptr;
    QPushButton* m_redoButton = nullptr;
    QPushButton* m_putBackButton = nullptr;
    QPushButton* m_zoomSelectionButton = nullptr;
    QPushButton* m_restoreAllButton = nullptr;
    QPushButton* m_saveButton = nullptr;
    QPushButton* m_cancelButton = nullptr;
    QProgressBar* m_saveBar = nullptr;
    QSlider* m_gainSlider = nullptr;

    QVector<EditLyricLine> m_lines;
    bool m_lyricsChanged = false;
    int m_shownLine = -2; // the line drawn as current
    QStackedWidget* m_lyricsStack = nullptr; // the editor, or "no lyrics"
    QLabel* m_noLyricsLabel = nullptr;
    QPushButton* m_findLyricsButton = nullptr;
    EditWaveform* m_closeUp = nullptr;
    QTableWidget* m_table = nullptr;
    QLabel* m_lyricsTimeLabel = nullptr;
    QLabel* m_lyricsStatusLabel = nullptr;
    QPushButton* m_lyricsPlayButton = nullptr;
    QPushButton* m_setNowButton = nullptr;
    QVector<QPushButton*> m_nudgeButtons;
    QPushButton* m_lyricsSaveButton = nullptr;
};

}
