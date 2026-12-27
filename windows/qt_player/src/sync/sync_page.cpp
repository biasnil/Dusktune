#include "dusktune/sync/sync_page.hpp"

#include "dusktune/sync/sync_dialog.hpp"
#include "dusktune/sync/sync_folder.hpp"
#include "dusktune/sync/sync_pairing_dialog.hpp"
#include "dusktune/sync/sync_service.hpp"
#include "dusktune/sync/sync_texts.hpp"
#include "dusktune/theme.hpp"
#include "dusktune/widgets/settings_card.hpp"
#include "dusktune/widgets/toggle_switch.hpp"

#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>

namespace dusktune::sync {

namespace {

constexpr int kResultWaitMs = 500; // Idle and finished() come together, in either order

struct TextRow
{
    QWidget* row = nullptr;
    QLabel* title = nullptr;
    QLabel* text = nullptr;
    QVBoxLayout* words = nullptr;
    QHBoxLayout* right = nullptr;
};

TextRow MakeTextRow(const QString& title, const QString& text)
{
    TextRow r;
    r.row = new QWidget();
    r.row->setMinimumHeight(46);
    auto* l = new QHBoxLayout(r.row);
    l->setContentsMargins(16, 10, 16, 10);
    l->setSpacing(16);
    r.words = new QVBoxLayout();
    r.words->setSpacing(3);
    r.title = PlainLabel(title);
    r.words->addWidget(r.title);
    r.text = PlainLabel(text, "SettingsSubtitle");
    r.words->addWidget(r.text);
    l->addLayout(r.words, 1);
    r.right = new QHBoxLayout();
    r.right->setSpacing(8);
    l->addLayout(r.right);
    return r;
}

QPixmap Dot(const QColor& color, qreal dpr)
{
    QPixmap out(qRound(10 * dpr), qRound(10 * dpr));
    out.setDevicePixelRatio(dpr);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(QRectF(1, 1, 8, 8));
    return out;
}

bool IsRunning(SyncPhase phase)
{
    return phase != SyncPhase::Idle;
}

}

struct SyncSection::Private
{
    enum class StartedBy { Unknown, ThisPc, Phone };

    SyncSection* q;
    SyncService& service;
    LinkState state = LinkState::Off;
    Peer peer;
    SyncPhase phase = SyncPhase::Idle;
    StartedBy startedBy = StartedBy::Unknown;
    Progress progress;
    bool hasResult = false;
    SyncResult result;
    bool left = false; // the plan was left: what the engine still sends about it doesn't count
    bool firewall = false;
    SyncDialog* dialog = nullptr;
    QTimer* noResult = nullptr;

    QVector<QWidget*> rows;
    TextRow off, unpaired, phone, help, activity, lists, control;
    QWidget* links = nullptr;
    QPushButton* setUp = nullptr;
    QLabel* dot = nullptr;
    QPushButton* sync = nullptr;
    QPushButton* retry = nullptr;
    QPushButton* pairAgain = nullptr;
    QPushButton* firewallSettings = nullptr;
    QProgressBar* bar = nullptr;
    QPushButton* show = nullptr;
    QPushButton* stop = nullptr;
    ToggleSwitch* listsSwitch = nullptr;
    ToggleSwitch* controlSwitch = nullptr;
    QPushButton* pairOther = nullptr;
    QPushButton* forget = nullptr;

    Private(SyncSection* section, SyncService& s) : q(section), service(s) {}

    QString name() const { return PeerName(peer.name); }

    void build();
    void update();
    void updateActivity();
    void setVisibleRows(const QSet<QWidget*>& visible);

    void openPairing(bool turnOnFirst, bool pair);
    bool confirm(const QString& title, const QString& text, const QString& details, const QString& action);
    void pairAnother();
    void forgetPhone();
    void turnOff();

    SyncDialog* syncDialog();
    void showDialog();
    void startSync();
    void leave();
    void onPhase(SyncPhase next);
    void onPlan(const Plan& plan);
    void onFinished(const SyncResult& done);
};

void SyncSection::Private::build()
{
    q->setStyleSheet(DialogStyle(IsDark()));
    auto* page = new QVBoxLayout(q);
    page->setContentsMargins(0, 0, 0, 0);
    page->setSpacing(0);
    const SettingsCard card = AddSettingsSection(page, SyncSection::tr("Sync"));
    q->findChild<QLabel*>(QStringLiteral("SettingsSectionTitle"))->hide(); // its page already has this title
    const auto add = [&](QWidget* row) {
        AddSettingsRow(card, row);
        rows << row;
    };

    off = MakeTextRow(SyncSection::tr("Sync with your phone"),
                      SyncSection::tr("Copies the songs that are missing on this PC or on your phone, both ways, over your own Wi-Fi."));
    setUp = SyncButton(SyncSection::tr("Set up"), "PrimaryButton");
    QObject::connect(setUp, &QPushButton::clicked, q, [this]() { openPairing(true, !peer.isPaired()); });
    off.right->addWidget(setUp);
    add(off.row);

    unpaired = MakeTextRow(SyncSection::tr("Sync with your phone"), SyncSection::tr("No phone is paired yet. You do this once."));
    auto* pair = SyncButton(SyncSection::tr("Pair a phone"), "PrimaryButton");
    QObject::connect(pair, &QPushButton::clicked, q, [this]() { openPairing(false, true); });
    unpaired.right->addWidget(pair);
    add(unpaired.row);

    phone = MakeTextRow(QString(), QString());
    QFont bold = phone.title->font();
    bold.setWeight(QFont::DemiBold);
    phone.title->setFont(bold);
    phone.words->removeWidget(phone.text);
    auto* stateLine = new QHBoxLayout();
    stateLine->setSpacing(6);
    dot = new QLabel();
    dot->setFixedSize(10, 10);
    stateLine->addWidget(dot);
    stateLine->addWidget(phone.text, 1);
    phone.words->addLayout(stateLine);
    retry = SyncButton(SyncSection::tr("Try again"));
    QObject::connect(retry, &QPushButton::clicked, q, [this]() {
        if (state == LinkState::CannotListen)
        {
            service.link()->start();
        }
        service.link()->tryAgain();
    });
    phone.right->addWidget(retry);
    pairAgain = SyncButton(SyncSection::tr("Pair again"));
    QObject::connect(pairAgain, &QPushButton::clicked, q, [this]() { openPairing(false, true); }); // the same phone: nothing to ask
    phone.right->addWidget(pairAgain);
    sync = SyncButton(SyncSection::tr("Sync now"), "PrimaryButton");
    QObject::connect(sync, &QPushButton::clicked, q, [this]() { startSync(); });
    phone.right->addWidget(sync);
    add(phone.row);

    help = MakeTextRow(QString(), QString());
    firewallSettings = SyncButton(SyncSection::tr("Firewall settings"));
    QObject::connect(firewallSettings, &QPushButton::clicked, q, []() {
        // "Allow apps to communicate through Windows Firewall"
        QProcess::startDetached(QStringLiteral("control.exe"), {QStringLiteral("/name"), QStringLiteral("Microsoft.WindowsFirewall"),
                                                                QStringLiteral("/page"), QStringLiteral("pageConfigureApps")});
    });
    help.right->addWidget(firewallSettings);
    add(help.row);

    activity = MakeTextRow(QString(), QString());
    bar = new QProgressBar();
    bar->setTextVisible(false);
    bar->setAccessibleName(SyncSection::tr("Sync progress"));
    activity.words->addSpacing(3);
    activity.words->addWidget(bar);
    show = SyncButton(SyncSection::tr("Show"));
    QObject::connect(show, &QPushButton::clicked, q, [this]() { showDialog(); });
    activity.right->addWidget(show);
    stop = SyncButton(SyncSection::tr("Stop"));
    QObject::connect(stop, &QPushButton::clicked, q, [this]() { service.engine()->stopSync(); });
    activity.right->addWidget(stop);
    add(activity.row);

    lists = MakeTextRow(SyncSection::tr("Also sync playlists and loved songs"),
                        SyncSection::tr("Playlists with the same name are put together, and songs loved on one device are loved on both. "
                                        "Nothing is taken out of a playlist."));
    listsSwitch = new ToggleSwitch();
    listsSwitch->setAccessibleName(lists.title->text());
    listsSwitch->setChecked(service.store().syncLists());
    MakeKeyboardFriendly(listsSwitch);
    QObject::connect(listsSwitch, &QAbstractButton::toggled, q, [this](bool on) { service.store().setSyncLists(on); });
    lists.right->addWidget(listsSwitch);
    add(lists.row);

    control = MakeTextRow(SyncSection::tr("Allow control from the other device"),
                          SyncSection::tr("The phone can then play, pause and choose songs on this PC, and set its volume up to 100%."));
    controlSwitch = new ToggleSwitch();
    controlSwitch->setAccessibleName(control.title->text());
    controlSwitch->setChecked(service.store().allowControl());
    MakeKeyboardFriendly(controlSwitch);
    QObject::connect(controlSwitch, &QAbstractButton::toggled, q, [this](bool on) { service.store().setAllowControl(on); });
    control.right->addWidget(controlSwitch);
    add(control.row);

    links = new QWidget();
    links->setMinimumHeight(46);
    auto* linkRow = new QHBoxLayout(links);
    linkRow->setContentsMargins(16, 8, 16, 8);
    linkRow->setSpacing(22);
    pairOther = SyncButton(SyncSection::tr("Pair a different phone"), "LinkButton");
    QObject::connect(pairOther, &QPushButton::clicked, q, [this]() { pairAnother(); });
    linkRow->addWidget(pairOther);
    forget = SyncButton(SyncSection::tr("Forget this phone"), "LinkButton");
    QObject::connect(forget, &QPushButton::clicked, q, [this]() { forgetPhone(); });
    linkRow->addWidget(forget);
    auto* turnOffButton = SyncButton(SyncSection::tr("Turn off Sync"), "LinkButton");
    QObject::connect(turnOffButton, &QPushButton::clicked, q, [this]() { turnOff(); });
    linkRow->addWidget(turnOffButton);
    linkRow->addStretch();
    add(links);

    AddSettingsFooter(page, SyncSection::tr("Nothing starts by itself, and nothing is deleted or replaced. Songs are compared by name, "
                                            "artist and length, so tidy names help. Songs from the phone go to Music\\%1.")
                                .arg(QFileInfo(SyncMusicFolder()).fileName()));

    noResult = new QTimer(q);
    noResult->setSingleShot(true);
    noResult->setInterval(kResultWaitMs);
    QObject::connect(noResult, &QTimer::timeout, q, [this]() {
        if (phase == SyncPhase::Idle && !hasResult && dialog)
        {
            dialog->hide(); // it ended without anything to tell
        }
    });
}

void SyncSection::Private::setVisibleRows(const QSet<QWidget*>& visible)
{
    bool first = true;
    for (QWidget* row : std::as_const(rows))
    {
        SetRowVisible(row, visible.contains(row));
        if (visible.contains(row) && first)
        {
            first = false;
            if (auto* divider = qobject_cast<QWidget*>(row->property("divider").value<QObject*>()))
            {
                divider->hide();
            }
        }
    }
}

void SyncSection::Private::update()
{
    setUp->setText(peer.isPaired() ? SyncSection::tr("Turn on") : SyncSection::tr("Set up"));
    if (state == LinkState::Off)
    {
        setVisibleRows({off.row});
        return;
    }
    pairOther->setVisible(peer.isPaired());
    forget->setVisible(peer.isPaired());
    QSet<QWidget*> visible;
    const bool connected = state == LinkState::Connected;
    QStringList helpLines;
    QString helpTitle;
    if (!peer.isPaired())
    {
        visible << unpaired.row << links;
        if (state == LinkState::CannotListen)
        {
            helpTitle = SyncSection::tr("Dusktune can't wait for your phone right now");
            helpLines << SyncSection::tr("Connect this PC to your Wi-Fi or router, then try again.");
        }
    }
    else
    {
        visible << phone.row << lists.row << control.row << links;
        phone.title->setText(name());
        QString text = connected ? SyncSection::tr("Connected") : SyncSection::tr("Not connected");
        switch (state)
        {
            case LinkState::NotPairedAnyMore:
                text = SyncSection::tr("Not paired any more");
                helpTitle = SyncSection::tr("The phone has forgotten this PC");
                helpLines << SyncSection::tr("Pair them again to go on. Songs that were copied stay.");
                break;
            case LinkState::UpdateThisApp:
                helpTitle = SyncSection::tr("Dusktune on this PC is too old");
                helpLines << SyncSection::tr("Update Dusktune on this PC, then try again.");
                break;
            case LinkState::UpdateOtherApp:
                helpTitle = SyncSection::tr("Dusktune on your phone is too old");
                helpLines << SyncSection::tr("Update Dusktune on your phone, then try again.");
                break;
            case LinkState::CannotListen:
                helpTitle = SyncSection::tr("Dusktune can't wait for your phone right now");
                helpLines << SyncSection::tr("Connect this PC to your Wi-Fi or router, then try again.");
                break;
            case LinkState::Connected:
                break;
            default:
                helpTitle = firewall ? SyncSection::tr("Windows Firewall may be blocking Dusktune") : SyncSection::tr("Open Dusktune on your phone");
                if (firewall)
                {
                    helpLines << SyncSection::tr("Allow Dusktune on the network you use now (Windows may call it public).");
                }
                helpLines << SyncSection::tr("Use the same Wi-Fi on both, not a guest network, and turn VPN off.");
                break;
        }
        phone.text->setText(text);
        const theme::Tokens& t = theme::tokens(IsDark());
        dot->setPixmap(Dot(connected ? t.accent : t.muted, q->devicePixelRatioF()));
    }
    if (!helpTitle.isEmpty())
    {
        visible << help.row;
        help.title->setText(helpTitle);
        help.text->setText(JoinSentences(helpLines));
        help.text->setVisible(!helpLines.isEmpty());
    }
    firewallSettings->setVisible(firewall && state == LinkState::Waiting);
    retry->setVisible(!connected && state != LinkState::NotPairedAnyMore);
    pairAgain->setVisible(state == LinkState::NotPairedAnyMore);
    sync->setEnabled(connected && !IsRunning(phase));
    const bool busy = IsRunning(phase) || hasResult;
    if (busy && peer.isPaired())
    {
        visible << activity.row;
        updateActivity();
    }
    setVisibleRows(visible);
}

void SyncSection::Private::updateActivity()
{
    if (!IsRunning(phase))
    {
        const QStringList lines = ResultLines(result, name());
        activity.title->setText(ResultTitle(result));
        activity.text->setText(lines.isEmpty() ? QString() : lines.first());
        activity.text->setVisible(!lines.isEmpty());
        bar->hide();
        stop->hide();
        show->setText(SyncSection::tr("Details"));
        return;
    }
    show->setText(SyncSection::tr("Show"));
    stop->show();
    const QLocale locale;
    const Progress& p = progress;
    const int done = p.doneHere + p.doneThere;
    const int total = p.totalHere + p.totalThere;
    QString title;
    QString text = startedBy == StartedBy::Phone ? SyncSection::tr("Started on %1.").arg(name()) : QString();
    switch (phase)
    {
        case SyncPhase::Idle: break;
        case SyncPhase::Preparing: title = SyncSection::tr("Comparing the songs on both devices…"); break;
        case SyncPhase::Planning: title = SyncSection::tr("Look at what is missing, then copy it"); break;
        case SyncPhase::OtherPlans:
            title = SyncSection::tr("%1 shows what is missing").arg(name());
            text = SyncSection::tr("Choose there what to copy.");
            break;
        case SyncPhase::Copying:
            title = total > 0 ? SyncSection::tr("Copying songs: %1 of %2").arg(locale.toString(done), locale.toString(total)) : SyncSection::tr("Copying songs");
            break;
        case SyncPhase::Lists: title = SyncSection::tr("Syncing playlists and loved songs…"); break;
        case SyncPhase::Paused:
            title = SyncSection::tr("Waiting for the connection");
            text = SyncSection::tr("Copying goes on by itself once both devices are on the same Wi-Fi with Dusktune open.");
            break;
    }
    activity.title->setText(title);
    activity.text->setText(text);
    activity.text->setVisible(!text.isEmpty());
    const bool counts = total > 0 && (phase == SyncPhase::Copying || phase == SyncPhase::Paused);
    bar->setVisible(phase != SyncPhase::Planning && phase != SyncPhase::OtherPlans && (counts || phase != SyncPhase::Paused));
    bar->setRange(0, counts ? 1000 : 0);
    if (counts)
    {
        bar->setValue(qRound(1000 * CopyFraction(done, p.failedHere + p.failedThere, total, p.bytesHere + p.bytesThere, p.ofHere + p.ofThere)));
    }
}

void SyncSection::Private::openPairing(bool turnOnFirst, bool pair)
{
    auto* pairing = new PairingDialog(service, turnOnFirst, pair, q->window());
    pairing->setAttribute(Qt::WA_DeleteOnClose);
    QObject::connect(pairing, &PairingDialog::turnedOn, q, [this]() {
        if (state == LinkState::Off)
        {
            state = peer.isPaired() ? LinkState::Waiting : LinkState::NotPaired; // the link says more in a moment
            update();
        }
    });
    pairing->open();
}

bool SyncSection::Private::confirm(const QString& title, const QString& text, const QString& details, const QString& action)
{
    QMessageBox box(q->window());
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(title);
    box.setTextFormat(Qt::PlainText);
    box.setText(text);
    box.setInformativeText(details);
    QPushButton* yes = box.addButton(action, QMessageBox::AcceptRole);
    box.setDefaultButton(box.addButton(SyncSection::tr("Cancel"), QMessageBox::RejectRole));
    box.exec();
    return box.clickedButton() == yes;
}

void SyncSection::Private::pairAnother()
{
    // Before a code is shown, scanned or typed (rule 15).
    if (peer.isPaired()
        && !confirm(SyncSection::tr("Pair a phone"), SyncSection::tr("Replace %1?").arg(name()),
                    SyncSection::tr("Only one phone can be paired at a time. The new one takes the place of this one once it is paired. "
                                    "Songs that were copied stay."),
                    SyncSection::tr("Continue")))
    {
        return;
    }
    openPairing(false, true);
}

void SyncSection::Private::forgetPhone()
{
    if (confirm(SyncSection::tr("Forget this phone"), SyncSection::tr("Forget %1?").arg(name()),
                SyncSection::tr("The two devices are no longer paired. Songs that were copied stay on both. To sync again, pair them again."),
                SyncSection::tr("Forget")))
    {
        if (IsRunning(phase))
        {
            service.engine()->stopSync();
        }
        service.link()->forgetPeer();
    }
}

void SyncSection::Private::turnOff()
{
    if (IsRunning(phase))
    {
        if (!confirm(SyncSection::tr("Turn off Sync"), SyncSection::tr("Turn off Sync?"),
                     SyncSection::tr("The sync that is running stops. Songs that have arrived stay."), SyncSection::tr("Turn off")))
        {
            return;
        }
        service.engine()->stopSync();
    }
    service.store().setOn(false);
    service.link()->stop();
    state = LinkState::Off;
    update();
}

SyncDialog* SyncSection::Private::syncDialog()
{
    if (!dialog)
    {
        dialog = new SyncDialog(q->window());
        dialog->setPeerName(peer.name);
        QObject::connect(dialog, &SyncDialog::copyRequested, q, [this](const QSet<QString>& ids) { service.engine()->copy(ids); });
        QObject::connect(dialog, &SyncDialog::skipRequested, q, [this](const QSet<QString>& ids) { service.engine()->skip(ids); });
        QObject::connect(dialog, &SyncDialog::stopRequested, q, [this]() { leave(); });
        QObject::connect(dialog, &SyncDialog::againRequested, q, [this]() { startSync(); });
        QObject::connect(dialog, &SyncDialog::resultRead, q, [this]() {
            hasResult = false;
            update();
        });
    }
    return dialog;
}

void SyncSection::Private::showDialog()
{
    SyncDialog* d = syncDialog();
    d->show();
    d->raise();
    d->activateWindow();
}

void SyncSection::Private::startSync()
{
    if (IsRunning(phase))
    {
        showDialog();
        return;
    }
    left = false;
    hasResult = false;
    startedBy = StartedBy::ThisPc;
    phase = SyncPhase::Preparing;
    progress = Progress();
    syncDialog()->beginNew();
    dialog->showPhase(phase, true);
    showDialog();
    update();
    service.engine()->startSync();
}

void SyncSection::Private::leave()
{
    if (phase == SyncPhase::Preparing || phase == SyncPhase::Planning)
    {
        left = true;
        phase = SyncPhase::Idle;
        startedBy = StartedBy::Unknown;
        update();
    }
    service.engine()->stopSync();
}

void SyncSection::Private::onPhase(SyncPhase next)
{
    if (left && (next == SyncPhase::Preparing || next == SyncPhase::Planning))
    {
        return;
    }
    left = left && next == SyncPhase::Idle; // finished() of the plan that was left may still come
    if (next == phase)
    {
        return;
    }
    if (!IsRunning(phase))
    {
        hasResult = false;
        progress = Progress();
        syncDialog()->beginNew();
    }
    if (next == SyncPhase::OtherPlans)
    {
        startedBy = StartedBy::Phone;
    }
    phase = next;
    if (IsRunning(next))
    {
        noResult->stop();
        syncDialog()->showPhase(next, startedBy != StartedBy::Phone);
    }
    else
    {
        startedBy = StartedBy::Unknown;
        if (!hasResult)
        {
            noResult->start();
        }
    }
    update();
}

void SyncSection::Private::onPlan(const Plan& plan)
{
    if (left)
    {
        return;
    }
    if (phase != SyncPhase::Planning)
    {
        onPhase(SyncPhase::Planning);
    }
    syncDialog()->showPlan(plan);
}

void SyncSection::Private::onFinished(const SyncResult& done)
{
    if (left)
    {
        left = false;
        return;
    }
    result = done;
    hasResult = true;
    noResult->stop();
    phase = SyncPhase::Idle;
    startedBy = StartedBy::Unknown;
    syncDialog()->showResult(result);
    update();
}

SyncSection::SyncSection(SyncService& service, QWidget* parent) : QWidget(parent), d(std::make_unique<Private>(this, service))
{
    d->peer = service.store().peer();
    d->state = !service.store().isOn() ? LinkState::Off : d->peer.isPaired() ? LinkState::Waiting : LinkState::NotPaired;
    d->build();
    d->update();

    connect(service.link(), &SyncLink::stateChanged, this, [this](LinkState state) {
        d->state = state;
        d->firewall = d->firewall && state == LinkState::Waiting;
        d->update();
    });
    const auto setPeer = [this](const Peer& peer) {
        d->peer = peer;
        if (d->dialog)
        {
            d->dialog->setPeerName(peer.name);
        }
        d->update();
    };
    connect(service.link(), &SyncLink::peerChanged, this, setPeer);
    connect(service.link(), &SyncLink::paired, this, setPeer);
    connect(service.link(), &SyncLink::firewallSuspected, this, [this]() {
        d->firewall = d->state == LinkState::Waiting;
        d->update();
    });
    connect(service.engine(), &SyncEngine::phaseChanged, this, [this](SyncPhase phase) { d->onPhase(phase); });
    connect(service.engine(), &SyncEngine::planReady, this, [this](const Plan& plan) { d->onPlan(plan); });
    connect(service.engine(), &SyncEngine::progressChanged, this, [this](const Progress& progress) {
        d->progress = progress;
        if (d->dialog)
        {
            d->dialog->showProgress(progress);
        }
        if (IsRunning(d->phase) && d->peer.isPaired())
        {
            d->updateActivity();
        }
    });
    connect(service.engine(), &SyncEngine::finished, this, [this](const SyncResult& result) { d->onFinished(result); });

}

SyncSection::~SyncSection() = default;

void SyncSection::refreshIcons(bool)
{
    setStyleSheet(DialogStyle(IsDark())); // the button that Tab is on
    d->update();
}

void SyncSection::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    // Opening this page asks the link to try once more (rule 22).
    if (!event->spontaneous() && d->peer.isPaired() && d->state != LinkState::Off && d->state != LinkState::Connected)
    {
        d->service.link()->tryAgain();
    }
}

}
