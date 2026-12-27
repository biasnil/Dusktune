#include "dusktune/title_rules.hpp"
#include "dusktune/app_info.hpp"
#include "dusktune/artist_table.hpp"
#include "dusktune/widgets/online_views.hpp"

#include <QDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QVBoxLayout>

#include <algorithm>
#include <optional>

namespace dusktune {

namespace {

const char kEnabledKey[] = "titleDetection";
const char kOrderKey[] = "titleOrder";
const char kCustomKey[] = "titlePhrasesAdded";
const char kDisabledKey[] = "titlePhrasesOff";
const char kOldWordsKey[] = "titleDropWords"; // from older versions: every word, in one list

// The built-in words when that one list was saved.
const QStringList kOldDefaults = {"Official Video", "Official Music Video", "Official Audio", "Official Lyric Video", "Official Visualizer",
                                  "Music Video", "Lyric Video", "Music Visualization", "Visualizer", "Visualiser", "Lyrics", "Lyric",
                                  "Explicit", "Clean", "Audio", "Video", "HD", "HQ", "4K", "MV", "M/V", "Full Album", "Topic"};

QSet<QString> Keys(const QStringList& phrases)
{
    QSet<QString> keys;
    for (const QString& phrase : phrases)
    {
        keys.insert(PhraseKey(phrase));
    }
    keys.remove(QString(""));
    return keys;
}

TitleRules ReadRules()
{
    const QSettings settings = AppSettings();
    TitleRules rules;
    rules.enabled = settings.value(kEnabledKey, true).toBool();
    rules.order = static_cast<TitleOrder>(qBound(0, settings.value(kOrderKey, 0).toInt(), 2));
    if (settings.contains(kCustomKey) || settings.contains(kDisabledKey))
    {
        rules.custom = settings.value(kCustomKey).toStringList();
        rules.disabled = settings.value(kDisabledKey).toStringList();
        return rules;
    }
    const QStringList old = settings.value(kOldWordsKey).toStringList();
    if (!settings.contains(kOldWordsKey) || Keys(old) == Keys(kOldDefaults))
    {
        return rules;
    }
    rules = WithPhrases(rules, old);
    // One that wasn't in that list wasn't taken out of it either.
    rules.disabled.removeIf([known = Keys(kOldDefaults)](const QString& phrase) { return !known.contains(PhraseKey(phrase)); });
    return rules;
}

std::optional<TitleCleaner>& Cleaner()
{
    static std::optional<TitleCleaner> cleaner;
    if (!cleaner)
    {
        cleaner.emplace(ReadRules());
    }
    return cleaner;
}

QSet<QString>& KnownArtists()
{
    static QSet<QString> keys;
    return keys;
}

TitleSuggestion Suggest(const TitleCleaner& cleaner, const QString& title, const QString& uploader)
{
    return cleaner.suggest(title, uploader, KnownArtists(), ArtistTable::bundled());
}

// `title`, known to have no artist in it, without the extras; "A - B" stays whole.
QString WithoutExtras(const TitleCleaner& cleaner, const QString& title)
{
    // Any artist's name will do; one this short is never taken for part of the title.
    const QString someone = QStringLiteral("Qzx");
    const TitleSuggestion found = cleaner.suggest(someone + QStringLiteral(" - ") + title, someone);
    const bool understood = !found.removed.isEmpty() && found.artist == someone && title.simplified().contains(found.title);
    return understood ? found.title : title.trimmed();
}

}

TitleRules SavedTitleRules()
{
    return Cleaner()->rules();
}

void SaveTitleRules(const TitleRules& rules)
{
    QSettings settings = AppSettings();
    settings.setValue(kEnabledKey, rules.enabled);
    settings.setValue(kOrderKey, static_cast<int>(rules.order));
    settings.setValue(kCustomKey, rules.custom);
    settings.setValue(kDisabledKey, rules.disabled);
    Cleaner().emplace(rules);
}

TitleRules WithPhrases(TitleRules rules, const QStringList& phrases)
{
    const QSet<QString> wanted = Keys(phrases);
    QSet<QString> listed;
    rules.disabled.clear();
    rules.custom.clear();
    for (const QString& phrase : DefaultTitlePhrases())
    {
        listed.insert(PhraseKey(phrase));
        if (!wanted.contains(PhraseKey(phrase)))
        {
            rules.disabled << phrase;
        }
    }
    for (const QString& phrase : phrases)
    {
        const QString key = PhraseKey(phrase);
        if (!key.isEmpty() && !listed.contains(key))
        {
            listed.insert(key);
            rules.custom << phrase.trimmed();
        }
    }
    return rules;
}

void SetKnownArtists(const QStringList& artists)
{
    QSet<QString> keys;
    for (const QString& artist : QSet<QString>(artists.begin(), artists.end()))
    {
        const QString key = ArtistKey(artist);
        if (key.size() >= 2)
        {
            keys.insert(key);
        }
    }
    KnownArtists() = keys;
}

SongName SongNameFromVideo(const QString& videoTitle, const QString& uploader, const QString& track, const QString& artist)
{
    const TitleCleaner& cleaner = *Cleaner();
    if (!track.isEmpty() && !artist.isEmpty())
    {
        return {artist, WithoutExtras(cleaner, track)}; // the site knows (YouTube Music)
    }
    const TitleSuggestion found = Suggest(cleaner, videoTitle, uploader);
    return {found.artist, found.title};
}

SongName SongNameForLookup(const QString& path, const QString& title, const QString& artist)
{
    // Nothing is saved from this, so it's cleaned with the setting off too.
    TitleRules rules = SavedTitleRules();
    rules.enabled = true;
    const TitleCleaner cleaner(rules);
    const QString fileName = QFileInfo(path).completeBaseName();
    const bool byFileName = title.trimmed().isEmpty() || title == fileName;
    QString text = byFileName ? fileName : title;
    if (byFileName)
    {
        // "01 - Artist - Title", "3. Artist - Title"; but "311 - Amber" is by 311.
        static const QRegularExpression kTrackNumber(
            QStringLiteral("^(?:0\\d{1,2}|\\d{1,3}(?=(?:\\s+[-–—]|\\.)\\s.*\\s[-–—]\\s))(?:\\s+[-–—]|\\.)\\s+(?=\\S)"));
        text.remove(kTrackNumber);
    }
    if (!artist.trimmed().isEmpty() && !title.trimmed().isEmpty())
    {
        text = WithoutExtras(cleaner, text);
    }
    const TitleSuggestion found = Suggest(cleaner, text, artist);
    if (artist.trimmed().isEmpty())
    {
        return {found.artist, found.title};
    }
    // "Song - Live" by someone else than "Song" is all title, also when the file is called the same.
    const bool split = title.trimmed().isEmpty() || ArtistKey(found.artist) == ArtistKey(artist);
    return {artist, split ? found.title : text};
}

bool EditTitleDropWords(QWidget* parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Words to drop from titles"));
    dialog.resize(440, 480);
    auto* l = new QVBoxLayout(&dialog);
    auto* note = new QLabel(QObject::tr("Left out of a song's name when one of these is all there is in the brackets: (Lyrics), [HD]. "
                                        "Forms like (Official 4K Video) or 【動態歌詞】 go by themselves. "
                                        "Delete a line to keep those words. One per line."));
    note->setWordWrap(true);
    note->setObjectName("PageSubtitle");
    l->addWidget(note);
    auto* edit = new QPlainTextEdit(SavedTitleRules().phrases().join('\n'));
    l->addWidget(edit, 1);
    auto* buttons = new QHBoxLayout();
    auto* reset = OnlineButton(QObject::tr("Reset to defaults"));
    QObject::connect(reset, &QPushButton::clicked, edit, [edit]() { edit->setPlainText(DefaultTitlePhrases().join('\n')); });
    buttons->addWidget(reset);
    buttons->addStretch();
    auto* cancel = OnlineButton(QObject::tr("Cancel"));
    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    buttons->addWidget(cancel);
    auto* save = OnlineButton(QObject::tr("Save"), "PrimaryButton");
    QObject::connect(save, &QPushButton::clicked, &dialog, &QDialog::accept);
    buttons->addWidget(save);
    l->addLayout(buttons);
    edit->setTabChangesFocus(true);
    for (QPushButton* button : {reset, cancel, save})
    {
        button->setFocusPolicy(Qt::TabFocus);
    }
    if (dialog.exec() != QDialog::Accepted)
    {
        return false;
    }
    SaveTitleRules(WithPhrases(SavedTitleRules(), edit->toPlainText().split('\n')));
    return true;
}

}
