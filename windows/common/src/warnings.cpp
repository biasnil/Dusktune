#include "dusktune/warnings.hpp"

#include <QMessageBox>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QDateTime>

namespace dusktune {

namespace {

// Messages hold names of playlists, songs and files, so never show them as HTML.
int ShowBox(QMessageBox::Icon icon, QWidget* parent, const QString& title, const QString& message, QMessageBox::StandardButtons buttons)
{
    QMessageBox box(icon, title, message, buttons, parent);
    box.setTextFormat(Qt::PlainText);
    return box.exec();
}

}

void ErrorReporter::appendToLog(const QString& level, const QString& title, const QString& message)
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);

    QFile logFile(dir + "/warnings.log");
    if (logFile.open(QIODevice::Append | QIODevice::Text))
    {
        QTextStream stream(&logFile);
        stream << QDateTime::currentDateTime().toString(Qt::ISODate)
               << " [" << level << "] " << title << ": " << message << '\n';
    }
    // If the log can't be opened, there's nowhere left to report that.
}

void ErrorReporter::warn(QWidget* parent, const QString& title, const QString& message)
{
    appendToLog("WARNING", title, message);
    ShowBox(QMessageBox::Warning, parent, title, message, QMessageBox::Ok);
}

void ErrorReporter::info(QWidget* parent, const QString& title, const QString& message)
{
    appendToLog("INFO", title, message);
    ShowBox(QMessageBox::Information, parent, title, message, QMessageBox::Ok);
}

bool ErrorReporter::confirm(QWidget* parent, const QString& title, const QString& message)
{
    const int reply = ShowBox(QMessageBox::Question, parent, title, message, QMessageBox::Yes | QMessageBox::No);
    bool confirmed = (reply == QMessageBox::Yes);
    appendToLog(confirmed ? "CONFIRMED" : "DECLINED", title, message);
    return confirmed;
}

void ErrorReporter::logOnly(const QString& message)
{
    appendToLog("NOTICE", QString(), message);
}

}
