#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <functional>

namespace launcher {

inline const QString branch = QStringLiteral("AnyKyty");
inline const QString upstream = QStringLiteral("https://github.com/simnJS/AnyPS5");

QString newId();
QString pathText(const QString& path);
bool cpuIsIntel();
QString defaultDataDirectory();

struct Game
{
    QString id = newId();
    QString name;
    QString directory;
    QString executable;
    QString source;
    QString app0;
    QString assetMode = QStringLiteral("folder");
    QString archive;
    QString archiveMember;
    QString archiveContent;
    QString artwork;
    QString titleId;
    QString version;
    QString moduleParent;
    bool intel = false;
    bool copyAssets = false;
    QString arguments;
    QString relinkerArguments;
    QString environment;
    QString precookStore;
    QString effectBundle;
    bool audit = false;

    QString binary() const;
    QString cache() const;
    static Game fromJson(const QJsonObject& value);
    QJsonObject toJson() const;
};

struct Runtime
{
    QString checkout;
    QString buildDir;
    QString relinker;
    QString libraries;
    QString toolPaths;
    QString upstreamBranch = branch;

    QString buildFolder() const;
    QString relinkerPath() const;
    QString librariesPath() const;
    QProcessEnvironment environment() const;
    static Runtime fromJson(const QJsonObject& value);
    QJsonObject toJson() const;
};

class Library
{
public:
    explicit Library(QString directory);
    QString directory;
    QList<Game> games;
    Runtime runtime;
    QString selected;
    Game* find(const QString& id);
    const Game* find(const QString& id) const;
    void save() const;

private:
    QJsonObject data_;
};

struct Metadata
{
    QString name;
    QString titleId;
    QString version;
};

struct Command
{
    QString program;
    QStringList arguments;
    QString directory;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
};

struct CacheFiles
{
    qsizetype count = 0;
    qint64 bytes = 0;
};

struct Commit
{
    QString id;
    QString date;
    QString subject;
};

struct Snapshot
{
    QString branch;
    QString local;
    QString remote;
    bool dirty = false;
    QList<Commit> commits;
};

struct LiveProfilerPlan
{
    Command command;
    QString error;
};

using Write = std::function<void(const QString&)>;

Metadata readMetadata(const QString& app0);
QMap<QString, CacheFiles> cacheSummary(const Game& game);
void validateGameEnvironment(const Game& game);
QProcessEnvironment gameEnvironment(const Game& game, const Runtime& runtime);
QString frameProfileDirectory(const Game& game, const QDateTime& when = QDateTime::currentDateTime());
Command launchCommand(const Game& game, const Runtime& runtime, const QString& mountedApp0 = {}, const QString& frameProfileDir = {});
LiveProfilerPlan liveProfilerCommand(const Runtime& runtime, const QString& profileDirectory,
                                     const QProcessEnvironment& baseEnvironment = QProcessEnvironment::systemEnvironment());

void prepareGame(const Game& game, const Runtime& runtime, const Write& write = {}, const QString& mountedApp0 = {});
void refreshLibraries(const Game& game, const Runtime& runtime, const Write& write = {});
Snapshot inspectCheckout(const Runtime& runtime, bool fetch = false, bool update = false, const Write& write = {});
QString cloneCheckout(const QString& destination, const Write& write = {}, const QString& sourceBranch = branch);
QString buildRuntime(const Runtime& runtime, const Write& write = {});
QJsonObject auditLog(const QString& log);

} // namespace launcher
