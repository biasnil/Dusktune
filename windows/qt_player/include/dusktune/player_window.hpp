#pragma once

#include <QWidget>
#include "dusktune/audio_engine.hpp"
#include "dusktune/playback_queue.hpp"
#include "dusktune/music_library.hpp"
#include "dusktune/wallpaper_library.hpp"
#include "dusktune/lyrics_provider.hpp"
#include "dusktune/discord_presence.hpp"
#include "dusktune/song_data.hpp"
#include "dusktune/smart_playlists.hpp"
#include "dusktune/theme.hpp"
#include "dusktune/visualizer_media.hpp"
#include "dusktune/radio_page.hpp"
#include "dusktune/media_mux.hpp"
#include "dusktune/song_edges.hpp"
#include "dusktune/audiobooks.hpp"
#include <QFont>
#include <QPointer>
#include <QSet>
#include <QThreadPool>
#include <functional>
#include <memory>
#include <optional>

class QTabWidget;
class QStackedWidget;
class QLineEdit;
class QListWidget;
class QLabel;
class QSlider;
class QPushButton;
class QCheckBox;
class QComboBox;
class QTimer;
class QNetworkAccessManager;
class QNetworkReply;
class QCloseEvent;
class QEvent;
class QResizeEvent;
class QScrollArea;
class QSettings;
class QAction;
class QDragEnterEvent;
class QDropEvent;
class QSystemTrayIcon;
class QAbstractButton;
class QProgressBar;
class QThread;
class QFrame;
class QHBoxLayout;
class QVBoxLayout;
class QListWidgetItem;
class QMenu;
class QButtonGroup;
class QBoxLayout;

namespace dusktune {

namespace sync {
class SyncSection;
class SyncService;
}

class ManualTagDialog;
class VideoBackgroundWidget;
class UpNextPanel;
class UpdateChecker;
class VisualizerWidget;
class AccentSettings;
class VisualizerStyleGrid;
class CardListWidget;
class WindowsMediaControls;
class CoverCache;
class TracksTable;
class TracksTableDelegate;
class SelectionActionBar;
class AlphabetIndex;
class AlbumGrid;
class AlbumPanel;
class MostPlayedList;
class ClickableWidget;
class WebImageCache;
class PodcastDirectoryPage;
class AudiobooksPage;
class AudiobookDialog;
class LinkDownloadDialog;
struct SettingsCard;
class DeviceSoundController;
class OutputDeviceMonitor;
struct DeviceSound;

class PlayerWindow : public QWidget
{
    Q_OBJECT

public:
    explicit PlayerWindow(QWidget* parent = nullptr);
    ~PlayerWindow() override;

    void showFromTray(); // also when Dusktune is started again

protected:
    void closeEvent(QCloseEvent* event) override;
    bool nativeEvent(const QByteArray& eventType, void* message, qintptr* result) override; // the taskbar buttons
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override; // music files play, folders join the library
    void changeEvent(QEvent* event) override; // the video wallpaper and visualizer pause while minimized
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override; // lyrics hover and click-to-seek, and the resizes of a few child widgets

private:
    // Saved settings (hiddenTabs, see saveSettings) and DUSKTUNE_SNAPSHOT depend on this order:
    // a new page goes at the end, before Count. Its line in kPages (window/pages.cpp) does the rest.
    enum class Page
    {
        Albums, Tracks, Artists, Folders, Playlists, Sound, Wallpapers, Settings, Podcasts, Radio, Audiobooks, Sync,
        Count
    };
    static constexpr int kPageCount = static_cast<int>(Page::Count);

    enum class PagePlace
    {
        Library,   // a button with icon and name at the top of the sidebar
        Playlists, // the PLAYLISTS caption over the sidebar's own list
        Tools,     // an icon in the row at the bottom
    };
    enum PageOption
    {
        CanHide = 1, // has a switch in Settings > Visible Tabs
        Titled = 2,  // the window puts the name above it; without this the page has its own header
    };
    struct PageInfo
    {
        Page page;
        const char* name; // English, for tr()
        theme::Icon icon;
        PagePlace place;
        int options; // PageOption
        QWidget* (PlayerWindow::*build)();
        int (*count)(const PlayerWindow&); // the number beside the button (Library only), or null
        void (*shown)(PlayerWindow&);      // each time the page is switched to, or null
    };
    static const PageInfo kPages[kPageCount]; // one line per page, in the sidebar's order
    static const PageInfo& pageInfo(Page page);

    // What m_stack shows: the pages with the sidebar and player bar, or Now Playing.
    enum Screen { LibraryScreen, NowPlayingScreen };

    // A group for each file, relative to qt_player/src.

    // The window itself: start, exit, events, shortcuts, the update tick (player_window.cpp)
    void saveBeforeExit();          // queue, settings, play counts... once, from closeEvent or aboutToQuit
    void setupShortcuts();
    void showToast(const QString& message);
    void updatePlayback();

    // Windows: media controls, taskbar buttons, tray icon, notifications (window/windows_integration.cpp)
    void setupWindowsIntegration();
    void notifySongStarted(const TrackInfo& info, const QByteArray& coverArt);

    // The list of pages, and switching between them (window/pages.cpp)
    void buildPages();
    QWidget* wrapPage(const QString& title, QWidget* content); // for Titled pages: the name above, and the side margins
    QPushButton* navButton(Page page) const { return m_navButtons[static_cast<int>(page)]; }
    Page currentPage() const;
    void showPage(Page page);
    void setPageVisible(Page page, bool visible); // Settings > Visible Tabs
    void onTabChanged(int index); // checks the page's sidebar button and runs its `shown`

    // Sidebar and search (window/sidebar.cpp)
    QWidget* buildSidebar();
    void addSidebarSearch(QVBoxLayout* sidebar);
    void addLibraryButtons(QVBoxLayout* sidebar, QButtonGroup* group);
    void addSidebarPlaylists(QVBoxLayout* sidebar, QButtonGroup* group);
    void addToolRow(QVBoxLayout* sidebar, QButtonGroup* group);
    void setSidebarCompact(bool compact); // icon-only rail for small windows
    void fitSidebarToWindow();
    void focusSearch();                   // Ctrl+F and the compact sidebar's Search button
    void applySearchFilter(const QString& text);
    void updateNavCounts();       // the counts beside the Library buttons

    // Player bar (window/player_bar.cpp)
    QWidget* buildPlayerBar();
    QWidget* buildBarSong();
    void addBarTransport(QHBoxLayout* bar);
    QWidget* buildBarTools();
    void fitBarsToWindow();               // tighter player bar and Now Playing in a small window
    void fitTimeLabels();                 // room for "1:02:03" beside both seek bars
    void applyElidedMiniTitle(); // cut to fit; unlike Now Playing's title it never scrolls

    // Now Playing (window/now_playing.cpp)
    QWidget* buildNowPlayingPage();
    void addNowPlayingTop(QVBoxLayout* page);
    void showChaptersMenu();
    QWidget* buildNowPlayingSong();
    void setupTitleMarquee();
    void addNowPlayingDock(QVBoxLayout* page);
    void addNowPlayingSeekBar(QVBoxLayout* dock);
    QWidget* buildNowPlayingVolume();
    QWidget* buildUpNextCard();
    void toggleFullScreen();
    void showNowPlayingMenu(const QPoint& globalPos);                      // right-click on Now Playing
    void updateNowPlayingUi(const TrackInfo& info);
    void updatePlayingFrom(); // Now Playing's "Playing from album / X" line
    void updateUpNextCard();  // Now Playing's "Up next" card: the track after this one
    void updateAmbientBackground(const QByteArray& coverArt, const QString& seed); // Now Playing's backdrop
    void showCoverPlaceholders(); // generated art in both cover slots, for a song without a cover
    void resetTitleMarquee(const QString& title); // works out whether the title needs to scroll
    void applyElidedTitleText(); // the title cut to fit, while it isn't scrolling

    // Theme and icons (window/appearance.cpp)
    void setThemeMode(int mode);  // 0 = System, 1 = Light, 2 = Dark
    void toggleTheme();
    void applyTheme();          // palette, stylesheet and every painted icon, for m_darkMode
    void refreshIcons();
    void updatePlayPauseIcons(); // also tells Windows' media controls and the tray menu
    void updateVolumeIcons();

    // Tracks page (window/tracks_page.cpp)
    QWidget* buildTracksTab();
    void addTracksHeader(QVBoxLayout* page);
    void addScanBar(QVBoxLayout* page);
    void addTracksFilters(QVBoxLayout* page);
    void buildTracksTable();
    QWidget* buildEmptyLibrary();
    void addTracksOverlays(QWidget* page);
    void refreshTracksTable();
    void fitTracksColumns(); // Title and Album share what the fixed columns leave
    void applyTracksFilter();     // search + filter pill + Genre / Year
    void updateTracksHeader();    // counts line, and which state shows (songs / empty / scanning)
    void updateSelectionBar();
    void layoutTracksOverlays();  // the selection bar and the A-Z index float over the page
    void sortTracksBy(int column);
    void updateSortLabel();
    void showTracksSortMenu(const QPoint& globalPos);
    void showTracksValueFilterMenu(bool genre); // the Genre / Year dropdowns
    void updateAlphabetIndex();
    void jumpToLetter(QChar letter);
    QString tracksRowPath(int row) const;
    QVector<TrackInfo> visibleTracks() const; // the rows shown, in order
    QVector<TrackInfo> selectedTracks() const; // Tracks table selection, in on-screen order
    QString selectedTrackPath() const;
    void playTracksTableRow(int row); // the visible rows as the queue, starting at `row`
    void shuffleTracks(const QVector<TrackInfo>& tracks, const QString& context);

    // Right-click menus of songs, albums, artists and playlists (window/track_menus.cpp)
    void showTrackContextMenu(const QPoint& pos);
    void enableTracksMenu(QListWidget* list, bool playlistRows); // hooks showTracksMenu up to a list's right-click
    // For anything that stands for a list of tracks (album, artist, playlist); `extra` adds more actions at the end.
    void showTracksMenu(const QPoint& globalPos, const QStringList& paths, const QString& name,
                        const std::function<void(QMenu&)>& extra = {});
    void addToPlaylistMenu(QMenu& menu, const QVector<TrackInfo>& tracks); // "Add to Playlist" > ... / New Playlist...

    // Albums and Artists pages (window/albums_artists.cpp)
    QWidget* buildAlbumsTab();
    QWidget* buildArtistsTab();
    void refreshAlbumsAndArtists();
    void openAlbum(int index); // -1 closes the panel
    void showAlbumsSortMenu();
    void showArtist(const QString& name);
    void openGroupTracks(const QString& title, const QStringList& paths);
    void updatePlayingMarks();    // the playing song's accent in the library views

    // Folders page and library scan (window/folders.cpp)
    QWidget* buildFoldersTab();
    void addFolder();
    void removeFolder(const QString& dir);
    void setFolderIsPodcast(const QString& dir, bool podcast);
    void refreshFoldersList();
    void refreshLibrary(); // same as startLibraryScan()
    // Runs on a worker thread and only reads the tags of new or changed files.
    // A request while one is running queues one more scan.
    void startLibraryScan();
    void onLibraryScanProgress(int done, int total);
    void onLibraryScanFinished(const MusicLibrary::ScanResult& scanned);
    void watchMissingFolders();

    // Playlists, smart playlists, .m3u (window/playlists.cpp)
    QWidget* buildPlaylistsTab();
    void refreshPlaylistsList();
    QPixmap playlistArt(const PlaylistData& playlist, int size); // 2x2 cover mosaic, or generated art
    void updatePlaylistIcons(); // once covers read in the background are in
    void activatePlaylistItem(QListWidgetItem* item); // a row of either playlist list: open it
    // New Playlist / New Smart Playlist / Import .m3u, below `anchor` (or at `at`, in its coordinates).
    void showNewPlaylistMenu(QWidget* anchor, QPoint at = QPoint(-1, -1));
    void openCreatePlaylistDialog();
    void openPlaylistTracks(int playlistIndex);
    void deletePlaylistAt(int index);                                      // asks first
    const SmartPlaylist* smartPlaylist(const QString& id) const;
    QVector<TrackInfo> smartPlaylistTracks(const SmartPlaylist& playlist) const;
    void openSmartPlaylist(const QString& id);
    void editSmartPlaylist(const QString& id); // empty id = a new one
    void deleteSmartPlaylist(const QString& id);
    void importM3u();
    void exportM3u(const QString& name, const QVector<TrackInfo>& tracks);

    // Podcasts page: folders marked Podcast, kept apart from the music (window/podcasts.cpp)
    QWidget* buildPodcastsTab();
    void podcastsShown();                 // the page was switched to
    void refreshPodcasts();               // the shows list, and the open show's episodes
    void openPodcastShow(const QString& name);
    void showPodcastEpisodeMenu(const QPoint& pos);
    bool isPodcast(const QString& path) const { return m_library.isPodcast(path); }

    // Radio, Download from link, missing covers (window/online.cpp)
    QWidget* buildRadioTab();
    void playStation(const RadioStation& station);
    void showStreamTitle(); // the station's current song, on the player bar, Now Playing and Windows' controls
    void openLinkDownload();
    void updateKnownArtists(); // the library's, for telling the artist from the title there
    void previewSounding(bool sounding);
    void openMissingCovers(); // Settings > Library > Find missing covers

    // Editing songs: tags, covers, MusicBrainz, the song editor (window/tagging.cpp)
    // These act on `path`, or (empty) the Tracks list's selected row.
    void openManualTagDialog(QString path = QString());
    void openChangeCoverDialog(QString path = QString());
    void openSongEditor(const QString& path); // Edit This Song: cut, trim, volume, lyric timing
    // Runs `write` while the engine lets go of the file, then reloads it at the same position:
    // rewriting a file that's playing fails on Windows or corrupts playback.
    bool writeTrackFile(const QString& path, const std::function<bool()>& write);
    void afterTrackFileWritten(const QString& path); // refreshes the library views and Now Playing
    // With `targetDialog` (its "Fill from internet") the result goes into its fields, never straight to disk.
    void lookupSelectedTrackOnMusicBrainz(ManualTagDialog* targetDialog = nullptr, QString path = QString());
    void handleMusicBrainzReply(QNetworkReply* reply, const QString& path,
                                bool forManualDialog, QPointer<ManualTagDialog> targetDialog);

    // Lyrics: the cache, then LRCLIB, Musixmatch, a local .lrc/.txt (window/lyrics.cpp)
    QWidget* buildLyricsPanel(); // Now Playing's right side
    void showLyricsTimingMenu();
    void fetchLyricsFor(const TrackInfo& info);
    void fetchFromLrclib(const TrackInfo& info, const QString& path);
    void fetchFromMusixmatch(const TrackInfo& info, const QString& path);
    void applyFallbackOrClearLyrics(const QString& path);
    void setLyricsOffset(int offsetMs);
    void updateLyricsOffsetUi();
    void setLyricsPlaceholder(const QString& text); // "Loading lyrics..." / "No lyrics found."
    // Populates m_lyricsList, and m_syncedLyrics if synced; `source` ("LRCLIB"...) labels it.
    void setLyricsContent(const QString& rawText, bool synced, const QString& source = QString());
    void updateSyncedLyricsHighlight(float cursorSeconds); // every tick while the lyrics are synced
    void updateLyricsPadding(); // the padding rows: half the lyrics list's height

    // Visualizer and video wallpapers (window/visualizer_wallpaper.cpp)
    void setVisualizerOn(bool on);
    void updateVisualizerActive(); // runs only while it's on screen
    void updateVisualizerForTrack(const TrackInfo& info, const QByteArray& coverArt);
    void openVisualizerMediaDialog();
    QWidget* buildWallpapersTab();
    void updateWallpaperForTrack(const TrackInfo& info);
    void refreshGlobalWallpaperLabel();
    void chooseGlobalWallpaper();
    void clearGlobalWallpaper();
    void refreshWallpaperEntriesList();
    void addWallpaperEntry();
    void editWallpaperEntryTracks();
    void removeSelectedWallpaperEntry();

    // Queue, Up Next, next / previous, shuffle and repeat (window/queue.cpp)
    // `context`: where playback started, for Up Next's "Next From". `startAt` < 0: where a long track, episode or book was left.
    void setQueueAndPlay(const QVector<TrackInfo>& queue, int startIndex, const QString& context = QString(), float startAt = -1.0f);
    void next(bool fromAutoAdvance);
    void previous();
    void cycleShuffleMode();
    void cycleRepeatMode();
    void updateShuffleRepeatLabels(); // on the player bar and Now Playing
    void settleHandOff(); // before what plays next changes: finish an audible crossfade, drop an unheard one
    void playNextTracks(const QVector<TrackInfo>& tracks);
    void addTracksToQueue(const QVector<TrackInfo>& tracks);
    void setUpNextVisible(bool visible);
    void refreshUpNext(); // the panel only while it's open; Now Playing's "Up next" card always
    void saveQueueAsPlaylist();
    void recordHistory(const TrackInfo& track); // each track that starts playing, for Up Next's History
    void saveQueueState();    // queue.json next to Dusktune.ini, on exit
    void restoreQueueState(); // ...and back on launch, paused where it was

    // Playback: loading, play / pause, seeking, volume, A-B repeat, sleep timer, play counts (window/playback.cpp)
    void openFile();
    void openStreamAndPlay(const TrackInfo& info, bool autoplay);
    // autoplay = false loads it paused; startAt >= 0 replaces the resume point and Smart Transitions' trimmed start.
    // A station comes back here with `preopened`, from openStreamAndPlay. False if it couldn't be opened.
    bool loadTrack(const TrackInfo& info, bool autoplay = true, float startAt = -1.0f, ma_data_source* preopened = nullptr);
    void play();
    void pause();
    void stop();
    void togglePlayPause();
    void setControlsEnabled(bool enabled);
    void seekBySeconds(float deltaSeconds);
    void seekTo(float seconds, bool here = false); // `here`: never the phone's. Drops a crossfade in progress
    void seekToSliderValue();
    void updateDiscordPresence(); // re-sends title + elapsed time; no-op unless enabled and playing
    void applyVolume();
    void adjustVolume(int delta);
    void toggleMute();
    void toggleReplayGain();
    void cycleAbRepeat();   // off -> A set -> looping A to B -> off
    void clearAbRepeat();
    void updateAbButton();
    void openSleepTimerMenu();
    void setSleepTimer(int minutes); // 0 = off, -1 = end of the current track
    void updateSleepTimer(float cursor, float end); // per tick: fires the timer, fades the volume out
    void rememberLongTrackPosition(); // saves (or clears) where a 10 min+ track was left
    void countPlayIfDue(float cursor, float length); // once half the song (at most 4 min) has been heard
    void toggleLoved();
    void updateLoveButton();

    // Crossfade and gapless hand-off, lined up near the end of a track (window/crossfade.cpp)
    // Gapless, on the exact sample: crossfade off, audiobooks, or the same album under Smart Transitions.
    void abortCrossfade(); // in the engine and in the queue
    const SongAnalysis* analysisOf(const TrackInfo& track) const; // null for audiobooks, and until analysis has unlocked Smart Options
    float trackBegin(const TrackInfo& track) const; // Smart Transitions: where the audio starts (silence skipped)
    float trackEnd(const TrackInfo& track, float length) const; // ...and where it ends
    void prepareHandOff(float cursor, float end);
    void startHandOff(bool gapless, float fadeLength);
    void updateCrossfadeProgress(float cursor, float end);
    float baseVolumeFor(float replayGainDb) const;
    void finalizeCrossfade();

    // Sound page: equalizer, effects, headphones, a sound per output device (window/sound_page.cpp)
    QWidget* buildSoundTab(); // Equalizer | Effects | Headphones
    QWidget* buildEffectsPage();
    QWidget* buildHeadphonesPage();
    QWidget* buildEqualizerTab();
    QWidget* buildEqualizerSection();
    void applyEqPreset(int index);
    void onEqEnabledToggled(bool checked);
    void onEqBandChanged(int bandIndex, int sliderValue);
    void onEqPostGainChanged(int sliderValue);
    void resetEqualizer();
    void setupDeviceSound(QVBoxLayout* page);
    void checkOutput(); // the output device may have changed or stopped
    void readEqInto(DeviceSound& sound) const;
    void applyEqFrom(const DeviceSound& sound);

    // Settings page (window/settings_page.cpp)
    QWidget* buildSettingsTab();
    void addChevronRow(const SettingsCard& card, const QString& text, const std::function<void()>& onClick);
    // A switch for `value`, saved under `key` with the other settings. What `value` starts as is the default.
    void addSavedSwitch(const SettingsCard& card, const QString& text, const char* key, bool& value,
                        const std::function<void()>& changed = {});
    // The page's cards, in its order.
    void addLibrarySettings(QVBoxLayout* page);
    void addAnalyzeRow(const SettingsCard& card);
    void addDetectGenresRow(const SettingsCard& card);
    void addSyncSettings(QVBoxLayout* page);
    void addSmartSettings(QVBoxLayout* page);
    void addAppearanceSettings(QVBoxLayout* page);
    void addPlaybackSettings(QVBoxLayout* page);
    void addWindowsSettings(QVBoxLayout* page);
    void addWallpaperSettings(QVBoxLayout* page);
    void addVisualizerSettings(QVBoxLayout* page);
    void addLyricsSettings(QVBoxLayout* page);
    void addDiscordSettings(QVBoxLayout* page);
    void addLinkDownloadSettings(QVBoxLayout* page);
    void addVisibleTabsSettings(QVBoxLayout* page);
    void addAboutSettings(QVBoxLayout* page);
    static QLabel* sectionHeader(const QString& text);
    void updateLibraryStatsUi();  // the counts, and the Analyze and Detect Genres rows
    void updateAnalysisProgressUi(); // just the Analyze row
    void startGenreDetection();
    void updateGenreProgressUi();
    void updateSmartOptionsUi();  // locks/unlocks the Smart Options switches
    void startAnalysis();
    void onAnalysisFinished(bool completed);
    void updateSmartOrder();      // Harmonic Shuffle on/off -> the queue's smart-shuffle order
    void openDuplicates();

    // Settings: language and About (window/language_about.cpp)
    void onLanguageChosen(int index); // saves it, then offers to restart (the language is set at startup)
    void restartApp();                // closes (saving everything, like quitting) and starts again
    void updateVersionUi();           // About > Version: the update check's state
    void showUpdateNotice(const QString& version, const QString& url); // the automatic check found one
    void reportProblem();             // an email with the app and Windows versions filled in
    void openTextPage(const QString& title, const QString& markdown);
    QString acknowledgementsMarkdown() const;

    // The settings file, %APPDATA%\Dusktune\Dusktune.ini (window/settings_storage.cpp)
    void loadSettings();
    void saveSettings();
    static void savePlaylists(QSettings& settings, const QVector<PlaylistData>& playlists);

    // Audiobooks (player_audiobooks.cpp)
    QWidget* buildAudiobooksTab();         // the store, the books and the Audiobooks page's signals
    const Audiobook* playingBook() const;  // nullptr = not a book, or not read yet
    bool isBookQueued(const Audiobook& book) const;
    void queueWholeBook(const Audiobook& book); // the list held only some of its files (new ones arrived, or an old saved queue)
    BookProgress bookProgress(const Audiobook& book) const;
    void playBook(const Audiobook& book);  // continues it
    void playBookAt(const Audiobook& book, const QString& path, double seconds); // a chapter or a bookmark
    bool stepChapter(bool forward);        // Next / Previous inside a book; false = go to another file
    float partStart() const;               // where a file of the list being moved to starts (loadTrack's startAt)
    void noteBookPart();                   // a file just started: its book continues there
    void rememberBookPosition(const QString& path, float position, float length);
    void updateBookUi();                   // Now Playing's chapter and bookmark buttons
    void openBookDialog(const Audiobook& book);
    void addBookmark();

    // Skip silence (skip_silence.cpp)
    void addSkipSilenceCard(QVBoxLayout* page);
    bool skipsSongSilence(const TrackInfo& track) const;
    void findSongEdges(const TrackInfo& track); // has them looked up in the background, if they're needed
    std::optional<SongEdges> songEdges(const TrackInfo& track) const; // only while its silence is skipped
    bool skipOpeningSilence(); // seeks to the first sound if the song is still before it
    float secondsLeft(float cursor, float end) const; // of listening until `end`, with a podcast's skipped pauses gone

    // Sync: the library (sync/player_sync_library.cpp)
    void setupSyncLibrary();   // answers the sync engine: scans, copied songs, merged lists
    void syncLibraryChanged(); // songs, tags, Loved or playlists changed: hands the engine a new copy, a moment later
    void giveSyncLibrary(int look); // the copy itself; `look` answers the engine's question (0 = none)
    void syncScanStarted();
    void syncScanFinished();
    void addSyncFolder();    // SyncMusicFolder() joins the library with its first song
    void mergeSyncedLists(); // Loved songs and playlists from the phone: only ever adds
    void saveSyncChanges();  // folders and playlists, right after Sync changed them

    // Sync: playing across two devices (sync/player_sync.cpp). Without a paired phone all of these do nothing.
    QWidget* buildSyncTab();
    void setupSyncPlayer();
    // The user's own buttons, keys and songs, while they belong to the phone; true = it got them.
    bool syncToggle();
    bool syncPlay();
    bool syncPause();
    bool syncNext(bool fromAutoAdvance);
    bool syncPrevious();
    bool syncSeek(float seconds);
    bool syncSeekBy(float deltaSeconds);
    bool syncCycleShuffle();
    bool syncCycleRepeat();
    bool syncChose(const QVector<TrackInfo>& queue, int index);
    bool syncSendsButtons() const;
    void syncVolumeMoved();                             // the slider sets the phone's volume while the phone is the target
    bool syncHandsOver(const TrackInfo& info) const;    // the song loads here, paused, and plays on the phone
    void syncHandOver();
    void syncMoved();                                   // another song, a jump, play or pause
    bool syncTick();                                    // true: the bars show the phone's player
    bool syncFollowTick();                              // true: this PC plays what the phone leads, nothing moves on by itself
    bool syncLeading() const;
    bool syncQuiet() const;                             // the phone asked for it: no dialogs
    bool syncShowsOther() const;
    bool syncPlayingFrom();                             // Now Playing's "PLAYING ON"
    void syncShowOther();                               // draws the phone's song again over what was just drawn
    void syncBeforeExit();                              // the saved queue is the user's own
    bool isSounding() const;                            // here, or on the phone while it's shown
    int ownVolume() const;                              // this PC's, whatever the slider shows
    PlaybackQueue& userQueue();                         // the user's own, also while it's put aside
    ShuffleMode shownShuffleMode() const;
    RepeatMode shownRepeatMode() const;
    QString shownPath() const;                          // the song the library marks as playing
    void updatePlayOnButtons();
    void showPlayOnMenu(QWidget* anchor);

private:
    AudioEngine m_engine;
    PlaybackQueue m_queue;
    MusicLibrary m_library;
    WallpaperLibrary m_wallpaperLibrary;
    DiscordPresence m_discordPresence;

    bool m_seeking = false;
    bool m_wasAtEnd = false;
    bool m_darkMode = true;
    bool m_replayGainEnabled = true;
    bool m_videoWallpaperEnabled = true;
    float m_currentReplayGainDb = 0.0f;

    bool m_crossfadeEnabled = false;
    int m_crossfadeSeconds = 5;
    bool m_gaplessHandOff = false;  // the in-progress "crossfade" is a gapless hand-off (no fade)
    float m_fadeLength = 5.0f;      // this crossfade's length (Smart Transitions can stretch it to the outro)
    float m_fadeProgress = 0.0f;    // how far it has got, 0..1
    bool m_handOffBlocked = false;  // the next track failed to preload: just advance at the end

    int m_themeMode = 2;            // 0 = System, 1 = Light, 2 = Dark
    bool m_analysisCompleted = false; // an analysis run finished once: unlocks Smart Options
    bool m_smartTransitions = false;
    bool m_beatMatchedCrossfade = false;
    bool m_skipSilencePodcasts = false;
    bool m_skipSilenceSongs = false;
    std::unique_ptr<SongEdgeFinder> m_songEdges;
    bool m_harmonicShuffle = false;
    bool m_sleepFadeOut = true;
    bool m_rememberLongTracks = true;

    int m_sleepMinutes = 0;          // 0 = off, -1 = end of track, else minutes
    qint64 m_sleepDeadlineMs = 0;    // when a minutes timer fires (ms since epoch)
    float m_sleepVolumeFactor = 1.0f; // the sleep fade-out, folded into baseVolumeFor()
    int m_tickCount = 0;

    SongDataStore* m_songData = nullptr;
    LibraryAnalyzer* m_analyzer = nullptr;
    GenreAnalyzer* m_genreAnalyzer = nullptr;
    QPushButton* m_genreButton = nullptr;      // Settings > Library > Detect Genres
    QPushButton* m_genreStopButton = nullptr;
    QProgressBar* m_genreProgress = nullptr;
    QLabel* m_genreStatusLabel = nullptr;

    QVector<SmartPlaylist> m_smartPlaylists; // the user's own (the built-in ones aren't stored)

    int m_lyricsOffsetMs = 0;              // the playing song's, + shows the lines later
    QWidget* m_lyricsOffsetRow = nullptr;  // the lyrics timing button, shown for synced lyrics only
    QPushButton* m_lyricsTimingButton = nullptr; // "Timing +0.50 s", opens a slider
    bool m_lyricsCentered = false; // synced lyrics or the "No lyrics" note: the line in the middle
    int m_lyricsLead = 0; // padding rows before the first lyric line; 0 until the list is first filled

    QStackedWidget* m_podcastsStack = nullptr;  // the shows (0), one show's episodes (1), or the online directory (2)
    PodcastDirectoryPage* m_podcastDirectory = nullptr;
    QButtonGroup* m_podcastModes = nullptr;     // On this PC / Subscriptions
    QLineEdit* m_podcastSearch = nullptr;
    bool m_podcastsShownOnce = false; // the first visit with nothing yet shows Top podcasts
    QListWidget* m_podcastShowsList = nullptr;
    QLabel* m_podcastsEmptyLabel = nullptr;
    QListWidget* m_podcastEpisodesList = nullptr;
    QLabel* m_podcastShowTitle = nullptr;
    QPushButton* m_podcastBackButton = nullptr;
    QString m_openPodcastShow;                  // the show whose episodes are shown, if any

    enum class AbState { Off, ASet, Looping };
    AbState m_abState = AbState::Off;
    float m_abA = 0.0f; // seconds
    float m_abB = 0.0f;
    QPushButton* m_abButton = nullptr;

    VisualizerWidget* m_visualizer = nullptr;
    QStackedWidget* m_coverStack = nullptr;   // the cover (0) or the visualizer (1)
    QPushButton* m_visualizerButton = nullptr;
    bool m_visualizerOn = false;
    int m_visualizerStyle = 0;
    VisualizerStyleGrid* m_visualizerStyleGrid = nullptr;
    VisualizerMediaLibrary m_visualizerMedia;

    QThread* m_scanThread = nullptr;
    std::shared_ptr<std::atomic<bool>> m_scanCancel;
    bool m_scanPending = false;
    QTimer* m_missingTimer = nullptr;   // runs while a library folder can't be reached
    int m_libraryRevision = 0;          // counts changes to the library...
    int m_savedRevision = 0;            // ...and which one library.json holds
    QThreadPool m_background;           // library.json and playlist covers, one at a time
    QWidget* m_scanBar = nullptr;       // "Loading library... N of M" under the Tracks header
    QLabel* m_scanLabel = nullptr;
    QProgressBar* m_scanProgress = nullptr;
    QLabel* m_scanPercentLabel = nullptr;

    CoverCache* m_covers = nullptr;
    WebImageCache* m_webImages = nullptr; // logos and covers from the web (Radio, podcasts, audiobooks)
    RadioPage* m_radioPage = nullptr;
    AudiobooksPage* m_audiobooksPage = nullptr;
    class HeadphoneSection* m_headphoneSection = nullptr; // Sound > Headphones: the AutoEq correction
    QVector<ChapterMark> m_chapters; // the playing file's (audiobooks); Now Playing's Chapters menu
    int m_currentChapter = -1;
    QPushButton* m_chaptersButton = nullptr;
    QPushButton* m_bookmarkButton = nullptr;
    AudiobookLibrary* m_bookLibrary = nullptr;
    AudiobookStore* m_bookStore = nullptr;
    QPointer<AudiobookDialog> m_bookDialog; // chapters and bookmarks, while it's open
    QPushButton* m_downloadLinkButton = nullptr; // sidebar tool row
    LinkDownloadDialog* m_linkDialog = nullptr;  // made on first use, kept (downloads carry on while it's closed)
    bool m_previewSounds = false;      // a search result's preview: the music waits
    bool m_resumeAfterPreview = false; // it was playing, and nobody touched it since
    QString m_pausedForPreview;        // what goes on then
    RadioStation m_currentStation;
    QString m_lastStreamTitle;
    int m_streamOpenGeneration = 0; // a station still connecting is dropped once something else is picked
    QWidget* m_tracksPage = nullptr;
    TracksTableDelegate* m_tracksDelegate = nullptr;
    QStackedWidget* m_tracksStack = nullptr; // the table (0) or the empty library (1)
    QLabel* m_tracksSubtitle = nullptr;
    QPushButton* m_shuffleAllButton = nullptr;
    QPushButton* m_playAllButton = nullptr;
    QWidget* m_filterRow = nullptr;
    QButtonGroup* m_filterGroup = nullptr;
    QPushButton* m_genreFilterButton = nullptr;
    QPushButton* m_yearFilterButton = nullptr;
    QLabel* m_sortLabel = nullptr;
    AlphabetIndex* m_alphabetIndex = nullptr;
    SelectionActionBar* m_selectionBar = nullptr;
    QLabel* m_emptyTile = nullptr;
    QPushButton* m_emptyAddFolderButton = nullptr;
    QPushButton* m_emptyOpenFileButton = nullptr;
    enum class TracksFilter { All, Loved, NeverPlayed, RecentlyAdded };
    TracksFilter m_tracksFilter = TracksFilter::All;
    QString m_genreFilter; // empty = every genre
    int m_yearFilter = 0;  // 0 = every year

    struct AlbumInfo
    {
        QString name;
        QString artist;   // the most common one among its songs
        int year = 0;
        qint64 addedMs = 0;
        double seconds = 0.0;
        QStringList paths; // in file order
    };
    QVector<AlbumInfo> m_albums; // as the grid shows them
    AlbumGrid* m_albumGrid = nullptr;
    AlbumPanel* m_albumPanel = nullptr;
    QScrollArea* m_albumsScroll = nullptr;
    QLabel* m_albumsSubtitle = nullptr;
    QPushButton* m_albumSortButton = nullptr;
    int m_albumSort = 0; // 0 = Recently added, 1 = Title, 2 = Artist, 3 = Year

    QMap<QString, QStringList> m_artistPaths;
    QLabel* m_artistsSubtitle = nullptr;
    QString m_selectedArtist;
    QLabel* m_artistAvatar = nullptr;
    QLabel* m_artistName = nullptr;
    QLabel* m_artistMeta = nullptr;
    QPushButton* m_artistPlayButton = nullptr;
    QPushButton* m_artistShuffleButton = nullptr;
    QLabel* m_mostPlayedCaption = nullptr;
    MostPlayedList* m_mostPlayed = nullptr;
    AlbumGrid* m_artistAlbums = nullptr;
    QVector<AlbumInfo> m_artistAlbumInfos;
    QVector<TrackInfo> m_artistTopTracks; // what Most Played shows
    QPushButton* m_refreshLibraryButton = nullptr;

    QString m_queueContext;            // "Next From ..." in Up Next
    QVector<TrackInfo> m_playHistory;  // played tracks, oldest first, current last (capped)
    UpNextPanel* m_upNextPanel = nullptr;
    QPushButton* m_queueButton = nullptr;    // player bar: shows/hides Up Next
    ClickableWidget* m_upNextCard = nullptr; // Now Playing: the next track; opens Up Next
    QLabel* m_upNextCover = nullptr;
    QLabel* m_upNextText = nullptr;
    QLabel* m_upNextIcon = nullptr;
    QLabel* m_playingFromCaption = nullptr;  // Now Playing: "PLAYING FROM ALBUM"
    QLabel* m_playingFromName = nullptr;     // ...over the album / playlist name
    QLabel* m_lyricsSourceTag = nullptr;     // "Synced · LRCLIB"
    QLabel* m_toast = nullptr;               // "X plays next." confirmation
    QTimer* m_toastTimer = nullptr;
    int m_videoWallpaperOpacityPercent = 100; // 100 = fully visible
    int m_volumeBeforeMute = 100;

    QString m_musixmatchApiKey;
    QLineEdit* m_musixmatchApiKeyEdit = nullptr;
    bool m_discordPresenceEnabled = false;
    QString m_discordClientId;
    QAbstractButton* m_discordPresenceCheckbox = nullptr;
    QLineEdit* m_discordClientIdEdit = nullptr;
    QListWidget* m_lyricsList = nullptr;
    QFont m_lyricsBaseFont;
    QVector<SyncedLyricLine> m_syncedLyrics; // empty unless the current lyrics are time-synced
    int m_lastLyricsLineIndex = -1; // a tick on the same line restyles nothing; -2 forces it
    int m_hoveredLyricsLineIndex = -1; // the synced line under the mouse, -1 = none

    QNetworkAccessManager* m_network = nullptr;
    bool m_musicBrainzLookupInFlight = false; // one at a time: MusicBrainz allows about one request a second

    QTabWidget* m_tabs = nullptr; // its tab bar is hidden: the sidebar switches pages
    QVector<QPushButton*> m_navButtons; // one per page, by its number in Page (nav, tool row, or the Playlists caption)
    QVector<QLabel*> m_navCounts;       // ...the count beside a checked nav button (null where there's none)
    QLabel* m_libraryCaption = nullptr;
    QFrame* m_toolRow = nullptr;        // the Tools pages, Download from link and Open File, pinned at the bottom
    QBoxLayout* m_toolRowLayout = nullptr;
    QFrame* m_sidebar = nullptr;
    QVBoxLayout* m_sidebarLayout = nullptr;
    int m_sidebarSpacerIndex = -1;
    QLabel* m_brandLabel = nullptr;
    QWidget* m_playlistsSection = nullptr;
    bool m_sidebarCompact = false;
    bool m_upNextOpen = false;
    QPushButton* m_railPlaylistsButton = nullptr; // the compact sidebar's own: Playlists' caption is hidden there
    QPushButton* m_railSearchButton = nullptr;
    QVBoxLayout* m_searchSlot = nullptr;          // m_searchBar's place in the sidebar...
    QHBoxLayout* m_tracksSearchSlot = nullptr;    // ...and in Tracks' header, while the sidebar is compact
    bool m_barsNarrow = false;
    bool m_barsLow = false;
    QWidget* m_barLeft = nullptr;
    QWidget* m_barRight = nullptr;
    QHBoxLayout* m_nowPlayingMain = nullptr;
    QVBoxLayout* m_nowPlayingDock = nullptr;
    QHBoxLayout* m_nowPlayingTransport = nullptr;
    QListWidget* m_sidebarPlaylistsList = nullptr;
    QPushButton* m_newPlaylistButton = nullptr;
    QAction* m_searchIconAction = nullptr;
    QStackedWidget* m_stack = nullptr;
    VideoBackgroundWidget* m_wallpaperWidget = nullptr;
    QWidget* m_nowPlayingPage = nullptr;
    QString m_nowPlayingStyle; // its stylesheet, without the accent (see refreshIcons)
    QLabel* m_ambientBackground = nullptr; // Now Playing's backdrop: the cover blurred and darkened, or generated art
    QLineEdit* m_searchBar = nullptr;
    TracksTable* m_tracksTable = nullptr;
    QListWidget* m_artistsList = nullptr;
    QListWidget* m_foldersList = nullptr;
    CardListWidget* m_playlistsList = nullptr;      // Playlists tab: the user's playlists (cards)
    CardListWidget* m_smartPlaylistsList = nullptr; // ...and the smart ones
    QHash<QString, QPixmap> m_playlistArtCache;
    QSet<QString> m_playlistArtPending; // being read in the background
    WindowsMediaControls* m_windowsMedia = nullptr;
    QSystemTrayIcon* m_tray = nullptr;
    QAction* m_trayPlayAction = nullptr;
    bool m_keepPlayingInTray = false; // closing the window hides it to the tray
    bool m_songNotifications = false;
    bool m_trayHintShown = false;
    bool m_quitting = false;      // the tray's Quit: really close
    bool m_savedForExit = false;
    bool m_startupSettled = false; // no notification for the song restored at start
    QString m_lastNotifiedPath;
    QLabel* m_globalWallpaperLabel = nullptr;
    QListWidget* m_wallpaperEntriesList = nullptr;
    QVector<QAbstractButton*> m_tabVisibilityCheckboxes; // Settings > Visible Tabs: the pages with CanHide, in Page's order

    QVector<QLabel*> m_statValueLabels; // Songs, Albums, Artists, Genres
    QPushButton* m_analyzeButton = nullptr;
    QLabel* m_analyzeStatusLabel = nullptr;
    QProgressBar* m_analyzeProgress = nullptr;
    QPushButton* m_analyzeStopButton = nullptr;
    QWidget* m_smartLockRow = nullptr;
    QAbstractButton* m_smartTransitionsSwitch = nullptr;
    QAbstractButton* m_beatMatchSwitch = nullptr;
    QAbstractButton* m_harmonicShuffleSwitch = nullptr;
    struct SavedSwitch
    {
        const char* key;
        bool* value;
        QAbstractButton* button;
    };
    QVector<SavedSwitch> m_savedSwitches; // see addSavedSwitch
    QVector<QPair<QLabel*, theme::Icon>> m_settingsIcons; // row icons, repainted on theme change
    QComboBox* m_themeCombo = nullptr;
    AccentSettings* m_accentSettings = nullptr; // pure black and the accent colour
    QComboBox* m_languageCombo = nullptr; // item data = the language code
    UpdateChecker* m_updateChecker = nullptr;
    QPushButton* m_versionButton = nullptr;      // About > Version: click to check for updates
    QLabel* m_versionStatusLabel = nullptr;      // "Checking..." / "You have the latest version." / ...
    QPushButton* m_downloadUpdateButton = nullptr; // shown while a newer version is available
    QAbstractButton* m_autoUpdateSwitch = nullptr;
    QAbstractButton* m_replayGainSwitch = nullptr;
    QPushButton* m_sleepButton = nullptr;
    QPushButton* m_loveButton = nullptr;  // Now Playing: Loved heart
    QPushButton* m_miniLoveButton = nullptr; // the player bar's heart
    QString m_countedPath;                // the playing track, once its play has been counted

    QAbstractButton* m_crossfadeCheckbox = nullptr;
    QLabel* m_crossfadeLabel = nullptr;
    QSlider* m_crossfadeSlider = nullptr;
    QAbstractButton* m_videoWallpaperCheckbox = nullptr;
    QSlider* m_videoWallpaperOpacitySlider = nullptr;

    QCheckBox* m_eqEnabledCheckbox = nullptr;
    QComboBox* m_eqPresetCombo = nullptr;
    QVector<QSlider*> m_eqBandSliders;   // one per AudioEngine::kEqBandCount, -150..150 (tenths of a dB)
    QVector<QLabel*> m_eqBandValueLabels;
    QSlider* m_eqPostGainSlider = nullptr; // same range
    QLabel* m_eqPostGainValueLabel = nullptr;
    float m_eqPostGainDb = 0.0f;

    // A separate EQ for each output device
    OutputDeviceMonitor* m_outputMonitor = nullptr;
    DeviceSoundController* m_deviceSound = nullptr;
    QTimer* m_outputCheckTimer = nullptr;
    int m_outputChecksLeft = 0;

    QLabel* m_coverArtLabel = nullptr;
    QLabel* m_titleLabel = nullptr;
    QLabel* m_formatLabel = nullptr;   // the player bar's "Artist · Album" line
    QStackedWidget* m_soundPages = nullptr;
    QButtonGroup* m_soundModes = nullptr;
    QSlider* m_seekSlider = nullptr;
    QLabel* m_timeLabel = nullptr;     // elapsed, left of the seek bar
    QLabel* m_durationLabel = nullptr; // total, right of the seek bar

    QLabel* m_bigCoverArtLabel = nullptr;
    bool m_coverPlaceholderShown = true; // a theme switch repaints it
    QLabel* m_bigTitleLabel = nullptr;
    QScrollArea* m_bigTitleScrollArea = nullptr; // clips the title, and scrolls it when it doesn't fit
    QTimer* m_titleMarqueeTimer = nullptr;
    QString m_titleMarqueeFullText; // uncut; the label alternates between this and a cut one
    QString m_miniTitleFullText; // uncut title for m_titleLabel
    bool m_titleMarqueeNeeded = false; // false: the title fits and never scrolls
    int m_titleMarqueePhase = 0; // 0 = paused with the cut title, 1 = scrolling, 2 = paused at the end
    int m_titleMarqueeTicksRemaining = 0; // for phases 0 and 2
    QLabel* m_bigSubtitleLabel = nullptr;
    QLabel* m_bigFormatLabel = nullptr;
    QSlider* m_bigSeekSlider = nullptr;
    QLabel* m_bigTimeLabel = nullptr;
    QLabel* m_bigDurationLabel = nullptr;
    QPushButton* m_shuffleButton = nullptr;
    QPushButton* m_bigShuffleButton = nullptr;
    QPushButton* m_bigRepeatButton = nullptr;
    QPushButton* m_bigPrevButton = nullptr;
    QPushButton* m_bigPlayButton = nullptr;
    QPushButton* m_bigNextButton = nullptr;
    QPushButton* m_backButton = nullptr;
    QPushButton* m_fullscreenButton = nullptr;
    QPushButton* m_volumeButton = nullptr;
    QPushButton* m_bigVolumeButton = nullptr;
    QPushButton* m_prevButton = nullptr;
    QPushButton* m_playButton = nullptr;
    int m_shownPlayingState = -1;        // what the play buttons show; -1 = repaint them
    QPushButton* m_nextButton = nullptr;
    QPushButton* m_repeatButton = nullptr;
    QSlider* m_bigVolumeSlider = nullptr;
    QPushButton* m_openButton = nullptr;
    QPushButton* m_replayGainButton = nullptr;
    QPushButton* m_bigReplayGainButton = nullptr;
    QPushButton* m_openNowPlayingButton = nullptr;
    QSlider* m_volumeSlider = nullptr;
    QTimer* m_updateTimer = nullptr;

    std::unique_ptr<sync::SyncService> m_sync;
    sync::SyncSection* m_syncSection = nullptr; // the Sync page
    struct SyncedLists
    {
        QStringList loved;
        QVector<PlaylistData> playlists;
    };
    QVector<SyncedLists> m_syncListsWaiting;
    QThreadPool m_syncLibraryPool;        // builds the engine's copy of the library
    QTimer* m_syncLibraryTimer = nullptr;
    bool m_syncLibraryGiven = false;
    bool m_syncScanned = false;           // the first scan since the start is done
    QVector<int> m_syncLooks;             // the engine's questions for a scan that hasn't started...
    QVector<int> m_syncLooksInScan;       // ...and those the running one answers

    struct SyncSide; // this window as sync::LocalPlayer, and what it keeps for that
    std::shared_ptr<SyncSide> m_syncSide;
    QPushButton* m_playOnButton = nullptr; // both shown only with a paired phone
    QPushButton* m_bigPlayOnButton = nullptr;
    QLabel* m_playingOnLabel = nullptr;    // the player bar's "Playing on Pixel 8"
    bool m_barsPlayOn = false;

};

} // namespace dusktune