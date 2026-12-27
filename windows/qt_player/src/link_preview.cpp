#include "dusktune/link_preview.hpp"
#include "dusktune/app_info.hpp"
#include "dusktune/stream_sound.hpp"
#include "dusktune/sync/sync_texts.hpp"
#include "dusktune/theme.hpp"
#include "dusktune/widgets/online_views.hpp"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QNetworkReply>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QUrl>
#include <QVBoxLayout>

namespace dusktune {

namespace {

constexpr double kSeconds = 25.0;
constexpr int kShortVideoSeconds = 40;  // played from its beginning
constexpr int kTickWaitMs = 300;
constexpr int kLoadingLimitMs = 30000;
constexpr qint64 kMaxPictureBytes = 1024 * 1024;
constexpr QSize kPicture(80, 45);
const char kPlayOnTickKey[] = "linkPreviewPlays";

// A line that ends in dots where its text doesn't fit; the whole of it is in its tooltip.
class ElidedLabel : public QLabel
{
public:
    ElidedLabel()
    {
        setTextFormat(Qt::PlainText);
        setMinimumWidth(1);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        const QRect room = contentsRect();
        painter.setPen(palette().color(foregroundRole()));
        painter.drawText(room, static_cast<int>(Qt::AlignVCenter | Qt::AlignLeft) | Qt::TextSingleLine,
                         fontMetrics().elidedText(text(), Qt::ElideRight, room.width()));
    }
};

}

LinkPreview::LinkPreview(QNetworkAccessManager* network, QWidget* parent) : QWidget(parent), m_network(network)
{
    auto* l = new QHBoxLayout(this);
    l->setContentsMargins(8, 8, 8, 8);
    l->setSpacing(12);
    setFixedHeight(kPicture.height() + 16); // a small dialog takes the room from the list
    m_picture = new QLabel();
    m_picture->setFixedSize(kPicture);
    l->addWidget(m_picture);

    auto* texts = new QVBoxLayout();
    texts->setSpacing(2);
    texts->addStretch();
    m_title = new ElidedLabel();
    texts->addWidget(m_title);
    m_details = new ElidedLabel();
    m_details->setObjectName("PageSubtitle");
    texts->addWidget(m_details);
    texts->addSpacing(4);
    m_progress = new QProgressBar();
    m_progress->setTextVisible(false);
    m_progress->setStyleSheet("QProgressBar { min-height: 3px; max-height: 3px; border-radius: 1px; } QProgressBar::chunk { border-radius: 1px; }");
    texts->addWidget(m_progress);
    texts->addStretch();
    l->addLayout(texts, 1);

    m_playOnTick = new QCheckBox(tr("Play when I tick"));
    m_playOnTick->setChecked(AppSettings().value(kPlayOnTickKey, true).toBool());
    m_playOnTick->setFocusPolicy(Qt::TabFocus);
    connect(m_playOnTick, &QCheckBox::toggled, this, [](bool on) {
        AppSettings().setValue(kPlayOnTickKey, on);
    });
    l->addWidget(m_playOnTick);
    m_playButton = new QPushButton();
    m_playButton->setObjectName("IconButton");
    m_playButton->setFixedSize(36, 36);
    m_playButton->setIconSize(QSize(20, 20));
    m_playButton->setFocusPolicy(Qt::TabFocus);
    connect(m_playButton, &QPushButton::clicked, this, [this]() { m_state == State::Stopped ? play() : stop(); });
    l->addWidget(m_playButton);

    m_wait.setSingleShot(true);
    m_wait.setInterval(kTickWaitMs);
    connect(&m_wait, &QTimer::timeout, this, [this]() {
        fetchPicture();
        if (m_state == State::Loading)
        {
            findSound(false);
        }
    });
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(kLoadingLimitMs);
    connect(&m_timeout, &QTimer::timeout, this, [this]() { fail(tr("The preview didn't load.")); });
    m_follow.setInterval(100);
    connect(&m_follow, &QTimer::timeout, this, &LinkPreview::followSound);
    m_sound = new StreamSound(this);
    connect(m_sound, &StreamSound::ready, this, [this]() {
        setSounding(true);
        updateVolume();
        if (!m_sound->play())
        {
            fail(tr("The preview didn't load."));
            return;
        }
        m_played = 0.0;
        m_follow.start();
    });
    connect(m_sound, &StreamSound::failed, this, &LinkPreview::soundFailed);
    connect(theme::Notifier::instance(), &theme::Notifier::changed, this, &LinkPreview::refreshIcons);
    setState(State::Stopped);
    hide();
}

LinkPreview::~LinkPreview()
{
    m_sounding = false; // whoever listens may be half gone
    endWork();
}

void LinkPreview::preview(const Video& video)
{
    endWork();
    if (m_pictureReply)
    {
        m_pictureReply->abort();
    }
    m_video = video;
    m_address.clear();
    m_message.clear();
    showPicture(theme::generatedArt(video.title, kPicture.width(), 0).toImage());
    setState(m_playOnTick->isChecked() ? State::Loading : State::Stopped);
    show();
    if (m_state == State::Stopped)
    {
        setSounding(false);
    }
    m_wait.start();
}

void LinkPreview::dismiss()
{
    stop();
    m_wait.stop();
    if (m_pictureReply)
    {
        m_pictureReply->abort();
    }
    hide();
}

void LinkPreview::hideEvent(QHideEvent* event)
{
    if (!event->spontaneous()) // the dialog was closed, not just minimized
    {
        dismiss();
    }
    QWidget::hideEvent(event);
}

void LinkPreview::play()
{
    m_message.clear();
    setState(State::Loading);
    if (m_wait.isActive())
    {
        return; // just ticked: it looks for the sound itself in a moment
    }
    if (m_address.isEmpty())
    {
        findSound(false);
    }
    else
    {
        openSound();
    }
}

void LinkPreview::stop()
{
    endWork();
    setState(State::Stopped);
    setSounding(false);
}

void LinkPreview::endWork()
{
    m_timeout.stop();
    if (m_process)
    {
        m_process->disconnect(this);
        m_process->stopAll();
        delete m_process.data();
    }
    m_follow.stop();
    m_sound->close();
}

void LinkPreview::findSound(bool runScripts)
{
    m_triedScripts = runScripts;
    m_timeout.start();
    const QStringList arguments{"--no-playlist", "--playlist-items", "1", "--match-filters", "playlist_count<=?1", "--socket-timeout", "10",
                                "--extractor-args", "youtube:skip=dash,translated_subs",
                                "-f", "bestaudio[protocol^=m3u8]/bestaudio/best[height<=480]/best", "--get-url", m_video.url};
    YtDlpProcess* process = NewYtDlp(this, runScripts ? ScriptRuntimes() + arguments : arguments);
    process->endWithApp();
    m_process = process;
    connect(process, &QProcess::finished, this, [this, process]() {
        process->deleteLater();
        m_process = nullptr;
        const QString address = QString::fromUtf8(process->readAllStandardOutput()).section('\n', 0, 0).trimmed();
        if (address.startsWith(QLatin1String("https://")))
        {
            m_address = address;
            openSound();
            return;
        }
        const QString errors = QString::fromUtf8(process->readAllStandardError());
        static const QRegularExpression kSignIn(QStringLiteral("confirm your age|private video|members|sign in if you"),
                                                QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression kOffline(QStringLiteral("getaddrinfo failed|Failed to resolve|Failed to establish a new connection|timed out"),
                                                 QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression kGone(QStringLiteral("unavailable|not available|removed|terminated|copyright"),
                                              QRegularExpression::CaseInsensitiveOption);
        if (kSignIn.match(errors).hasMatch())
        {
            fail(tr("No preview: YouTube wants a sign-in."));
        }
        else if (kOffline.match(errors).hasMatch())
        {
            fail(tr("No preview: YouTube can't be reached."));
        }
        else if (errors.isEmpty() || kGone.match(errors).hasMatch())
        {
            fail(tr("No preview for this one.")); // nothing said: a channel or a playlist
        }
        else
        {
            soundFailed();
        }
    });
    connect(process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
        {
            fail(tr("No preview for this one."));
        }
    }, Qt::QueuedConnection);
    process->start();
}

void LinkPreview::openSound()
{
    m_timeout.start();
    m_sound->open(m_address, startSeconds());
}

void LinkPreview::followSound()
{
    const double played = m_sound->playedSeconds();
    if (played > m_played)
    {
        m_played = played;
        m_timeout.start();
        if (m_state == State::Loading)
        {
            setState(State::Playing);
        }
        m_progress->setValue(static_cast<int>(played * 1000));
    }
    if (m_sound->hasEnded() && m_state == State::Loading)
    {
        soundFailed(); // it opened, but its pieces weren't there
    }
    else if (played >= kSeconds || m_sound->hasEnded())
    {
        stop();
    }
}

void LinkPreview::soundFailed()
{
    endWork();
    m_address.clear();
    if (m_triedScripts)
    {
        fail(tr("The preview didn't load."));
        return;
    }
    setState(State::Loading);
    findSound(true);
}

void LinkPreview::fail(const QString& text)
{
    m_message = text;
    m_address.clear();
    stop();
}

double LinkPreview::startSeconds() const
{
    return m_video.seconds < kShortVideoSeconds ? 0.0 : m_video.seconds / 4.0;
}

void LinkPreview::updateVolume()
{
    m_sound->setVolume(volume ? qBound(0.0f, volume(), 1.0f) : 1.0f);
}

QWidget* LinkPreview::playOnTickBox() const
{
    return m_playOnTick;
}

void LinkPreview::setState(State state)
{
    m_state = state;
    if (state != State::Playing)
    {
        const double left = m_video.seconds > 0 ? m_video.seconds - startSeconds() : kSeconds;
        m_progress->setRange(0, static_cast<int>(qMin(kSeconds, left) * 1000));
        m_progress->setValue(0);
    }
    m_title->setText(m_video.title);
    m_title->setToolTip(theme::plainToolTip(m_video.title));
    const QString details = state == State::Loading ? tr("Loading preview…") : m_message.isEmpty() ? m_video.artist : m_message;
    m_details->setText(details);
    m_details->setToolTip(theme::plainToolTip(details));
    m_playButton->setToolTip(state == State::Stopped ? tr("Play") : tr("Stop"));
    m_playButton->setAccessibleName(m_playButton->toolTip());
    refreshIcons();
}

void LinkPreview::setSounding(bool sounding)
{
    if (sounding != m_sounding)
    {
        m_sounding = sounding;
        emit soundingChanged(sounding);
    }
}

void LinkPreview::fetchPicture()
{
    QUrl url(m_video.thumbnail);
    static const QRegularExpression kVideoPicture(QStringLiteral("^/vi/[\\w-]+/"));
    if (const auto match = kVideoPicture.match(url.path()); match.hasMatch() && url.host() == QLatin1String("i.ytimg.com"))
    {
        // The search's list gives a WebP, which Qt can't read here. This one's a small 16:9 JPEG.
        url = QUrl(QStringLiteral("https://i.ytimg.com") + match.captured() + QStringLiteral("mqdefault.jpg"));
    }
    if (url.scheme() != QLatin1String("https"))
    {
        return;
    }
    QNetworkReply* reply = NetworkGet(m_network, url);
    m_pictureReply = reply;
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received) {
        if (received > kMaxPictureBytes)
        {
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        QImage picture;
        if (reply->error() == QNetworkReply::NoError && picture.loadFromData(reply->readAll()))
        {
            showPicture(picture);
        }
    });
}

void LinkPreview::showPicture(const QImage& picture)
{
    const qreal ratio = devicePixelRatioF();
    const QSize size = (QSizeF(kPicture) * ratio).toSize();
    QImage scaled = picture.scaled(size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    scaled.setDevicePixelRatio(1.0); // generated art has 2
    QPixmap shown(size);
    shown.fill(Qt::transparent);
    QPainter p(&shown);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath shape;
    shape.addRoundedRect(QRectF(QPointF(), QSizeF(size)), 6 * ratio, 6 * ratio);
    p.setClipPath(shape);
    p.drawImage((size.width() - scaled.width()) / 2, (size.height() - scaled.height()) / 2, scaled);
    p.end();
    shown.setDevicePixelRatio(ratio);
    m_picture->setPixmap(shown);
}

void LinkPreview::refreshIcons()
{
    const theme::Icon icon = m_state == State::Stopped ? theme::Icon::Play : theme::Icon::Stop;
    m_playButton->setIcon(theme::icon(icon, theme::tokens(sync::IsDark()).text, QColor(), QColor(), 20));
    update();
}

void LinkPreview::paintEvent(QPaintEvent*)
{
    const theme::Tokens& t = theme::tokens(sync::IsDark());
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(t.border);
    p.setBrush(t.surface);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
}

}
