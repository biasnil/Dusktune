#include "dusktune/sync/sync_dialog.hpp"

#include "dusktune/sync/sync_plan_list.hpp"
#include "dusktune/sync/sync_texts.hpp"
#include "dusktune/theme.hpp"
#include "dusktune/translations.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace dusktune::sync {

namespace {

QVBoxLayout* PageLayout(QWidget* page, QLabel** title)
{
    auto* l = new QVBoxLayout(page);
    l->setContentsMargins(22, 20, 22, 18);
    l->setSpacing(10);
    *title = PlainLabel(QString(), "PanelTitle");
    l->addWidget(*title);
    return l;
}

}

double CopyFraction(int done, int failed, int total, qint64 bytes, qint64 of)
{
    const double part = of > 0 ? static_cast<double>(bytes) / static_cast<double>(of) : total > 0 ? static_cast<double>(done + failed) / total : 0.0;
    return qBound(0.0, part, 1.0);
}

QString ResultTitle(const SyncResult& result)
{
    return !result.error.isEmpty() ? Tr("Sync didn't work") : result.stopped ? Tr("Sync stopped") : Tr("Sync finished");
}

QStringList ResultLines(const SyncResult& result, const QString& name)
{
    const Progress& p = result.songs;
    QStringList lines;
    const auto number = [](int n) { return QLocale().toString(n); };
    if (!result.error.isEmpty())
    {
        lines << SyncErrorText(result.error, name);
    }
    if (p.doneHere > 0)
    {
        lines << (p.doneHere == 1 ? Tr("1 song was copied to this PC.") : Tr("%1 songs were copied to this PC.").arg(number(p.doneHere)));
    }
    if (p.doneThere > 0)
    {
        lines << (p.doneThere == 1 ? Tr("1 song was copied to %1.").arg(name)
                                   : Tr("%1 songs were copied to %2.").arg(number(p.doneThere), name));
    }
    if (p.doneHere <= 0 && p.doneThere <= 0 && result.error.isEmpty())
    {
        lines << Tr("No songs were copied.");
    }
    if (const int failed = p.failedHere + p.failedThere; failed > 0)
    {
        lines << (failed == 1 ? Tr("1 song couldn't be copied. Sync again to try it once more.")
                              : Tr("%1 songs couldn't be copied. Sync again to try them once more.").arg(number(failed)));
    }
    if (result.lovedAdded > 0)
    {
        lines << (result.lovedAdded == 1 ? Tr("1 song is now loved on this PC too.")
                                         : Tr("%1 songs are now loved on this PC too.").arg(number(result.lovedAdded)));
    }
    if (result.playlistsAdded > 0)
    {
        lines << (result.playlistsAdded == 1 ? Tr("1 new playlist on this PC.") : Tr("%1 new playlists on this PC.").arg(number(result.playlistsAdded)));
    }
    if (result.playlistSongsAdded > 0)
    {
        lines << (result.playlistSongsAdded == 1 ? Tr("1 song was added to playlists on this PC.")
                                                 : Tr("%1 songs were added to playlists on this PC.").arg(number(result.playlistSongsAdded)));
    }
    for (const QString& note : result.notes)
    {
        lines << PlainLine(note);
    }
    return lines;
}

SyncDialog::SyncDialog(QWidget* parent) : QDialog(parent), m_name(PeerName(QString())), m_pages(new QStackedWidget()), m_model(new PlanModel(this))
{
    setWindowTitle(tr("Sync"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(m_pages);
    m_pages->addWidget(buildWaitingPage());
    m_pages->addWidget(buildPlanPage());
    m_pages->addWidget(buildCopyPage());
    m_pages->addWidget(buildResultPage());
    resize(680, 560);
    connect(m_model, &PlanModel::totalsChanged, this, &SyncDialog::updatePlanTexts);
    connect(theme::Notifier::instance(), &theme::Notifier::changed, this, &SyncDialog::applyStyle);
    applyStyle();
    setPeerName(QString());
}

void SyncDialog::applyStyle()
{
    const bool dark = IsDark();
    setStyleSheet(DialogStyle(dark));
    for (QLabel* label : {m_space, m_here.failed, m_there.failed})
    {
        label->setStyleSheet(QStringLiteral("color: %1;").arg(ErrorColor(dark).name()));
    }
}

QWidget* SyncDialog::buildWaitingPage()
{
    auto* page = new QWidget();
    auto* l = PageLayout(page, &m_waitingTitle);
    m_waitingText = PlainLabel();
    l->addWidget(m_waitingText);
    auto* bar = new QProgressBar();
    bar->setRange(0, 0);
    bar->setTextVisible(false);
    bar->setAccessibleName(tr("Please wait"));
    l->addWidget(bar);
    l->addStretch();
    auto* buttons = new QHBoxLayout();
    buttons->addStretch();
    auto* cancel = SyncButton(tr("Cancel"));
    connect(cancel, &QPushButton::clicked, this, [this]() {
        emit stopRequested();
        hide();
    });
    buttons->addWidget(cancel);
    l->addLayout(buttons);
    return page;
}

QWidget* SyncDialog::buildPlanPage()
{
    auto* page = new QWidget();
    auto* l = PageLayout(page, &m_planTitle);
    m_planSummary = PlainLabel();
    l->addWidget(m_planSummary);
    m_list = new PlanList(m_model);
    m_list->setAccessibleName(tr("Songs to copy"));
    connect(m_list, &PlanList::dropRequested, this, [this](const QString& id) { askToDrop({id}); });
    l->addWidget(m_list, 1);
    m_noList = new QWidget();
    l->addWidget(m_noList, 1);
    m_planNotes = PlainLabel(QString(), "PageSubtitle");
    l->addWidget(m_planNotes);
    m_space = PlainLabel();
    l->addWidget(m_space);

    auto* buttons = new QHBoxLayout();
    m_dropUnticked = SyncButton(QString(), "LinkButton");
    connect(m_dropUnticked, &QPushButton::clicked, this, [this]() { askToDrop(m_model->untickedMissing()); });
    buttons->addWidget(m_dropUnticked);
    buttons->addStretch();
    auto* cancel = SyncButton(tr("Cancel"));
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(cancel);
    m_copy = SyncButton(QString(), "PrimaryButton");
    connect(m_copy, &QPushButton::clicked, this, &SyncDialog::copy);
    buttons->addWidget(m_copy);
    l->addLayout(buttons);
    return page;
}

SyncDialog::Direction SyncDialog::addDirection(QVBoxLayout* page)
{
    Direction d{};
    d.heading = PlainLabel();
    QFont bold = d.heading->font();
    bold.setWeight(QFont::DemiBold);
    d.heading->setFont(bold);
    d.bar = new QProgressBar();
    d.bar->setRange(0, 1000);
    d.bar->setTextVisible(false);
    d.numbers = PlainLabel();
    d.title = PlainLabel(QString(), "PageSubtitle");
    d.failed = PlainLabel();
    page->addSpacing(8);
    page->addWidget(d.heading);
    page->addWidget(d.bar);
    page->addWidget(d.numbers);
    page->addWidget(d.title);
    page->addWidget(d.failed);
    return d;
}

QWidget* SyncDialog::buildCopyPage()
{
    auto* page = new QWidget();
    auto* l = PageLayout(page, &m_copyTitle);
    m_copyText = PlainLabel();
    l->addWidget(m_copyText);
    m_here = addDirection(l);
    m_there = addDirection(l);
    l->addStretch();
    l->addWidget(PlainLabel(tr("You can close this window: copying goes on. If you stop, the songs that have arrived stay."), "PageSubtitle"));
    auto* buttons = new QHBoxLayout();
    auto* stop = SyncButton(tr("Stop"));
    connect(stop, &QPushButton::clicked, this, &SyncDialog::stopRequested);
    buttons->addWidget(stop);
    buttons->addStretch();
    m_hide = SyncButton(tr("Close"));
    connect(m_hide, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(m_hide);
    l->addLayout(buttons);
    return page;
}

QWidget* SyncDialog::buildResultPage()
{
    auto* page = new QWidget();
    auto* l = PageLayout(page, &m_resultTitle);
    // There can be many playlists with missing songs.
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* lines = new QWidget();
    m_resultLines = new QVBoxLayout(lines);
    m_resultLines->setContentsMargins(0, 0, 8, 0);
    m_resultLines->setSpacing(8);
    m_resultLines->addStretch();
    scroll->setWidget(lines);
    l->addWidget(scroll, 1);
    auto* buttons = new QHBoxLayout();
    buttons->addStretch();
    m_again = SyncButton(tr("Try again"));
    connect(m_again, &QPushButton::clicked, this, &SyncDialog::againRequested);
    buttons->addWidget(m_again);
    m_resultDone = SyncButton(tr("Done"), "PrimaryButton");
    connect(m_resultDone, &QPushButton::clicked, this, &QDialog::accept);
    buttons->addWidget(m_resultDone);
    l->addLayout(buttons);
    return page;
}

void SyncDialog::setPeerName(const QString& name)
{
    m_name = PeerName(name);
    m_model->setPeerName(name);
    m_here.heading->setText(tr("To this PC"));
    m_there.heading->setText(tr("To %1").arg(m_name));
    m_here.bar->setAccessibleName(m_here.heading->text());
    m_there.bar->setAccessibleName(m_there.heading->text());
    updatePlanTexts();
}

void SyncDialog::beginNew()
{
    m_hasPlan = false;
    m_sent = false;
    m_model->setPlan(Plan(), false);
    showProgress(Progress());
}

void SyncDialog::showPhase(SyncPhase phase, bool startedHere)
{
    switch (phase)
    {
        case SyncPhase::Idle:
            break;
        case SyncPhase::Preparing:
            m_sent = false;
            m_waitingTitle->setText(tr("Comparing the songs on both devices…"));
            m_waitingText->setText(startedHere ? tr("First you see what is missing. Nothing is copied until you agree.")
                                               : tr("Started on %1.").arg(m_name));
            m_pages->setCurrentIndex(Waiting);
            break;
        case SyncPhase::Planning:
            break; // the plan itself opens the page
        case SyncPhase::OtherPlans:
            m_waitingTitle->setText(tr("%1 shows what is missing").arg(m_name));
            m_waitingText->setText(tr("Choose there what to copy. It starts when you agree on the phone."));
            m_pages->setCurrentIndex(Waiting);
            break;
        case SyncPhase::Copying:
        case SyncPhase::Lists:
        case SyncPhase::Paused:
        {
            const bool paused = phase == SyncPhase::Paused;
            m_copyTitle->setText(paused ? tr("Waiting for the connection")
                                 : phase == SyncPhase::Lists ? tr("Syncing playlists and loved songs…") : tr("Copying songs"));
            m_copyText->setText(paused ? tr("Copying goes on by itself once both devices are on the same Wi-Fi with Dusktune open.")
                                       : startedHere ? QString() : tr("Started on %1.").arg(m_name));
            m_copyText->setVisible(!m_copyText->text().isEmpty());
            m_here.bar->setEnabled(!paused);
            m_there.bar->setEnabled(!paused);
            if (m_pages->currentIndex() != Copying)
            {
                m_pages->setCurrentIndex(Copying);
                m_hide->setDefault(true);
                m_hide->setFocus(); // not Stop: a second Enter on "Copy all missing" would press it
            }
            break;
        }
    }
}

void SyncDialog::showPlan(const Plan& plan)
{
    m_model->setPlan(plan, m_hasPlan);
    m_hasPlan = true;
    m_sent = false;
    m_plan = plan;
    m_plan.songs.clear();
    updatePlanTexts();
    m_pages->setCurrentIndex(Planning);
    m_copy->setDefault(true);
    m_list->setCurrentIndex(m_model->index(0));
    (m_model->isEmpty() ? static_cast<QWidget*>(m_copy) : m_list)->setFocus();
}

void SyncDialog::updatePlanTexts()
{
    const PlanTotals t = m_model->totals();
    const auto number = [](int n) { return QLocale().toString(n); };
    const bool empty = m_model->isEmpty();
    m_planTitle->setText(empty ? tr("Nothing is missing on either device") : tr("This is what's missing"));

    QStringList summary;
    if (t.here > 0)
    {
        summary << tr("%1 to this PC (%2).").arg(SongsText(t.here), SizeText(t.bytesHere));
    }
    if (t.there > 0)
    {
        summary << tr("%1 to %2 (%3).").arg(SongsText(t.there), m_name, SizeText(t.bytesThere));
    }
    if (!empty && t.here + t.there == 0)
    {
        summary << tr("No songs are chosen.");
    }
    if (m_plan.lists)
    {
        summary << (empty ? tr("Continue syncs playlists and loved songs.") : tr("Playlists and loved songs follow after the songs."));
    }
    m_planSummary->setText(JoinSentences(summary));
    m_planSummary->setVisible(!summary.isEmpty());
    m_list->setVisible(!empty);
    m_noList->setVisible(empty);

    QStringList notes;
    if (m_model->checkCount() > 0)
    {
        notes << tr("Songs to check may be on the other device already, under a slightly different name or length. They are only copied "
                    "if you tick them.");
    }
    if (m_plan.cannotPlayThere > 0)
    {
        notes << (m_plan.cannotPlayThere == 1 ? tr("1 song can't be played on %1, so it isn't copied.").arg(m_name)
                                              : tr("%1 songs can't be played on %2, so they aren't copied.").arg(number(m_plan.cannotPlayThere), m_name));
    }
    if (m_plan.cannotPlayHere > 0)
    {
        notes << (m_plan.cannotPlayHere == 1 ? tr("1 song can't be played on this PC, so it isn't copied.")
                                             : tr("%1 songs can't be played on this PC, so they aren't copied.").arg(number(m_plan.cannotPlayHere)));
    }
    m_planNotes->setText(notes.join('\n'));
    m_planNotes->setVisible(!notes.isEmpty());

    // Rounded up: with exactly the shown space freed it has to fit.
    const auto missing = [](qint64 bytes) { return SizeText((bytes + 1024 * 1024 - 1) / (1024 * 1024) * 1024 * 1024); };
    QStringList space;
    if (t.shortHere > 0)
    {
        space << tr("%1 more space is needed on this PC. Untick some songs or free up space.").arg(missing(t.shortHere));
    }
    if (t.shortThere > 0)
    {
        space << tr("%1 more space is needed on %2. Untick some songs or free up space there.").arg(missing(t.shortThere), m_name);
    }
    m_space->setText(space.join('\n'));
    m_space->setVisible(!space.isEmpty());

    m_dropUnticked->setText(t.unticked == 1 ? tr("Don't ask again about 1 unticked song")
                                            : tr("Don't ask again about %1 unticked songs").arg(number(t.unticked)));
    m_dropUnticked->setVisible(t.unticked > 0);

    switch (t.button)
    {
        case PlanTotals::Button::CopyAllMissing: m_copy->setText(tr("Copy all missing")); break;
        case PlanTotals::Button::CopySome:
            m_copy->setText(t.here + t.there == 1 ? tr("Copy 1 song") : tr("Copy %1 songs").arg(number(t.here + t.there)));
            break;
        case PlanTotals::Button::Continue: m_copy->setText(tr("Continue")); break;
        case PlanTotals::Button::Done: m_copy->setText(tr("Done")); break;
    }
    m_copy->setEnabled(space.isEmpty() && !m_sent);
}

void SyncDialog::copy()
{
    if (m_sent)
    {
        return;
    }
    if (m_model->totals().button == PlanTotals::Button::Done)
    {
        accept(); // leaving the plan ends the sync
        return;
    }
    m_sent = true;
    m_copy->setEnabled(false);
    emit copyRequested(m_model->tickedIds());
}

void SyncDialog::askToDrop(const QSet<QString>& ids)
{
    if (ids.isEmpty() || m_sent)
    {
        return;
    }
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(tr("Don't ask again"));
    box.setTextFormat(Qt::PlainText);
    box.setText(ids.size() == 1 ? tr("Don't ask about this song again?")
                                : tr("Don't ask about %1 songs again?").arg(QLocale().toString(ids.size())));
    box.setInformativeText(tr("A sync started on this PC won't offer them any more. Nothing is deleted."));
    QPushButton* yes = box.addButton(tr("Don't ask again"), QMessageBox::AcceptRole);
    box.addButton(tr("Cancel"), QMessageBox::RejectRole);
    box.setDefaultButton(yes);
    box.exec();
    if (box.clickedButton() == yes && m_pages->currentIndex() == Planning)
    {
        m_model->drop(ids);
        emit skipRequested(ids);
    }
}

void SyncDialog::showDirection(const Direction& d, int done, int failed, int total, qint64 bytes, qint64 of, const QString& title)
{
    const bool any = total > 0;
    d.bar->setVisible(any);
    d.bar->setValue(qRound(CopyFraction(done, failed, total, bytes, of) * 1000));
    const QLocale locale;
    d.numbers->setText(any ? tr("%1 of %2, %3 of %4").arg(locale.toString(done), SongsText(total), SizeText(bytes), SizeText(of))
                           : tr("Nothing to copy"));
    const QString plain = PlainLine(title);
    // One line: a long title must not move everything below it.
    d.title->setWordWrap(false);
    d.title->setMinimumWidth(1);
    d.title->setText(d.title->fontMetrics().elidedText(plain, Qt::ElideRight, qMax(200, d.bar->width())));
    d.title->setVisible(any);
    d.failed->setText(failed == 1 ? tr("1 song couldn't be copied") : tr("%1 songs couldn't be copied").arg(locale.toString(failed)));
    d.failed->setVisible(failed > 0);
}

void SyncDialog::showProgress(const Progress& p)
{
    showDirection(m_here, p.doneHere, p.failedHere, p.totalHere, p.bytesHere, p.ofHere, p.titleHere);
    showDirection(m_there, p.doneThere, p.failedThere, p.totalThere, p.bytesThere, p.ofThere, p.titleThere);
}

void SyncDialog::showResult(const SyncResult& result)
{
    m_resultTitle->setText(ResultTitle(result));
    while (m_resultLines->count() > 1)
    {
        QLayoutItem* item = m_resultLines->takeAt(0);
        delete item->widget();
        delete item;
    }
    for (const QString& line : ResultLines(result, m_name))
    {
        m_resultLines->insertWidget(m_resultLines->count() - 1, PlainLabel(line));
    }
    m_again->setVisible(!result.error.isEmpty());
    m_pages->setCurrentIndex(Result);
    m_resultDone->setDefault(true);
    m_resultDone->setFocus();
}

void SyncDialog::done(int result)
{
    const int page = m_pages->currentIndex();
    if (page == Planning && !m_sent)
    {
        emit stopRequested();
    }
    else if (page == Result)
    {
        emit resultRead();
    }
    QDialog::done(result);
}

}
