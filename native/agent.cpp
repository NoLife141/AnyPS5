#include "ipc.hpp"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QJsonDocument>

#include <cstdio>

#ifdef Q_OS_WIN
#include "archive_windows.hpp"

#include <windows.h>
#include <shellapi.h>

#include <string_view>
#endif

int main(int argc, char** argv)
{
#ifdef Q_OS_WIN
    // Archive paths use the original Unicode command line, including paths outside the active code page.
    if (argc > 1 && std::string_view(argv[1]) == "archive") {
        int wideCount = 0;
        auto* arguments = CommandLineToArgvW(GetCommandLineW(), &wideCount);
        if (!arguments) {
            std::fputs("Could not read the archive command line.\n", stderr);
            return 2;
        }
        const auto result = launcher::runArchive(wideCount - 1, arguments + 1);
        LocalFree(arguments);
        return result;
    }
#endif
    QCoreApplication app(argc, argv);
    app.setApplicationName("Launcher");
    app.setOrganizationName("AnyKyty");
    QCommandLineParser parser;
    parser.setApplicationDescription("Send a command to the local AnyKyty launcher.");
    parser.addHelpOption();
    parser.addOption({"data-dir", "Use a separate launcher profile.", "path"});
    parser.addOption({"seconds", "Precook time limit.", "seconds", "3600"});
    parser.addOption({"modules-only", "Skip creation of compute pipelines."});
    parser.addPositionalArgument("action", "status, games, recent-log, prepare, launch, cook, stop-cook, or close-game");
    parser.addPositionalArgument("game-id", "The game to prepare, launch, or cook.", "[game-id]");
    parser.process(app);
    const auto positions = parser.positionalArguments();
    if (positions.isEmpty() || positions.size() > 2)
        parser.showHelp(2);
    const auto action = positions[0];
    QJsonObject request{{"action", action}};
    if (action == "prepare" || action == "launch" || action == "cook") {
        if (positions.size() != 2)
            parser.showHelp(2);
        request.insert("game_id", positions[1]);
    }
    if (action == "cook") {
        bool valid = false;
        int seconds = parser.value("seconds").toInt(&valid);
        if (!valid)
            parser.showHelp(2);
        request.insert("seconds", seconds);
        request.insert("modules_only", parser.isSet("modules-only"));
    }
    try {
        const auto result = launcher::callAgent(launcher::dataDirectory(parser.value("data-dir")), request);
        const auto output = QJsonDocument(result).toJson(QJsonDocument::Indented);
        std::fwrite(output.constData(), 1, output.size(), stdout);
        return result.value("ok").toBool() ? 0 : 1;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 2;
    }
}
