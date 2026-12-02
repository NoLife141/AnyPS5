#include "components.hpp"
#include "ipc.hpp"
#include "launcher_version.hpp"
#include "version_check.hpp"
#include "window.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QIcon>
#include <QLibrary>
#include <QLockFile>
#include <QMessageBox>
#include <QPalette>
#include <QStyleHints>
#include <QUrl>

#include <stdexcept>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

void appearance(QApplication& app)
{
    app.setStyle("Fusion");
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    app.styleHints()->setColorScheme(Qt::ColorScheme::Dark);
#endif
    app.setWindowIcon(QIcon(":/anyps5-mark.png"));
    const auto sans = QFontDatabase::addApplicationFont(":/plex-sans.ttf");
    QFontDatabase::addApplicationFont(":/plex-mono.ttf");
    const auto families = QFontDatabase::applicationFontFamilies(sans);
    if (!families.isEmpty())
        app.setFont(QFont(families.front(), 10));
    auto palette = app.palette();
    palette.setColor(QPalette::Window, QColor("#19191E"));
    palette.setColor(QPalette::WindowText, QColor("#F4F4F6"));
    palette.setColor(QPalette::Base, QColor("#16161B"));
    palette.setColor(QPalette::AlternateBase, QColor("#23232A"));
    palette.setColor(QPalette::Text, QColor("#F4F4F6"));
    palette.setColor(QPalette::PlaceholderText, QColor("#8E8E9E"));
    palette.setColor(QPalette::Button, QColor("#2A2A32"));
    palette.setColor(QPalette::ButtonText, QColor("#F4F4F6"));
    palette.setColor(QPalette::Highlight, QColor("#818CF8"));
    palette.setColor(QPalette::HighlightedText, QColor("#0B0B10"));
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor("#6E6E7A"));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#6E6E7A"));
    app.setPalette(palette);
    QFile style(":/style.qss");
    if (style.open(QIODevice::ReadOnly))
        app.setStyleSheet(QString::fromUtf8(style.readAll()));
}

} // namespace

void launcher::nativeCaption(QWidget& window)
{
#ifdef Q_OS_WIN
    // Keep the system frame and caption buttons in the launcher's palette on Windows 11.
    using SetAttribute = HRESULT (WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto apply = reinterpret_cast<SetAttribute>(QLibrary::resolve("dwmapi", "DwmSetWindowAttribute"));
    if (!apply)
        return;
    const auto handle = reinterpret_cast<HWND>(window.winId());
    const BOOL dark = TRUE;
    const COLORREF caption = RGB(17, 17, 22);
    const COLORREF border = RGB(39, 39, 47);
    const COLORREF foreground = RGB(244, 244, 245);
    apply(handle, 20, &dark, sizeof(dark));
    apply(handle, 34, &border, sizeof(border));
    apply(handle, 35, &caption, sizeof(caption));
    apply(handle, 36, &foreground, sizeof(foreground));
#else
    (void)window;
#endif
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setApplicationName("Launcher");
    app.setApplicationDisplayName("Launcher");
    app.setApplicationVersion(QString::fromLatin1(launcher::build::version));
    app.setOrganizationName("AnyKyty");
    app.setDesktopFileName("anykyty-launcher");
    QCommandLineParser parser;
    parser.setApplicationDescription("Native AnyKyty launcher.");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({"data-dir", "Use a separate local launcher profile and agent endpoint.", "path"});
    parser.addOption({"version-url", "Check a loopback HTTP address for a test version.", "url"});
    parser.process(app);
    appearance(app);
    try {
        const auto directory = launcher::dataDirectory(parser.value("data-dir"));
        if (directory.isEmpty() || !QDir().mkpath(directory))
            throw std::runtime_error("Cannot create the launcher data folder.");
        QLockFile lock(QDir(directory).filePath("launcher.lock"));
        lock.setStaleLockTime(0);
        if (!lock.tryLock(0)) {
            QMessageBox::information(nullptr, "AnyKyty Launcher", "A launcher is already open for this data folder.");
            return 2;
        }
        launcher::Window window(directory);
        window.show();
        launcher::nativeCaption(window);
        if (window.versionCheckEnabled()) {
            const auto mockVersion = parser.isSet("version-url");
            const auto versionUrl = mockVersion ? parser.value("version-url") : QString::fromLatin1(launcher::build::updateVersionUrl);
            launcher::checkVersion(window, QUrl(versionUrl, QUrl::StrictMode), mockVersion);
        }
        return app.exec();
    } catch (const std::exception& error) {
        QMessageBox::critical(nullptr, "Unable to open launcher", QString::fromUtf8(error.what()));
        return 2;
    }
}
