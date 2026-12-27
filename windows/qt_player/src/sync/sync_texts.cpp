#include "dusktune/sync/sync_texts.hpp"

#include "dusktune/theme.hpp"
#include "dusktune/translations.hpp"

#include <QEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QPushButton>

namespace dusktune::sync {

namespace {

class KeepSpaceKey : public QObject
{
public:
    using QObject::QObject;

    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::ShortcutOverride && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Space)
        {
            event->accept();
            return true;
        }
        return QObject::eventFilter(watched, event);
    }
};

}

QString PlainLine(const QString& text)
{
    QString out;
    for (const QChar c : text)
    {
        const ushort u = c.unicode();
        if ((u >= 0x202A && u <= 0x202E) || (u >= 0x2066 && u <= 0x2069))
        {
            continue;
        }
        out += c.category() == QChar::Other_Control || u == 0x2028 || u == 0x2029 ? QChar(' ') : c;
        if (out.size() >= 300 && !c.isHighSurrogate())
        {
            break;
        }
    }
    return out.trimmed();
}

QString PeerName(const QString& name)
{
    const QString plain = PlainLine(name);
    return plain.isEmpty() ? Tr("your phone") : plain;
}

QString SizeText(qint64 bytes)
{
    const qint64 size = qMax<qint64>(0, bytes);
    return QLocale().formattedDataSize(size, size >= 1024 * 1024 * 1024 ? 1 : 0, QLocale::DataSizeTraditionalFormat);
}

QString SongsText(int count)
{
    return count == 1 ? Tr("1 song") : Tr("%1 songs").arg(QLocale().toString(count));
}

QString JoinSentences(const QStringList& sentences)
{
    return sentences.join(ActiveLanguage().startsWith(QLatin1String("zh")) ? QString() : QStringLiteral(" "));
}

QString PairingErrorText(const QString& code)
{
    if (code == QLatin1String("wrong_code"))
    {
        return Tr("That code isn't right.");
    }
    if (code == QLatin1String("expired") || code == QLatin1String("not_paired"))
    {
        return Tr("That code has expired. Use the new one.");
    }
    if (code == QLatin1String("not_dusktune"))
    {
        return Tr("This is not a Dusktune code.");
    }
    if (code == QLatin1String("update"))
    {
        return Tr("Dusktune on this PC needs an update.");
    }
    if (code == QLatin1String("unknown"))
    {
        return Tr("The other app needs an update.");
    }
    if (code == QLatin1String("not_found"))
    {
        return Tr("No phone with a code was found. Show the code on the phone's Sync page, and use the same Wi-Fi on both: "
                  "not a guest network, and VPN off.");
    }
    if (code == QLatin1String("no_answer") || code == QLatin1String("lost") || code == QLatin1String("timeout"))
    {
        return Tr("The phone didn't answer. Use the same Wi-Fi on both: not a guest network, and VPN off.");
    }
    return Tr("Something went wrong. Try again.");
}

QString SyncErrorText(const QString& code, const QString& name)
{
    if (code == QLatin1String("unknown"))
    {
        return Tr("The other app needs an update.");
    }
    if (code == QLatin1String("not_found"))
    {
        return Tr("That song isn't there any more.");
    }
    if (code == QLatin1String("busy"))
    {
        return Tr("The other device is already syncing. Wait until it has finished.");
    }
    if (code == QLatin1String("space"))
    {
        return Tr("There isn't enough space on %1. Free up some space there, then sync again.").arg(name);
    }
    if (code == QLatin1String("space_here"))
    {
        return Tr("There isn't enough space on this PC. Free up some space, then sync again.");
    }
    if (code == QLatin1String("folder"))
    {
        return Tr("Dusktune can't read one of your music folders, so it can't tell which songs are missing. Connect the drive again, "
                  "or remove that folder from the library, then sync again.");
    }
    if (code == QLatin1String("open_app_music"))
    {
        return Tr("Open Dusktune on your phone and allow access to its music.");
    }
    if (code == QLatin1String("changed"))
    {
        return Tr("Couldn't copy.");
    }
    if (code == QLatin1String("open_app"))
    {
        return Tr("Open Dusktune on your phone, then sync again.");
    }
    if (code == QLatin1String("denied"))
    {
        return Tr("The other device doesn't allow this.");
    }
    if (code == QLatin1String("lost") || code == QLatin1String("timeout"))
    {
        return Tr("The connection to %1 was lost. Songs that have arrived stay.").arg(name);
    }
    return Tr("Something went wrong. Try again.");
}

bool IsDark()
{
    return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
}

QColor ErrorColor(bool dark)
{
    return dark ? QColor(0xff, 0x8f, 0x85) : QColor(0xb3, 0x26, 0x1e);
}

QLabel* PlainLabel(const QString& text, const char* objectName)
{
    auto* label = new QLabel();
    label->setTextFormat(Qt::PlainText);
    label->setText(text);
    label->setWordWrap(true);
    if (objectName)
    {
        label->setObjectName(objectName);
    }
    return label;
}

void ShowError(QLabel* label, const QString& text)
{
    label->setStyleSheet(QStringLiteral("color: %1;").arg(ErrorColor(IsDark()).name()));
    label->setText(text);
    label->setVisible(!text.isEmpty());
}

QPushButton* SyncButton(const QString& text, const char* objectName)
{
    auto* button = new QPushButton(text);
    if (objectName)
    {
        button->setObjectName(objectName);
    }
    button->setCursor(Qt::PointingHandCursor);
    button->setAutoDefault(true); // Enter presses it
    MakeKeyboardFriendly(button);
    return button;
}

void MakeKeyboardFriendly(QWidget* control)
{
    control->setFocusPolicy(Qt::TabFocus);
    control->installEventFilter(new KeepSpaceKey(control));
}

QString DialogStyle(bool dark)
{
    const theme::Tokens& t = theme::tokens(dark);
    return QStringLiteral("QPushButton:focus { border: 1px solid %1; outline: none; }"
                          "QPushButton#PrimaryButton:focus { border: 2px solid %2; padding: 6px 15px; }"
                          "QPushButton#LinkButton:focus { border: none; text-decoration: underline; }")
        .arg(t.accent.name(), t.text.name());
}

}
