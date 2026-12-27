#pragma once

#include <QImage>
#include <QObject>
#include <QThread>
#include <QWidget>

#include <atomic>
#include <memory>

class QCamera;
class QMediaCaptureSession;
class QTimer;
class QVideoFrame;
class QVideoSink;

namespace dusktune::sync {

QImage QrImage(const QString& text); // one pixel a module, no border; null if it can't be made
QString ReadQr(const QImage& picture); // the text of the QR code in it, or empty

// Black on white in both themes, on whole screen pixels at any scaling.
class QrCodeView : public QWidget
{
public:
    explicit QrCodeView(QWidget* parent = nullptr);
    void setText(const QString& text);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QString m_text;
    QImage m_code;
};

// The camera runs only between start() and stop(), and stops by itself at the first code.
// Pictures are looked at on a thread of its own and never kept.
class QrCamera : public QObject
{
    Q_OBJECT

public:
    explicit QrCamera(QObject* parent = nullptr);
    ~QrCamera() override;

    static bool hasCamera();
    void start();
    void stop();
    bool isRunning() const { return m_running; }
    QVideoSink* sink() const { return m_sink; } // where the pictures arrive

signals:
    void preview(const QImage& picture);
    void found(const QString& text);
    void failed(); // no camera, in use, or not allowed

private:
    void look(const QVideoFrame& frame);
    void fail();

    QThread m_thread;
    QObject* m_worker = nullptr; // lives on m_thread
    QVideoSink* m_sink = nullptr;
    QTimer* m_firstPicture = nullptr;
    std::unique_ptr<QCamera> m_camera;
    std::unique_ptr<QMediaCaptureSession> m_session;
    std::atomic<bool> m_looking{false};
    bool m_running = false;
    int m_run = 0; // so a picture from before a stop() can't count
};

// Mirrored.
class CameraView : public QWidget
{
public:
    explicit CameraView(QWidget* parent = nullptr);
    void setPicture(const QImage& picture);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QImage m_picture;
};

}
