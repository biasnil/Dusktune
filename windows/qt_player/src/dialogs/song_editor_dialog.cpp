#include "dusktune/dialogs/song_editor_dialog.hpp"
#include "dusktune/lyrics_provider.hpp"
#include "dusktune/warnings.hpp"
#include "dusktune/widgets/click_seek_slider.hpp"
#include "dusktune/widgets/edit_waveform.hpp"
#include "dusktune/widgets/online_views.hpp"

#include <QButtonGroup>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkReply>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QStackedWidget>
#include <QTableWidget>
#include <QThread>
#include <QTimer>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <cmath>

namespace dusktune {

namespace {

constexpr qint64 kMinViewMs = 500;       // the closest zoom
constexpr qint64 kCloseUpMs = 10000;     // the lyrics' close-up
constexpr qint64 kNudgeMs = 50;
constexpr int kLyricsBackSeconds = 5;

// Reached with Tab, but a click leaves the keys with the waveform.
QPushButton* EditorButton(const QString& text, const char* objectName = nullptr)
{
    QPushButton* button = OnlineButton(text, objectName);
    button->setFocusPolicy(Qt::TabFocus);
    button->setAutoDefault(false);
    return button;
}

// A song replaced through a shortcut to it: the work file goes next to the real one.
QString FolderOf(const QString& path)
{
    const QFileInfo info(path);
    return QFileInfo(info.isSymLink() ? info.symLinkTarget() : path).absolutePath();
}

QString Decibels(float db)
{
    return QStringLiteral("%1%2 dB").arg(db < 0 ? QStringLiteral("−") : QStringLiteral("+")).arg(std::abs(db), 0, 'f', 1);
}

}

SongEditorDialog::SongEditorDialog(const TrackInfo& track, int lyricsOffsetMs, float volume, const theme::Tokens& tokens,
                                   QNetworkAccessManager* network, QWidget* parent)
    : QDialog(parent), m_track(track), m_lyricsOffsetMs(lyricsOffsetMs), m_volume(volume), m_t(tokens), m_network(network)
{
    setWindowTitle(tr("Edit This Song"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setWindowFlag(Qt::WindowMinMaxButtonsHint, true);
    setMinimumHeight(480);
    QSize size(1120, 700);
    if (parent && parent->screen())
    {
        size = size.boundedTo(parent->screen()->availableSize() * 9 / 10);
    }
    resize(size);

    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(22, 18, 22, 18);
    l->setSpacing(12);
    l->addStrut(776); // at least 820 wide, more where a language's buttons need it

    auto* top = new QHBoxLayout();
    top->setSpacing(6);
    auto* names = new QVBoxLayout();
    names->setSpacing(2);
    auto* title = new QLabel();
    title->setObjectName("PanelTitle");
    title->setTextFormat(Qt::PlainText);
    title->ensurePolished();
    const QString name = track.title.isEmpty() ? QFileInfo(track.path).completeBaseName() : track.title;
    title->setText(title->fontMetrics().elidedText(name, Qt::ElideRight, 480));
    title->setToolTip(QDir::toNativeSeparators(track.path));
    names->addWidget(title);
    auto* subtitle = new QLabel();
    subtitle->setObjectName("PageSubtitle");
    subtitle->setTextFormat(Qt::PlainText);
    subtitle->setText(subtitle->fontMetrics().elidedText(track.artist.isEmpty() ? QFileInfo(track.path).fileName() : track.artist,
                                                         Qt::ElideRight, 480));
    names->addWidget(subtitle);
    top->addLayout(names, 1);
    m_modes = new QButtonGroup(this);
    m_modes->setExclusive(true);
    const QStringList modes = {tr("Audio"), tr("Lyrics")};
    for (int i = 0; i < modes.size(); ++i)
    {
        QPushButton* pill = OnlinePill(modes[i]);
        pill->setFocusPolicy(Qt::TabFocus);
        pill->setAutoDefault(false);
        m_modes->addButton(pill, i);
        top->addWidget(pill, 0, Qt::AlignVCenter);
    }
    m_modes->button(0)->setChecked(true);
    connect(m_modes, &QButtonGroup::idClicked, this, &SongEditorDialog::showPage);
    l->addLayout(top);

    m_tick = new QTimer(this); // before the pages: building them can stop playback
    m_tick->setInterval(30);
    connect(m_tick, &QTimer::timeout, this, &SongEditorDialog::onTick);

    m_stack = new QStackedWidget();
    m_stack->addWidget(buildLoadingPage());
    m_stack->addWidget(buildAudioPage());
    m_stack->addWidget(buildLyricsPage());
    l->addWidget(m_stack, 1);

    connect(this, &SongEditorDialog::workProgress, this, [this](double done) {
        m_loadingBar->setValue(qRound(done * 1000));
        m_saveBar->setValue(qRound(done * 1000));
    });
}

SongEditorDialog::~SongEditorDialog()
{
    m_closing = true;
    m_cancel.store(true);
    if (m_worker)
    {
        m_worker->wait();
        delete m_worker; // its finished signal won't arrive any more
    }
}

void SongEditorDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    if (!m_source && !isWorking())
    {
        openSong();
    }
}

// Work off the UI thread

void SongEditorDialog::runWorker(const std::function<void()>& work, const std::function<void()>& done)
{
    m_cancel.store(false);
    m_loadingBar->setValue(0);
    m_saveBar->setValue(0);
    m_worker = QThread::create(work);
    connect(m_worker, &QThread::finished, this, [this, done]() {
        m_worker->deleteLater();
        m_worker = nullptr;
        if (!m_closing)
        {
            done();
        }
    });
    m_worker->start();
}

QWidget* SongEditorDialog::buildLoadingPage()
{
    auto* page = new QWidget();
    auto* l = new QVBoxLayout(page);
    l->addStretch();
    m_loadingLabel = new QLabel(tr("Opening the song…"));
    m_loadingLabel->setAlignment(Qt::AlignCenter);
    m_loadingLabel->setWordWrap(true);
    l->addWidget(m_loadingLabel);
    m_loadingBar = new QProgressBar();
    m_loadingBar->setRange(0, 1000);
    m_loadingBar->setTextVisible(false);
    m_loadingBar->setFixedWidth(360);
    m_loadingBar->setAccessibleName(tr("Progress"));
    l->addSpacing(10);
    l->addWidget(m_loadingBar, 0, Qt::AlignHCenter);
    l->addStretch();
    return page;
}

void SongEditorDialog::openSong()
{
    m_preview.reset();
    m_source.reset();
    m_loadingLabel->setText(tr("Opening the song…"));
    m_loadingBar->show();
    m_stack->setCurrentIndex(0);
    auto result = std::make_shared<std::shared_ptr<EditSource>>();
    auto error = std::make_shared<QString>();
    runWorker(
        [this, path = m_track.path, result, error]() {
            *result = EditSource::open(path, [this](double done) { emit workProgress(done); }, m_cancel, error.get());
        },
        [this, result, error]() {
            if (!*result)
            {
                m_loadingBar->hide();
                m_loadingLabel->setText(*error);
                return;
            }
            m_source = *result;
            m_preview = std::make_unique<EditPreview>(m_source);
            m_preview->setVolume(m_volume);
            m_history = {AudioEdit::whole(m_source->frames())};
            m_savedEdit = m_history.first();
            m_step = 0;
            m_volumeStepOpen = false;
            m_selection.reset();
            m_gap.reset();
            m_overview->setSource(m_source);
            m_wave->setSource(m_source);
            m_closeUp->setSource(m_source);
            m_closeUp->setEdit(edit());
            m_view = WaveView::whole(m_source->frames(), m_source->fromMs(kMinViewMs));
            updateAudioPage();
            if (m_lines.isEmpty())
            {
                loadLyrics();
            }
            showPage(m_modes->checkedId());
        });
}

void SongEditorDialog::showPage(int index)
{
    if (!m_source)
    {
        return; // shown once it's open
    }
    if (m_stack->currentIndex() == index + 1)
    {
        return; // the playhead is on this page's timeline already
    }
    m_preview->stop();
    m_tick->stop();
    if (index == 1)
    {
        // The lyrics follow the song's file as it is, not the edit.
        m_preview->seek(edit().toSource(m_preview->position()));
        m_table->setFocus();
    }
    else if (m_stack->currentIndex() == 2)
    {
        m_preview->seek(edit().fromSource(m_preview->position()));
    }
    m_stack->setCurrentIndex(index + 1);
    if (index == 0)
    {
        m_wave->setFocus();
        setView(m_view.showing(m_preview->position()));
    }
    updatePlayhead();
}

// Playback

void SongEditorDialog::togglePlay()
{
    if (!m_source || isWorking())
    {
        return;
    }
    if (m_preview->isPlaying())
    {
        m_preview->stop();
        m_tick->stop();
        updatePlayhead();
        return;
    }
    const bool lyrics = m_stack->currentIndex() == 2;
    const AudioEdit playing = lyrics ? AudioEdit::whole(m_source->frames()) : edit();
    qint64 from = !lyrics && m_selection ? m_selection->start : m_preview->position();
    if (from >= playing.length())
    {
        from = 0; // from the end: again from the start
    }
    if (!m_preview->play(playing, from))
    {
        ErrorReporter::warn(this, tr("Couldn't play"), tr("No sound output was found. Connect speakers or headphones and try again."));
        return;
    }
    m_tick->start();
    if (!lyrics)
    {
        setView(m_view.showing(from));
    }
    updatePlayhead();
}

void SongEditorDialog::seek(qint64 position)
{
    const qint64 length = m_stack->currentIndex() == 2 ? m_source->frames() : edit().length();
    m_preview->seek(qBound<qint64>(0, position, length));
    updatePlayhead();
}

void SongEditorDialog::onTick()
{
    if (!m_preview || !m_preview->isPlaying())
    {
        m_tick->stop();
    }
    if (!m_source)
    {
        return;
    }
    if (m_stack->currentIndex() == 1)
    {
        // The view follows the playhead, unless it was scrolled somewhere else.
        const qint64 position = m_preview->position();
        const qint64 near = m_view.frames / 8;
        if (position >= m_view.start - near && position <= m_view.end() + near)
        {
            setView(m_view.showing(position));
        }
    }
    updatePlayhead();
}

void SongEditorDialog::updatePlayhead()
{
    if (!m_source)
    {
        return; // being opened again
    }
    const bool playing = m_preview->isPlaying();
    const qint64 position = m_preview->position();
    for (QPushButton* button : {m_playButton, m_lyricsPlayButton})
    {
        const QString text = playing ? tr("Pause") : tr("Play");
        if (button->text() != text)
        {
            button->setText(text);
            button->setIcon(theme::icon(playing ? theme::Icon::Pause : theme::Icon::Play, m_t.accentText, QColor(), QColor(), 14));
        }
    }
    if (m_stack->currentIndex() == 2)
    {
        updateLyricsPlayhead();
        return;
    }
    m_wave->setPlayhead(position);
    m_overview->setPlayhead(position);
    m_timeLabel->setText(FormatPrecise(m_source->toMs(position)) + QStringLiteral(" / ") + FormatPrecise(m_source->toMs(edit().length())));
}

// Audio

QWidget* SongEditorDialog::buildAudioPage()
{
    auto* page = new QWidget();
    auto* l = new QVBoxLayout(page);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(10);

    m_overview = new EditOverview(m_t);
    m_overview->setAccessibleName(tr("Whole song"));
    m_overview->setToolTip(tr("The whole song. Click to go to a part of it."));
    connect(m_overview, &EditOverview::jumped, this, [this](qint64 position) { setView(m_view.at(position - m_view.frames / 2)); });
    l->addWidget(m_overview);

    m_wave = new EditWaveform(m_t);
    m_wave->setAccessibleName(tr("Waveform"));
    m_wave->setMinimumHeight(110);
    connect(m_wave, &EditWaveform::viewChanged, this, &SongEditorDialog::setView);
    connect(m_wave, &EditWaveform::clicked, this, [this](qint64 position) {
        setSelection(std::nullopt);
        pickGap(std::nullopt);
        seek(position);
    });
    connect(m_wave, &EditWaveform::selectionChanged, this, [this](qint64 from, qint64 to) {
        pickGap(std::nullopt);
        setSelection(to > from ? std::optional<EditSpan>({from, to}) : std::nullopt);
    });
    connect(m_wave, &EditWaveform::gapClicked, this, [this](const EditGap& gap) {
        setSelection(std::nullopt);
        pickGap(gap);
    });
    l->addWidget(m_wave, 1);

    m_tools = new QWidget();
    auto* tools = new QVBoxLayout(m_tools);
    tools->setContentsMargins(0, 0, 0, 0);
    tools->setSpacing(10);

    auto* info = new QHBoxLayout();
    info->setSpacing(6);
    m_timeLabel = new QLabel(QStringLiteral("0:00.00"));
    m_timeLabel->setMinimumWidth(130);
    info->addWidget(m_timeLabel);
    m_infoLabel = new QLabel();
    m_infoLabel->setObjectName("PageSubtitle");
    m_infoLabel->setWordWrap(true);
    m_infoLabel->setMinimumHeight(m_infoLabel->fontMetrics().height() * 2 + 2); // the hint can take two lines: nothing jumps
    info->addWidget(m_infoLabel, 1);
    m_putBackButton = EditorButton(tr("Put back"));
    connect(m_putBackButton, &QPushButton::clicked, this, [this]() {
        if (m_gap)
        {
            const EditGap gap = *m_gap;
            change(edit().restore(gap), tr("Put back %1.").arg(seconds(gap.source.length())), gap.position);
        }
    });
    info->addWidget(m_putBackButton);
    m_zoomSelectionButton = EditorButton(tr("Zoom to selection"), "FlatButton");
    m_zoomSelectionButton->setToolTip(tr("Zoom to selection") + QStringLiteral(" (Z)"));
    connect(m_zoomSelectionButton, &QPushButton::clicked, this, [this]() {
        if (m_selection)
        {
            setView(m_view.around(m_selection->start, m_selection->end));
        }
    });
    info->addWidget(m_zoomSelectionButton);
    const auto zoom = [this](double factor) {
        // Around the playhead if it's on screen, else around the middle.
        const qint64 position = m_preview->position();
        const bool shown = position >= m_view.start && position <= m_view.end();
        setView(m_view.zoomed(factor, shown ? position : m_view.start + m_view.frames / 2));
    };
    QPushButton* zoomOut = EditorButton(QStringLiteral("−"), "FlatButton");
    zoomOut->setAccessibleName(tr("Zoom out"));
    zoomOut->setToolTip(tr("Zoom out") + QStringLiteral(" (−)"));
    connect(zoomOut, &QPushButton::clicked, this, [zoom]() { zoom(0.5); });
    info->addWidget(zoomOut);
    QPushButton* zoomIn = EditorButton(QStringLiteral("+"), "FlatButton");
    zoomIn->setAccessibleName(tr("Zoom in"));
    zoomIn->setToolTip(tr("Zoom in") + QStringLiteral(" (+)"));
    connect(zoomIn, &QPushButton::clicked, this, [zoom]() { zoom(2.0); });
    info->addWidget(zoomIn);
    QPushButton* whole = EditorButton(tr("Whole song"), "FlatButton");
    whole->setToolTip(tr("Whole song") + QStringLiteral(" (0)"));
    connect(whole, &QPushButton::clicked, this, [this]() { setView(WaveView::whole(edit().length(), m_view.minFrames)); });
    info->addWidget(whole);
    tools->addLayout(info);

    auto* row = new QHBoxLayout();
    row->setSpacing(8);
    const auto add = [row](const QString& text, const QString& key, const char* objectName = nullptr) {
        QPushButton* button = EditorButton(text, objectName);
        button->setToolTip(QStringLiteral("%1 (%2)").arg(text, key));
        row->addWidget(button);
        return button;
    };
    m_playButton = add(tr("Play"), QStringLiteral("Space"), "PrimaryButton");
    m_playButton->setIcon(theme::icon(theme::Icon::Play, m_t.accentText, QColor(), QColor(), 14));
    m_playButton->setMinimumWidth(100);
    connect(m_playButton, &QPushButton::clicked, this, &SongEditorDialog::togglePlay);
    row->addSpacing(8);
    m_cutButton = add(tr("Cut"), QStringLiteral("Del"));
    connect(m_cutButton, &QPushButton::clicked, this, &SongEditorDialog::cutSelection);
    m_trimButton = add(tr("Trim"), QStringLiteral("T"));
    m_trimButton->setToolTip(tr("Keep only the selected part") + QStringLiteral(" (T)"));
    connect(m_trimButton, &QPushButton::clicked, this, &SongEditorDialog::trimToSelection);
    row->addSpacing(8);
    m_undoButton = add(tr("Undo"), QStringLiteral("Ctrl+Z"));
    connect(m_undoButton, &QPushButton::clicked, this, [this]() { goToStep(m_step - 1); });
    m_redoButton = add(tr("Redo"), QStringLiteral("Ctrl+Y"));
    connect(m_redoButton, &QPushButton::clicked, this, [this]() { goToStep(m_step + 1); });
    row->addStretch();
    QPushButton* startHere = add(tr("Start here"), QStringLiteral("I"), "FlatButton");
    startHere->setToolTip(tr("Start the selection at the playhead") + QStringLiteral(" (I)"));
    connect(startHere, &QPushButton::clicked, this, [this]() { selectFrom(true); });
    QPushButton* endHere = add(tr("End here"), QStringLiteral("O"), "FlatButton");
    endHere->setToolTip(tr("End the selection at the playhead") + QStringLiteral(" (O)"));
    connect(endHere, &QPushButton::clicked, this, [this]() { selectFrom(false); });
    tools->addLayout(row);

    auto* volumeRow = new QHBoxLayout();
    volumeRow->setSpacing(8);
    volumeRow->addWidget(new QLabel(tr("Volume")));
    m_gainSlider = new ClickSeekSlider(Qt::Horizontal);
    m_gainSlider->setRange(-qRound(AudioEdit::kMaxGainDb * 2), qRound(AudioEdit::kMaxGainDb * 2)); // half decibels
    m_gainSlider->setAccessibleName(tr("Volume of the whole song"));
    m_gainSlider->setToolTip(tr("Makes the whole song louder or quieter."));
    m_gainSlider->setFocusPolicy(Qt::TabFocus);
    m_gainSlider->setMinimumWidth(120);
    m_gainSlider->setMaximumWidth(260);
    connect(m_gainSlider, &QSlider::valueChanged, this, &SongEditorDialog::onVolumeChanged);
    connect(m_gainSlider, &QSlider::sliderReleased, this, [this]() { m_volumeStepOpen = false; });
    volumeRow->addWidget(m_gainSlider, 1);
    m_gainLabel = new QLabel(Decibels(0.0f));
    m_gainLabel->setObjectName("EqValue");
    m_gainLabel->setMinimumWidth(m_gainLabel->fontMetrics().horizontalAdvance(QStringLiteral("+12.0 dB")) + 8);
    volumeRow->addWidget(m_gainLabel);
    QPushButton* normalize = EditorButton(tr("Normalize"));
    normalize->setToolTip(tr("Brings the loudest moment to just under full volume, as loud as it can be without distorting."));
    connect(normalize, &QPushButton::clicked, this, [this]() {
        AudioEdit next = edit();
        next.gainDb = NormalizeGainDb(m_source->peakOf(edit()));
        change(next, tr("Volume set to %1.").arg(Decibels(next.gainDb)), m_preview->position());
    });
    volumeRow->addWidget(normalize);
    volumeRow->addStretch();
    m_restoreAllButton = EditorButton(tr("Put everything back"));
    connect(m_restoreAllButton, &QPushButton::clicked, this, [this]() {
        change(AudioEdit::whole(m_source->frames()), tr("Everything is back as it was."), 0);
    });
    volumeRow->addWidget(m_restoreAllButton);
    tools->addLayout(volumeRow);
    l->addWidget(m_tools);

    auto* bottom = new QHBoxLayout();
    bottom->setSpacing(10);
    m_statusLabel = new QLabel(tr("Your original file isn't changed until you save."));
    m_statusLabel->setObjectName("PageSubtitle");
    m_statusLabel->setTextFormat(Qt::PlainText);
    m_statusLabel->setWordWrap(true);
    bottom->addWidget(m_statusLabel, 1);
    m_saveBar = new QProgressBar();
    m_saveBar->setRange(0, 1000);
    m_saveBar->setTextVisible(false);
    m_saveBar->setFixedWidth(220);
    m_saveBar->setAccessibleName(tr("Progress"));
    m_saveBar->hide();
    bottom->addWidget(m_saveBar);
    m_cancelButton = EditorButton(tr("Cancel"));
    m_cancelButton->hide();
    connect(m_cancelButton, &QPushButton::clicked, this, [this]() {
        m_cancel.store(true);
        m_cancelButton->setEnabled(false);
    });
    bottom->addWidget(m_cancelButton);
    m_saveButton = EditorButton(tr("Save…"), "PrimaryButton");
    m_saveButton->setToolTip(tr("Save…") + QStringLiteral(" (Ctrl+S)"));
    connect(m_saveButton, &QPushButton::clicked, this, &SongEditorDialog::askSave);
    bottom->addWidget(m_saveButton);
    l->addLayout(bottom);
    return page;
}

QString SongEditorDialog::seconds(qint64 frames) const
{
    return tr("%1 s").arg(locale().toString(m_source->toMs(frames) / 1000.0, 'f', 1));
}

void SongEditorDialog::updateAudioPage()
{
    const AudioEdit& now = edit();
    m_overview->setEdit(now);
    m_wave->setEdit(now);
    setView(m_view);
    setSelection(m_selection);
    pickGap(m_gap);
    m_undoButton->setEnabled(m_step > 0);
    m_redoButton->setEnabled(m_step < m_history.size() - 1);
    const bool changed = now.isChanged(m_source->frames());
    m_restoreAllButton->setEnabled(changed);
    m_saveButton->setEnabled(changed && now.length() > 0);
    m_gainSlider->blockSignals(true);
    m_gainSlider->setValue(qRound(now.gainDb * 2));
    m_gainSlider->blockSignals(false);
    m_gainLabel->setText(Decibels(now.gainDb));
    updatePlayhead();
}

void SongEditorDialog::change(const AudioEdit& next, const QString& said, qint64 playhead)
{
    m_preview->stop();
    m_tick->stop();
    m_volumeStepOpen = false;
    if (!(next == edit()))
    {
        m_history.resize(m_step + 1); // what was undone is gone
        m_history << next;
        m_step = m_history.size() - 1;
    }
    m_view = m_view.forTotal(next.length());
    m_selection.reset();
    m_gap.reset();
    m_preview->seek(qBound<qint64>(0, playhead, next.length()));
    m_statusLabel->setText(said);
    updateAudioPage();
}

void SongEditorDialog::goToStep(int step)
{
    if (step < 0 || step >= m_history.size() || isWorking())
    {
        return;
    }
    m_preview->stop();
    m_tick->stop();
    m_volumeStepOpen = false;
    // The playhead stays at the same moment of the song.
    const qint64 moment = edit().toSource(m_preview->position());
    m_step = step;
    m_view = m_view.forTotal(edit().length());
    m_selection.reset();
    m_gap.reset();
    m_preview->seek(edit().fromSource(moment));
    m_statusLabel->setText(tr("Your original file isn't changed until you save."));
    updateAudioPage();
}

void SongEditorDialog::onVolumeChanged(int halfDecibels)
{
    AudioEdit next = edit();
    next.gainDb = halfDecibels / 2.0f;
    if (m_volumeStepOpen && m_step > 0)
    {
        m_history.resize(m_step);
    }
    else
    {
        m_history.resize(m_step + 1);
    }
    m_history << next;
    m_step = m_history.size() - 1;
    m_volumeStepOpen = true;
    m_preview->setGainDb(next.gainDb); // heard while it moves
    updateAudioPage();
}

void SongEditorDialog::setView(const WaveView& view)
{
    m_view = view;
    m_wave->setView(view);
    m_overview->setView(view);
}

void SongEditorDialog::setSelection(std::optional<EditSpan> selection)
{
    m_selection = selection;
    m_wave->setSelection(selection);
    m_cutButton->setEnabled(selection.has_value());
    m_trimButton->setEnabled(selection.has_value());
    m_zoomSelectionButton->setVisible(selection.has_value());
    if (selection)
    {
        m_infoLabel->setText(tr("Selected %1 to %2 (%3)").arg(FormatPrecise(m_source->toMs(selection->start)),
                                                              FormatPrecise(m_source->toMs(selection->end)), seconds(selection->length())));
    }
    else if (!m_gap)
    {
        m_infoLabel->setText(tr("Drag to select, click to set the playhead. The wheel zooms; Shift and the wheel scroll."));
    }
}

void SongEditorDialog::pickGap(const std::optional<EditGap>& gap)
{
    m_gap = gap;
    m_wave->setPickedGap(gap);
    m_putBackButton->setVisible(gap.has_value());
    if (gap)
    {
        m_infoLabel->setText(tr("Cut part: %1").arg(seconds(gap->source.length())));
    }
    else if (!m_selection)
    {
        setSelection(std::nullopt); // the hint again
    }
}

void SongEditorDialog::cutSelection()
{
    if (m_selection)
    {
        const EditSpan part = *m_selection;
        change(edit().cut(part.start, part.end), tr("Cut %1.").arg(seconds(part.length())), part.start);
    }
}

void SongEditorDialog::trimToSelection()
{
    if (m_selection)
    {
        const EditSpan part = *m_selection;
        change(edit().keepOnly(part.start, part.end), tr("Trimmed to %1.").arg(seconds(part.length())), 0);
    }
}

void SongEditorDialog::selectFrom(bool start)
{
    const qint64 position = m_preview->position();
    EditSpan span;
    if (start)
    {
        span = {position, m_selection && m_selection->end > position ? m_selection->end : edit().length()};
    }
    else
    {
        span = {m_selection && m_selection->start < position ? m_selection->start : 0, position};
    }
    pickGap(std::nullopt);
    setSelection(span.length() > 0 ? std::optional<EditSpan>(span) : std::nullopt);
}

void SongEditorDialog::movePlayhead(double secondsBy, bool select)
{
    const qint64 from = m_preview->position();
    const qint64 to = qBound<qint64>(0, from + static_cast<qint64>(secondsBy * m_source->sampleRate()), edit().length());
    if (select)
    {
        const bool extends = m_selection && (m_selection->start == from || m_selection->end == from);
        m_selectAnchor = extends ? (m_selection->start == from ? m_selection->end : m_selection->start) : from;
        pickGap(std::nullopt);
        setSelection(to == m_selectAnchor ? std::nullopt
                                          : std::optional<EditSpan>({qMin(to, m_selectAnchor), qMax(to, m_selectAnchor)}));
    }
    seek(to);
    setView(m_view.showing(to));
}

// Saving

void SongEditorDialog::askSave()
{
    if (!m_source || isWorking() || !m_saveButton->isEnabled())
    {
        return;
    }
    m_preview->stop();
    m_tick->stop();
    updatePlayhead();
    const bool canReplace = m_source->format().canReplace;
    QMessageBox box(this);
    box.setWindowTitle(tr("Save the edited song"));
    box.setIcon(QMessageBox::Question);
    box.setText(canReplace ? tr("Save it as a new copy next to the original, or replace the original?")
                           : tr("It's saved as a new M4A copy next to the original."));
    box.setInformativeText(canReplace ? tr("Replacing can't be undone.")
                                      : tr("Dusktune can't write this song's format, so the original can't be replaced."));
    QPushButton* copy = box.addButton(tr("Save as a new copy"), QMessageBox::AcceptRole);
    QPushButton* replace = canReplace ? box.addButton(tr("Replace"), QMessageBox::DestructiveRole) : nullptr;
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(copy);
    box.exec();
    if (box.clickedButton() == copy)
    {
        save(false);
    }
    else if (replace && box.clickedButton() == replace)
    {
        save(true);
    }
}

void SongEditorDialog::save(bool replace)
{
    QString folder = FolderOf(m_track.path);
    if (!replace)
    {
        // Somewhere Dusktune may not write (a CD, a shared folder): the copy can go elsewhere.
        QTemporaryFile probe(folder + QStringLiteral("/Dusktune-XXXXXX.afedit"));
        if (!probe.open())
        {
            folder = QFileDialog::getExistingDirectory(this, tr("This song's folder is read-only. Choose where to save the copy"));
            if (folder.isEmpty())
            {
                return;
            }
        }
    }
    for (QWidget* widget : {m_tools, static_cast<QWidget*>(m_wave), static_cast<QWidget*>(m_overview)})
    {
        widget->setEnabled(false);
    }
    for (QAbstractButton* button : m_modes->buttons())
    {
        button->setEnabled(false);
    }
    m_saveButton->hide();
    m_saveBar->show();
    m_cancelButton->setEnabled(true);
    m_cancelButton->show();
    m_statusLabel->setText(tr("Saving…"));

    auto rendered = std::make_shared<QString>();
    auto error = std::make_shared<QString>();
    runWorker(
        [this, source = m_source, now = edit(), folder, rendered, error]() {
            *rendered = RenderEditedSong(*source, now, folder, [this](double done) { emit workProgress(done); }, m_cancel, error.get());
            if (m_closing && !rendered->isEmpty())
            {
                QFile::remove(*rendered);
            }
        },
        [this, rendered, error, replace]() { onRendered(*rendered, *error, replace); });
}

void SongEditorDialog::onRendered(const QString& rendered, const QString& error, bool replace)
{
    for (QWidget* widget : {m_tools, static_cast<QWidget*>(m_wave), static_cast<QWidget*>(m_overview)})
    {
        widget->setEnabled(true);
    }
    for (QAbstractButton* button : m_modes->buttons())
    {
        button->setEnabled(true);
    }
    m_saveBar->hide();
    m_cancelButton->hide();
    m_saveButton->show();
    m_wave->setFocus();

    const auto failed = [this](const QString& why) {
        m_statusLabel->setText(tr("Not saved. Your original file isn't changed."));
        ErrorReporter::warn(this, tr("Couldn't save the edited song"), why + QStringLiteral("\n\n") + tr("Nothing was changed."));
    };
    if (rendered.isEmpty())
    {
        if (error.isEmpty())
        {
            m_statusLabel->setText(tr("Cancelled. Nothing was saved."));
        }
        else
        {
            failed(error);
        }
        return;
    }
    if (m_cancel.load()) // clicked just as it finished
    {
        QFile::remove(rendered);
        m_statusLabel->setText(tr("Cancelled. Nothing was saved."));
        return;
    }

    QString problem;
    if (!replace)
    {
        const QString copy = KeepAsEditedCopy(rendered, m_track.path, m_source->format().suffix, &problem);
        if (copy.isEmpty())
        {
            failed(problem);
            return;
        }
        m_savedEdit = edit();
        m_statusLabel->setText(tr("Saved as %1.").arg(QFileInfo(copy).fileName()));
        if (copySaved)
        {
            copySaved(copy);
        }
        return;
    }

    const bool cutSomething = edit().spans != AudioEdit::whole(m_source->frames()).spans;
    if (!m_source->fileUnchanged()) // while the edit was being saved
    {
        QFile::remove(rendered);
        failed(tr("The song's file was changed by something else. Close the editor and open the song again."));
        return;
    }
    const auto swap = [&]() { return ReplaceWithEditedSong(rendered, m_track.path, &problem); };
    if (replaceSong ? !replaceSong(*m_source, edit(), swap) : !swap())
    {
        failed(problem);
        return;
    }
    // Like the phone app, the lyrics keep their times.
    const bool timed = std::any_of(m_lines.begin(), m_lines.end(), [](const EditLyricLine& line) { return line.isTimed(); });
    m_statusLabel->setText(cutSomething && timed ? tr("The song was replaced with your edit. Its lyrics keep their old times: set them under Lyrics.")
                                                 : tr("The song was replaced with your edit."));
    openSong(); // carry on from the file as it is now
}

// Lyrics

QWidget* SongEditorDialog::buildLyricsPage()
{
    m_lyricsStack = new QStackedWidget();

    auto* page = new QWidget();
    auto* l = new QVBoxLayout(page);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(10);
    m_closeUp = new EditWaveform(m_t);
    m_closeUp->setSelectable(false);
    m_closeUp->setFixedHeight(110);
    m_closeUp->setFocusPolicy(Qt::NoFocus);
    m_closeUp->setAccessibleName(tr("Waveform"));
    connect(m_closeUp, &EditWaveform::clicked, this, &SongEditorDialog::seek);
    l->addWidget(m_closeUp);

    auto* row = new QHBoxLayout();
    row->setSpacing(8);
    m_lyricsPlayButton = EditorButton(tr("Play"), "PrimaryButton");
    m_lyricsPlayButton->setIcon(theme::icon(theme::Icon::Play, m_t.accentText, QColor(), QColor(), 14));
    m_lyricsPlayButton->setMinimumWidth(100);
    m_lyricsPlayButton->setToolTip(tr("Play") + QStringLiteral(" (Space)"));
    connect(m_lyricsPlayButton, &QPushButton::clicked, this, &SongEditorDialog::togglePlay);
    row->addWidget(m_lyricsPlayButton);
    QPushButton* back = EditorButton(tr("Back %1 s").arg(kLyricsBackSeconds));
    back->setToolTip(tr("Back %1 s").arg(kLyricsBackSeconds) + QStringLiteral(" (Ctrl+←)"));
    connect(back, &QPushButton::clicked, this, [this]() { seek(m_preview->position() - m_source->fromMs(kLyricsBackSeconds * 1000)); });
    row->addWidget(back);
    m_lyricsTimeLabel = new QLabel(QStringLiteral("0:00.00"));
    row->addSpacing(4);
    row->addWidget(m_lyricsTimeLabel);
    row->addStretch();
    m_setNowButton = EditorButton(tr("Set to now"));
    m_setNowButton->setToolTip(tr("The selected line starts now; the next one is picked for you") + QStringLiteral(" (Enter)"));
    connect(m_setNowButton, &QPushButton::clicked, this, &SongEditorDialog::setLineToNow);
    row->addWidget(m_setNowButton);
    const auto addNudges = [this, row](const QString& caption, bool all) {
        row->addSpacing(8);
        auto* label = new QLabel(caption);
        label->setObjectName("MutedLabel");
        row->addWidget(label);
        for (qint64 ms : {-kNudgeMs, kNudgeMs})
        {
            QPushButton* button = EditorButton(ms < 0 ? QStringLiteral("−0.05") : QStringLiteral("+0.05"), "FlatButton");
            const QString what = all ? (ms < 0 ? tr("All lines 0.05 s earlier") : tr("All lines 0.05 s later"))
                                     : (ms < 0 ? tr("This line 0.05 s earlier") : tr("This line 0.05 s later"));
            button->setAccessibleName(what);
            button->setToolTip(all ? what : what + (ms < 0 ? QStringLiteral(" (,)") : QStringLiteral(" (.)")));
            connect(button, &QPushButton::clicked, this, [this, ms, all]() { nudge(ms, all); });
            row->addWidget(button);
            if (!all)
            {
                m_nudgeButtons << button;
            }
        }
    };
    addNudges(tr("This line:"), false);
    addNudges(tr("All lines:"), true);
    l->addLayout(row);

    m_table = new QTableWidget(0, 2);
    m_table->horizontalHeader()->hide();
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_table->setColumnWidth(0, 96);
    m_table->verticalHeader()->setDefaultSectionSize(34);
    m_table->setShowGrid(false);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_table->setAccessibleName(tr("Lyric lines"));
    m_table->installEventFilter(this); // Space, Enter and the nudge keys
    connect(m_table, &QTableWidget::cellClicked, this, [this](int line) {
        if (m_lines[line].isTimed())
        {
            seek(m_source->fromMs(m_lines[line].ms));
        }
    });
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &SongEditorDialog::updateLyricsPage);
    l->addWidget(m_table, 1);

    auto* bottom = new QHBoxLayout();
    bottom->setSpacing(10);
    m_lyricsStatusLabel = new QLabel(tr("Play the song, pick a line, and click Set to now when it starts."));
    m_lyricsStatusLabel->setObjectName("PageSubtitle");
    m_lyricsStatusLabel->setWordWrap(true);
    bottom->addWidget(m_lyricsStatusLabel, 1);
    QPushButton* exportButton = EditorButton(tr("Export .lrc…"));
    exportButton->setToolTip(tr("Saves a lyrics file other players can read."));
    connect(exportButton, &QPushButton::clicked, this, &SongEditorDialog::exportLrc);
    bottom->addWidget(exportButton);
    m_lyricsSaveButton = EditorButton(tr("Save"), "PrimaryButton");
    m_lyricsSaveButton->setToolTip(tr("Keeps the new timing for this song in Dusktune") + QStringLiteral(" (Ctrl+S)"));
    connect(m_lyricsSaveButton, &QPushButton::clicked, this, &SongEditorDialog::saveLyrics);
    bottom->addWidget(m_lyricsSaveButton);
    l->addLayout(bottom);
    m_lyricsStack->addWidget(page);

    auto* none = new QWidget();
    auto* n = new QVBoxLayout(none);
    n->addStretch();
    m_noLyricsLabel = new QLabel();
    m_noLyricsLabel->setAlignment(Qt::AlignCenter);
    m_noLyricsLabel->setWordWrap(true);
    n->addWidget(m_noLyricsLabel);
    n->addSpacing(8);
    m_findLyricsButton = EditorButton(tr("Find lyrics online"));
    connect(m_findLyricsButton, &QPushButton::clicked, this, &SongEditorDialog::findLyricsOnline);
    n->addWidget(m_findLyricsButton, 0, Qt::AlignHCenter);
    n->addStretch();
    m_lyricsStack->addWidget(none);
    return m_lyricsStack;
}

void SongEditorDialog::loadLyrics()
{
    LyricsResult lyrics = ReadCachedLyrics(m_track.path);
    if (lyrics.rawText.isEmpty())
    {
        lyrics = ReadSidecarLyrics(m_track.path);
    }
    setLyrics(lyrics, m_lyricsOffsetMs);
    if (m_lines.isEmpty())
    {
        m_noLyricsLabel->setText(tr("This song has no lyrics yet. A .lrc or .txt file next to it, with the same name, works too."));
    }
}

void SongEditorDialog::findLyricsOnline()
{
    m_findLyricsButton->setEnabled(false);
    m_noLyricsLabel->setText(tr("Looking on LRCLIB…"));
    QUrlQuery query;
    query.addQueryItem("track_name", m_track.title.isEmpty() ? QFileInfo(m_track.path).completeBaseName() : m_track.title);
    if (!m_track.artist.isEmpty())
    {
        query.addQueryItem("artist_name", m_track.artist);
    }
    QUrl url(QStringLiteral("https://lrclib.net/api/search"));
    url.setQuery(query);
    QNetworkReply* reply = NetworkGet(m_network, url);
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        m_findLyricsButton->setEnabled(true);
        if (reply->error() != QNetworkReply::NoError)
        {
            m_noLyricsLabel->setText(tr("Couldn't connect. Check your internet connection and try again."));
            return;
        }
        // The version of this length first, then any; synced before plain.
        LyricsResult best;
        int bestScore = 0;
        const double length = m_source ? m_source->toMs(m_source->frames()) / 1000.0 : m_track.durationSeconds;
        for (const QJsonValue& value : QJsonDocument::fromJson(reply->readAll()).array())
        {
            const QJsonObject song = value.toObject();
            const QString synced = song.value("syncedLyrics").toString();
            const QString plain = song.value("plainLyrics").toString();
            const bool sameLength = std::abs(song.value("duration").toDouble() - length) <= 5.0;
            const int score = (sameLength ? 2 : 0) + (!synced.trimmed().isEmpty() ? 2 : !plain.trimmed().isEmpty() ? 1 : -10);
            if (score > bestScore)
            {
                bestScore = score;
                best = synced.trimmed().isEmpty() ? LyricsResult{plain, false} : LyricsResult{synced, true};
            }
        }
        if (best.rawText.isEmpty())
        {
            m_noLyricsLabel->setText(tr("No lyrics found for this song."));
            return;
        }
        WriteCachedLyrics(m_track.path, best.rawText, best.synced);
        setLyrics(best, m_lyricsOffsetMs);
        updatePlayhead();
    });
}

void SongEditorDialog::setLyrics(const LyricsResult& lyrics, int offsetMs)
{
    m_lines = lyrics.rawText.isEmpty() ? QVector<EditLyricLine>() : EditLinesFrom(lyrics, offsetMs);
    m_lyricsChanged = false;
    m_shownLine = -2;
    m_table->setRowCount(m_lines.size());
    for (int i = 0; i < m_lines.size(); ++i)
    {
        auto* time = new QTableWidgetItem();
        time->setForeground(m_t.muted);
        m_table->setItem(i, 0, time);
        m_table->setItem(i, 1, new QTableWidgetItem(m_lines[i].text.isEmpty() ? QStringLiteral("♪") : m_lines[i].text));
    }
    if (!m_lines.isEmpty())
    {
        m_table->selectRow(0);
    }
    m_lyricsStack->setCurrentIndex(m_lines.isEmpty() ? 1 : 0);
    updateLyricsPage();
}

void SongEditorDialog::updateLyricsPage()
{
    for (int i = 0; i < m_lines.size(); ++i)
    {
        m_table->item(i, 0)->setText(m_lines[i].isTimed() ? FormatPrecise(m_lines[i].ms) : QStringLiteral("--:--.--"));
    }
    const int line = m_table->currentRow();
    const bool picked = line >= 0 && line < m_lines.size();
    m_setNowButton->setEnabled(picked);
    for (QPushButton* button : m_nudgeButtons)
    {
        button->setEnabled(picked && m_lines[line].isTimed());
    }
    m_lyricsSaveButton->setEnabled(m_lyricsChanged);
}

void SongEditorDialog::updateLyricsPlayhead()
{
    const qint64 position = m_preview->position();
    const qint64 window = m_source->fromMs(kCloseUpMs);
    WaveView view = WaveView::whole(m_source->frames(), window);
    view.frames = qMin(window, qMax<qint64>(1, m_source->frames()));
    m_closeUp->setView(view.at(position - window / 2));
    m_closeUp->setPlayhead(position);

    const qint64 ms = m_source->toMs(position);
    const int current = CurrentLyricLine(m_lines, ms);
    QVector<qint64> markers;
    int currentMarker = -1;
    for (int i = 0; i < m_lines.size(); ++i)
    {
        if (m_lines[i].isTimed())
        {
            currentMarker = i == current ? static_cast<int>(markers.size()) : currentMarker;
            markers << m_source->fromMs(m_lines[i].ms);
        }
    }
    m_closeUp->setMarkers(markers, currentMarker);
    m_lyricsTimeLabel->setText(FormatPrecise(ms));
    if (current != m_shownLine)
    {
        for (int i : {m_shownLine, current})
        {
            if (i >= 0 && i < m_lines.size())
            {
                QTableWidgetItem* item = m_table->item(i, 1);
                QFont font = item->font();
                font.setBold(i == current);
                item->setFont(font);
                item->setForeground(i == current ? m_t.accent : m_t.text);
            }
        }
        m_shownLine = current;
        if (current >= 0 && m_preview->isPlaying())
        {
            m_table->scrollTo(m_table->model()->index(current, 1), QAbstractItemView::PositionAtCenter);
        }
    }
}

void SongEditorDialog::setLineToNow()
{
    const int line = m_table->currentRow();
    if (line < 0 || line >= m_lines.size())
    {
        return;
    }
    SetLyricTime(m_lines[line], m_source->toMs(m_preview->position()));
    m_lyricsChanged = true;
    if (line + 1 < m_lines.size())
    {
        m_table->selectRow(line + 1); // ready for its moment
    }
    updateLyricsPage();
    updateLyricsPlayhead();
}

void SongEditorDialog::nudge(qint64 ms, bool all)
{
    const int line = m_table->currentRow();
    if (all)
    {
        ShiftLyrics(m_lines, ms);
        m_lyricsChanged |= std::any_of(m_lines.begin(), m_lines.end(), [](const EditLyricLine& l) { return l.isTimed(); });
    }
    else if (line >= 0 && line < m_lines.size() && m_lines[line].isTimed())
    {
        SetLyricTime(m_lines[line], m_lines[line].ms + ms);
        m_lyricsChanged = true;
    }
    updateLyricsPage();
    updateLyricsPlayhead();
}

void SongEditorDialog::saveLyrics()
{
    if (!m_lyricsChanged)
    {
        return;
    }
    if (!SaveEditedLyrics(m_track.path, FormatLrc(m_lines)))
    {
        ErrorReporter::warn(this, tr("Couldn't save the lyrics"), tr("The file couldn't be written."));
        return;
    }
    m_lyricsOffsetMs = 0;
    m_lyricsChanged = false;
    m_lyricsStatusLabel->setText(tr("Saved. Dusktune uses the new timing for this song."));
    updateLyricsPage();
    if (lyricsSaved)
    {
        lyricsSaved();
    }
}

void SongEditorDialog::exportLrc()
{
    const QFileInfo song(m_track.path);
    const QString path = QFileDialog::getSaveFileName(this, tr("Export .lrc"), song.dir().filePath(song.completeBaseName() + QStringLiteral(".lrc")),
                                                      tr("Lyrics") + QStringLiteral(" (*.lrc)"));
    if (path.isEmpty())
    {
        return;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(FormatLrc(m_lines, m_track.title, m_track.artist).toUtf8()) < 0 || !file.commit())
    {
        ErrorReporter::warn(this, tr("Couldn't save the lyrics"), tr("The file couldn't be written."));
        return;
    }
    m_lyricsStatusLabel->setText(tr("Saved as %1.").arg(QFileInfo(path).fileName()));
}

// Keys, closing

bool SongEditorDialog::handleKey(QKeyEvent* event)
{
    if (!m_source || isWorking())
    {
        return false;
    }
    const bool ctrl = event->modifiers() & Qt::ControlModifier;
    const bool shift = event->modifiers() & Qt::ShiftModifier;
    const int key = event->key();
    if (key == Qt::Key_Space && !event->isAutoRepeat() && (m_stack->currentIndex() == 1 || !m_lines.isEmpty()))
    {
        togglePlay();
        return true;
    }

    if (m_stack->currentIndex() == 2)
    {
        if (m_lines.isEmpty())
        {
            return false;
        }
        switch (key)
        {
            case Qt::Key_Return:
            case Qt::Key_Enter:
                if (!event->isAutoRepeat())
                {
                    setLineToNow();
                }
                return true;
            case Qt::Key_Comma:  nudge(-kNudgeMs, false); return true;
            case Qt::Key_Period: nudge(kNudgeMs, false); return true;
            case Qt::Key_Left:   seek(m_preview->position() - m_source->fromMs(ctrl ? kLyricsBackSeconds * 1000 : 1000)); return true;
            case Qt::Key_Right:  seek(m_preview->position() + m_source->fromMs(ctrl ? kLyricsBackSeconds * 1000 : 1000)); return true;
            case Qt::Key_S:
                if (ctrl)
                {
                    saveLyrics();
                    return true;
                }
                return false;
            default: return false;
        }
    }

    if (ctrl)
    {
        switch (key)
        {
            case Qt::Key_Z: goToStep(shift ? m_step + 1 : m_step - 1); return true;
            case Qt::Key_Y: goToStep(m_step + 1); return true;
            case Qt::Key_X: cutSelection(); return true;
            case Qt::Key_S: askSave(); return true;
            case Qt::Key_A:
                pickGap(std::nullopt);
                setSelection(edit().length() > 0 ? std::optional<EditSpan>({0, edit().length()}) : std::nullopt);
                return true;
            case Qt::Key_Left:  movePlayhead(-0.05, shift); return true;
            case Qt::Key_Right: movePlayhead(0.05, shift); return true;
            default: return false;
        }
    }
    const qint64 middle = m_view.start + m_view.frames / 2;
    const qint64 playhead = m_preview->position();
    const qint64 focus = playhead >= m_view.start && playhead <= m_view.end() ? playhead : middle;
    const double length = static_cast<double>(edit().length()) / m_source->sampleRate();
    switch (key)
    {
        case Qt::Key_Left:  movePlayhead(-1.0, shift); return true;
        case Qt::Key_Right: movePlayhead(1.0, shift); return true;
        case Qt::Key_Home:  movePlayhead(-length - 1.0, shift); return true;
        case Qt::Key_End:   movePlayhead(length + 1.0, shift); return true;
        case Qt::Key_Delete:
        case Qt::Key_Backspace: cutSelection(); return true;
        case Qt::Key_T: trimToSelection(); return true;
        case Qt::Key_I: selectFrom(true); return true;
        case Qt::Key_O: selectFrom(false); return true;
        case Qt::Key_Plus:
        case Qt::Key_Equal: setView(m_view.zoomed(2.0, focus)); return true;
        case Qt::Key_Minus: setView(m_view.zoomed(0.5, focus)); return true;
        case Qt::Key_0: setView(WaveView::whole(edit().length(), m_view.minFrames)); return true;
        case Qt::Key_Z: m_zoomSelectionButton->click(); return true;
        case Qt::Key_Escape:
            if (m_selection || m_gap)
            {
                setSelection(std::nullopt);
                pickGap(std::nullopt);
                return true;
            }
            return false; // closes the editor
        default: return false;
    }
}

void SongEditorDialog::keyPressEvent(QKeyEvent* event)
{
    if (!handleKey(event))
    {
        QDialog::keyPressEvent(event);
    }
}

bool SongEditorDialog::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_table && event->type() == QEvent::KeyPress && handleKey(static_cast<QKeyEvent*>(event)))
    {
        return true;
    }
    return QDialog::eventFilter(watched, event);
}

void SongEditorDialog::reject()
{
    if (isWorking() && m_source)
    {
        m_cancelButton->click(); // saving: stops that first
        return;
    }
    if (m_source)
    {
        const bool audio = edit().isChanged(m_source->frames()) && !(edit() == m_savedEdit);
        if ((audio || m_lyricsChanged)
            && !ErrorReporter::confirm(this, tr("Close without saving?"), tr("Your changes to this song aren't saved. Close anyway?")))
        {
            return;
        }
        m_preview->stop();
    }
    m_tick->stop();
    QDialog::reject();
}

}
