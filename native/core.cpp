#include "core.hpp"
#include "self_unwrap.hpp"

#include <QByteArray>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QStringDecoder>
#include <QTemporaryDir>
#include <QUuid>
#include <QtEndian>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#endif

namespace launcher {
namespace {

using namespace Qt::StringLiterals;

#ifdef Q_OS_WIN
const auto executableSuffix = u".exe"_s;
const auto gameExecutable = u"eboot.exe"_s;
#else
const QString executableSuffix;
const auto gameExecutable = u"eboot.elf"_s;
#endif
const QStringList moduleDirs{u"sce_module"_s, u"sce_modules"_s, u"prx"_s};
const QRegularExpression cacheToken(uR"(\A[A-Za-z0-9][A-Za-z0-9._-]{0,80}\z)"_s);
const QRegularExpression envName(uR"(\A[A-Za-z_][A-Za-z0-9_]*\z)"_s);

[[noreturn]] void fail(const QString& message)
{
    throw std::runtime_error(message.toUtf8().constData());
}

void report(const Write& write, const QString& line)
{
    if (write)
        write(line);
}

QString join(const QString& directory, const QString& name)
{
    return QDir(directory).filePath(name);
}

QStringList lines(const QString& text)
{
    if (text.isEmpty())
        return {};
    auto result = text.split(u'\n');
    if (result.last().isEmpty())
        result.removeLast();
    for (auto& line : result)
        if (line.endsWith(u'\r'))
            line.chop(1);
    return result;
}

QString requireFile(const QString& path, const QString& label)
{
    if (path.isEmpty() || !QFileInfo(path).isFile())
        fail(u"%1 is missing. Check the path in Runtime setup."_s.arg(label));
    return path;
}

void makeDirectory(const QString& path)
{
    if (path.isEmpty() || !QDir().mkpath(path))
        fail(u"Cannot create directory %1."_s.arg(path));
}

QByteArray readSmallFile(const QString& path, qint64 limit)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > limit)
        return {};
    return file.readAll();
}

QProcessEnvironment titleEnvironment(const Game& game, const Runtime& runtime)
{
    auto environment = runtime.environment();
    for (const auto& line : lines(game.environment)) {
        if (line.trimmed().isEmpty())
            continue;
        const auto equals = line.indexOf(u'=');
        const auto name = line.left(equals).trimmed();
        const auto value = line.mid(equals + 1);
        if (equals < 0 || !envName.match(name).hasMatch() || value.contains(QChar::Null))
            fail(u"Invalid environment entry %1."_s.arg(name));
        environment.insert(name, value);
    }
    return environment;
}

QString buildPath(const Runtime& runtime)
{
    if (!runtime.buildDir.isEmpty())
        return runtime.buildDir;
    return runtime.checkout.isEmpty() ? QString{} : join(runtime.checkout, u"build"_s);
}

bool validCacheIdentity(const Game& game)
{
    return cacheToken.match(game.titleId).hasMatch() && cacheToken.match(game.version).hasMatch()
        && !game.titleId.contains(u".."_s) && !game.version.contains(u".."_s);
}

QString cachePrefix(const Game& game)
{
    return game.titleId + u'_' + game.version + u'.';
}

} // namespace

QString newId()
{
    return QUuid::createUuid().toString(QUuid::Id128);
}

QString pathText(const QString& path)
{
    auto text = path.trimmed();
    if (text.isEmpty())
        return {};
    if (text == u"~"_s || text.startsWith(u"~/"_s))
        text.replace(0, 1, QDir::homePath());
    const QFileInfo info(QDir::fromNativeSeparators(text));
    const auto canonical = info.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical);
}

bool cpuIsIntel()
{
#ifdef Q_OS_WIN
    return qEnvironmentVariable("PROCESSOR_IDENTIFIER").contains(u"GenuineIntel"_s, Qt::CaseInsensitive);
#else
    return readSmallFile(u"/proc/cpuinfo"_s, 1024 * 1024).contains("GenuineIntel");
#endif
}

QString defaultDataDirectory()
{
    const auto configured = qEnvironmentVariable("ANYKYTY_LAUNCHER_HOME");
    if (!configured.isEmpty())
        return pathText(configured);
    QCoreApplication::setOrganizationName(u"AnyKyty"_s);
    QCoreApplication::setApplicationName(u"Launcher"_s);
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
}

QString Game::binary() const
{
    if (!executable.isEmpty())
        return executable;
    return directory.isEmpty() ? QString{} : join(directory, gameExecutable);
}

QString Game::cache() const
{
    return directory.isEmpty() ? QString{} : join(directory, u"_PipelineCache"_s);
}

Game Game::fromJson(const QJsonObject& value)
{
    Game game;
    game.id = value.value(u"id"_s).toString(game.id);
    game.name = value.value(u"name"_s).toString();
    game.directory = value.value(u"directory"_s).toString();
    game.executable = value.value(u"executable"_s).toString();
    game.source = value.value(u"source"_s).toString();
    game.app0 = value.value(u"app0"_s).toString();
    game.assetMode = value.value(u"asset_mode"_s).toString(game.assetMode);
    game.archive = value.value(u"archive"_s).toString();
    game.archiveMember = value.value(u"archive_member"_s).toString();
    game.archiveContent = value.value(u"archive_content"_s).toString();
    game.artwork = value.value(u"artwork"_s).toString();
    game.titleId = value.value(u"title_id"_s).toString();
    game.version = value.value(u"version"_s).toString();
    game.moduleParent = value.value(u"module_parent"_s).toString();
    game.intel = value.value(u"intel"_s).toBool();
    game.copyAssets = value.value(u"copy_assets"_s).toBool();
    game.arguments = value.value(u"arguments"_s).toString();
    game.relinkerArguments = value.value(u"relinker_arguments"_s).toString();
    game.environment = value.value(u"environment"_s).toString();
    game.audit = value.value(u"audit"_s).toBool();
    return game;
}

QJsonObject Game::toJson() const
{
    return {
        {u"id"_s, id}, {u"name"_s, name}, {u"directory"_s, directory}, {u"executable"_s, executable},
        {u"source"_s, source}, {u"app0"_s, app0}, {u"asset_mode"_s, assetMode}, {u"archive"_s, archive},
        {u"archive_member"_s, archiveMember}, {u"archive_content"_s, archiveContent}, {u"artwork"_s, artwork},
        {u"title_id"_s, titleId}, {u"version"_s, version}, {u"module_parent"_s, moduleParent}, {u"intel"_s, intel},
        {u"copy_assets"_s, copyAssets}, {u"arguments"_s, arguments}, {u"relinker_arguments"_s, relinkerArguments},
        {u"environment"_s, environment}, {u"audit"_s, audit},
    };
}

Runtime Runtime::fromJson(const QJsonObject& value)
{
    const auto tracked = value.value(u"upstream_branch"_s).toString().trimmed();
    return {
        value.value(u"checkout"_s).toString(), value.value(u"build_dir"_s).toString(),
        value.value(u"relinker"_s).toString(), value.value(u"libraries"_s).toString(),
        value.value(u"cooker"_s).toString(), value.value(u"tool_paths"_s).toString(),
        tracked.isEmpty() ? branch : tracked,
    };
}

QJsonObject Runtime::toJson() const
{
    return {
        {u"checkout"_s, checkout}, {u"build_dir"_s, buildDir}, {u"relinker"_s, relinker}, {u"libraries"_s, libraries},
        {u"cooker"_s, cooker}, {u"tool_paths"_s, toolPaths}, {u"upstream_branch"_s, upstreamBranch},
    };
}

QString Runtime::relinkerPath() const
{
    if (!relinker.isEmpty())
        return relinker;
    const auto build = buildPath(*this);
    return build.isEmpty() ? QString{} : join(build, u"core/relinker/relinker"_s + executableSuffix);
}

QString Runtime::librariesPath() const
{
    if (!libraries.isEmpty())
        return libraries;
    const auto build = buildPath(*this);
    return build.isEmpty() ? QString{} : join(build, u"core/libs/libs"_s);
}

QString Runtime::cookerPath() const
{
    if (!cooker.isEmpty())
        return cooker;
    const auto build = buildPath(*this);
    if (build.isEmpty())
        return {};
    const auto filename = u"kyty_precache"_s + executableSuffix;
    const QStringList candidates{
        join(build, u"precache-tool/"_s + filename), join(build, u"tools/precache/"_s + filename),
        join(build, filename),
    };
    for (const auto& file : candidates)
        if (QFileInfo(file).isFile())
            return file;
    return candidates.first();
}

QProcessEnvironment Runtime::environment() const
{
    auto env = QProcessEnvironment::systemEnvironment();
    QStringList paths;
    for (const auto& line : lines(toolPaths))
        if (const auto path = line.trimmed(); !path.isEmpty())
            paths.push_back(path);
    if (!paths.isEmpty()) {
        paths.push_back(env.value(u"PATH"_s));
        env.insert(u"PATH"_s, paths.join(QDir::listSeparator()));
    }
    return env;
}

Library::Library(QString location) : directory(pathText(location))
{
    makeDirectory(directory);
    QFile file(join(directory, u"library.json"_s));
    if (!file.exists())
        return;
    if (!file.open(QIODevice::ReadOnly))
        fail(u"Cannot open the local library. %1"_s.arg(file.errorString()));
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        fail(u"The local library is not a valid JSON profile. %1"_s.arg(error.errorString()));
    data_ = document.object();
    runtime = Runtime::fromJson(data_.value(u"runtime"_s).toObject());
    selected = data_.value(u"selected"_s).toString();
    const auto entries = data_.value(u"games"_s).toArray();
    for (const auto& entry : entries)
        if (entry.isObject())
            games.push_back(Game::fromJson(entry.toObject()));
}

Game* Library::find(const QString& id)
{
    for (auto& game : games)
        if (game.id == id)
            return &game;
    return nullptr;
}

const Game* Library::find(const QString& id) const
{
    for (const auto& game : games)
        if (game.id == id)
            return &game;
    return nullptr;
}

void Library::save() const
{
    auto document = data_;
    QJsonArray rows;
    for (const auto& game : games)
        rows.append(game.toJson());
    document.insert(u"games"_s, rows);
    document.insert(u"runtime"_s, runtime.toJson());
    document.insert(u"selected"_s, selected.isEmpty() ? QJsonValue{} : QJsonValue(selected));
    QSaveFile file(join(directory, u"library.json"_s));
    const auto data = QJsonDocument(document).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        fail(u"Cannot save the local library. %1"_s.arg(file.errorString()));
}

Metadata readMetadata(const QString& app0)
{
    if (app0.isEmpty())
        return {};
    const auto system = join(app0, u"sce_sys"_s);
    auto data = readSmallFile(join(system, u"param.json"_s), 4 * 1024 * 1024);
    if (data.startsWith("\xef\xbb\xbf"))
        data.remove(0, 3);
    const auto json = QJsonDocument::fromJson(data).object();
    if (!json.isEmpty()) {
        const auto languages = json.value(u"localizedParameters"_s).toObject();
        const auto preferred = languages.value(u"defaultLanguage"_s).toString(json.value(u"defaultLanguage"_s).toString());
        auto displayName = [&](const QString& locale) {
            return languages.value(locale).toObject().value(u"titleName"_s).toString();
        };
        auto name = displayName(preferred);
        if (name.isEmpty())
            name = displayName(u"en-US"_s);
        if (name.isEmpty())
            for (auto it = languages.begin(); it != languages.end() && name.isEmpty(); ++it)
                name = displayName(it.key());
        Metadata result{name, json.value(u"titleId"_s).toString(), json.value(u"contentVersion"_s).toString()};
        if (!result.name.isEmpty() || !result.titleId.isEmpty() || !result.version.isEmpty())
            return result;
    }

    data = readSmallFile(join(system, u"param.sfo"_s), 4 * 1024 * 1024);
    if (data.size() < 20 || data.first(4) != QByteArray("\0PSF", 4))
        return {};
    const auto* bytes = data.constData();
    const quint64 keys = qFromLittleEndian<quint32>(bytes + 8);
    const quint64 values = qFromLittleEndian<quint32>(bytes + 12);
    const auto count = qFromLittleEndian<quint32>(bytes + 16);
    const auto size = quint64(data.size());
    if (count > 4096 || 20 + quint64(count) * 16 > keys || keys > values || values > size)
        return {};
    QMap<QByteArray, QString> fields;
    for (quint32 i = 0; i < count; ++i) {
        const auto* entry = bytes + 20 + i * 16;
        if (qFromLittleEndian<quint16>(entry + 2) != 0x0204)
            continue;
        const auto keyStart = keys + qFromLittleEndian<quint16>(entry);
        const auto valueStart = values + qFromLittleEndian<quint32>(entry + 12);
        const auto length = qFromLittleEndian<quint32>(entry + 4);
        if (keyStart >= values || valueStart > size || length > size - valueStart)
            continue;
        const auto keyEnd = data.indexOf('\0', qsizetype(keyStart));
        if (keyEnd < 0 || quint64(keyEnd) >= values)
            continue;
        auto value = data.mid(qsizetype(valueStart), length);
        if (const auto end = value.indexOf('\0'); end >= 0)
            value.truncate(end);
        fields.insert(data.mid(qsizetype(keyStart), keyEnd - qsizetype(keyStart)), QString::fromUtf8(value));
    }
    return {fields.value("TITLE"), fields.value("TITLE_ID"), fields.value("APP_VER")};
}

QMap<QString, CacheFiles> cacheSummary(const Game& game)
{
    QMap<QString, CacheFiles> result;
    if (game.cache().isEmpty())
        return result;
    for (const auto& file : QDir(game.cache()).entryInfoList(QDir::Files)) {
        auto suffix = file.suffix().toLower();
        if (!suffix.isEmpty())
            suffix.prepend(u'.');
        auto& totals = result[suffix];
        ++totals.count;
        totals.bytes += file.size();
    }
    return result;
}

void validateGameEnvironment(const Game& game)
{
    titleEnvironment(game, {});
}

QString cookPrerequisite(const Game& game, const Runtime& runtime)
{
    if (!QFileInfo(runtime.cookerPath()).isFile())
        return u"Choose the native precook executable in Runtime setup."_s;
    if (game.directory.isEmpty() || !QFileInfo(game.directory).isDir())
        return u"Prepare the game runtime before precooking."_s;
    if (!validCacheIdentity(game))
        return u"Set the exact title ID and content version in Edit game."_s;
    const auto prefix = cachePrefix(game);
    for (const auto& file : QDir(game.cache()).entryInfoList(QDir::Files)) {
        if (file.fileName().startsWith(prefix) && QStringList{u"kpm"_s, u"code"_s, u"shaders"_s}.contains(file.suffix()))
            return {};
    }
    return u"Play to record variants or import a matching recipe set."_s;
}

Command launchCommand(const Game& game, const Runtime& runtime, const QString& mountedApp0)
{
    const auto binary = requireFile(game.binary(), u"Game executable"_s);
    if (game.directory.isEmpty() || !QFileInfo(game.directory).isDir())
        fail(u"Choose an accessible runtime folder in Edit game."_s);
    auto env = titleEnvironment(game, runtime);
    if (game.assetMode == u"external"_s || game.assetMode == u"tar"_s) {
        const auto root = mountedApp0.isEmpty() && game.assetMode == u"external"_s ? game.app0 : mountedApp0;
        if (root.isEmpty() || !QFileInfo(root).isDir())
            fail(u"Choose an accessible mounted App0 folder in Edit game."_s);
        env.insert(u"ANYPS5_APP0_ROOT"_s, root);
    } else if (game.assetMode == u"zar"_s) {
        if (!QFileInfo(join(game.directory, u"app0.zar"_s)).isFile())
            fail(u"This runtime needs app0.zar beside its app0 folder."_s);
    } else if (!game.app0.isEmpty() && !QFileInfo(join(game.directory, u"app0"_s)).isDir()) {
        fail(u"Prepare a runtime with app0 or choose External App0 for a patched runtime."_s);
    }
    if (game.audit) {
        env.insert(u"KYTY_PIPELINE_COMPILE_AUDIT"_s, u"1"_s);
        env.insert(u"KYTY_SHADER_VARIANT_LOG"_s, u"1"_s);
    }
    return {binary, lines(game.arguments), game.directory, env};
}

Command cookCommand(const Game& game, const Runtime& runtime, int seconds, bool modulesOnly)
{
    if (const auto missing = cookPrerequisite(game, runtime); !missing.isEmpty())
        fail(missing);
    if (seconds < 3 || seconds > 86400)
        fail(u"Set a time limit between 3 seconds and 24 hours."_s);
    QStringList arguments{pathText(game.directory), game.titleId, game.version, QString::number(seconds)};
    if (modulesOnly)
        arguments.push_back(u"--modules-only"_s);
    auto env = titleEnvironment(game, runtime);
    env.insert(u"KYTY_PIPELINE_MANIFEST"_s, u"1"_s);
    env.insert(u"KYTY_SHADER_CACHE"_s, u"1"_s);
    env.insert(u"KYTY_RECORD_PIPELINE_MANIFEST"_s, u"0"_s);
    env.insert(u"KYTY_GRAPHICS_DEBUG_DUMP"_s, u"0"_s);
    env.insert(u"KYTY_STARTUP_WAIT_SECONDS"_s, u"0"_s);
    const auto cooker = pathText(runtime.cookerPath());
    return {cooker, arguments, QFileInfo(cooker).absolutePath(), env};
}

namespace {

struct ProcessResult
{
    int code;
    QString output;
};

QString findTool(const QString& name, const QProcessEnvironment& environment)
{
    return QStandardPaths::findExecutable(name, environment.value(u"PATH"_s).split(QDir::listSeparator(), Qt::SkipEmptyParts));
}

ProcessResult execute(const Command& command, const Write& write = {}, int timeout = 0, const QString& outputFile = {})
{
    const auto executable = QFileInfo(command.program).isAbsolute()
        ? command.program : findTool(command.program, command.environment);
    if (executable.isEmpty())
        fail(u"%1 is unavailable. Check your tool paths in Runtime setup."_s.arg(command.program));
    QProcess process;
    process.setProcessEnvironment(command.environment);
    process.setWorkingDirectory(command.directory);
    process.setStandardInputFile(QProcess::nullDevice());
    if (outputFile.isEmpty())
        process.setProcessChannelMode(QProcess::MergedChannels);
    else
        process.setStandardOutputFile(outputFile);
    process.start(executable, command.arguments);
    if (!process.waitForStarted(15'000))
        fail(u"Cannot start %1. %2"_s.arg(QFileInfo(executable).fileName(), process.errorString()));
    QStringDecoder decoder(QStringDecoder::Utf8);
    QString output;
    QString pending;
    auto drain = [&] {
        const auto bytes = outputFile.isEmpty() ? process.readAllStandardOutput() : process.readAllStandardError();
        const QString text = decoder(bytes);
        output.append(text);
        const auto limit = write ? 65536 : 4 * 1024 * 1024;
        if (output.size() > limit)
            output.remove(0, output.size() - limit);
        if (!write)
            return;
        pending.append(text);
        qsizetype start = 0;
        for (auto lineEnd = pending.indexOf(u'\n', start); lineEnd >= 0; lineEnd = pending.indexOf(u'\n', start)) {
            auto line = pending.mid(start, lineEnd - start);
            if (line.endsWith(u'\r'))
                line.chop(1);
            write(line);
            start = lineEnd + 1;
        }
        pending.remove(0, start);
        if (pending.size() >= 65536) {
            write(pending);
            pending.clear();
        }
    };
    QElapsedTimer clock;
    clock.start();
    while (process.state() != QProcess::NotRunning) {
        process.waitForReadyRead(200);
        drain();
        if (timeout && clock.elapsed() >= timeout) {
            process.kill();
            process.waitForFinished(5000);
            drain();
            fail(u"%1 exceeded its time limit."_s.arg(QFileInfo(executable).fileName()));
        }
    }
    drain();
    if (!pending.isEmpty() && write)
        write(pending);
    return {process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1, output.trimmed()};
}

QString checked(const Command& command, const Write& write = {}, int timeout = 0, const QString& outputFile = {})
{
    const auto result = execute(command, write, timeout, outputFile);
    if (result.code != 0)
        fail(result.output.isEmpty()
                 ? u"%1 exited with code %2."_s.arg(QFileInfo(command.program).fileName()).arg(result.code)
                 : result.output);
    return result.output;
}

bool existsOrLink(const QString& path)
{
    const QFileInfo file(path);
    return file.exists() || file.isSymLink();
}

void copyFile(const QString& source, const QString& destination)
{
    QFile input(source);
    QSaveFile output(destination);
    if (!input.open(QIODevice::ReadOnly))
        fail(u"Cannot read %1. %2"_s.arg(source, input.errorString()));
    if (QFileInfo(destination).isSymLink() || !output.open(QIODevice::WriteOnly))
        fail(u"Cannot write %1. %2"_s.arg(destination, output.errorString()));
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    qint64 total = 0;
    for (qint64 count = 0; (count = input.read(buffer.data(), buffer.size())) != 0;) {
        if (count < 0 || output.write(buffer.constData(), count) != count)
            fail(u"Could not finish copying %1."_s.arg(source));
        total += count;
    }
    if (total != input.size() || !output.commit())
        fail(u"Could not finish copying %1."_s.arg(source));
}

const QDir::Filters assetEntries = QDir::NoDotAndDotDot | QDir::Files | QDir::Dirs | QDir::Hidden;

void copyDirectory(const QString& source, const QString& destination)
{
    makeDirectory(destination);
    for (const auto& entry : QDir(source).entryInfoList(assetEntries)) {
        const auto target = join(destination, entry.fileName());
        if (entry.isDir()) {
            if (entry.isSymLink())
                fail(u"Copy assets cannot follow a directory link at %1."_s.arg(entry.filePath()));
            copyDirectory(entry.filePath(), target);
        } else if (entry.isFile()) {
            copyFile(entry.filePath(), target);
        }
    }
}

#ifdef Q_OS_WIN
std::wstring nativePath(const QString& path)
{
    auto result = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
    if (result.startsWith(uR"(\\?\)"_s))
        return result.toStdWString();
    if (result.startsWith(uR"(\\)"_s))
        return (uR"(\\?\UNC\)"_s + result.mid(2)).toStdWString();
    return (uR"(\\?\)"_s + result).toStdWString();
}

bool makeJunction(const QString& source, const QString& destination)
{
    const auto from = QDir::toNativeSeparators(source);
    if (from.startsWith(uR"(\\)"_s))
        return false;
    const auto substitute = (uR"(\??\)"_s + from).toStdWString();
    const auto display = from.toStdWString();
    const auto target = nativePath(destination);
    const auto substituteBytes = substitute.size() * sizeof(wchar_t);
    const auto displayBytes = display.size() * sizeof(wchar_t);
    const auto namesSize = substituteBytes + displayBytes + 2 * sizeof(wchar_t);
    if (namesSize > MAXIMUM_REPARSE_DATA_BUFFER_SIZE - 16 || !CreateDirectoryW(target.c_str(), nullptr))
        return false;
    const auto handle = CreateFileW(target.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
                                    nullptr);
    bool created = false;
    if (handle != INVALID_HANDLE_VALUE) {
        QByteArray buffer(qsizetype(16 + namesSize), '\0');
        qToLittleEndian<quint32>(IO_REPARSE_TAG_MOUNT_POINT, buffer.data());
        qToLittleEndian<quint16>(quint16(8 + namesSize), buffer.data() + 4);
        qToLittleEndian<quint16>(quint16(substituteBytes), buffer.data() + 10);
        qToLittleEndian<quint16>(quint16(substituteBytes + sizeof(wchar_t)), buffer.data() + 12);
        qToLittleEndian<quint16>(quint16(displayBytes), buffer.data() + 14);
        std::memcpy(buffer.data() + 16, substitute.data(), substituteBytes);
        std::memcpy(buffer.data() + 16 + substituteBytes + sizeof(wchar_t), display.data(), displayBytes);
        DWORD received = 0;
        created = DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, buffer.data(), DWORD(buffer.size()), nullptr, 0,
                                  &received, nullptr) != 0;
        CloseHandle(handle);
    }
    if (!created)
        RemoveDirectoryW(target.c_str());
    return created;
}
#endif

struct TemporaryLinks
{
    QStringList locations;
    ~TemporaryLinks()
    {
#ifdef Q_OS_WIN
        // Remove staged junctions directly before QTemporaryDir walks its tree.
        for (const auto& junction : locations)
            RemoveDirectoryW(nativePath(junction).c_str());
#endif
    }
};

void linkOrCopy(const QFileInfo& source, const QString& destination, bool copy, TemporaryLinks& links)
{
    if (copy) {
        if (source.isDir())
            copyDirectory(source.filePath(), destination);
        else
            copyFile(source.filePath(), destination);
        return;
    }
#ifdef Q_OS_WIN
    const auto canonical = source.canonicalFilePath();
    if (source.isDir()) {
        if (!makeJunction(canonical, destination))
            fail(u"Cannot link App0 folder %1. Use Copy assets or a local NTFS runtime folder."_s.arg(source.filePath()));
        links.locations.push_back(destination);
    } else if (!CreateHardLinkW(nativePath(destination).c_str(), nativePath(canonical).c_str(), nullptr)) {
        copyFile(source.filePath(), destination);
    }
#else
    Q_UNUSED(links);
    if (!QFile::link(source.absoluteFilePath(), destination))
        fail(u"Cannot link %1 into the runtime."_s.arg(source.filePath()));
#endif
}

void overlayAssets(const QString& source, const QString& destination, bool copy, TemporaryLinks& links)
{
    if (!QFileInfo(source).isDir())
        fail(u"App0 folder is unavailable at %1."_s.arg(source));
    makeDirectory(destination);
    for (const auto& entry : QDir(source).entryInfoList(assetEntries)) {
        const auto target = join(destination, entry.fileName());
        if (!existsOrLink(target))
            linkOrCopy(entry, target, copy, links);
        else if (const QFileInfo current(target); current.isDir() && !current.isSymLink() && entry.isDir() && !entry.isSymLink())
            overlayAssets(entry.filePath(), target, copy, links);
    }
}

void stageLibraries(const Runtime& runtime, const QString& destination)
{
    const auto source = runtime.librariesPath();
    if (source.isEmpty() || !QFileInfo(join(source, u"libc.prx"_s)).isFile())
        fail(u"Choose a built AnyKyty libraries folder containing libc.prx."_s);
    makeDirectory(destination);
    for (const auto& entry : QDir(source).entryInfoList(QDir::Files)) {
        if (const auto suffix = entry.suffix().toLower(); suffix == u"prx"_s || suffix == u"dll"_s || suffix == u"so"_s)
            copyFile(entry.filePath(), join(destination, entry.fileName()));
    }
}

bool isElf(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.read(4) == QByteArray("\x7f" "ELF", 4);
}

bool isSelfModule(const QFileInfo& file)
{
    static const QStringList extensions{u"prx"_s, u"sprx"_s, u"suprx"_s, u"self"_s, u"fself"_s};
    return extensions.contains(file.suffix().toLower()) && !isElf(file.filePath());
}

} // namespace

void prepareGame(const Game& game, const Runtime& runtime, const Write& write, const QString& mountedApp0)
{
    const bool external = game.assetMode == u"external"_s || game.assetMode == u"tar"_s;
    const auto configuredRoot = mountedApp0.isEmpty() ? game.app0 : mountedApp0;
    if (external && (configuredRoot.isEmpty() || !QFileInfo(configuredRoot).isDir()))
        fail(u"Choose an accessible mounted App0 folder before preparing the runtime."_s);
    auto input = pathText(game.source.isEmpty() && external ? join(configuredRoot, u"eboot.bin"_s) : game.source);
    if (!QFileInfo(input).isFile())
        fail(u"Choose the decrypted game executable."_s);
    const auto destination = pathText(game.directory);
    if (destination.isEmpty() || existsOrLink(destination))
        fail(u"Choose a new runtime folder. Existing runtimes may contain saves."_s);
    const auto inputDir = QFileInfo(input).absolutePath();
    const auto assets = pathText(configuredRoot.isEmpty() ? inputDir : configuredRoot);
#ifdef Q_OS_WIN
    constexpr auto matching = Qt::CaseInsensitive;
#else
    constexpr auto matching = Qt::CaseSensitive;
#endif
    auto sourcePrefix = assets;
    if (!sourcePrefix.endsWith(u'/'))
        sourcePrefix.append(u'/');
    if (destination.compare(assets, matching) == 0 || destination.startsWith(sourcePrefix, matching))
        fail(u"Choose a runtime folder outside the source App0 tree."_s);
    const auto relinker = requireFile(runtime.relinkerPath(), u"Relinker"_s);
    const auto parent = QFileInfo(destination).absolutePath();
    makeDirectory(parent);
    QTemporaryDir temporary(join(parent, u".prepare-XXXXXX"_s));
    if (!temporary.isValid())
        fail(u"Cannot create a temporary runtime beside %1."_s.arg(destination));
    TemporaryLinks links;
    const auto staging = join(temporary.path(), u"runtime"_s);
    makeDirectory(staging);

    auto moduleRoot = pathText(game.moduleParent.isEmpty() ? (external ? assets : inputDir) : game.moduleParent);
    QFileInfoList modules;
    for (const auto& folder : moduleDirs)
        modules.append(QDir(join(moduleRoot, folder)).entryInfoList(QDir::Files));
    const auto patchManifest = join(inputDir, u"relinker-patches.toml"_s);
    if (external || !isElf(input) || std::any_of(modules.cbegin(), modules.cend(), isSelfModule)) {
        report(write, u"Preparing the decrypted executable and bundled modules."_s);
        const auto inputs = join(temporary.path(), u"inputs"_s);
        makeDirectory(inputs);
        if (QFileInfo(patchManifest).isFile())
            copyFile(patchManifest, join(inputs, u"relinker-patches.toml"_s));
        for (const auto& folder : moduleDirs)
            if (QFileInfo(join(moduleRoot, folder)).isDir())
                makeDirectory(join(inputs, folder));
        const auto executable = join(inputs, isElf(input) ? QFileInfo(input).fileName() : u"eboot.elf"_s);
        if (isElf(input))
            copyFile(input, executable);
        else
            self::unwrap(input, executable);
        for (const auto& module : modules) {
            const auto output = join(join(inputs, module.dir().dirName()), module.fileName());
            if (isSelfModule(module))
                self::unwrap(module.filePath(), output);
            else
                copyFile(module.filePath(), output);
        }
        input = executable;
        moduleRoot = inputs;
    }

    report(write, u"Relinking the game for this host."_s);
    QStringList arguments;
#ifdef Q_OS_WIN
    arguments.push_back(u"--windows"_s);
#endif
    if (game.intel)
        arguments.push_back(u"--to-intel"_s);
    arguments.append({u"--sce-module-path"_s, moduleRoot});
    arguments.append(lines(game.relinkerArguments));
    const auto output = join(staging, QFileInfo(game.binary()).fileName());
    arguments.append({u"--"_s, input, output});
    checked({relinker, arguments, staging, runtime.environment()}, write);
    if (!QFileInfo(output).isFile())
        fail(u"The relinker completed without producing a native executable."_s);

    report(write, u"Staging AnyKyty runtime libraries."_s);
    stageLibraries(runtime, join(staging, u"libs"_s));
    const auto runtimeApp0 = join(staging, u"app0"_s);
    makeDirectory(runtimeApp0);
    if (game.assetMode == u"folder"_s) {
        report(write, u"Staging App0 resources."_s);
        overlayAssets(assets, runtimeApp0, game.copyAssets, links);
    } else {
        for (const auto& name : {u"sce_sys"_s, u"eboot.bin"_s}) {
            const QFileInfo source(join(assets, name));
            const auto target = join(runtimeApp0, name);
            if (source.exists() && !existsOrLink(target))
                linkOrCopy(source, target, external || game.copyAssets, links);
        }
        if (game.assetMode == u"zar"_s) {
            const QFileInfo archive(game.archive);
            if (!archive.isFile() || archive.suffix().compare(u"zar"_s, Qt::CaseInsensitive) != 0)
                fail(u"Choose an existing ZArchive (.zar)."_s);
            report(write, u"Staging app0.zar beside the runtime."_s);
            linkOrCopy(archive, join(staging, u"app0.zar"_s), game.copyAssets, links);
        }
    }
    if (!QDir().rename(staging, destination))
        fail(u"Could not install the new runtime at %1. Existing files were kept."_s.arg(destination));
    links.locations.clear();
    report(write, u"Runtime ready at %1."_s.arg(destination));
}

void refreshLibraries(const Game& game, const Runtime& runtime, const Write& write)
{
    if (!QFileInfo(game.binary()).isFile() || !QFileInfo(game.directory).isDir())
        fail(u"Choose a prepared runtime first."_s);
    const auto current = join(game.directory, u"libs"_s);
    if (pathText(current) == pathText(runtime.librariesPath()))
        fail(u"This game already uses the configured libraries folder."_s);
    const auto backup = join(game.directory, u"libs-backup-"_s + newId().left(8));
    QTemporaryDir temporary(join(game.directory, u".libs-XXXXXX"_s));
    if (!temporary.isValid())
        fail(u"Cannot create temporary library files."_s);
    const auto staged = join(temporary.path(), u"libs"_s);
    if (QFileInfo(current).isDir())
        copyDirectory(current, staged);
    stageLibraries(runtime, staged);
    const bool hadOriginal = existsOrLink(current);
    if (hadOriginal && !QDir().rename(current, backup))
        fail(u"Cannot save the existing runtime libraries. Close the game and retry."_s);
    if (!QDir().rename(staged, current)) {
        if (hadOriginal && !QDir().rename(backup, current))
            fail(u"Could not install the libraries. The previous libraries are available at %1."_s.arg(backup));
        fail(u"Could not install the libraries. Close the game and retry."_s);
    }
    report(write, u"Installed the configured runtime libraries into %1."_s.arg(current));
    if (hadOriginal)
        report(write, u"Previous libraries saved at %1."_s.arg(backup));
}

void importRecipes(const Game& game, const QString& source, const Write& write)
{
    if (game.directory.isEmpty() || !QFileInfo(game.directory).isDir())
        fail(u"Prepare the game runtime before importing recipes."_s);
    if (!validCacheIdentity(game))
        fail(u"Set the exact title ID and content version before importing recipes."_s);
    const auto prefix = cachePrefix(game);
    static const QRegularExpression allowed(uR"(\A[A-Za-z0-9._-]+\.(?:kpm|code)\z)"_s);
    auto matches = [&](const QString& name) { return name.startsWith(prefix) && allowed.match(name).hasMatch(); };
    QTemporaryDir stage(join(game.directory, u".recipe-import-XXXXXX"_s));
    if (!stage.isValid())
        fail(u"Cannot stage the recipe files. Check runtime folder access."_s);
    const QFileInfo selected(source);
    if (selected.isDir()) {
        const auto child = join(selected.absoluteFilePath(), u"_PipelineCache"_s);
        const QDir folder(QFileInfo(child).isDir() ? child : selected.absoluteFilePath());
        for (const auto& file : folder.entryInfoList(QDir::Files))
            if (matches(file.fileName()))
                copyFile(file.filePath(), join(stage.path(), file.fileName()));
    } else {
        if (!selected.isFile() || selected.suffix().compare(u"zip"_s, Qt::CaseInsensitive) != 0)
            fail(u"Choose a recipe directory or ZIP archive."_s);
        const auto environment = QProcessEnvironment::systemEnvironment();
        const auto unzip = findTool(u"unzip"_s, environment);
        auto tar = findTool(u"bsdtar"_s, environment);
#ifdef Q_OS_WIN
        if (tar.isEmpty())
            tar = findTool(u"tar"_s, environment);
#endif
        if (unzip.isEmpty() && tar.isEmpty())
            fail(u"ZIP import requires unzip or bsdtar. You can also import the extracted directory."_s);
        const auto archive = selected.absoluteFilePath();
        const auto entries = unzip.isEmpty()
            ? checked({tar, {u"-tf"_s, archive}, stage.path(), environment}, {}, 60'000)
            : checked({unzip, {u"-Z1"_s, archive}, stage.path(), environment}, {}, 60'000);
        static const QRegularExpression safeEntry(uR"(\A(?:[A-Za-z0-9._ -]+/)*[A-Za-z0-9._-]+\z)"_s);
        for (const auto& entry : lines(entries)) {
            const auto name = entry.section(u'/', -1);
            if (!matches(name))
                continue;
            if (!safeEntry.match(entry).hasMatch() || entry.split(u'/').contains(QStringLiteral("..")))
                fail(u"The ZIP contains an unsupported recipe path %1."_s.arg(entry));
            const auto target = join(stage.path(), name);
            if (existsOrLink(target))
                fail(u"The ZIP contains more than one recipe named %1."_s.arg(name));
            if (unzip.isEmpty())
                checked({tar, {u"-xOf"_s, archive, u"--"_s, entry}, stage.path(), environment}, {}, 0, target);
            else
                checked({unzip, {u"-p"_s, archive, entry}, stage.path(), environment}, {}, 0, target);
        }
    }

    const auto files = QDir(stage.path()).entryInfoList(QDir::Files);
    if (files.isEmpty())
        fail(u"No .kpm or .code files matched %1"_s.arg(prefix));
    const auto destination = game.cache();
    makeDirectory(destination);
    auto digest = [](const QString& path) {
        QFile file(path);
        QCryptographicHash sha(QCryptographicHash::Sha256);
        if (!file.open(QIODevice::ReadOnly) || !sha.addData(&file))
            fail(u"Cannot verify %1."_s.arg(path));
        return sha.result();
    };
    for (const auto& file : files) {
        const QFileInfo target(join(destination, file.fileName()));
        if (existsOrLink(target.filePath()) && (!target.isFile() || target.isSymLink() || target.size() != file.size()
                                               || digest(target.filePath()) != digest(file.filePath())))
            fail(u"Existing cache differs for %1. Use a separate runtime for this recipe set."_s.arg(file.fileName()));
    }
    QStringList installed;
    for (const auto& file : files) {
        const auto target = join(destination, file.fileName());
        if (existsOrLink(target))
            continue;
        if (!QFile::rename(file.filePath(), target)) {
            for (const auto& item : installed)
                QFile::remove(item);
            fail(u"Could not install %1. Existing recipes were kept."_s.arg(file.fileName()));
        }
        installed.push_back(target);
    }
    for (const auto& path : installed)
        report(write, u"Imported %1."_s.arg(QFileInfo(path).fileName()));
    if (installed.isEmpty())
        report(write, u"The matching recipes are already present."_s);
}

namespace {

Command gitCommand(const QString& directory, const QStringList& arguments, const Runtime& runtime)
{
    return {u"git"_s, arguments, directory, runtime.environment()};
}

QString checkoutRoot(const Runtime& runtime)
{
    if (runtime.checkout.isEmpty() || !QFileInfo(runtime.checkout).isDir())
        fail(u"Choose an AnyKyty checkout in Runtime setup."_s);
    const auto root = pathText(runtime.checkout);
    if (pathText(checked(gitCommand(root, {u"rev-parse"_s, u"--show-toplevel"_s}, runtime), {}, 30'000)) != root)
        fail(u"Select the root of the AnyKyty checkout."_s);
    return root;
}

QString checkoutBranch(const QString& root, const Runtime& runtime)
{
    const auto result = checked(gitCommand(root, {u"branch"_s, u"--show-current"_s}, runtime), {}, 30'000);
    return result.isEmpty() ? u"(detached)"_s : result;
}

bool checkoutDirty(const QString& root, const Runtime& runtime)
{
    return !checked(gitCommand(root, {u"status"_s, u"--porcelain"_s}, runtime), {}, 60'000).isEmpty();
}

QString checkedBranchName(const QString& name, const Runtime& runtime)
{
    if (name.isEmpty() || name.startsWith(u'-') || name == u"HEAD"_s || name.contains(QChar::Null))
        fail(u"Enter a valid upstream branch name."_s);
    // Validate the literal branch ref without expanding Git's previous-checkout syntax.
    const auto ref = u"refs/heads/"_s + name;
    if (execute(gitCommand({}, {u"check-ref-format"_s, ref}, runtime), {}, 30'000).code != 0)
        fail(u"%1 is not a valid Git branch name."_s.arg(name));
    return ref;
}

} // namespace

Snapshot inspectCheckout(const Runtime& runtime, bool fetch, bool update, const Write& write)
{
    const auto root = checkoutRoot(runtime);
    const auto current = checkoutBranch(root, runtime);
    const auto& tracked = runtime.upstreamBranch;
    const auto trackingReference = u"refs/remotes/anykyty-launcher/"_s + tracked;
    if (update && current != tracked)
        fail(u"Check out %1 before updating this source."_s.arg(tracked));
    if (update && checkoutDirty(root, runtime))
        fail(u"This checkout has local changes. Keep them here and use a clean checkout to update."_s);
    if (fetch || update) {
        const auto ref = checkedBranchName(tracked, runtime);
        report(write, u"Fetching %1 from the official upstream."_s.arg(tracked));
        checked(gitCommand(root, {u"fetch"_s, u"--no-tags"_s, upstream + u".git"_s,
                                 ref + u':' + trackingReference}, runtime),
                write, 180'000);
    }
    if (update) {
        report(write, u"Fast-forwarding %1."_s.arg(tracked));
        checked(gitCommand(root, {u"merge"_s, u"--ff-only"_s, trackingReference}, runtime), write, 120'000);
        checked(gitCommand(root, {u"submodule"_s, u"update"_s, u"--init"_s, u"--recursive"_s}, runtime), write);
    }
    Snapshot result;
    result.branch = current;
    result.local = checked(gitCommand(root, {u"rev-parse"_s, u"HEAD"_s}, runtime), {}, 30'000);
    if (const auto remote = execute(gitCommand(root, {u"rev-parse"_s, u"--verify"_s, trackingReference}, runtime), {}, 30'000);
        remote.code == 0)
        result.remote = remote.output;
    result.dirty = checkoutDirty(root, runtime);
    const auto log = checked(gitCommand(root, {u"log"_s, u"-20"_s, u"--pretty=format:%h%x09%as%x09%s"_s,
                                               result.remote.isEmpty() ? result.local : result.remote}, runtime), {}, 30'000);
    for (const auto& line : lines(log)) {
        const auto first = line.indexOf(u'\t');
        const auto second = line.indexOf(u'\t', first + 1);
        if (first >= 0 && second >= 0)
            result.commits.push_back({line.left(first), line.mid(first + 1, second - first - 1), line.mid(second + 1)});
    }
    return result;
}

QString cloneCheckout(const QString& destination, const Write& write, const QString& sourceBranch)
{
    const auto path = pathText(destination);
    if (path.isEmpty() || existsOrLink(path))
        fail(u"Choose a new checkout folder."_s);
    const Runtime runtime;
    const auto ref = checkedBranchName(sourceBranch, runtime);
    const auto remote = upstream + u".git"_s;
    const auto head = execute(gitCommand({}, {u"ls-remote"_s, u"--exit-code"_s, u"--heads"_s,
                                              remote, ref}, runtime), {}, 60'000);
    if (head.code == 2)
        fail(u"Branch %1 was not found on the official upstream."_s.arg(sourceBranch));
    if (head.code != 0)
        fail(head.output.isEmpty() ? u"Cannot read branches from the official upstream."_s : head.output);
    const auto parent = QFileInfo(path).absolutePath();
    makeDirectory(parent);
    QTemporaryDir temporary(join(parent, u".checkout-XXXXXX"_s));
    if (!temporary.isValid())
        fail(u"Cannot stage the upstream checkout."_s);
    const auto stage = join(temporary.path(), u"source"_s);
    checked({u"git"_s, {u"clone"_s, u"--recurse-submodules"_s, u"--branch"_s, sourceBranch,
                        u"--single-branch"_s, remote, stage}, parent}, write);
    if (checkoutBranch(stage, runtime) != sourceBranch)
        fail(u"Could not check out branch %1."_s.arg(sourceBranch));
    if (!QDir().rename(stage, path))
        fail(u"Cannot place the new checkout at %1."_s.arg(path));
    return path;
}

QString buildRuntime(const Runtime& runtime, const Write& write)
{
    const auto root = checkoutRoot(runtime);
    if (checkoutBranch(root, runtime) != runtime.upstreamBranch)
        fail(u"Check out %1 before building this source."_s.arg(runtime.upstreamBranch));
    const auto build = pathText(buildPath(runtime));
    const auto env = runtime.environment();
    const auto cmake = findTool(u"cmake"_s, env);
    if (cmake.isEmpty())
        fail(u"CMake is unavailable. Add the toolchain bin folders in Runtime setup."_s);
    if (!QFileInfo(join(build, u"CMakeCache.txt"_s)).isFile()) {
#ifdef Q_OS_WIN
        const auto gcc = u"gcc"_s;
        const auto gxx = u"g++"_s;
#else
        const auto gcc = u"gcc-14"_s;
        const auto gxx = u"g++-14"_s;
#endif
        report(write, u"Configuring the release build."_s);
        checked({cmake, {u"-S"_s, root, u"-B"_s, build, u"-G"_s, u"Ninja"_s,
                          u"-DCMAKE_BUILD_TYPE=Release"_s, u"-DCMAKE_C_COMPILER="_s + gcc,
                          u"-DCMAKE_CXX_COMPILER="_s + gxx}, root, env}, write);
    }
    report(write, u"Building the Kyty GPU core, runtime libraries and relinker."_s);
    checked({cmake, {u"--build"_s, build, u"--target"_s, u"kyty_gpu"_s, u"libs"_s, u"relinker"_s}, root, env}, write);
    const auto targets = execute({cmake, {u"--build"_s, build, u"--target"_s, u"help"_s}, root, env}, {}, 60'000);
    const auto targetLines = lines(targets.output);
    if (targets.code == 0 && std::any_of(targetLines.cbegin(), targetLines.cend(), [](const QString& line) {
            return line.section(u':', 0, 0).trimmed() == u"kyty_precache"_s;
        })) {
        report(write, u"Building the native shader cooker."_s);
        checked({cmake, {u"--build"_s, build, u"--target"_s, u"kyty_precache"_s}, root, env}, write);
        return build;
    }
#ifndef Q_OS_WIN
    const auto script = join(root, u"tools/precache/build-precache"_s);
    if (QFileInfo(script).isFile()) {
        report(write, u"Building the native Linux cooker."_s);
        checked({u"bash"_s, {script, build}, root, env}, write);
        return build;
    }
#endif
    report(write, u"No native precook target is available in this checkout. Select a compatible executable in Runtime setup."_s);
    return build;
}

QJsonObject auditLog(const QString& log)
{
    QFile file(log);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        fail(u"Cannot open the captured run. %1"_s.arg(file.errorString()));
    static const QRegularExpression entryPattern(uR"(\[kyty-startup\] guest_entry monotonic_ns=(\d+)$)"_s);
    static const QRegularExpression workPattern(uR"(\[kyty-startup\] first_(?:draw|dispatch) monotonic_ns=(\d+)$)"_s);
    static const QRegularExpression releasePattern(uR"(\[kyty-startup\] preparation_released monotonic_ns=(\d+)$)"_s);
    static const QRegularExpression manifestPattern(
        uR"(\[kyty-startup\] manifest_release monotonic_ns=(\d+) result=(\w+) .* jobs_finished=(\d+) jobs_total=(\d+)$)"_s);
    static const QRegularExpression shaderPattern(uR"(\[kyty-variant\] build .* @(\d+)$)"_s);
    static const QRegularExpression missPattern(
        uR"(\[kyty-startup\] runtime_pipeline .* route=(.+?) variant=\S+ shader=\S+ monotonic_ns=(\d+)$)"_s);
    static const QRegularExpression driverPattern(
        uR"(\[kyty-driver-pipeline\] kind=(\w+) variant=([0-9a-f]{16}) mode=(create|lookup) event=(no_compile|compile_required|unverified) result=\S+ monotonic_ns=(\d+)$)"_s);
    const auto auditMarker = u"[kyty-startup] precook_audit shader_variants=1 driver_pipeline=1"_s;
    qint64 entry = -1;
    qint64 preparationRelease = -1;
    qint64 latestWork = -1;
    bool auditEnabled = false;
    bool auditObserved = false;
    QList<qint64> shaders;
    QList<QPair<QString, qint64>> misses;
    QList<QJsonObject> manifests;
    struct DriverEvent { QString kind; QString variant; QString mode; QString result; qint64 time; };
    QList<DriverEvent> events;
    qsizetype number = 0;
    while (!file.atEnd()) {
        ++number;
        const auto line = QString::fromUtf8(file.readLine()).trimmed();
        if (const auto guest = entryPattern.match(line); guest.hasMatch()) {
            if (entry >= 0)
                fail(u"Multiple guest entries. Audit one captured run at a time."_s);
            entry = guest.captured(1).toLongLong();
        } else if (line.endsWith(auditMarker)) {
            auditEnabled = true;
        } else if (const auto release = releasePattern.match(line); release.hasMatch()) {
            preparationRelease = release.captured(1).toLongLong();
        } else if (const auto manifest = manifestPattern.match(line); manifest.hasMatch()) {
            manifests.push_back({
                {u"monotonic_ns"_s, QJsonValue(manifest.captured(1).toLongLong())},
                {u"result"_s, manifest.captured(2)}, {u"finished"_s, QJsonValue(manifest.captured(3).toLongLong())},
                {u"total"_s, QJsonValue(manifest.captured(4).toLongLong())},
            });
        } else if (const auto work = workPattern.match(line); work.hasMatch()) {
            latestWork = std::max(latestWork, work.captured(1).toLongLong());
        } else if (const auto shader = shaderPattern.match(line); shader.hasMatch()) {
            shaders.push_back(shader.captured(1).toLongLong());
        } else if (const auto miss = missPattern.match(line); miss.hasMatch()) {
            misses.push_back({miss.captured(1), miss.captured(2).toLongLong()});
        } else if (line.contains(u"[kyty-driver-pipeline] "_s)) {
            const auto match = driverPattern.match(line);
            if (!match.hasMatch())
                fail(u"Line %1 contains a malformed driver audit event."_s.arg(number));
            events.push_back({match.captured(1), match.captured(2), match.captured(3),
                              match.captured(4), match.captured(5).toLongLong()});
            auditObserved |= match.captured(4) != u"unverified"_s;
        }
    }
    if (entry < 0)
        fail(u"Guest entry is missing. Enable compile audit for the next run."_s);
    QJsonValue startup;
    qint64 startupTime = -1;
    for (const auto& manifest : manifests) {
        const auto time = manifest.value(u"monotonic_ns"_s).toInteger();
        if (time < entry && time > startupTime) {
            startup = manifest;
            startupTime = time;
        }
    }
    QMap<QString, qint64> missCounts;
    for (const auto& [route, time] : misses)
        if (time >= entry)
            ++missCounts[route];
    QMap<QString, qint64> probeCounts;
    QSet<QString> requiredVariants;
    qint64 required = 0;
    qint64 unverified = 0;
    for (const auto& [kind, variant, mode, result, time] : events) {
        if (time < entry)
            continue;
        ++probeCounts[kind + u'/' + mode + u'/' + result];
        if (mode == u"create"_s && result == u"compile_required"_s) {
            ++required;
            requiredVariants.insert(kind + u'/' + variant);
        }
        unverified += result == u"unverified"_s;
    }
    const auto translated = qint64(std::count_if(shaders.cbegin(), shaders.cend(), [&](qint64 time) { return time >= entry; }));
    QJsonObject missed;
    for (auto it = missCounts.cbegin(); it != missCounts.cend(); ++it)
        missed.insert(it.key(), QJsonValue(it.value()));
    QJsonObject probes;
    for (auto it = probeCounts.cbegin(); it != probeCounts.cend(); ++it)
        probes.insert(it.key(), QJsonValue(it.value()));
    auto variantList = requiredVariants.values();
    std::sort(variantList.begin(), variantList.end());
    const bool workObserved = latestWork >= entry;
    return {
        {u"guest_work_observed"_s, workObserved}, {u"audit_enabled"_s, auditEnabled},
        {u"preparation_released_before_guest"_s, preparationRelease >= 0 && preparationRelease <= entry},
        {u"manifest_release_before_guest"_s, startup}, {u"driver_audit_observed"_s, auditObserved},
        {u"guest_shader_builds"_s, QJsonValue(translated)}, {u"guest_pipeline_miss_routes"_s, missed},
        {u"guest_driver_probes"_s, probes}, {u"guest_creates_requiring_compilation"_s, QJsonValue(required)},
        {u"guest_compile_required_variants"_s, QJsonArray::fromStringList(variantList)},
        {u"guest_unverified_driver_probes"_s, QJsonValue(unverified)},
        {u"zero_compilation_observed"_s, workObserved && auditEnabled && auditObserved
                                       && !translated && !required && !unverified && !missCounts.value(u"skipped"_s)},
    };
}

} // namespace launcher
