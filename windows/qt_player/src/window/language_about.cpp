#include "dusktune/player_window.hpp"

#include "dusktune/app_info.hpp"
#include "dusktune/dialogs/text_page_dialog.hpp"
#include "dusktune/translations.hpp"
#include "dusktune/update_checker.hpp"
#include "dusktune/warnings.hpp"

#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSysInfo>
#include <QUrl>
#include <QUrlQuery>

namespace dusktune {

void PlayerWindow::onLanguageChosen(int index)
{
    const QString code = m_languageCombo->itemData(index).toString();
    if (code.isEmpty() || code == SavedLanguage())
    {
        return;
    }
    SaveLanguage(code);
    if (ResolveLanguage(code) == ActiveLanguage())
    {
        return; // e.g. "System default" when Windows is already in the language shown
    }

    QMessageBox box(QMessageBox::Question, tr("Restart Dusktune?"),
                    tr("Dusktune needs to restart to change the language. Your queue and where you were "
                       "in the song are kept."),
                    QMessageBox::NoButton, this);
    QPushButton* restart = box.addButton(tr("Restart Now"), QMessageBox::AcceptRole);
    box.addButton(tr("Later"), QMessageBox::RejectRole);
    box.setDefaultButton(restart);
    box.exec();
    if (box.clickedButton() == restart)
    {
        restartApp();
    }
}

void PlayerWindow::restartApp()
{
    close(); // saves everything, like quitting
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), QCoreApplication::arguments().mid(1)))
    {
        ErrorReporter::logOnly("Couldn't restart: " + QCoreApplication::applicationFilePath());
    }
    qApp->quit();
}

void PlayerWindow::updateVersionUi()
{
    using State = UpdateChecker::State;
    const State state = m_updateChecker->state();
    QString status;
    switch (state)
    {
        case State::Idle:      break;
        case State::Checking:  status = tr("Checking for updates…"); break;
        case State::UpToDate:  status = tr("You have the latest version."); break;
        case State::Available: status = tr("Version %1 is available.").arg(m_updateChecker->availableVersion()); break;
        case State::Failed:    status = tr("Couldn't check for updates. Check your internet connection and try again."); break;
    }
    m_versionStatusLabel->setText(status);
    m_versionStatusLabel->setVisible(!status.isEmpty());
    m_downloadUpdateButton->setVisible(state == State::Available);
    m_versionButton->setEnabled(state != State::Checking);
}

void PlayerWindow::showUpdateNotice(const QString& version, const QString& url)
{
    QMessageBox box(QMessageBox::Information, tr("Update available"),
                    tr("Dusktune %1 is available. You have %2.").arg(version, app::Version()),
                    QMessageBox::NoButton, this);
    QPushButton* open = box.addButton(tr("Open Download Page"), QMessageBox::AcceptRole);
    box.addButton(tr("Later"), QMessageBox::RejectRole);
    box.setDefaultButton(open);
    box.exec();
    if (box.clickedButton() == open)
    {
        QDesktopServices::openUrl(QUrl(url));
    }
}

void PlayerWindow::reportProblem()
{
    // The subject and details stay in English so every report can be read.
    // Only versions are filled in: no logs, file names or library data.
    const QString body = tr("Describe the problem here:") + QStringLiteral("\n\n\n---\n")
        + QString("App: Dusktune %1 for Windows\n").arg(app::Version())
        + QString("Windows: %1 (%2)\n").arg(QSysInfo::prettyProductName(), QSysInfo::kernelVersion())
        + QString("Language: %1 (Windows: %2)\n").arg(ActiveLanguage(), QLocale::system().name());
    QUrlQuery query;
    query.addQueryItem("subject", QStringLiteral("Dusktune Windows – problem report"));
    query.addQueryItem("body", body);
    const QString email = QString::fromLatin1(app::kSupportEmail);
    QUrl url(QStringLiteral("mailto:") + email);
    url.setQuery(query);
    if (!QDesktopServices::openUrl(url))
    {
        QGuiApplication::clipboard()->setText(email);
        showToast(tr("No email app found. The address was copied: %1").arg(email));
    }
}

void PlayerWindow::openTextPage(const QString& title, const QString& markdown)
{
    TextPageDialog dialog(title, markdown, this);
    dialog.exec();
}

QString PlayerWindow::acknowledgementsMarkdown() const
{
    // Kept by hand: update it when CMakeLists.txt, vendor/ or the bundled fonts change.
    struct Entry
    {
        const char* name;
        const char* url;
        const char* license;    // empty for an online service
        const char* licenseUrl;
    };
    static const Entry libraries[] = {
        {"Qt 6", "https://www.qt.io", "GNU LGPL 3.0", "https://www.gnu.org/licenses/lgpl-3.0.html"},
        {"TagLib", "https://taglib.org", "GNU LGPL 2.1 / MPL 1.1", "https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html"},
        {"miniaudio", "https://miniaud.io", "Public domain (Unlicense) / MIT No Attribution", "https://github.com/mackron/miniaudio/blob/master/LICENSE"},
        // MSYS2's FFmpeg (bundled with Qt Multimedia) is built with GPL parts; it reports "GPL version 3 or later".
        {"FFmpeg", "https://ffmpeg.org", "GNU GPL 3.0+", "https://ffmpeg.org/legal.html"},
        {"ONNX Runtime", "https://onnxruntime.ai", "MIT License", "https://github.com/microsoft/onnxruntime/blob/main/LICENSE"},
        {"YAMNet", "https://github.com/tensorflow/models/tree/master/research/audioset/yamnet", "Apache License 2.0",
         "https://www.apache.org/licenses/LICENSE-2.0"},
        {"AutoEq", "https://github.com/jaakkopasanen/AutoEq", "MIT License", "https://github.com/jaakkopasanen/AutoEq/blob/master/LICENSE"},
        {"MusicBrainz (artist names)", "https://musicbrainz.org", "Creative Commons CC0 1.0", "https://creativecommons.org/publicdomain/zero/1.0/"},
        {"OpenSSL", "https://www.openssl.org", "Apache License 2.0", "https://openssl-library.org/source/license/"},
        {"ZXing-C++", "https://github.com/zxing-cpp/zxing-cpp", "Apache License 2.0", "https://github.com/zxing-cpp/zxing-cpp/blob/master/LICENSE"},
        {"zint", "https://zint.org.uk", "BSD 3-Clause License", "https://github.com/zint/zint/blob/master/LICENSE"},
    };
    static const Entry fonts[] = {
        {"Inter", "https://rsms.me/inter/", "SIL Open Font License 1.1", "https://openfontlicense.org"},
        {"Playfair Display", "https://github.com/clauseggers/Playfair", "SIL Open Font License 1.1", "https://openfontlicense.org"},
    };
    static const Entry services[] = {
        {"MusicBrainz", "https://musicbrainz.org", "", ""},
        {"LRCLIB", "https://lrclib.net", "", ""},
        {"Musixmatch", "https://www.musixmatch.com", "", ""},
        {"GitHub", "https://github.com", "", ""},
        {"Discord", "https://discord.com", "", ""},
    };
    auto list = [](const Entry* begin, const Entry* end) {
        QString text;
        for (const Entry* e = begin; e != end; ++e)
        {
            text += QString("- [%1](%2)").arg(QString::fromUtf8(e->name), QString::fromUtf8(e->url));
            if (*e->license)
            {
                text += QString(" — [%1](%2)").arg(QString::fromUtf8(e->license), QString::fromUtf8(e->licenseUrl));
            }
            text += '\n';
        }
        return text;
    };
    return tr("Dusktune is built with these libraries, fonts and services. Thank you to everyone who works on them.")
        + "\n\n## " + tr("Libraries") + "\n\n" + list(std::begin(libraries), std::end(libraries))
        + "\n" + tr("FFmpeg plays the video wallpapers, through Qt Multimedia.") + " "
        + tr("ONNX Runtime and Google's YAMNet model detect genres, on this computer.") + " "
        + tr("AutoEq's measurements are what Headphone correction uses.") + " "
        + tr("MusicBrainz's artist names help Download from link tell the artist from the title.") + " "
        + tr("OpenSSL encrypts the connection of Sync; ZXing-C++ and zint draw and read its QR codes.") + "\n"
        + "\n## " + tr("Fonts") + "\n\n" + list(std::begin(fonts), std::end(fonts))
        + "\n## " + tr("Online services") + "\n\n" + list(std::begin(services), std::end(services))
        + "\n" + tr("Each licence's full text is on the page linked next to it.") + "\n";
}

} // namespace dusktune
