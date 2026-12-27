#pragma once

#include <QColor>
#include <QString>

class QLabel;
class QPushButton;
class QWidget;

// Shared by the Sync card and its dialogs.
namespace dusktune::sync {

// Text from the phone as one plain line: nothing in it may turn the text around or break the row.
QString PlainLine(const QString& text);
QString PeerName(const QString& name); // or "your phone"
QString SizeText(qint64 bytes);
QString SongsText(int count); // "1 song", "12 songs"

QString JoinSentences(const QStringList& sentences); // Chinese has no space after a full stop
QString PairingErrorText(const QString& code);                      // of SyncLink::pairingFailed()
QString SyncErrorText(const QString& code, const QString& name);    // of SyncResult::error

bool IsDark(); // the app's theme; a widget's own palette can be changed by the stylesheet
QColor ErrorColor(bool dark);
QLabel* PlainLabel(const QString& text = QString(), const char* objectName = nullptr); // wraps, never rich text
void ShowError(QLabel* label, const QString& text); // empty hides it

// Works with Tab, Enter and Space too; the player's own shortcuts would take Space.
QPushButton* SyncButton(const QString& text, const char* objectName = nullptr);
void MakeKeyboardFriendly(QWidget* control);
QString DialogStyle(bool dark); // what shows where the keyboard is

}
