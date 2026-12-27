#include "dusktune/link_download.hpp"
#include "dusktune/app_files.hpp"
#include "dusktune/app_info.hpp"
#include "dusktune/audiobooks_page.hpp"
#include "dusktune/link_preview.hpp"
#include "dusktune/media_mux.hpp"
#include "dusktune/theme.hpp"
#include "dusktune/track_info.hpp"
#include "dusktune/widgets/online_views.hpp"
#include "dusktune/yt_dlp.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSettings>
#include <QShortcut>
#include <QStandardPaths>
#include <QStyledItemDelegate>
#include <QThread>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

namespace dusktune {

namespace {

const char kYtDlpDownload[] = "https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe";

constexpr int kSearchResults = 25;
constexpr int kSearchAsksFor = 50; // live streams are left out: they never end
constexpr int kSearchAsksForMore = 200; // for some words nearly all of the first 50 are live streams

// "https://...", and what was meant as a link: "youtube.com/watch?v=...", "www.example.com".
bool LooksLikeLink(const QString& text)
{
    static const QRegularExpression kLink(QStringLiteral("^(?:[a-z][a-z0-9+.-]*://.*|www\\.\\S+|\\S+\\.[a-z]{2,}/\\S*)$"),
                                          QRegularExpression::CaseInsensitiveOption);
    return kLink.match(text).hasMatch();
}

constexpr int kChannelRole = Qt::UserRole;
constexpr int kLengthRole = Qt::UserRole + 1;
constexpr int kTitleSizeRole = Qt::UserRole + 2;
const QString kBetween = QStringLiteral("   ·   ");

// A search result's line: a long title is shortened, so its channel and length stay in sight.
class ResultDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const QSize size = QStyledItemDelegate::sizeHint(option, index);
        return index.data(kChannelRole).isValid() ? QSize(1, size.height()) : size; // the list's width, whatever that is
    }

protected:
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (!index.data(kChannelRole).isValid() || !option->widget)
        {
            return;
        }
        const QStyle* style = option->widget->style();
        const int margin = style->pixelMetric(QStyle::PM_FocusFrameHMargin, option, option->widget) + 1;
        const int room = style->subElementRect(QStyle::SE_ItemViewItemText, option, option->widget).width() - 2 * margin - 12; // the theme's padding
        if (option->fontMetrics.horizontalAdvance(option->text) <= room)
        {
            return;
        }
        QString end;
        for (const QString& part : {option->fontMetrics.elidedText(index.data(kChannelRole).toString(), Qt::ElideRight, room / 3),
                                    index.data(kLengthRole).toString()})
        {
            if (!part.isEmpty())
            {
                end += kBetween + part;
            }
        }
        const QString title = option->text.left(index.data(kTitleSizeRole).toInt());
        option->text = option->fontMetrics.elidedText(title, Qt::ElideRight, room - option->fontMetrics.horizontalAdvance(end)) + end;
    }
};

constexpr int kMaxTries = 3;

// "Song (2).m4a" when there's already a Song: never over a file that's there.
QString FreeFilePath(const QString& folder, const QString& name, const QString& extension)
{
    const QString base = SafeFileName(name);
    QString path = QDir(folder).filePath(base + extension);
    for (int i = 2; QFileInfo::exists(path); ++i)
    {
        path = QDir(folder).filePath(base + QStringLiteral(" (") + QString::number(i) + QLatin1Char(')') + extension);
    }
    return path;
}

QString CleanArtist(QString artist)
{
    artist.remove(QRegularExpression(QStringLiteral("\\s*-\\s*Topic$"), QRegularExpression::CaseInsensitiveOption));
    artist.remove(QRegularExpression(QStringLiteral("VEVO$")));
    artist.remove(QRegularExpression(QStringLiteral("\\s*(Official|Music)$"), QRegularExpression::CaseInsensitiveOption));
    return artist.simplified();
}

// JPEGs, the biggest first, then the rest. Sites list sizes that aren't there, so there's a next one to try.
QStringList ThumbnailUrls(const QJsonObject& info)
{
    QVector<QPair<int, QString>> found;
    for (const QJsonValue& value : info.value("thumbnails").toArray())
    {
        const QJsonObject thumbnail = value.toObject();
        const QString url = thumbnail.value("url").toString();
        if (QUrl(url).path().endsWith(QLatin1String(".jpg"), Qt::CaseInsensitive))
        {
            found.append({thumbnail.value("width").toInt(thumbnail.value("preference").toInt() + 1000), url});
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    QStringList urls;
    for (int i = 0; i < found.size() && i < 4; ++i)
    {
        urls << found[i].second;
    }
    const QString main = info.value("thumbnail").toString();
    if (!main.isEmpty() && !urls.contains(main))
    {
        urls << main;
    }
    return urls;
}

// On archive.org the uploader is an email address, or missing: its author then.
QString UploaderOf(const QJsonObject& info)
{
    const QString uploader = info.value("uploader").toString(info.value("channel").toString());
    const QString author = info.value("creators").toArray().at(0).toString(info.value("artist").toString());
    static const QRegularExpression kEmail(QStringLiteral("^\\S+@\\S+\\.\\S+$"));
    return uploader.isEmpty() || kEmail.match(uploader).hasMatch() ? author : uploader;
}

int YearOf(const QJsonObject& info)
{
    if (const int year = info.value("release_year").toInt(); year > 0)
    {
        return year;
    }
    return info.value("upload_date").toString().left(4).toInt(); // "20240131"
}

}

LinkDownloadDialog::LinkDownloadDialog(QNetworkAccessManager* network, QWidget* parent) : QDialog(parent), m_network(network)
{
    setWindowTitle(tr("Download from link"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    resize(620, 560);

    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(22, 20, 22, 18);
    l->setSpacing(12);
    auto* heading = new QLabel(tr("Download from link"));
    heading->setObjectName("PanelTitle");
    l->addWidget(heading);
    auto* note = new QLabel(tr("Paste a link to a video or playlist (YouTube and many other sites), or type words to search YouTube. "
                               "Only download what you have the right to."));
    note->setObjectName("PageSubtitle");
    note->setWordWrap(true);
    l->addWidget(note);

    auto* linkRow = new QHBoxLayout();
    m_link = new QLineEdit();
    m_link->setPlaceholderText(tr("A link, or a song and artist"));
    m_link->setClearButtonEnabled(true);
    m_link->setAccessibleName(tr("Link or search words"));
    linkRow->addWidget(m_link, 1);
    m_lookUpButton = OnlineButton(tr("Look up"));
    linkRow->addWidget(m_lookUpButton);
    l->addLayout(linkRow);
    connect(m_lookUpButton, &QPushButton::clicked, this, &LinkDownloadDialog::lookUp);
    connect(m_link, &QLineEdit::returnPressed, this, &LinkDownloadDialog::lookUp);
    connect(m_link, &QLineEdit::textChanged, this, [this]() {
        showLookUpButton();
        if (m_state == State::Ready)
        {
            clearFound(); // the list was for the other link
            setState(State::Idle);
            m_status->clear();
        }
    });

    m_sourceLabel = new QLabel();
    m_sourceLabel->setObjectName("SoftLabel");
    m_sourceLabel->setWordWrap(true);
    m_sourceLabel->setTextFormat(Qt::PlainText); // a site's titles, whatever they hold
    m_sourceLabel->setMinimumWidth(1);           // a long one without spaces mustn't widen the dialog
    m_sourceLabel->hide();
    l->addWidget(m_sourceLabel);

    auto* saveRow = new QHBoxLayout();
    saveRow->setSpacing(16);
    saveRow->addWidget(new QLabel(tr("Save as:")));
    m_saveAs = new QButtonGroup(this);
    auto* songs = new QRadioButton(tr("Songs, into Music"));
    auto* book = new QRadioButton(tr("An audiobook, into Audiobooks"));
    songs->setChecked(true);
    m_saveAs->addButton(songs, 0);
    m_saveAs->addButton(book, 1);
    saveRow->addWidget(songs);
    saveRow->addWidget(book);
    saveRow->addStretch();
    l->addLayout(saveRow);
    m_oneBook = new QCheckBox(tr("Save the playlist as one book (its videos as chapters)"));
    m_oneBook->setChecked(true);
    m_oneBook->hide();
    l->addWidget(m_oneBook);
    connect(m_saveAs, &QButtonGroup::idClicked, this, [this]() {
        m_oneBook->setVisible(m_saveAs->checkedId() == 1 && m_found.size() > 1 && !m_isSearch);
    });

    m_items = new QListWidget();
    m_items->setAccessibleName(tr("Items to download"));
    m_items->setItemDelegate(new ResultDelegate(m_items));
    // A click anywhere on a found line ticks it. One on the box has done that already.
    connect(m_items, &QListWidget::itemPressed, this, [this](QListWidgetItem* item) { m_pressedState = item->checkState(); });
    connect(m_items, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (m_isSearch && item->checkState() == m_pressedState)
        {
            item->setCheckState(m_pressedState == Qt::Checked ? Qt::Unchecked : Qt::Checked);
        }
    });
    l->addWidget(m_items, 1);

    m_preview = new LinkPreview(m_network, this);
    l->addWidget(m_preview);
    connect(m_items, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) { previewTicked(m_items->row(item)); });
    for (QWidget* place : std::initializer_list<QWidget*>{m_items, m_preview->playOnTickBox()})
    {
        for (const Qt::Key key : {Qt::Key_Return, Qt::Key_Enter})
        {
            // Enter would press Search, and what was ticked would be gone.
            auto* enter = new QShortcut(QKeySequence(key), place, nullptr, nullptr, Qt::WidgetShortcut);
            enter->setEnabled(false);
            connect(enter, &QShortcut::activated, this, &LinkDownloadDialog::startDownloads);
            m_enterKeys << enter;
        }
    }

    m_status = new QLabel();
    m_status->setObjectName("PageSubtitle");
    m_status->setWordWrap(true);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setMinimumWidth(1);
    l->addWidget(m_status);
    m_progress = new QProgressBar();
    m_progress->setTextVisible(false);
    m_progress->setRange(0, 1000);
    m_progress->hide();
    l->addWidget(m_progress);

    auto* buttons = new QHBoxLayout();
    buttons->addStretch();
    m_stopButton = OnlineButton(tr("Stop"));
    m_stopButton->hide();
    connect(m_stopButton, &QPushButton::clicked, this, &LinkDownloadDialog::stop);
    buttons->addWidget(m_stopButton);
    auto* close = OnlineButton(tr("Close"));
    close->setToolTip(tr("Downloads carry on while this is closed."));
    connect(close, &QPushButton::clicked, this, &QDialog::hide);
    buttons->addWidget(close);
    m_downloadButton = OnlineButton(tr("Download"), "PrimaryButton");
    m_downloadButton->setEnabled(false);
    connect(m_downloadButton, &QPushButton::clicked, this, &LinkDownloadDialog::startDownloads);
    buttons->addWidget(m_downloadButton);
    l->addLayout(buttons);
    for (QPushButton* button : {m_lookUpButton, m_stopButton, close, m_downloadButton})
    {
        button->setFocusPolicy(Qt::TabFocus);
    }
    setState(State::Idle);
}

LinkDownloadDialog::~LinkDownloadDialog()
{
    delete m_preview; // silent at once: the threads below can take a while
    *m_cancelled = true;
    if (m_process)
    {
        m_process->disconnect(this);
        m_process->stopAll();
    }
    for (QThread* thread : findChildren<QThread*>())
    {
        thread->wait(); // still writing a file: it reports back here
    }
    if (m_state == State::Downloading)
    {
        QDir(tempFolder()).removeRecursively();
    }
}

void LinkDownloadDialog::setLink(const QString& url)
{
    if (m_state != State::Idle && m_state != State::Ready)
    {
        return;
    }
    const QString typed = m_link->text().trimmed();
    if (url == m_offered && !typed.isEmpty() && !LooksLikeLink(typed))
    {
        return; // still the link from before the search
    }
    m_offered = url;
    m_link->setText(url);
}

void LinkDownloadDialog::showLookUpButton()
{
    const QString typed = m_link->text().trimmed();
    m_lookUpButton->setText(typed.isEmpty() || LooksLikeLink(typed) ? tr("Look up") : tr("Search"));
}

QString LinkDownloadDialog::tempFolder() const
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)).filePath(QStringLiteral("Dusktune/downloads"));
}

QString LinkDownloadDialog::runFolder() const
{
    return QDir(tempFolder()).filePath(QString::number(m_run));
}

void LinkDownloadDialog::setState(State state)
{
    m_state = state;
    const bool busy = state == State::Installing || state == State::LookingUp || state == State::Downloading;
    m_lookUpButton->setEnabled(!busy);
    m_link->setEnabled(!busy);
    m_downloadButton->setEnabled(state == State::Ready && !m_found.isEmpty());
    m_stopButton->setVisible(state == State::Downloading || state == State::LookingUp);
    m_progress->setVisible(busy);
    for (QShortcut* enter : m_enterKeys)
    {
        enter->setEnabled(state == State::Ready && m_isSearch);
    }
    for (QAbstractButton* button : m_saveAs->buttons())
    {
        button->setEnabled(!busy);
    }
    m_oneBook->setEnabled(!busy);
}

void LinkDownloadDialog::setStatus(const QString& text, double progress)
{
    m_status->setText(text);
    if (progress < 0)
    {
        m_progress->setRange(0, 0); // busy
    }
    else
    {
        m_progress->setRange(0, 1000);
        m_progress->setValue(static_cast<int>(progress * 1000));
    }
}

void LinkDownloadDialog::lookUp()
{
    const QString url = m_link->text().trimmed();
    if (LooksLikeLink(url))
    {
        m_offered = url; // one pasted by hand: not to be filled in over a later search
    }
    if (!url.startsWith(QLatin1String("http://"), Qt::CaseInsensitive) && !url.startsWith(QLatin1String("https://"), Qt::CaseInsensitive))
    {
        if (url.isEmpty())
        {
            m_status->setText(tr("Paste a link, or type what to search for."));
        }
        else if (LooksLikeLink(url))
        {
            m_status->setText(tr("Paste a link that starts with https://"));
        }
        else
        {
            ensureYtDlp([this, url]() { updateYtDlp([this, url]() { search(url, kSearchAsksFor); }); });
        }
        return;
    }
    ensureYtDlp([this]() { updateYtDlp([this]() { probe(); }); });
}

void LinkDownloadDialog::ensureYtDlp(const std::function<void()>& then)
{
    if (QFileInfo::exists(YtDlpPath()))
    {
        then();
        return;
    }
    const auto answer = QMessageBox::question(
        this, tr("Download yt-dlp?"),
        tr("Download from link uses yt-dlp, a free open-source downloader (about 18 MB), to read links. "
           "Dusktune downloads it from its GitHub page and keeps it up to date.\n\nDownload it now?"));
    if (answer != QMessageBox::Yes)
    {
        return;
    }
    setState(State::Installing);
    setStatus(tr("Downloading yt-dlp…"), 0.0);
    QDir().mkpath(QFileInfo(YtDlpPath()).absolutePath());
    auto file = std::make_shared<QFile>(YtDlpPath() + QStringLiteral(".part"));
    if (!file->open(QIODevice::WriteOnly))
    {
        setState(State::Idle);
        m_status->setText(tr("Couldn't save yt-dlp in %1.").arg(QDir::toNativeSeparators(QFileInfo(YtDlpPath()).absolutePath())));
        return;
    }
    QNetworkReply* reply = NetworkGet(m_network, QUrl(QString::fromLatin1(kYtDlpDownload)));
    reply->setReadBufferSize(1024 * 1024);
    connect(reply, &QNetworkReply::readyRead, this, [reply, file]() { file->write(reply->readAll()); });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        if (total > 0)
        {
            setStatus(tr("Downloading yt-dlp…"), static_cast<double>(received) / total);
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, file, then]() {
        reply->deleteLater();
        file->write(reply->readAll());
        const bool written = file->flush() && file->error() == QFileDevice::NoError; // false on a full disk
        file->close();
        if (!written || reply->error() != QNetworkReply::NoError || file->size() < 1000000)
        {
            file->remove();
            setState(State::Idle);
            m_status->setText(tr("yt-dlp couldn't be downloaded. Check your connection and try again."));
            return;
        }
        QFile::remove(YtDlpPath());
        if (!file->rename(YtDlpPath()))
        {
            file->remove();
            setState(State::Idle);
            m_status->setText(tr("Couldn't save yt-dlp in %1.").arg(QDir::toNativeSeparators(QFileInfo(YtDlpPath()).absolutePath())));
            return;
        }
        AppSettings().setValue("ytdlpCheckedOn", QDate::currentDate().toString(Qt::ISODate)); // just downloaded: the latest
        setState(State::Idle);
        then();
    });
}

void LinkDownloadDialog::updateYtDlp(const std::function<void()>& then)
{
    // Sites change, so yt-dlp updates itself once a day.
    QSettings settings = AppSettings();
    const QString today = QDate::currentDate().toString(Qt::ISODate);
    if (settings.value("ytdlpCheckedOn").toString() == today)
    {
        then();
        return;
    }
    settings.setValue("ytdlpCheckedOn", today);
    setState(State::Installing);
    setStatus(tr("Updating yt-dlp…"));
    QProcess* process = NewYtDlp(this, {"-U"});
    WhenDone(process, this, [this, then](int) {
        setState(State::Idle);
        then(); // updated or not, it's usable
    });
    process->start();
}

void LinkDownloadDialog::clearFound()
{
    m_found.clear();
    m_isSearch = false;
    m_preview->dismiss();
    m_items->clear();
    m_sourceLabel->hide();
    m_oneBook->hide();
}

void LinkDownloadDialog::probe()
{
    setState(State::LookingUp);
    setStatus(tr("Looking up the link…"));
    clearFound();
    m_lookedUp = m_link->text().trimmed();
    const int run = ++m_run;
    YtDlpProcess* process = NewYtDlp(this, ScriptRuntimes() + QStringList{"--flat-playlist", "-J", m_lookedUp});
    process->endWithApp();
    m_process = process;
    WhenDone(process, this, [this, process, run](int code) {
        if (run != m_run)
        {
            return; // stopped
        }
        setState(State::Idle);
        if (code == kCouldNotStart)
        {
            QFile::remove(YtDlpPath()); // damaged: the next look-up offers a fresh one
            m_status->setText(tr("yt-dlp couldn't be started. Look up the link again to download a fresh copy."));
            return;
        }
        const QJsonObject info = QJsonDocument::fromJson(process->readAllStandardOutput()).object();
        if (code != 0 || info.isEmpty())
        {
            const QString error = ReadableError(process->readAllStandardError());
            m_status->setText(error.isEmpty() ? tr("Nothing to download was found at this link.")
                                              : tr("Nothing to download: %1").arg(error));
            return;
        }
        m_playlistTitle.clear();
        m_playlistUploader = UploaderOf(info);
        const QString type = info.value("_type").toString();
        if (type == QLatin1String("playlist") || type == QLatin1String("multi_video"))
        {
            m_playlistTitle = info.value("title").toString();
            addEntries(info.value("entries").toArray(), true);
        }
        else
        {
            m_found.append({info.value("webpage_url").toString(m_lookedUp), info.value("title").toString(),
                            static_cast<int>(info.value("duration").toDouble())});
        }
        showItems();
    });
    process->start();
}

void LinkDownloadDialog::search(const QString& words, int asksFor)
{
    setState(State::LookingUp);
    setStatus(tr("Searching YouTube…"));
    clearFound();
    m_lookedUp = words;
    const int run = ++m_run;
    YtDlpProcess* process = NewYtDlp(this, QStringList{"--flat-playlist", "-J",
                                                       QStringLiteral("ytsearch%1:").arg(asksFor) + words});
    process->endWithApp();
    m_process = process;
    WhenDone(process, this, [this, process, run, words, asksFor](int code) {
        if (run != m_run)
        {
            return; // stopped
        }
        setState(State::Idle);
        if (code == kCouldNotStart)
        {
            QFile::remove(YtDlpPath()); // damaged: the next search offers a fresh one
            m_status->setText(tr("yt-dlp couldn't be started. Search again to download a fresh copy."));
            return;
        }
        const QJsonObject info = QJsonDocument::fromJson(process->readAllStandardOutput()).object();
        if (code != 0 || info.isEmpty())
        {
            const QString error = ReadableError(process->readAllStandardError());
            m_status->setText(error.isEmpty() ? tr("The search didn't work. Try again in a moment.")
                                              : tr("The search didn't work: %1").arg(error));
            return;
        }
        m_playlistTitle.clear();
        m_playlistUploader.clear();
        const QJsonArray entries = info.value("entries").toArray();
        for (const QJsonValue& value : entries)
        {
            const QJsonObject entry = value.toObject();
            const QString url = entry.value("url").toString();
            const QString live = entry.value("live_status").toString();
            if (m_found.size() == kSearchResults || !url.startsWith(QLatin1String("https://"))
                || live == QLatin1String("is_live") || live == QLatin1String("is_upcoming"))
            {
                continue;
            }
            m_found.append({url, entry.value("title").toString(url), static_cast<int>(entry.value("duration").toDouble()), 0,
                            UploaderOf(entry), entry.value("thumbnails").toArray().at(0).toObject().value("url").toString()});
        }
        if (m_found.size() < kSearchResults && entries.size() >= asksFor && asksFor < kSearchAsksForMore)
        {
            search(words, kSearchAsksForMore);
            return;
        }
        if (m_found.isEmpty())
        {
            m_status->setText(tr("Nothing was found. Try other words."));
            return;
        }
        m_isSearch = true;
        showItems();
    });
    process->start();
}

void LinkDownloadDialog::addEntries(const QJsonArray& entries, bool topLevel)
{
    for (int i = 0; i < entries.size(); ++i)
    {
        const QJsonObject entry = entries[i].toObject();
        if (entry.contains("entries"))
        {
            addEntries(entry.value("entries").toArray(), false); // a channel lists its tabs: Videos, Shorts...
            continue;
        }
        Item item{entry.value("url").toString(), entry.value("title").toString(), static_cast<int>(entry.value("duration").toDouble())};
        if (!item.url.startsWith(QLatin1String("http")) || entry.contains("formats"))
        {
            if (!topLevel)
            {
                continue;
            }
            // No link of its own (archive.org gives the whole page's): reached by its place in the playlist.
            item.url = m_lookedUp;
            item.playlistIndex = i + 1;
        }
        if (item.title.isEmpty())
        {
            item.title = entry.value("id").toString(item.url);
        }
        m_found.append(item);
    }
}

void LinkDownloadDialog::showItems()
{
    m_items->clear();
    for (const Item& item : m_found)
    {
        QStringList parts{item.title};
        if (!item.channel.isEmpty())
        {
            parts << item.channel;
        }
        if (item.seconds > 0)
        {
            parts << FormatDuration(item.seconds);
        }
        auto* row = new QListWidgetItem(parts.join(kBetween));
        row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
        row->setCheckState(m_isSearch ? Qt::Unchecked : Qt::Checked); // a playlist: untick what you don't want
        if (m_isSearch)
        {
            row->setToolTip(theme::plainToolTip(item.title));
            row->setData(kChannelRole, item.channel);
            row->setData(kLengthRole, item.seconds > 0 ? FormatDuration(item.seconds) : QString());
            row->setData(kTitleSizeRole, item.title.size());
        }
        m_items->addItem(row);
    }
    const QString words = m_sourceLabel->fontMetrics().elidedText(m_lookedUp, Qt::ElideRight, 360); // a pasted page of text mustn't push the list away
    m_sourceLabel->setText(m_isSearch                  ? tr("%1 results on YouTube for “%2”").arg(QString::number(m_found.size()), words)
                           : m_playlistTitle.isEmpty() ? m_playlistUploader
                                                       : tr("Playlist “%1” · %2 items").arg(m_playlistTitle).arg(m_found.size()));
    m_sourceLabel->setVisible(!m_sourceLabel->text().isEmpty());
    m_oneBook->setVisible(m_saveAs->checkedId() == 1 && m_found.size() > 1 && !m_isSearch);
    m_status->setText(m_isSearch          ? tr("Tick what you want, then choose Download.")
                      : m_found.isEmpty() ? tr("This playlist is empty.")
                                        : m_found.size() == 1 ? tr("Ready to download.") : tr("Pick the items to download."));
    setState(State::Ready);
}

void LinkDownloadDialog::previewTicked(int row)
{
    if (!m_isSearch || row < 0 || row >= m_found.size())
    {
        return;
    }
    if (m_items->item(row)->checkState() == Qt::Checked)
    {
        const Item& item = m_found[row];
        const SongName name = SongNameFromVideo(item.title, item.channel, QString(), QString());
        m_previewed = row;
        m_preview->preview({item.url, name.title, name.artist, item.thumbnail, item.seconds});
        layout()->activate(); // the strip takes its room from the list
        m_items->scrollToItem(m_items->item(row));
    }
    else if (row == m_previewed)
    {
        m_preview->dismiss();
    }
}

void LinkDownloadDialog::startDownloads()
{
    m_queue.clear();
    for (int i = 0; i < m_items->count(); ++i)
    {
        if (m_items->item(i)->checkState() == Qt::Checked)
        {
            m_queue << i;
        }
    }
    if (m_queue.isEmpty())
    {
        m_status->setText(tr("Tick at least one item."));
        return;
    }
    m_preview->dismiss();
    m_asBook = m_saveAs->checkedId() == 1;
    m_asOneBook = m_asBook && !m_isSearch && m_found.size() > 1 && m_oneBook->isChecked() && m_queue.size() > 1;
    m_total = m_queue.size();
    m_saved = 0;
    m_failed = 0;
    m_lastError.clear();
    m_bookParts.clear();
    m_bookCover.clear();
    ++m_run;
    m_cancelled = std::make_shared<std::atomic<bool>>(false);
    QDir(tempFolder()).removeRecursively();
    QDir().mkpath(runFolder());
    setState(State::Downloading);
    downloadNext();
}

void LinkDownloadDialog::downloadNext()
{
    if (m_state != State::Downloading)
    {
        return;
    }
    if (m_queue.isEmpty())
    {
        if (m_asOneBook && !m_bookParts.isEmpty())
        {
            saveBook();
            return;
        }
        setState(State::Ready);
        const QString done = m_failed == 0 ? tr("Done: %1 saved.").arg(m_saved)
                             : m_saved == 0 && !m_lastError.isEmpty() ? tr("Couldn't be downloaded: %1").arg(m_lastError)
                                                                      : tr("Done: %1 saved, %2 couldn't be downloaded.").arg(m_saved).arg(m_failed);
        m_status->setText(done);
        emit message(done);
        QDir(tempFolder()).removeRecursively();
        return;
    }
    downloadItem(m_queue.takeFirst(), 1);
}

void LinkDownloadDialog::downloadItem(int index, int attempt)
{
    const Item item = m_found[index];
    m_current = index;
    const int number = m_total - m_queue.size();
    const QString label = m_total > 1 ? tr("Downloading %1 of %2: %3").arg(number).arg(m_total).arg(item.title)
                                      : tr("Downloading %1").arg(item.title);
    setStatus(label, 0.0);
    QStringList arguments = ScriptRuntimes();
    if (item.playlistIndex > 0)
    {
        arguments << "--yes-playlist" << "--playlist-items" << QString::number(item.playlistIndex);
    }
    else
    {
        // An item can be a playlist itself (a channel's list of playlists): not mixed into one song.
        arguments << "--no-playlist" << "--playlist-items" << "1" << "--match-filters" << "playlist_count<=?1";
    }
    // Named by its place in the list: a site's ids can hold anything.
    QString folder = runFolder();
    folder.replace('%', QLatin1String("%%"));
    // AAC (M4A) goes in as it is. Sites without audio on its own: a small video, whose audio is then taken out.
    arguments << "--newline" << "--progress" << "--no-mtime" << "--dump-json" << "--no-simulate"
              << "-f" << "bestaudio[ext=m4a]/bestaudio[acodec^=mp4a]/bestaudio/best[height<=480]/best"
              << "-o" << QDir(folder).filePath(QString::number(index) + QStringLiteral(".%(ext)s")) << item.url;
    YtDlpProcess* process = NewYtDlp(this, arguments);
    process->endWithApp();
    m_process = process;
    const int run = m_run;
    auto info = std::make_shared<QJsonObject>();
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process, info, label, run]() {
        while (process->canReadLine())
        {
            const QByteArray line = process->readLine().trimmed();
            if (line.startsWith('{'))
            {
                *info = QJsonDocument::fromJson(line).object();
                continue;
            }
            static const QRegularExpression kPercent(QStringLiteral("\\[download\\]\\s+([\\d.]+)%"));
            const QRegularExpressionMatch match = kPercent.match(QString::fromUtf8(line));
            if (match.hasMatch() && run == m_run)
            {
                setStatus(label, match.captured(1).toDouble() / 100.0 * 0.95);
            }
        }
    });
    WhenDone(process, this, [this, process, info, item, index, attempt, run](int code) {
        if (run != m_run)
        {
            return; // stopped
        }
        QString file;
        if (code == 0 && !info->isEmpty())
        {
            for (const QFileInfo& entry : QDir(runFolder()).entryInfoList({QString::number(index) + QStringLiteral(".*")}, QDir::Files))
            {
                if (entry.suffix() != QLatin1String("part") && entry.suffix() != QLatin1String("ytdl"))
                {
                    file = entry.absoluteFilePath();
                }
            }
        }
        if (file.isEmpty())
        {
            const QByteArray errors = process->readAllStandardError();
            // YouTube turns some downloads away at random; asking again gets a new address.
            if (errors.contains("HTTP Error 403") && attempt < kMaxTries)
            {
                downloadItem(index, attempt + 1);
                return;
            }
            ++m_failed;
            m_lastError = code == 0 && info->isEmpty() ? tr("this is a playlist of its own. Look up its link instead.") : ReadableError(errors);
            emit message(tr("“%1” couldn't be downloaded.").arg(item.title));
            downloadNext();
            return;
        }
        if (info->value("extractor_key").toString() == QLatin1String("Generic") && !item.title.isEmpty())
        {
            info->insert("title", item.title); // from a plain file it only knows the file's name; the list (an RSS feed) knew better
        }
        finishItem(*info, file);
    });
    process->start();
}

void LinkDownloadDialog::finishItem(const QJsonObject& info, const QString& file)
{
    const int run = m_run;
    fetchCover(ThumbnailUrls(info), [this, info, file, run](const QByteArray& cover) {
        if (run != m_run)
        {
            return; // stopped
        }
        if (m_asOneBook)
        {
            m_bookParts.append({info, file});
            if (m_bookCover.isEmpty())
            {
                m_bookCover = cover;
            }
            downloadNext();
            return;
        }
        JoinRequest request;
        request.inputs = {file};
        request.coverJpeg = cover;
        request.year = YearOf(info);
        const QString title = info.value("title").toString();
        const QString uploader = UploaderOf(info);
        if (m_asBook)
        {
            // An audiobook keeps the video's chapters.
            for (const QJsonValue& value : info.value("chapters").toArray())
            {
                const QJsonObject chapter = value.toObject();
                request.chapters.append({chapter.value("start_time").toDouble(), chapter.value("title").toString()});
            }
            request.title = title;
            request.album = title;
            request.artist = CleanArtist(uploader);
            request.genre = QStringLiteral("Audiobook");
            request.comment = info.value("webpage_url").toString();
            QDir().mkpath(AudiobooksRoot());
            request.output = FreeFilePath(AudiobooksRoot(), title, QStringLiteral(".m4b"));
        }
        else
        {
            // The first artist: from the list, as a name can have a comma of its own ("Tyler, The Creator").
            const QString artist = info.value("artists").toArray().at(0).toString(info.value("artist").toString().section(',', 0, 0)).trimmed();
            const SongName name = SongNameFromVideo(title, uploader, info.value("track").toString(), artist);
            request.title = name.title;
            request.artist = name.artist;
            request.album = info.value("album").toString();
            request.comment = info.value("webpage_url").toString();
            const QString folder = musicFolder ? musicFolder() : QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
            const QString base = name.artist.isEmpty() ? name.title : name.artist + QStringLiteral(" - ") + name.title;
            QDir().mkpath(folder);
            request.output = FreeFilePath(folder, base, QStringLiteral(".m4a"));
        }
        setStatus(tr("Saving %1…").arg(request.title), 0.97);
        saveFile(request, m_asBook);
    });
}

void LinkDownloadDialog::fetchCover(const QStringList& urls, const std::function<void(const QByteArray&)>& then)
{
    if (urls.isEmpty())
    {
        then(QByteArray());
        return;
    }
    QNetworkReply* reply = NetworkGet(m_network, QUrl(urls.first()));
    connect(reply, &QNetworkReply::finished, this, [this, reply, urls, then]() {
        reply->deleteLater();
        const QByteArray cover = reply->error() == QNetworkReply::NoError ? SquareJpeg(reply->readAll()) : QByteArray();
        cover.isEmpty() ? fetchCover(urls.mid(1), then) : then(cover);
    });
}

void LinkDownloadDialog::saveFile(const JoinRequest& request, bool book, const QVector<JoinRequest>& instead)
{
    const int run = m_run;
    const auto cancelled = m_cancelled;
    QThread* thread = QThread::create([this, request, book, instead, run, cancelled]() {
        const auto carryOn = [cancelled](double) { return !*cancelled; };
        QString error = JoinAudioToMp4(request, carryOn);
        QString saved = request.output;
        if (!error.isEmpty() && !instead.isEmpty() && !*cancelled)
        {
            saved = QFileInfo(instead.first().output).absolutePath();
            QDir().mkpath(saved);
            error.clear();
            for (const JoinRequest& part : instead)
            {
                if (error.isEmpty())
                {
                    error = JoinAudioToMp4(part, carryOn);
                }
            }
            if (!error.isEmpty())
            {
                for (const JoinRequest& part : instead)
                {
                    QFile::remove(part.output); // no half a book
                }
                QDir().rmdir(saved);
            }
        }
        for (const QString& file : request.inputs)
        {
            QFile::remove(file);
        }
        QMetaObject::invokeMethod(this, [this, error, request, saved, book, run]() {
            if (error.isEmpty())
            {
                book ? emit bookSaved(saved) : emit songSaved(saved);
            }
            if (run != m_run)
            {
                return; // stopped
            }
            if (error.isEmpty())
            {
                ++m_saved;
                if (QListWidgetItem* row = m_isSearch ? m_items->item(m_current) : nullptr)
                {
                    row->setCheckState(Qt::Unchecked); // so the next pick doesn't download it again
                }
            }
            else
            {
                ++m_failed;
                m_lastError = error;
                emit message(tr("“%1” couldn't be saved: %2").arg(request.title, error));
            }
            downloadNext();
        }, Qt::QueuedConnection);
    });
    thread->setParent(this); // so closing the app waits for it
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start(QThread::LowPriority);
}

void LinkDownloadDialog::saveBook()
{
    JoinRequest request;
    for (const Downloaded& part : m_bookParts)
    {
        request.inputs << part.file;
        request.partTitles << part.info.value("title").toString();
    }
    const QString title = m_playlistTitle.isEmpty() ? m_bookParts.first().info.value("title").toString() : m_playlistTitle;
    request.title = title;
    request.album = title;
    request.artist = CleanArtist(m_playlistUploader);
    request.genre = QStringLiteral("Audiobook");
    request.coverJpeg = m_bookCover;
    QDir().mkpath(AudiobooksRoot());
    request.output = FreeFilePath(AudiobooksRoot(), title, QStringLiteral(".m4b"));
    request.sameSound = true;
    // Videos that don't sound alike can't be one file: then a folder of numbered parts under the same album.
    const QString folder = FreeFilePath(AudiobooksRoot(), title, QString());
    QVector<JoinRequest> parts;
    for (int i = 0; i < m_bookParts.size() && m_bookParts.size() > 1; ++i)
    {
        JoinRequest part = request;
        part.inputs = {m_bookParts[i].file};
        part.partTitles.clear();
        part.title = request.partTitles[i];
        part.track = i + 1;
        // Past Windows' 260 characters in all, a file's tags and length can't be written or read.
        QString name = part.title.left(qBound(10, 240 - static_cast<int>(folder.size()), 60));
        if (!name.isEmpty() && name.back().isHighSurrogate())
        {
            name.chop(1);
        }
        part.output = QDir(folder).filePath(QStringLiteral("%1 %2.m4b").arg(i + 1, 3, 10, QLatin1Char('0')).arg(SafeFileName(name)));
        parts << part;
    }
    setStatus(tr("Putting the book together…"));
    m_bookParts.clear();
    saveFile(request, true, parts); // the queue is empty then: wraps up
}

void LinkDownloadDialog::stop()
{
    ++m_run; // what's still on its way no longer counts
    *m_cancelled = true;
    if (m_process)
    {
        m_process->stopAll();
    }
    if (m_state == State::LookingUp)
    {
        setState(State::Idle);
        m_status->setText(tr("Stopped."));
        return;
    }
    m_queue.clear();
    m_bookParts.clear();
    QDir(tempFolder()).removeRecursively();
    setState(State::Ready);
    m_status->setText(m_saved > 0 ? tr("Stopped. %1 saved.").arg(m_saved) : tr("Stopped."));
}

}
