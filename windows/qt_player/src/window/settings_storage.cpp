#include "dusktune/player_window.hpp"
#include "window_parts.hpp"

#include "dusktune/app_info.hpp"
#include "dusktune/secret_store.hpp"
#include "dusktune/warnings.hpp"
#include "dusktune/widgets/video_background_widget.hpp"
#include "dusktune/widgets/visualizer_style_grid.hpp"
#include "dusktune/widgets/visualizer_widget.hpp"

#include <QCheckBox>
#include <QDir>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QSlider>

// The settings file, %APPDATA%\Dusktune\Dusktune.ini. A new switch needs nothing here: see addSavedSwitch.
namespace dusktune {

void PlayerWindow::loadSettings()
{
    QSettings settings = AppSettings();

    // Older settings only have darkMode: kept as Light/Dark.
    const int themeFallback = settings.value("darkMode", true).toBool() ? 2 : 1;
    setThemeMode(settings.value("themeMode", themeFallback).toInt()); // applies it

    int volume = settings.value("volume", 100).toInt();
    m_volumeSlider->setValue(volume);

    m_replayGainEnabled = settings.value("replayGainEnabled", true).toBool();
    m_replayGainButton->setChecked(m_replayGainEnabled);
    m_bigReplayGainButton->setChecked(m_replayGainEnabled);
    m_replayGainSwitch->setChecked(m_replayGainEnabled);

    m_crossfadeEnabled = settings.value("crossfadeEnabled", false).toBool();
    m_crossfadeCheckbox->setChecked(m_crossfadeEnabled);
    m_crossfadeSlider->setEnabled(m_crossfadeEnabled); // setChecked(false) on an unchecked switch doesn't fire toggled
    m_crossfadeLabel->setEnabled(m_crossfadeEnabled);

    m_crossfadeSeconds = settings.value("crossfadeSeconds", 5).toInt();
    m_crossfadeSlider->setValue(m_crossfadeSeconds);

    for (const SavedSwitch& saved : m_savedSwitches)
    {
        *saved.value = settings.value(saved.key, *saved.value).toBool();
        saved.button->setChecked(*saved.value);
    }

    // Smart Options (locked until an analysis run has finished once).
    m_analysisCompleted = settings.value("analysisCompleted", false).toBool();
    m_smartTransitions = settings.value("smartTransitions", false).toBool();
    m_beatMatchedCrossfade = settings.value("beatMatchedCrossfade", false).toBool();
    m_harmonicShuffle = settings.value("harmonicShuffle", false).toBool();
    m_smartTransitionsSwitch->setChecked(m_smartTransitions);
    m_beatMatchSwitch->setChecked(m_beatMatchedCrossfade);
    m_harmonicShuffleSwitch->setChecked(m_harmonicShuffle);
    updateSmartOptionsUi();
    updateSmartOrder();

    m_visualizerStyle = qBound(0, settings.value("visualizerStyle", 0).toInt(), kVisualizerStyleCount - 1);
    m_visualizerStyleGrid->setSelected(m_visualizerStyle);
    m_visualizer->setStyle(static_cast<VisualizerStyle>(m_visualizerStyle));

    m_videoWallpaperEnabled = settings.value("videoWallpaperEnabled", true).toBool();
    m_videoWallpaperCheckbox->setChecked(m_videoWallpaperEnabled);

    m_videoWallpaperOpacityPercent = settings.value("videoWallpaperOpacity", 100).toInt();
    m_videoWallpaperOpacitySlider->setValue(m_videoWallpaperOpacityPercent);
    m_videoWallpaperOpacitySlider->setEnabled(m_videoWallpaperEnabled);
    m_wallpaperWidget->setOpacity(m_videoWallpaperOpacityPercent / 100.0);

    m_musixmatchApiKey = UnprotectSecret(settings.value("musixmatchApiKey").toString());
    m_musixmatchApiKeyEdit->setText(m_musixmatchApiKey);

    m_discordPresenceEnabled = settings.value("discordPresenceEnabled", false).toBool();
    m_discordPresenceCheckbox->setChecked(m_discordPresenceEnabled); // fires the toggled lambda -> setEnabled()

    m_discordClientId = settings.value("discordClientId").toString();
    m_discordClientIdEdit->setText(m_discordClientId); // fires the textChanged lambda -> init()

    if (m_engine.isEqualizerAvailable())
    {
        bool eqEnabled = settings.value("eqEnabled", false).toBool();
        m_eqEnabledCheckbox->setChecked(eqEnabled); // fires onEqEnabledToggled, which calls setEqualizerEnabled

        QStringList bandValues = settings.value("eqBandGainsDb").toStringList();
        for (int i = 0; i < m_eqBandSliders.size(); ++i)
        {
            float gainDb = (i < bandValues.size()) ? bandValues[i].toFloat() : 0.0f;
            m_eqBandSliders[i]->setValue(static_cast<int>(gainDb * 10.0f)); // fires onEqBandChanged
        }

        float postGainDb = settings.value("eqPostGainDb", 0.0).toFloat();
        m_eqPostGainSlider->setValue(static_cast<int>(postGainDb * 10.0f)); // fires onEqPostGainChanged
    }

    // A folder that isn't there now (an unplugged drive) stays in the list:
    // its songs are hidden, not forgotten.
    const QStringList folders = settings.value("musicFolders").toStringList();
    QStringList missingFolders;
    for (const QString& dir : folders)
    {
        if (!QDir(dir).exists())
        {
            missingFolders << dir;
            ErrorReporter::logOnly("Saved music folder can't be found right now: " + dir);
        }
    }
    m_library.setFolders(folders);
    QStringList podcastFolders;
    for (const QString& dir : settings.value("podcastFolders").toStringList())
    {
        if (folders.contains(dir))
        {
            podcastFolders << dir;
        }
    }
    m_library.setPodcastFolders(podcastFolders);
    m_library.setMissingFolders(missingFolders);
    watchMissingFolders();

    // The last scan's results show straight away; the scan the constructor starts later catches up with the disk.
    m_library.setTracks(TracksInFolders(MusicLibrary::LoadCache(), folders));
    refreshFoldersList();
    refreshTracksTable();
    refreshAlbumsAndArtists();
    updateLibraryStatsUi();
    refreshPodcasts();

    // Only paths are stored: a song that's missing from the library still shows, by its filename.
    int playlistCount = settings.beginReadArray("playlists");
    for (int i = 0; i < playlistCount; ++i)
    {
        settings.setArrayIndex(i);
        PlaylistData playlist;
        playlist.name = settings.value("name").toString();
        playlist.trackPaths = settings.value("trackPaths").toStringList();
        if (!playlist.name.isEmpty())
        {
            m_library.addPlaylist(playlist);
        }
    }
    settings.endArray();
    refreshPlaylistsList();

    QList<QVariant> hiddenTabs = settings.value("hiddenTabs").toList();
    for (const QVariant& tab : hiddenTabs)
    {
        const int position = tab.toInt();
        if (position >= 0 && position < m_tabVisibilityCheckboxes.size())
        {
            m_tabVisibilityCheckboxes[position]->setChecked(false); // fires toggled -> setPageVisible()
        }
    }
}

void PlayerWindow::saveSettings()
{
    QSettings settings = AppSettings();
    settings.setValue("themeMode", m_themeMode);
    settings.setValue("darkMode", m_darkMode); // an older Dusktune reads this one
    settings.setValue("volume", ownVolume());
    settings.setValue("replayGainEnabled", m_replayGainEnabled);
    for (const SavedSwitch& saved : m_savedSwitches)
    {
        settings.setValue(saved.key, *saved.value);
    }
    settings.setValue("analysisCompleted", m_analysisCompleted);
    settings.setValue("smartTransitions", m_smartTransitions);
    settings.setValue("beatMatchedCrossfade", m_beatMatchedCrossfade);
    settings.setValue("harmonicShuffle", m_harmonicShuffle);
    settings.setValue("crossfadeEnabled", m_crossfadeEnabled);
    settings.setValue("crossfadeSeconds", m_crossfadeSeconds);
    settings.setValue("visualizerStyle", m_visualizerStyle);
    settings.setValue("videoWallpaperEnabled", m_videoWallpaperEnabled);
    settings.setValue("videoWallpaperOpacity", m_videoWallpaperOpacityPercent);
    settings.setValue("musixmatchApiKey", ProtectSecret(m_musixmatchApiKey));
    settings.setValue("discordPresenceEnabled", m_discordPresenceEnabled);
    settings.setValue("discordClientId", m_discordClientId);

    if (m_engine.isEqualizerAvailable())
    {
        settings.setValue("eqEnabled", m_engine.isEqualizerEnabled());
        QStringList bandValues;
        for (int i = 0; i < AudioEngine::kEqBandCount; ++i)
        {
            bandValues << QString::number(m_engine.equalizerBandGain(i));
        }
        settings.setValue("eqBandGainsDb", bandValues);
        settings.setValue("eqPostGainDb", m_eqPostGainDb);
    }

    settings.setValue("musicFolders", m_library.folders());
    settings.setValue("podcastFolders", m_library.podcastFolders());

    savePlaylists(settings, m_library.playlists());

    // Positions among the pages with CanHide, not Page's numbers (Podcasts is 5, not 8). Changing which
    // of the existing pages have CanHide would make saved settings hide the wrong ones.
    QList<QVariant> hiddenTabs;
    for (int i = 0; i < m_tabVisibilityCheckboxes.size(); ++i)
    {
        if (!m_tabVisibilityCheckboxes[i]->isChecked())
        {
            hiddenTabs << i;
        }
    }
    settings.setValue("hiddenTabs", hiddenTabs);
}

void PlayerWindow::savePlaylists(QSettings& settings, const QVector<PlaylistData>& playlists)
{
    // Removed first, or deleted playlists would linger as stale array entries.
    settings.remove("playlists");
    settings.beginWriteArray("playlists", playlists.size());
    for (int i = 0; i < playlists.size(); ++i)
    {
        settings.setArrayIndex(i);
        settings.setValue("name", playlists[i].name);
        settings.setValue("trackPaths", playlists[i].trackPaths);
    }
    settings.endArray();
}

} // namespace dusktune
