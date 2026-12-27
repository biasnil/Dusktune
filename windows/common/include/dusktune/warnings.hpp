#pragma once

#include <QString>

class QWidget;

namespace dusktune {

// Every message or question to the user goes through here, not a raw QMessageBox: each one is also logged
// to %APPDATA%\Dusktune\warnings.log, so a missed popup leaves a trail.
class ErrorReporter
{
public:
    // Modal warning about a problem the user should know about now.
    static void warn(QWidget* parent, const QString& title, const QString& message);

    static void info(QWidget* parent, const QString& title, const QString& message);

    // Yes/No question before a destructive action; true only for Yes.
    static bool confirm(QWidget* parent, const QString& title, const QString& message);

    // For problems worth a record but not a popup, such as a saved folder that has gone missing.
    static void logOnly(const QString& message);

private:
    static void appendToLog(const QString& level, const QString& title, const QString& message);
};

}
