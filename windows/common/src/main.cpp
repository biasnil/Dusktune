#include <QApplication>
#include <QDir>
#include <QIcon>
#include <QFont>
#include <QFontDatabase>
#include "dusktune/app_info.hpp"
#include "dusktune/player_window.hpp"
#include "dusktune/single_instance.hpp"
#include "dusktune/translations.hpp"
#include "dusktune/warnings.hpp"

namespace {
\
void qtMessageHandler(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    const char* levelName = "QT-DEBUG";
    switch (type)
    {
        case QtDebugMsg:    levelName = "QT-DEBUG"; break;
        case QtInfoMsg:     levelName = "QT-INFO"; break;
        case QtWarningMsg:  levelName = "QT-WARNING"; break;
        case QtCriticalMsg: levelName = "QT-CRITICAL"; break;
        case QtFatalMsg:    levelName = "QT-FATAL"; break;
    }

    QString category = context.category ? QString::fromUtf8(context.category) : QString();
    QString formatted = (category.isEmpty() || category == "default")
        ? message
        : "[" + category + "] " + message;

    dusktune::ErrorReporter::logOnly(QString(levelName) + ": " + formatted);

    if (type == QtFatalMsg)
    {
        abort(); // as Qt's own handler does
    }
}

}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    dusktune::UseSettings(dusktune::FindSettings()); // also names the folder of warnings.log
    app.setApplicationVersion(dusktune::app::Version());
    qInstallMessageHandler(qtMessageHandler); // after QApplication, which ErrorReporter's QStandardPaths lookup needs

    dusktune::SingleInstance instance; // before the window, so it stays claimed until that has saved everything
    const dusktune::SingleInstance::Start start = instance.start();
    if (start == dusktune::SingleInstance::Start::HandedOver)
    {
        return 0;
    }
    dusktune::CarryOver carriedOver;
    if (start == dusktune::SingleInstance::Start::First)
    {
        carriedOver = dusktune::CarryOverSettings();
    }

    // Before any window exists, so every tr() is in this language.
    const QString language = dusktune::ResolveLanguage(dusktune::SavedLanguage());
    dusktune::InstallTranslation(language);

    // The native Windows style mostly ignores a custom QPalette, so themes need Fusion.
    app.setStyle("Fusion");
    app.setWindowIcon(QIcon(":/icons/dusktune.png"));

    // Bundled fonts (SIL Open Font License) have no Chinese or Japanese glyphs: those fall back to YaHei,
    // or JhengHei for its Traditional Chinese shapes.
    for (const char* font : {":/fonts/Inter.ttf", ":/fonts/PlayfairDisplay.ttf", ":/fonts/PlayfairDisplay-Italic.ttf"})
    {
        if (QFontDatabase::addApplicationFont(QString::fromLatin1(font)) < 0)
        {
            dusktune::ErrorReporter::logOnly(QString("Couldn't load bundled font %1").arg(font));
        }
    }
    QFont uiFont;
    const char* chineseFont = language == QLatin1String("zh_Hant") ? "Microsoft JhengHei UI" : "Microsoft YaHei UI";
    uiFont.setFamilies({"Inter", chineseFont, "Segoe UI"});
    uiFont.setPointSizeF(9.5);
    uiFont.setHintingPreference(QFont::PreferNoHinting); // Windows' default hinting squashes Inter
    app.setFont(uiFont);

    QString problem;
    if (start == dusktune::SingleInstance::Start::NoAnswer)
    {
        problem = QObject::tr("Dusktune is already open, but it doesn't answer. Try again in a moment, or end it in "
                              "Task Manager and open it again.");
    }
    else if (carriedOver.result == dusktune::CarryOver::Result::OldAppOpen)
    {
        problem = QObject::tr("AudioForge is still open. Dusktune is its new name and takes over its library and settings, so only one "
                              "of them can run. Close AudioForge, also its icon beside the clock, then open Dusktune again.");
    }
    else if (carriedOver.result == dusktune::CarryOver::Result::Unreadable)
    {
        problem = QObject::tr("Dusktune can't read this file with your settings, so it didn't start:\n\n%1\n\nNothing is lost. Another "
                              "program may be using the file. Try again in a moment, or restart the computer.")
                      .arg(QDir::toNativeSeparators(carriedOver.file));
    }
    if (!problem.isEmpty())
    {
        dusktune::ErrorReporter::warn(nullptr, QStringLiteral("Dusktune"), problem);
        return 1;
    }

    dusktune::PlayerWindow window;
    QObject::connect(&instance, &dusktune::SingleInstance::showRequested, &window, &dusktune::PlayerWindow::showFromTray);
    window.show();

    return app.exec();
}