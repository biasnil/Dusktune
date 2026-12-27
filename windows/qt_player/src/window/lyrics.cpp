#include "dusktune/player_window.hpp"

#include "dusktune/app_info.hpp"
#include "dusktune/widgets/click_seek_slider.hpp"
#include "dusktune/widgets/online_views.hpp"

#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLinearGradient>
#include <QListWidget>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <cmath>

namespace dusktune {

QWidget* PlayerWindow::buildLyricsPanel()
{
    auto* lyricsPanel = new QWidget();
    lyricsPanel->setMinimumWidth(320);
    lyricsPanel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored); // as tall as the player column
    auto* lyricsColumn = new QVBoxLayout(lyricsPanel);
    lyricsColumn->setContentsMargins(0, 0, 0, 0);
    lyricsColumn->setSpacing(10);
    auto* lyricsHeader = new QHBoxLayout();
    lyricsHeader->setSpacing(10);
    auto* lyricsCaption = new QLabel(tr("LYRICS"));
    QFont captionFont = lyricsCaption->font();
    captionFont.setPixelSize(11);
    captionFont.setWeight(QFont::Medium);
    captionFont.setLetterSpacing(QFont::AbsoluteSpacing, 2);
    lyricsCaption->setFont(captionFont);
    lyricsCaption->setStyleSheet("background: transparent; color: rgba(244,235,229,150);");
    lyricsHeader->addWidget(lyricsCaption);
    m_lyricsSourceTag = new QLabel();
    m_lyricsSourceTag->setObjectName("SourceTag");
    m_lyricsSourceTag->hide();
    lyricsHeader->addWidget(m_lyricsSourceTag);
    lyricsHeader->addStretch();

    // Synced lyrics only; kept per song.
    auto* timingButton = new QPushButton();
    timingButton->setObjectName("PillToggle");
    timingButton->setCursor(Qt::PointingHandCursor);
    timingButton->setFocusPolicy(Qt::NoFocus);
    connect(timingButton, &QPushButton::clicked, this, &PlayerWindow::showLyricsTimingMenu);
    m_lyricsOffsetRow = timingButton;
    m_lyricsTimingButton = timingButton;
    m_lyricsOffsetRow->hide();
    lyricsHeader->addWidget(timingButton);
    lyricsColumn->addLayout(lyricsHeader);

    m_lyricsList = new QListWidget();
    m_lyricsList->setStyleSheet(
        "QListWidget { background: transparent; border: none; }"
        "QListWidget::item { border: none; padding: 9px 0; }"
        "QListWidget::item:selected, QListWidget::item:hover { background: transparent; }");
    m_lyricsList->setSelectionMode(QAbstractItemView::NoSelection);
    m_lyricsList->setFocusPolicy(Qt::NoFocus);
    m_lyricsList->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // it scrolls itself
    m_lyricsList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_lyricsList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_lyricsList->setWordWrap(true);
    m_lyricsBaseFont = m_lyricsList->font();
    m_lyricsBaseFont.setPixelSize(24);
    m_lyricsBaseFont.setWeight(QFont::Medium);
    m_lyricsList->setFont(m_lyricsBaseFont);
    m_lyricsList->viewport()->setMouseTracking(true); // for hover
    m_lyricsList->viewport()->installEventFilter(this); // hover, click to seek, and the padding rows' height
    // Fades the lines out at the top and bottom edges.
    auto* fade = new QGraphicsOpacityEffect(m_lyricsList);
    QLinearGradient fadeMask(0, 0, 0, 1);
    fadeMask.setCoordinateMode(QGradient::ObjectBoundingMode);
    fadeMask.setColorAt(0.0, Qt::transparent);
    fadeMask.setColorAt(0.18, Qt::black);
    fadeMask.setColorAt(0.82, Qt::black);
    fadeMask.setColorAt(1.0, Qt::transparent);
    fade->setOpacityMask(fadeMask);
    m_lyricsList->setGraphicsEffect(fade);
    lyricsColumn->addWidget(m_lyricsList, 1);
    return lyricsPanel;
}

void PlayerWindow::showLyricsTimingMenu()
{
    // A slider: up to 10 s either way, in 0.05 s steps; - shows the lines earlier.
    constexpr int kStepMs = 50;
    constexpr int kLimitMs = 10000;
    QMenu menu(this);
    auto* panel = new QWidget();
    panel->setMinimumWidth(320);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(14, 10, 14, 10);
    layout->setSpacing(8);
    auto* value = new QLabel();
    value->setAlignment(Qt::AlignCenter);
    layout->addWidget(value);
    auto* slider = new ClickSeekSlider(Qt::Horizontal);
    slider->setRange(-kLimitMs / kStepMs, kLimitMs / kStepMs);
    slider->setValue(m_lyricsOffsetMs / kStepMs);
    slider->setSingleStep(1);
    slider->setPageStep(10); // 0.5 s
    slider->setAccessibleName(tr("Lyrics timing"));
    layout->addWidget(slider);
    auto* buttons = new QHBoxLayout();
    auto* earlier = OnlineButton(tr("−0.05 s"));
    auto* reset = OnlineButton(tr("Reset"));
    auto* later = OnlineButton(tr("+0.05 s"));
    buttons->addWidget(earlier);
    buttons->addStretch();
    buttons->addWidget(reset);
    buttons->addStretch();
    buttons->addWidget(later);
    layout->addLayout(buttons);
    auto* hint = new QLabel(tr("Drag left if the lines come too late, right if too early."));
    hint->setObjectName("PageSubtitle");
    hint->setAlignment(Qt::AlignCenter);
    layout->addWidget(hint);
    auto show = [this, value]() {
        value->setText(m_lyricsOffsetMs == 0 ? tr("In time") : QStringLiteral("%1%2 s").arg(m_lyricsOffsetMs > 0 ? "+" : "−")
                                                                     .arg(std::abs(m_lyricsOffsetMs) / 1000.0, 0, 'f', 2));
    };
    show();
    connect(slider, &QSlider::valueChanged, panel, [this, show](int steps) {
        setLyricsOffset(steps * kStepMs);
        show();
    });
    connect(earlier, &QPushButton::clicked, slider, [slider]() { slider->setValue(slider->value() - 1); });
    connect(later, &QPushButton::clicked, slider, [slider]() { slider->setValue(slider->value() + 1); });
    connect(reset, &QPushButton::clicked, slider, [slider]() { slider->setValue(0); });
    auto* action = new QWidgetAction(&menu);
    action->setDefaultWidget(panel);
    menu.addAction(action);
    menu.exec(m_lyricsTimingButton->mapToGlobal(QPoint(0, m_lyricsTimingButton->height())));
}

void PlayerWindow::fetchLyricsFor(const TrackInfo& info)
{
    if (syncShowsOther())
    {
        return; // read when this PC's own song shows again
    }
    QString path = info.path; // a reply that comes after the track changed is dropped
    setLyricsPlaceholder(tr("Loading lyrics..."));

    LyricsResult cached = ReadCachedLyrics(path);
    if (!cached.rawText.isEmpty())
    {
        setLyricsContent(cached.rawText, cached.synced, tr("Saved"));
        return;
    }

    if (info.title.isEmpty())
    {
        applyFallbackOrClearLyrics(path);
        return;
    }

    fetchFromLrclib(info, path);
}

void PlayerWindow::fetchFromLrclib(const TrackInfo& info, const QString& path)
{
    QUrl url("https://lrclib.net/api/search");
    QUrlQuery query;
    query.addQueryItem("track_name", info.title);
    if (!info.artist.isEmpty())
    {
        query.addQueryItem("artist_name", info.artist);
    }
    url.setQuery(query);

    // LRCLIB needs no API key, but asks for an identifying User-Agent.
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, app::UserAgent());

    QNetworkReply* reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, path, info]() {
        reply->deleteLater();

        if (m_queue.isEmpty() || m_queue.currentTrack().path != path)
        {
            return; // a different track is playing now
        }

        if (reply->error() == QNetworkReply::NoError)
        {
            QJsonArray results = QJsonDocument::fromJson(reply->readAll()).array();
            if (!results.isEmpty())
            {
                QJsonObject best = results.first().toObject();
                QString synced = best.value("syncedLyrics").toString();
                QString plain = best.value("plainLyrics").toString();

                if (!synced.trimmed().isEmpty())
                {
                    WriteCachedLyrics(path, synced, /*synced=*/true);
                    setLyricsContent(synced, /*synced=*/true, QStringLiteral("LRCLIB"));
                    return;
                }
                if (!plain.trimmed().isEmpty())
                {
                    WriteCachedLyrics(path, plain, /*synced=*/false);
                    setLyricsContent(plain, /*synced=*/false, QStringLiteral("LRCLIB"));
                    return;
                }
            }
        }

        // No match, no lyrics on it, or a network error.
        fetchFromMusixmatch(info, path);
    });
}

void PlayerWindow::fetchFromMusixmatch(const TrackInfo& info, const QString& path)
{
    if (m_musixmatchApiKey.isEmpty())
    {
        applyFallbackOrClearLyrics(path);
        return;
    }

    QUrl searchUrl("https://api.musixmatch.com/ws/1.1/track.search");
    QUrlQuery searchQuery;
    searchQuery.addQueryItem("q_track", info.title);
    if (!info.artist.isEmpty())
    {
        searchQuery.addQueryItem("q_artist", info.artist);
    }
    searchQuery.addQueryItem("page_size", "1");
    searchQuery.addQueryItem("s_track_rating", "desc");
    searchQuery.addQueryItem("apikey", m_musixmatchApiKey);
    searchUrl.setQuery(searchQuery);

    QNetworkReply* searchReply = m_network->get(QNetworkRequest(searchUrl));
    connect(searchReply, &QNetworkReply::finished, this, [this, searchReply, path]() {
        searchReply->deleteLater();

        // The track may have changed while this request was in flight.
        if (m_queue.isEmpty() || m_queue.currentTrack().path != path)
        {
            return;
        }

        if (searchReply->error() != QNetworkReply::NoError)
        {
            applyFallbackOrClearLyrics(path);
            return;
        }

        QJsonObject searchBody = QJsonDocument::fromJson(searchReply->readAll())
            .object().value("message").toObject().value("body").toObject();
        QJsonArray trackList = searchBody.value("track_list").toArray();
        if (trackList.isEmpty())
        {
            applyFallbackOrClearLyrics(path);
            return;
        }

        QJsonObject track = trackList.first().toObject().value("track").toObject();
        qint64 trackId = static_cast<qint64>(track.value("track_id").toDouble());
        if (trackId <= 0)
        {
            applyFallbackOrClearLyrics(path);
            return;
        }

        QUrl lyricsUrl("https://api.musixmatch.com/ws/1.1/track.lyrics.get");
        QUrlQuery lyricsQuery;
        lyricsQuery.addQueryItem("track_id", QString::number(trackId));
        lyricsQuery.addQueryItem("apikey", m_musixmatchApiKey);
        lyricsUrl.setQuery(lyricsQuery);

        QNetworkReply* lyricsReply = m_network->get(QNetworkRequest(lyricsUrl));
        connect(lyricsReply, &QNetworkReply::finished, this, [this, lyricsReply, path]() {
            lyricsReply->deleteLater();

            if (m_queue.isEmpty() || m_queue.currentTrack().path != path)
            {
                return;
            }

            if (lyricsReply->error() != QNetworkReply::NoError)
            {
                applyFallbackOrClearLyrics(path);
                return;
            }

            QJsonObject lyricsBody = QJsonDocument::fromJson(lyricsReply->readAll())
                .object().value("message").toObject().value("body").toObject();
            QString lyricsText = lyricsBody.value("lyrics").toObject().value("lyrics_body").toString().trimmed();

            if (lyricsText.isEmpty())
            {
                applyFallbackOrClearLyrics(path);
                return;
            }

            // The free tier returns about 30% of the lyrics with Musixmatch's own notice appended: shown as it comes.
            setLyricsContent(lyricsText, /*synced=*/false, QStringLiteral("Musixmatch"));
        });
    });
}

void PlayerWindow::applyFallbackOrClearLyrics(const QString& path)
{
    if (syncShowsOther() || m_queue.isEmpty() || m_queue.currentTrack().path != path)
    {
        return; // a different track is playing now
    }

    LyricsResult sidecar = ReadSidecarLyrics(path);
    if (!sidecar.rawText.isEmpty())
    {
        setLyricsContent(sidecar.rawText, sidecar.synced, tr("Local file"));
    }
    else
    {
        setLyricsPlaceholder(tr("No lyrics found."));
    }
}

void PlayerWindow::setLyricsOffset(int offsetMs)
{
    if (m_queue.isEmpty())
    {
        return;
    }
    m_lyricsOffsetMs = qBound(-10000, offsetMs, 10000);
    m_songData->setLyricsOffset(m_queue.currentTrack().path, m_lyricsOffsetMs);
    m_lastLyricsLineIndex = -2; // restyle on the next tick, even if it's the same line index
    updateLyricsOffsetUi();
}

void PlayerWindow::updateLyricsOffsetUi()
{
    m_lyricsOffsetRow->setVisible(!m_syncedLyrics.isEmpty());
    m_lyricsTimingButton->setText(m_lyricsOffsetMs == 0
        ? tr("Timing")
        : tr("Timing %1").arg(QString("%1%2 s").arg(m_lyricsOffsetMs > 0 ? "+" : "−")
                                          .arg(std::abs(m_lyricsOffsetMs) / 1000.0, 0, 'f', 2)));
}

void PlayerWindow::setLyricsPlaceholder(const QString& text)
{
    m_lyricsList->clear();
    m_syncedLyrics.clear();
    m_lastLyricsLineIndex = -1;
    m_hoveredLyricsLineIndex = -1;
    updateLyricsOffsetUi();
    m_lyricsSourceTag->hide();

    // In the middle, between the padding rows.
    m_lyricsList->addItem(new QListWidgetItem());
    m_lyricsLead = 1;
    m_lyricsCentered = true;
    auto* item = new QListWidgetItem(text);
    item->setFlags(item->flags() & ~Qt::ItemIsSelectable);
    item->setForeground(QColor(255, 255, 255, 130));
    m_lyricsList->addItem(item);
    m_lyricsList->addItem(new QListWidgetItem());
    updateLyricsPadding();
}

void PlayerWindow::setLyricsContent(const QString& rawText, bool synced, const QString& source)
{
    if (syncShowsOther())
    {
        return;
    }
    m_lyricsList->clear();
    m_syncedLyrics.clear();
    m_lastLyricsLineIndex = -1;
    m_hoveredLyricsLineIndex = -1;

    if (synced)
    {
        m_syncedLyrics = ParseSyncedLyrics(rawText);
    }
    updateLyricsOffsetUi();
    // "Synced · LRCLIB": what kind of lyrics, and where they came from.
    QStringList tag;
    if (!m_syncedLyrics.isEmpty())
    {
        tag << tr("Synced");
    }
    if (!source.isEmpty())
    {
        tag << source;
    }
    m_lyricsSourceTag->setText(tag.join(QStringLiteral(" · ")));
    m_lyricsSourceTag->setVisible(!tag.isEmpty());

    // Padding rows before and after (see updateLyricsPadding()).
    m_lyricsList->addItem(new QListWidgetItem());
    m_lyricsLead = 1;
    m_lyricsCentered = synced && !m_syncedLyrics.isEmpty();
    if (synced && !m_syncedLyrics.isEmpty())
    {
        // All dim: the next tick's updateSyncedLyricsHighlight() lights up the current one.
        for (const SyncedLyricLine& line : m_syncedLyrics)
        {
            auto* item = new QListWidgetItem(line.text.isEmpty() ? QStringLiteral("♪") : line.text);
            item->setFlags(item->flags() & ~Qt::ItemIsSelectable);
            item->setFont(m_lyricsBaseFont);
            item->setForeground(QColor(244, 235, 229, 133));
            m_lyricsList->addItem(item);
        }
    }
    else
    {
        // A Musixmatch snippet, a .txt, or a .lrc without valid timestamps: plain lines, no highlight.
        for (const QString& line : rawText.trimmed().split('\n'))
        {
            if (line.trimmed().isEmpty())
            {
                continue;
            }
            auto* item = new QListWidgetItem(line.trimmed());
            item->setFlags(item->flags() & ~Qt::ItemIsSelectable);
            item->setFont(m_lyricsBaseFont);
            item->setForeground(QColor(255, 255, 255, 200));
            m_lyricsList->addItem(item);
        }
    }
    m_lyricsList->addItem(new QListWidgetItem());
    updateLyricsPadding();
}

void PlayerWindow::updateSyncedLyricsHighlight(float cursorSeconds)
{
    int currentIndex = -1;
    for (int i = 0; i < m_syncedLyrics.size(); ++i)
    {
        if (m_syncedLyrics[i].seconds <= cursorSeconds)
        {
            currentIndex = i;
        }
        else
        {
            break;
        }
    }

    if (currentIndex == m_lastLyricsLineIndex)
    {
        return; // still the same line
    }
    m_lastLyricsLineIndex = currentIndex;

    for (int i = 0; i < m_syncedLyrics.size(); ++i)
    {
        QListWidgetItem* item = m_lyricsList->item(i + m_lyricsLead);
        if (!item)
        {
            break;
        }
        QFont font = m_lyricsBaseFont;
        if (i == currentIndex)
        {
            font.setPixelSize(m_lyricsBaseFont.pixelSize() + 8); // 32 px
            item->setForeground(QColor(244, 235, 229));
        }
        else
        {
            // Sung lines fade back; the ones still to come stay readable.
            item->setForeground(QColor(244, 235, 229, i < currentIndex ? 77 : 133));
        }
        font.setUnderline(i == m_hoveredLyricsLineIndex); // keep the hover underline through a restyle
        item->setFont(font);
    }

    // The current line in the middle (before the first one: the start of the song, at the top).
    if (QListWidgetItem* item = m_lyricsList->item(qMax(0, currentIndex + m_lyricsLead)))
    {
        m_lyricsList->scrollToItem(item, currentIndex >= 0 ? QAbstractItemView::PositionAtCenter
                                                           : QAbstractItemView::PositionAtTop);
    }
}

void PlayerWindow::updateLyricsPadding()
{
    if (m_lyricsLead == 0 || m_lyricsList->count() < 2)
    {
        return;
    }
    // Synced lyrics and the "No lyrics" note: half the height above, so any line can sit in the middle.
    // Plain lyrics read from the top, just clear of the fade.
    const int height = m_lyricsList->viewport()->height();
    m_lyricsList->item(0)->setSizeHint(QSize(1, m_lyricsCentered ? height / 2 : height / 7));
    m_lyricsList->item(m_lyricsList->count() - 1)->setSizeHint(QSize(1, height / 2));
    if (m_syncedLyrics.isEmpty())
    {
        m_lyricsList->scrollToItem(m_lyricsList->item(m_lyricsCentered ? 1 : 0),
                                   m_lyricsCentered ? QAbstractItemView::PositionAtCenter : QAbstractItemView::PositionAtTop);
    }
    m_lastLyricsLineIndex = -2; // synced: re-center on the next tick
}

} // namespace dusktune
