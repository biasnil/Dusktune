#pragma once

#include <QCoreApplication>
#include <QString>
#include <QVector>

namespace dusktune {

// The interface text is English in the source, in tr() / Tr(); resources/i18n/<code>.json maps each string to its
// translation, and a missing one shows in English. The language is set once, at startup.

struct LanguageOption
{
    QString code;       // "system", "en", "fr", "zh_Hans", "zh_Hant", "ms"
    QString nativeName; // shown in the picker as-is, never translated ("Français")
};

const QVector<LanguageOption>& LanguageOptions(); // "system" first

QString SavedLanguage();                    // the setting ("system" if never set)
void SaveLanguage(const QString& code);
QString ResolveLanguage(const QString& setting); // "system" -> Windows' display language, if we have it

// Call after QApplication exists and before any window is built.
void InstallTranslation(const QString& language);
QString ActiveLanguage(); // what InstallTranslation() set ("en" until then)

// A bundled text in the active language: ":/about/terms" -> ":/about/terms_fr.md", or the English one.
QString ReadLocalizedText(const QString& base);

// For code outside a QObject, where tr() isn't available.
inline QString Tr(const char* text)
{
    return QCoreApplication::translate("Dusktune", text);
}

}
