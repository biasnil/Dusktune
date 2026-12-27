#pragma once

#include <QDialog>
#include <QStringList>

#include "dusktune/sync/sync_types.hpp"

class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QVBoxLayout;

namespace dusktune::sync {

class CameraView;
class QrCamera;
class QrCodeView;
class SyncService;

// Turning Sync on for the first time, and pairing: this PC shows a code, or reads the phone's.
class PairingDialog : public QDialog
{
    Q_OBJECT

public:
    // `pair` false: only turns Sync on, a phone is paired already.
    PairingDialog(SyncService& service, bool turnOnFirst, bool pair, QWidget* parent = nullptr);

    QrCamera* camera() const { return m_camera; }

signals:
    void turnedOn();

protected:
    void done(int result) override; // the code and the camera go with the window

private:
    enum Page { TurnOn, ShowCode, ReadCode, Choose, Connecting, Paired };

    QWidget* buildTurnOnPage(bool pair);
    QWidget* buildShowPage();
    QWidget* buildReadPage();
    QWidget* buildChoosePage();
    QWidget* buildConnectingPage();
    QWidget* buildPairedPage();

    void openPage(Page page);
    void onCode(const PairingCode& code);
    void onFailed(const QString& code);
    void onState(LinkState state);
    void onDevices(const QStringList& names);
    void joinTyped(const QString& device);
    void startCamera();
    void stopCamera(const QString& note = QString());

    SyncService& m_service;
    QStackedWidget* m_pages;
    QrCamera* m_camera;
    QString m_typed; // for asking again with the chosen phone

    QPushButton* m_turnOn = nullptr;
    QrCodeView* m_qr = nullptr;
    QLabel* m_code = nullptr;
    QLabel* m_seconds = nullptr;
    QLabel* m_showError = nullptr;
    QPushButton* m_listenAgain = nullptr;

    CameraView* m_cameraView = nullptr;
    QLabel* m_cameraNote = nullptr;
    QPushButton* m_cameraButton = nullptr;
    QLineEdit* m_input = nullptr;
    QPushButton* m_connect = nullptr;
    QLabel* m_readError = nullptr;

    QVBoxLayout* m_choices = nullptr;
    QLabel* m_pairedText = nullptr;
    QPushButton* m_pairedDone = nullptr;
};

}
