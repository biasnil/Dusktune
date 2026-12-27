#include "dusktune/sync/sync_camera.hpp"

#include "dusktune/sync/sync_texts.hpp"
#include "dusktune/theme.hpp"

#include <QCamera>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QVideoFrame>
#include <QVideoSink>

#include <ZXing/CreateBarcode.h>
#include <ZXing/ReadBarcode.h>
#include <ZXing/WriteBarcode.h>

namespace dusktune::sync {

namespace {
constexpr int kQuietModules = 4; // the white border a QR code needs
constexpr int kLongestSide = 1280; // plenty for a code held up to a webcam
constexpr int kFirstPictureMs = 8000;
}

QImage QrImage(const QString& text)
{
    if (text.isEmpty())
    {
        return QImage();
    }
    try
    {
        const std::string bytes = text.toStdString();
        const ZXing::Barcode code = ZXing::CreateBarcodeFromText(
            bytes, ZXing::CreatorOptions(ZXing::BarcodeFormat::QRCode, "ecLevel=M"));
        const ZXing::Image image = ZXing::WriteBarcodeToImage(code, ZXing::WriterOptions().scale(1).addQuietZones(false));
        if (image.data() == nullptr)
        {
            return QImage();
        }
        QImage out(image.width(), image.height(), QImage::Format_Grayscale8);
        for (int y = 0; y < image.height(); ++y)
        {
            for (int x = 0; x < image.width(); ++x)
            {
                out.scanLine(y)[x] = *image.data(x, y);
            }
        }
        return out;
    }
    catch (const std::exception&)
    {
        return QImage();
    }
}

QString ReadQr(const QImage& picture)
{
    QImage gray = picture;
    if (qMax(gray.width(), gray.height()) > kLongestSide)
    {
        gray = gray.scaled(kLongestSide, kLongestSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    gray = gray.convertToFormat(QImage::Format_Grayscale8);
    if (gray.isNull())
    {
        return QString();
    }
    try
    {
        const auto codes = ZXing::ReadBarcodes(
            ZXing::ImageView(gray.constBits(), gray.width(), gray.height(), ZXing::ImageFormat::Lum, static_cast<int>(gray.bytesPerLine())),
            ZXing::ReaderOptions().formats(ZXing::BarcodeFormat::QRCode).tryHarder(true).maxNumberOfSymbols(1));
        for (const ZXing::Barcode& code : codes)
        {
            if (code.isValid())
            {
                return QString::fromStdString(code.text());
            }
        }
    }
    catch (const std::exception&)
    {
        // A picture it can't handle: the next one comes in a moment.
    }
    return QString();
}

QrCodeView::QrCodeView(QWidget* parent) : QWidget(parent)
{
    setFixedSize(272, 272);
}

void QrCodeView::setText(const QString& text)
{
    if (text != m_text)
    {
        m_text = text;
        m_code = QrImage(text);
        update();
    }
}

void QrCodeView::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    QColor empty = palette().color(QPalette::WindowText); // no code yet: only its place, not a glaring white square
    empty.setAlpha(20);
    p.setBrush(m_code.isNull() ? empty : QColor(Qt::white));
    p.drawRoundedRect(rect(), 10, 10);
    if (m_code.isNull())
    {
        return;
    }
    // Whole pixels for each module: at 125% or 150% a smoothed code is hard to scan.
    const qreal dpr = devicePixelRatioF();
    const int side = static_cast<int>(width() * dpr);
    const int module = qMax(1, side / (m_code.width() + 2 * kQuietModules));
    const int codeSide = module * m_code.width();
    QImage sharp = m_code.scaled(codeSide, codeSide, Qt::IgnoreAspectRatio, Qt::FastTransformation);
    sharp.setDevicePixelRatio(dpr);
    const QPointF origin = QPointF(mapTo(window(), QPoint(0, 0))) * dpr;
    const auto whole = [&](qreal start) { return (qRound(start + (side - codeSide) / 2.0) - start) / dpr; };
    p.setRenderHint(QPainter::Antialiasing, false);
    p.drawImage(QPointF(whole(origin.x()), whole(origin.y())), sharp);
}

QrCamera::QrCamera(QObject* parent) : QObject(parent), m_worker(new QObject()), m_sink(new QVideoSink(this)), m_firstPicture(new QTimer(this))
{
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread.setObjectName(QStringLiteral("QR camera"));
    connect(m_sink, &QVideoSink::videoFrameChanged, this, &QrCamera::look);
    m_firstPicture->setSingleShot(true);
    m_firstPicture->setInterval(kFirstPictureMs);
    connect(m_firstPicture, &QTimer::timeout, this, &QrCamera::fail);
}

QrCamera::~QrCamera()
{
    stop();
    m_thread.quit();
    m_thread.wait();
}

bool QrCamera::hasCamera()
{
    return !QMediaDevices::videoInputs().isEmpty();
}

void QrCamera::start()
{
    stop();
    m_running = true;
    if (!m_thread.isRunning())
    {
        m_thread.start(QThread::LowPriority);
    }
    m_session = std::make_unique<QMediaCaptureSession>();
    m_camera = std::make_unique<QCamera>(QMediaDevices::defaultVideoInput());
    // Queued: fail() deletes the camera that is telling this.
    connect(m_camera.get(), &QCamera::errorOccurred, this, [this, run = m_run](QCamera::Error error) {
        if (error != QCamera::NoError && run == m_run)
        {
            fail();
        }
    }, Qt::QueuedConnection);
    m_session->setCamera(m_camera.get());
    m_session->setVideoSink(m_sink);
    m_camera->start();
    m_firstPicture->start();
}

void QrCamera::stop()
{
    ++m_run;
    m_running = false;
    m_firstPicture->stop();
    if (m_camera)
    {
        m_camera->stop();
        m_session->setVideoSink(nullptr);
        m_session->setCamera(nullptr);
        m_camera.reset();
        m_session.reset();
    }
}

void QrCamera::fail()
{
    if (m_running)
    {
        stop();
        emit failed();
    }
}

void QrCamera::look(const QVideoFrame& frame)
{
    if (!m_running || !frame.isValid() || m_looking.exchange(true))
    {
        return; // still busy with the one before: this one is left out
    }
    m_firstPicture->stop();
    QMetaObject::invokeMethod(m_worker, [this, frame, run = m_run]() {
        const QImage picture = frame.toImage();
        const QString text = picture.isNull() ? QString() : ReadQr(picture);
        const QImage small = picture.scaled(960, 720, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
        // This object waits for the thread before it goes away.
        QMetaObject::invokeMethod(this, [this, text, small, run]() {
            m_looking = false;
            if (run != m_run)
            {
                return;
            }
            if (!small.isNull())
            {
                emit preview(small);
            }
            if (!text.isEmpty())
            {
                stop();
                emit found(text);
            }
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

CameraView::CameraView(QWidget* parent) : QWidget(parent)
{
    setFixedSize(320, 220);
}

void CameraView::setPicture(const QImage& picture)
{
    m_picture = picture;
    update();
}

void CameraView::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    QPainterPath shape;
    shape.addRoundedRect(rect(), 10, 10);
    p.fillPath(shape, theme::tokens(IsDark()).surfaceHi);
    if (m_picture.isNull())
    {
        return;
    }
    p.setClipPath(shape);
    const QSizeF size = QSizeF(m_picture.size()).scaled(this->size(), Qt::KeepAspectRatioByExpanding);
    p.translate(width(), 0);
    p.scale(-1, 1);
    p.drawImage(QRectF((width() - size.width()) / 2, (height() - size.height()) / 2, size.width(), size.height()), m_picture);
}

}
