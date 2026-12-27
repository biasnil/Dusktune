#include "dusktune/player_window.hpp"

#include "dusktune/track_metadata.hpp"
#include "dusktune/windows_integration.hpp"

#include <QAction>
#include <QCoreApplication>
#include <QFileInfo>
#include <QMenu>
#include <QPixmap>
#include <QSystemTrayIcon>

// Windows: media controls, taskbar buttons, tray icon, notifications
namespace dusktune {

void PlayerWindow::setupWindowsIntegration()
{
    // The Windows media controls (overlay, lock screen, background media keys) and the taskbar buttons.
    m_windowsMedia = new WindowsMediaControls(this);
    connect(m_windowsMedia, &WindowsMediaControls::playPauseRequested, this, &PlayerWindow::togglePlayPause);
    connect(m_windowsMedia, &WindowsMediaControls::playRequested, this, [this]() {
        if (!isSounding())
        {
            togglePlayPause();
        }
    });
    connect(m_windowsMedia, &WindowsMediaControls::pauseRequested, this, [this]() {
        if (isSounding())
        {
            togglePlayPause();
        }
    });
    connect(m_windowsMedia, &WindowsMediaControls::nextRequested, this, [this]() { next(false); });
    connect(m_windowsMedia, &WindowsMediaControls::previousRequested, this, &PlayerWindow::previous);
    if (!m_queue.isEmpty() && m_engine.isLoaded()) // the song restored at start
    {
        const TrackInfo& info = m_queue.currentTrack();
        m_windowsMedia->setTrack(info.title.isEmpty() ? QFileInfo(info.path).completeBaseName() : info.title,
                                 info.artist, info.album, info.coverArt.isEmpty() ? ReadCoverArt(info.path) : info.coverArt);
        m_windowsMedia->setPlaybackState(true, m_engine.isPlaying());
    }

    // The tray icon: Play/Pause, Next, Previous, Show, Quit; a click brings the window back.
    if (!QSystemTrayIcon::isSystemTrayAvailable())
    {
        return;
    }
    m_tray = new QSystemTrayIcon(windowIcon(), this);
    m_tray->setToolTip(QStringLiteral("Dusktune"));
    auto* menu = new QMenu(this);
    m_trayPlayAction = menu->addAction(tr("Play"), this, &PlayerWindow::togglePlayPause);
    menu->addAction(tr("Next"), this, [this]() { next(false); });
    menu->addAction(tr("Previous"), this, &PlayerWindow::previous);
    menu->addSeparator();
    menu->addAction(tr("Show Dusktune"), this, &PlayerWindow::showFromTray);
    menu->addAction(tr("Quit"), this, [this]() {
        m_quitting = true;
        close(); // saves
        QCoreApplication::quit();
    });
    m_tray->setContextMenu(menu);
    connect(m_tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
        {
            showFromTray();
        }
    });
    connect(m_tray, &QSystemTrayIcon::messageClicked, this, &PlayerWindow::showFromTray);
    m_tray->show();
}

void PlayerWindow::showFromTray()
{
    setWindowState(windowState() & ~Qt::WindowMinimized); // back to how it was: maximized stays maximized
    show();
    raise();
    activateWindow();
}

void PlayerWindow::notifySongStarted(const TrackInfo& info, const QByteArray& coverArt)
{
    // Only when Dusktune isn't what you're looking at, and not for the song restored at start.
    if (!m_songNotifications || !m_tray || !m_startupSettled || (isVisible() && isActiveWindow() && !isMinimized()))
    {
        return;
    }
    QPixmap cover;
    if (coverArt.isEmpty() || !cover.loadFromData(coverArt))
    {
        cover = theme::generatedArt(info.title, 64, 8);
    }
    QString details = info.artist;
    if (!info.album.isEmpty())
    {
        details += (details.isEmpty() ? QString() : QStringLiteral(" • ")) + info.album;
    }
    m_tray->showMessage(info.title.isEmpty() ? QFileInfo(info.path).completeBaseName() : info.title, details,
                        QIcon(cover), 5000);
}

bool PlayerWindow::nativeEvent(const QByteArray& eventType, void* message, qintptr* result)
{
    if (m_windowsMedia && eventType == "windows_generic_MSG" && m_windowsMedia->handleNativeEvent(message, result))
    {
        return true;
    }
    return QWidget::nativeEvent(eventType, message, result);
}

} // namespace dusktune
