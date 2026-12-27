#include "dusktune/sync/sync_pairing_dialog.hpp"

#include "dusktune/sync/sync_camera.hpp"
#include "dusktune/sync/sync_service.hpp"
#include "dusktune/sync/sync_texts.hpp"
#include "dusktune/sync/sync_wire.hpp"
#include "dusktune/theme.hpp"

#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace dusktune::sync {

namespace {

QVBoxLayout* PageLayout(QWidget* page, const QString& title)
{
    auto* l = new QVBoxLayout(page);
    l->setContentsMargins(22, 20, 22, 18);
    l->setSpacing(12);
    auto* heading = new QLabel(title);
    heading->setObjectName("PanelTitle");
    l->addWidget(heading);
    return l;
}

}

PairingDialog::PairingDialog(SyncService& service, bool turnOnFirst, bool pair, QWidget* parent)
    : QDialog(parent), m_service(service), m_pages(new QStackedWidget()), m_camera(new QrCamera(this))
{
    setWindowTitle(turnOnFirst ? tr("Set up Sync") : tr("Pair a phone"));
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setStyleSheet(DialogStyle(IsDark()));
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->addWidget(m_pages);
    m_pages->addWidget(buildTurnOnPage(pair));
    m_pages->addWidget(buildShowPage());
    m_pages->addWidget(buildReadPage());
    m_pages->addWidget(buildChoosePage());
    m_pages->addWidget(buildConnectingPage());
    m_pages->addWidget(buildPairedPage());
    resize(620, 470);

    connect(theme::Notifier::instance(), &theme::Notifier::changed, this, [this]() { setStyleSheet(DialogStyle(IsDark())); });

    SyncLink* link = m_service.link();
    connect(link, &SyncLink::codeChanged, this, &PairingDialog::onCode);
    connect(link, &SyncLink::pairingFailed, this, &PairingDialog::onFailed);
    connect(link, &SyncLink::stateChanged, this, &PairingDialog::onState);
    connect(link, &SyncLink::devicesFound, this, &PairingDialog::onDevices);
    connect(link, &SyncLink::paired, this, [this](const Peer& peer) {
        m_pairedText->setText(tr("This PC and %1 are paired. The phone connects by itself when Dusktune is open on it.")
                                  .arg(PeerName(peer.name)));
        openPage(Paired);
    });

    connect(m_camera, &QrCamera::preview, m_cameraView, &CameraView::setPicture);
    connect(m_camera, &QrCamera::failed, this, [this]() {
        stopCamera(tr("The camera can't be used right now. Another app may be using it, or Windows' privacy settings may not "
                      "allow it. You can type the code instead."));
    });
    connect(m_camera, &QrCamera::found, this, [this](const QString& text) {
        stopCamera();
        openPage(Connecting);
        m_service.link()->joinQr(text);
    });

    openPage(turnOnFirst ? TurnOn : ShowCode);
}

QWidget* PairingDialog::buildTurnOnPage(bool pair)
{
    auto* page = new QWidget();
    auto* l = PageLayout(page, tr("Sync with your phone"));
    l->addWidget(PlainLabel(tr("Sync copies the songs that are missing on this PC or on your phone, both ways, over your own Wi-Fi. "
                               "Nothing is deleted or replaced.")));
    auto* note = PlainLabel(tr("Windows may ask about the network now. Allow Dusktune on the network you use now (Windows may call it public)."));
    QFont bold = note->font();
    bold.setWeight(QFont::DemiBold);
    note->setFont(bold);
    l->addWidget(note);
    l->addWidget(PlainLabel(tr("Dusktune then waits for your phone while it runs. Only the phone you pair can connect, and you can "
                               "turn Sync off at any time."), "MutedLabel"));
    l->addStretch();
    auto* buttons = new QHBoxLayout();
    buttons->addStretch();
    auto* cancel = SyncButton(tr("Cancel"));
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(cancel);
    m_turnOn = SyncButton(tr("Turn on Sync"), "PrimaryButton");
    connect(m_turnOn, &QPushButton::clicked, this, [this, pair]() {
        m_service.store().setOn(true);
        m_service.link()->start();
        emit turnedOn();
        if (pair)
        {
            openPage(ShowCode);
        }
        else
        {
            accept();
        }
    });
    buttons->addWidget(m_turnOn);
    l->addLayout(buttons);
    return page;
}

QWidget* PairingDialog::buildShowPage()
{
    auto* page = new QWidget();
    auto* l = PageLayout(page, tr("Pair a phone"));
    l->addWidget(PlainLabel(tr("On your phone, open Dusktune, go to Settings, then Sync, and scan this code or type it.")));

    auto* middle = new QHBoxLayout();
    middle->setSpacing(24);
    m_qr = new QrCodeView();
    m_qr->setAccessibleName(tr("QR code for pairing with your phone"));
    middle->addWidget(m_qr, 0, Qt::AlignTop);
    auto* side = new QVBoxLayout();
    side->setSpacing(6);
    side->addStretch();
    side->addWidget(PlainLabel(tr("Code to type"), "MutedLabel"));
    m_code = PlainLabel();
    m_code->setWordWrap(false);
    QFont large = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    large.setPixelSize(38);
    large.setWeight(QFont::DemiBold);
    m_code->setFont(large);
    side->addWidget(m_code);
    m_seconds = PlainLabel(QString(), "MutedLabel");
    side->addWidget(m_seconds);
    m_showError = PlainLabel();
    m_showError->hide();
    side->addWidget(m_showError);
    m_listenAgain = SyncButton(tr("Try again"));
    m_listenAgain->hide();
    connect(m_listenAgain, &QPushButton::clicked, this, [this]() {
        m_listenAgain->hide();
        ShowError(m_showError, QString());
        m_service.link()->start();
        m_service.link()->showCode();
    });
    side->addWidget(m_listenAgain, 0, Qt::AlignLeft);
    side->addStretch();
    middle->addLayout(side, 1);
    l->addLayout(middle);
    l->addStretch();

    auto* buttons = new QHBoxLayout();
    auto* other = SyncButton(tr("Scan or type the phone's code"));
    connect(other, &QPushButton::clicked, this, [this]() { openPage(ReadCode); });
    buttons->addWidget(other);
    buttons->addStretch();
    auto* cancel = SyncButton(tr("Cancel"));
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(cancel);
    l->addLayout(buttons);
    return page;
}

QWidget* PairingDialog::buildReadPage()
{
    auto* page = new QWidget();
    auto* l = PageLayout(page, tr("Scan or type the phone's code"));
    l->addWidget(PlainLabel(tr("On your phone, open Dusktune, go to Settings, then Sync, and choose Show a code.")));

    auto* camera = new QHBoxLayout();
    camera->setSpacing(18);
    m_cameraView = new CameraView();
    m_cameraView->setAccessibleName(tr("Camera picture"));
    camera->addWidget(m_cameraView);
    auto* side = new QVBoxLayout();
    side->setSpacing(8);
    m_cameraNote = PlainLabel();
    side->addStretch();
    side->addWidget(m_cameraNote);
    m_cameraButton = SyncButton(tr("Use the camera"));
    connect(m_cameraButton, &QPushButton::clicked, this, [this]() {
        if (m_camera->isRunning())
        {
            stopCamera();
        }
        else
        {
            startCamera();
        }
    });
    side->addWidget(m_cameraButton, 0, Qt::AlignLeft);
    side->addStretch();
    camera->addLayout(side, 1);
    l->addLayout(camera);

    auto* typing = new QHBoxLayout();
    m_input = new QLineEdit();
    m_input->setPlaceholderText(QStringLiteral("K7QF-2M9X"));
    m_input->setMaxLength(24);
    m_input->setAccessibleName(tr("The phone's code"));
    typing->addWidget(PlainLabel(tr("Or type it:")));
    typing->addWidget(m_input, 1);
    m_connect = SyncButton(tr("Connect"), "PrimaryButton");
    m_connect->setEnabled(false);
    connect(m_connect, &QPushButton::clicked, this, [this]() { joinTyped(QString()); });
    connect(m_input, &QLineEdit::textChanged, this, [this](const QString& text) {
        ShowError(m_readError, QString());
        m_connect->setEnabled(!text.trimmed().isEmpty());
        m_connect->setDefault(true);
    });
    typing->addWidget(m_connect);
    l->addLayout(typing);
    m_readError = PlainLabel();
    m_readError->hide();
    l->addWidget(m_readError);
    l->addStretch();

    auto* buttons = new QHBoxLayout();
    auto* back = SyncButton(tr("Show a code instead"));
    connect(back, &QPushButton::clicked, this, [this]() { openPage(ShowCode); });
    buttons->addWidget(back);
    buttons->addStretch();
    auto* cancel = SyncButton(tr("Cancel"));
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(cancel);
    l->addLayout(buttons);
    return page;
}

QWidget* PairingDialog::buildChoosePage()
{
    auto* page = new QWidget();
    auto* l = PageLayout(page, tr("Which one is your phone?"));
    l->addWidget(PlainLabel(tr("More than one phone is showing a code.")));
    m_choices = new QVBoxLayout();
    m_choices->setSpacing(6);
    l->addLayout(m_choices);
    l->addStretch();
    auto* buttons = new QHBoxLayout();
    buttons->addStretch();
    auto* back = SyncButton(tr("Back"));
    connect(back, &QPushButton::clicked, this, [this]() {
        m_service.link()->cancelJoin();
        openPage(ReadCode);
    });
    buttons->addWidget(back);
    l->addLayout(buttons);
    return page;
}

QWidget* PairingDialog::buildConnectingPage()
{
    auto* page = new QWidget();
    auto* l = PageLayout(page, tr("Connecting…"));
    l->addWidget(PlainLabel(tr("Keep the code on the phone's screen.")));
    auto* bar = new QProgressBar();
    bar->setRange(0, 0);
    bar->setTextVisible(false);
    bar->setAccessibleName(tr("Connecting…"));
    l->addWidget(bar);
    l->addStretch();
    auto* buttons = new QHBoxLayout();
    buttons->addStretch();
    auto* back = SyncButton(tr("Cancel"));
    connect(back, &QPushButton::clicked, this, [this]() {
        m_service.link()->cancelJoin();
        openPage(ReadCode);
    });
    buttons->addWidget(back);
    l->addLayout(buttons);
    return page;
}

QWidget* PairingDialog::buildPairedPage()
{
    auto* page = new QWidget();
    auto* l = PageLayout(page, tr("Paired"));
    m_pairedText = PlainLabel();
    l->addWidget(m_pairedText);
    l->addStretch();
    auto* buttons = new QHBoxLayout();
    buttons->addStretch();
    m_pairedDone = SyncButton(tr("Done"), "PrimaryButton");
    connect(m_pairedDone, &QPushButton::clicked, this, &QDialog::accept);
    buttons->addWidget(m_pairedDone);
    l->addLayout(buttons);
    return page;
}

void PairingDialog::openPage(Page page)
{
    const Page old = static_cast<Page>(m_pages->currentIndex());
    if (page != ReadCode)
    {
        stopCamera();
    }
    m_pages->setCurrentIndex(page);
    if (page == ShowCode)
    {
        m_listenAgain->hide();
        onCode(PairingCode());
        ShowError(m_showError, QString());
        m_service.link()->showCode();
    }
    else if (old == ShowCode)
    {
        m_service.link()->hideCode();
    }
    if (page == ReadCode)
    {
        if (old == ShowCode)
        {
            ShowError(m_readError, QString());
        }
        stopCamera();
        m_input->setFocus();
    }
    else if (page == TurnOn)
    {
        m_turnOn->setDefault(true);
        m_turnOn->setFocus();
    }
    else if (page == Paired)
    {
        m_pairedDone->setDefault(true);
        m_pairedDone->setFocus();
    }
}

void PairingDialog::onCode(const PairingCode& code)
{
    m_qr->setText(code.typed.isEmpty() ? QString() : code.qrText);
    m_code->setText(code.typed.isEmpty() ? QStringLiteral("····-····") : code.typed);
    m_code->setAccessibleName(tr("Code to type") + QLatin1Char(' ') + code.typed); // else it reads only one of the two
    const int seconds = static_cast<int>(qBound(qint64(0), (code.msLeft + 999) / 1000, qint64(60)));
    m_seconds->setText(code.typed.isEmpty() ? (m_listenAgain->isHidden() ? tr("Making a new code…") : QString())
                       : seconds == 1       ? tr("1 second left")
                                            : tr("%1 seconds left").arg(seconds));
    if (!code.typed.isEmpty())
    {
        ShowError(m_showError, code.qrText.isEmpty() // no address to put in it
            ? tr("This PC isn't connected to a network. Connect it to the same Wi-Fi or router as your phone.") : QString());
    }
}

void PairingDialog::onFailed(const QString& code)
{
    switch (m_pages->currentIndex())
    {
        case ShowCode:
            ShowError(m_showError, PairingErrorText(code));
            break;
        case Choose:
        case Connecting:
            openPage(ReadCode);
            ShowError(m_readError, PairingErrorText(code));
            break;
        default:
            break; // cancelled just before
    }
}

void PairingDialog::onState(LinkState state)
{
    if (state != LinkState::CannotListen)
    {
        return;
    }
    const QString text = tr("Dusktune can't wait for your phone right now. Connect this PC to your Wi-Fi or router, then try again.");
    if (m_pages->currentIndex() == ShowCode)
    {
        m_listenAgain->show();
        onCode(PairingCode());
        ShowError(m_showError, text);
    }
    else if (m_pages->currentIndex() == Connecting)
    {
        openPage(ReadCode);
        ShowError(m_readError, text);
    }
}

void PairingDialog::onDevices(const QStringList& names)
{
    if (m_pages->currentIndex() != Connecting)
    {
        return;
    }
    while (QLayoutItem* item = m_choices->takeAt(0))
    {
        item->widget()->hide();
        item->widget()->deleteLater();
        delete item;
    }
    for (const QString& name : names)
    {
        // An "&" would be taken for a shortcut mark.
        auto* choice = SyncButton(PeerName(name).replace('&', QLatin1String("&&")));
        choice->setAccessibleName(PeerName(name));
        connect(choice, &QPushButton::clicked, this, [this, name]() { joinTyped(name); });
        m_choices->addWidget(choice);
    }
    openPage(Choose);
}

void PairingDialog::joinTyped(const QString& device)
{
    if (device.isEmpty())
    {
        const std::optional<QString> code = CleanCode(m_input->text());
        if (!code)
        {
            ShowError(m_readError, tr("This isn't a whole code. It has 8 letters and numbers, like K7QF-2M9X."));
            return;
        }
        m_typed = *code;
    }
    openPage(Connecting);
    m_service.link()->joinCode(m_typed, device);
}

void PairingDialog::startCamera()
{
    ShowError(m_readError, QString());
    if (!QrCamera::hasCamera())
    {
        stopCamera(tr("No camera was found on this PC. Type the code instead."));
        return;
    }
    m_cameraView->show();
    m_cameraNote->setText(tr("Hold the phone's QR code in front of the camera."));
    m_cameraButton->setText(tr("Stop the camera"));
    m_camera->start();
}

void PairingDialog::stopCamera(const QString& note)
{
    m_camera->stop();
    m_cameraView->setPicture(QImage());
    m_cameraView->hide();
    m_cameraNote->setText(!note.isEmpty() ? note : tr("Dusktune uses the camera only to read the code on your phone. No pictures are kept."));
    m_cameraButton->setText(tr("Use the camera"));
}

void PairingDialog::done(int result)
{
    m_camera->stop();
    if (m_pages->currentIndex() == ShowCode)
    {
        m_service.link()->hideCode();
    }
    else if (m_pages->currentIndex() == Connecting || m_pages->currentIndex() == Choose)
    {
        m_service.link()->cancelJoin();
    }
    QDialog::done(result);
}

}
