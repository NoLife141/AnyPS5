#include "precook.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <utility>

#ifdef Q_OS_UNIX
#include <csignal>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace launcher {
namespace {

using namespace Qt::StringLiterals;

QString join(const QString& directory, const QString& name)
{
    return QDir(directory).filePath(name);
}

QString scripts(const PrecookSetup& setup)
{
    return join(setup.checkout, u"tools/precache"_s);
}

QString fileStamp(const QString& path)
{
    const QFileInfo info(path);
    if (!info.exists())
        return {};
    return u"%1:%2"_s.arg(info.size()).arg(info.lastModified().toMSecsSinceEpoch());
}

QString lastLine(const QString& text, const QRegularExpression& pattern = {})
{
    auto rows = text.split(u'\n', Qt::SkipEmptyParts);
    for (auto it = rows.crbegin(); it != rows.crend(); ++it) {
        const auto row = it->trimmed();
        if (!row.isEmpty() && (pattern.pattern().isEmpty() || pattern.match(row).hasMatch()))
            return row;
    }
    return {};
}

QString quoted(const QString& word)
{
    static const QRegularExpression plain(uR"(\A[A-Za-z0-9_@%+=:,./-]+\z)"_s);
    if (plain.match(word).hasMatch())
        return word;
    auto copy = word;
    copy.replace(u"'"_s, uR"('"'"')"_s);
    return u'\'' + copy + u'\'';
}

QString display(const QString& program, const QStringList& arguments)
{
    QStringList words{quoted(program)};
    for (const auto& word : arguments)
        words.append(quoted(word));
    return words.join(u' ');
}

QStringList shellWords(const QString& text)
{
    QStringList words;
    QString current;
    bool started = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const auto c = text[i];
        if (c == u'\'') {
            started = true;
            const auto end = text.indexOf(u'\'', i + 1);
            current += text.mid(i + 1, (end < 0 ? text.size() : end) - i - 1);
            i = end < 0 ? text.size() : end;
        } else if (c == u'"') {
            started = true;
            for (++i; i < text.size() && text[i] != u'"'; ++i) {
                if (text[i] == u'\\' && i + 1 < text.size())
                    ++i;
                current += text[i];
            }
        } else if (c == u'\\' && i + 1 < text.size()) {
            started = true;
            current += text[++i];
        } else if (c.isSpace()) {
            if (started)
                words.append(current);
            current.clear();
            started = false;
        } else {
            started = true;
            current += c;
        }
    }
    if (started)
        words.append(current);
    return words;
}

QString resolve(const QString& program, const QProcessEnvironment& environment)
{
    if (QFileInfo(program).isAbsolute())
        return QFileInfo(program).isFile() ? program : QString();
    return QStandardPaths::findExecutable(program, environment.value(u"PATH"_s).split(QDir::listSeparator(), Qt::SkipEmptyParts));
}

qint64 newest(const QStringList& paths)
{
    qint64 result = 0;
    for (const auto& path : paths) {
        const QFileInfo info(path);
        if (!info.exists())
            return -1;
        result = std::max(result, info.lastModified().toMSecsSinceEpoch());
    }
    return result;
}

QByteArray readAll(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeText(const QString& path, const QByteArray& data)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

qint64 descendant(qint64 root, const QByteArray& name)
{
#ifdef Q_OS_LINUX
    QList<qint64> queue{root};
    for (int visited = 0; !queue.isEmpty() && visited < 4096; ++visited) {
        const auto pid = queue.takeFirst();
        if (readAll(u"/proc/%1/comm"_s.arg(pid)).trimmed() == name)
            return pid;
        for (const auto& task : QDir(u"/proc/%1/task"_s.arg(pid)).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            for (const auto& child : readAll(u"/proc/%1/task/%2/children"_s.arg(pid).arg(task)).split(' ')) {
                bool valid = false;
                const auto value = child.trimmed().toLongLong(&valid);
                if (valid && value > 0)
                    queue.append(value);
            }
        }
    }
#else
    Q_UNUSED(root);
    Q_UNUSED(name);
#endif
    return 0;
}

QString linkedSource(const QString& folder)
{
    QString parent;
    const auto entries = QDir(folder).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System | QDir::Hidden);
    for (const auto& entry : entries) {
        if (!entry.isSymLink())
            continue;
        const auto target = QFileInfo(entry.symLinkTarget()).absolutePath();
        if (!parent.isEmpty() && target != parent)
            return folder;
        parent = target;
    }
    if (parent.isEmpty() || !QFileInfo(parent).isDir())
        return folder;
    for (const auto& entry : entries)
        if (!QFileInfo::exists(join(parent, entry.fileName())))
            return folder;
    return parent;
}

QString duration(qint64 ms)
{
    const auto seconds = ms / 1000;
    if (seconds >= 3600)
        return u"%1 h %2 min"_s.arg(seconds / 3600).arg(seconds % 3600 / 60, 2, 10, QChar(u'0'));
    if (seconds >= 60)
        return u"%1 min %2 s"_s.arg(seconds / 60).arg(seconds % 60, 2, 10, QChar(u'0'));
    return u"%1 s"_s.arg(seconds);
}

} // namespace

QString stateName(StepState state)
{
    switch (state) {
    case StepState::Pending: return u"pending"_s;
    case StepState::Running: return u"running"_s;
    case StepState::Done: return u"done"_s;
    case StepState::Failed: return u"failed"_s;
    case StepState::Skipped: return u"skipped"_s;
    }
    return u"pending"_s;
}

QString checkoutOfBuild(const QString& build)
{
    const auto cache = QString::fromUtf8(readAll(join(build, u"CMakeCache.txt"_s)));
    static const QRegularExpression home(uR"(^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$)"_s, QRegularExpression::MultilineOption);
    const auto match = home.match(cache);
    return match.hasMatch() ? QDir::cleanPath(match.captured(1).trimmed()) : QString();
}

QString findGameExecutable(const QString& folder)
{
    if (folder.isEmpty() || !QFileInfo(folder).isDir())
        return {};
#ifdef Q_OS_WIN
    const auto preferred = join(folder, u"eboot.exe"_s);
#else
    const auto preferred = join(folder, u"eboot.elf"_s);
#endif
    if (QFileInfo(preferred).isFile())
        return preferred;
    QString best;
    qint64 size = -1;
    for (const auto& entry : QDir(folder).entryInfoList(QDir::Files | QDir::Executable)) {
        const auto suffix = entry.suffix().toLower();
        if (suffix == u"so"_s || suffix == u"prx"_s || suffix == u"sh"_s || suffix == u"py"_s || suffix == u"dll"_s)
            continue;
#ifndef Q_OS_WIN
        QFile file(entry.filePath());
        if (!file.open(QIODevice::ReadOnly) || file.read(4) != QByteArray("\x7f" "ELF", 4))
            continue;
#else
        if (suffix != u"exe"_s)
            continue;
#endif
        if (entry.size() > size) {
            best = entry.filePath();
            size = entry.size();
        }
    }
    return best;
}

PrecookSetup precookSetup(const Game& game, const Runtime& runtime)
{
    PrecookSetup setup;
    setup.build = runtime.buildFolder();
    setup.checkout = runtime.checkout.isEmpty() ? checkoutOfBuild(setup.build) : runtime.checkout;
    setup.game = game.directory;
    setup.store = game.precookStore.isEmpty() ? join(game.directory, u"precook-store"_s) : game.precookStore;
    setup.executable = game.binary();
    const auto local = join(game.directory, u"app0"_s);
    setup.assets = !game.app0.isEmpty() && QFileInfo(game.app0).isDir() ? game.app0 : linkedSource(local);
    setup.bundle = game.effectBundle;
    setup.title = game.titleId;
    setup.version = game.version;
    if (setup.title.isEmpty()) {
        const auto metadata = readMetadata(setup.assets);
        setup.title = metadata.titleId;
        setup.version = metadata.version;
    }
    setup.environment = gameEnvironment(game, runtime);
    return setup;
}

QString precookProblem(const PrecookSetup& setup)
{
#ifndef Q_OS_LINUX
    return u"The precook steps run on Linux. On Windows, run tools/precache/precook_gui.py from the AnyKyty checkout."_s;
#else
    if (setup.build.isEmpty() || !QFileInfo(join(setup.build, u"CMakeCache.txt"_s)).isFile())
        return u"Choose your AnyKyty build folder (the one with CMakeCache.txt) in Runtime setup."_s;
    if (setup.checkout.isEmpty() || !QFileInfo(join(scripts(setup), u"cache_store.py"_s)).isFile())
        return u"%1 has no tools/precache/cache_store.py. Update the AnyKyty checkout to a version with docs/user/PRECOOK.md, build it, then try again."_s
            .arg(QDir::toNativeSeparators(setup.checkout.isEmpty() ? setup.build : setup.checkout));
    if (resolve(setup.python, setup.environment).isEmpty())
        return u"Python 3.11 or newer is needed and %1 was not found. Install it (for example sudo apt install python3)."_s.arg(setup.python);
    if (resolve(u"bash"_s, setup.environment).isEmpty())
        return u"bash was not found. Install it, then try again."_s;
    if (setup.game.isEmpty() || !QFileInfo(setup.game).isDir())
        return u"The game folder is missing. Choose it in Edit game."_s;
    if (!QFileInfo(setup.executable).isFile())
        return u"The converted executable was not found. Choose it in Edit game."_s;
    if (!QFileInfo(setup.assets).isDir())
        return u"The title's data folder %1 was not found. Choose the App0 folder in Edit game."_s.arg(QDir::toNativeSeparators(setup.assets));
    if (setup.title.isEmpty())
        return u"The title ID is unknown. Enter TITLE_ID from sce_sys/param.sfo in Edit game."_s;
    static const QRegularExpression valid(uR"(\A[A-Za-z0-9][A-Za-z0-9._-]*\z)"_s);
    if (!valid.match(precook::stem(setup)).hasMatch())
        return u"The title ID and version give an unusable name. Check them in Edit game."_s;
    return {};
#endif
}

namespace precook {

QList<Step> steps()
{
    const std::array<std::pair<const char16_t*, const char16_t*>, 9> rows{{
        {u"tool", u"Build the precook tool and read the stamp"},
        {u"stem", u"Name the title"},
        {u"collect", u"Collect what to precook"},
        {u"store", u"Fill the store"},
        {u"precook", u"Precook on the GPU"},
        {u"recover", u"Recover after a driver crash"},
        {u"keep", u"Keep the result under the stamp"},
        {u"start", u"Start the title with it"},
        {u"check", u"Check that nothing compiles in game"},
    }};
    QList<Step> result;
    for (const auto& [id, title] : rows) {
        Step step;
        step.id = QString::fromUtf16(id);
        step.title = QString::fromUtf16(title);
        result.append(step);
    }
    return result;
}

QString stem(const PrecookSetup& setup)
{
    return setup.version.isEmpty() ? setup.title : setup.title + u'_' + setup.version;
}

QString toolDirectory(const PrecookSetup& setup)
{
    return join(setup.store, u"precache-tool"_s);
}

QString tool(const PrecookSetup& setup)
{
    return join(toolDirectory(setup), u"kyty_precache"_s);
}

QString inventory(const PrecookSetup& setup)
{
    return join(setup.store, u"inventory"_s);
}

QString work(const PrecookSetup& setup, const QString& stamp)
{
    return join(setup.store, u"work-"_s + stamp);
}

QString gameCache(const PrecookSetup& setup)
{
    return join(setup.game, u"_PipelineCache"_s);
}

QString stateFile(const PrecookSetup& setup)
{
    return join(setup.store, u"launcher-steps.json"_s);
}

QString readStamp(const QString& build)
{
    static const QRegularExpression pattern(uR"(KYTY_SHADER_STORE_STAMP\s+(0x[0-9a-fA-F]+))"_s);
    const auto match = pattern.match(QString::fromUtf8(readAll(join(build, u"core/kyty/generated/kytyShaderStoreStamp.h"_s))));
    if (!match.hasMatch())
        return {};
    bool valid = false;
    const auto value = match.captured(1).mid(2).toULongLong(&valid, 16);
    return valid ? u"0x%1"_s.arg(value, 16, 16, QChar(u'0')) : QString();
}

bool toolCurrent(const PrecookSetup& setup)
{
    const auto header = readAll(join(setup.build, u"core/kyty/generated/kytyShaderStoreStamp.h"_s));
    if (header.isEmpty() || readAll(join(toolDirectory(setup), u"kytyShaderStoreStamp.h"_s)) != header)
        return false;
    const QFileInfo binary(tool(setup));
    if (!binary.isFile())
        return false;
    const auto inputs = newest({
        join(setup.build, u"core/kyty/libkyty_gpu.a"_s), join(setup.build, u"core/libs/libs/unpatched/libc.prx"_s),
        join(setup.build, u"core/libs/libs/unpatched/libkernel.prx"_s), join(scripts(setup), u"build-precache"_s),
        join(scripts(setup), u"Precache.cpp"_s), join(scripts(setup), u"ComputeRecipe.cpp"_s),
        join(scripts(setup), u"ComputePrepare.cpp"_s),
    });
    return inputs >= 0 && binary.lastModified().toMSecsSinceEpoch() >= inputs;
}

qint64 memoryCeilingGiB()
{
    qint64 total = 0;
    for (const auto& row : readAll(u"/proc/meminfo"_s).split('\n')) {
        if (row.startsWith("MemTotal:"))
            total = row.simplified().split(' ').value(1).toLongLong() / (1024 * 1024);
    }
    return std::clamp<qint64>(total - 8, 16, 32);
}

Command buildTool(const PrecookSetup& setup)
{
    return {u"nice"_s, {u"-n"_s, u"10"_s, u"bash"_s, join(scripts(setup), u"build-precache"_s), setup.build, toolDirectory(setup)},
            setup.checkout, setup.environment};
}

Command stampCommand(const PrecookSetup& setup)
{
    return {setup.python, {join(scripts(setup), u"cache_store.py"_s), u"stamp"_s, setup.build}, setup.checkout, setup.environment};
}

Command inventoryCommand(const PrecookSetup& setup)
{
    QStringList arguments{u"-n"_s, u"10"_s, setup.python, join(scripts(setup), u"precache"_s), u"--binary"_s, tool(setup),
                          u"inventory"_s, setup.assets, inventory(setup), u"--auto-bindings"_s, setup.executable,
                          u"--program-recipes"_s};
    if (!setup.bundle.isEmpty())
        arguments.append({u"--graphics-bundle"_s, setup.bundle});
    return {u"nice"_s, arguments, setup.store, setup.environment};
}

Command computeCommand(const PrecookSetup& setup)
{
    return {u"nice"_s, {u"-n"_s, u"10"_s, setup.python, join(scripts(setup), u"precache"_s), u"--binary"_s, tool(setup),
                        u"prepare"_s, join(inventory(setup), u"shaders.code"_s), join(inventory(setup), u"compute-recipes.txt"_s)},
            setup.store, setup.environment};
}

Command graphicsCommand(const PrecookSetup& setup, const QString& output)
{
    return {u"nice"_s, {u"-n"_s, u"10"_s, setup.python, join(scripts(setup), u"precache"_s), u"--binary"_s, tool(setup),
                        u"prepare-graphics"_s, join(inventory(setup), u"shaders.code"_s), output,
                        u"--effects"_s, join(inventory(setup), u"graphics-code.kpm"_s),
                        u"--effects"_s, join(inventory(setup), u"graphics-effects.kpm"_s)},
            setup.store, setup.environment};
}

Command storeCommand(const PrecookSetup& setup, const QStringList& arguments)
{
    QStringList words{join(scripts(setup), u"cache_store.py"_s), u"--root"_s, setup.store, u"--stem"_s, stem(setup)};
    words.append(arguments);
    return {setup.python, words, setup.store, setup.environment};
}

Command precookCommand(const PrecookSetup& setup, const QString& stamp, const QString& signature,
                       const QProcessEnvironment& environment)
{
    QStringList words{tool(setup), work(setup, stamp), setup.title, setup.version, QString::number(setup.seconds),
                      u"--compute-binaries"_s, u"--binary-index"_s};
    if (!signature.isEmpty())
        words.append({u"--expected-device"_s, signature});
    if (!resolve(u"gdb"_s, environment).isEmpty())
        words = QStringList{u"gdb"_s, u"-q"_s, u"-nx"_s, u"-batch"_s, u"-x"_s, join(scripts(setup), u"crash_gdb.py"_s), u"--args"_s} + words;
    words = QStringList{u"nice"_s, u"-n"_s, u"10"_s} + words;
    if (!resolve(u"systemd-run"_s, environment).isEmpty()) {
        const auto ceiling = u"MemoryMax=%1G"_s.arg(memoryCeilingGiB());
        words = QStringList{u"systemd-run"_s, u"--user"_s, u"--scope"_s, u"--quiet"_s, u"-p"_s, ceiling,
                            u"-p"_s, u"MemorySwapMax=0"_s, u"--"_s} + words;
    }
    const auto program = words.takeFirst();
    return {program, words, work(setup, stamp), environment};
}

Command auditCommand(const PrecookSetup& setup, const QString& log)
{
    return {setup.python, {join(setup.checkout, u"tools/kyty_precook_audit.py"_s), log, u"--require-zero"_s},
            setup.checkout, setup.environment};
}

QProcessEnvironment driverEnvironment(const QProcessEnvironment& base, const QString& script, bool keepDisplay)
{
    auto environment = base;
    for (const auto& row : script.split(u'\n', Qt::SkipEmptyParts)) {
        auto words = shellWords(row);
        if (words.isEmpty())
            continue;
        const auto verb = words.takeFirst();
        if (verb == u"unset"_s) {
            for (const auto& name : words)
                if (!keepDisplay || (name != u"DISPLAY"_s && name != u"XAUTHORITY"_s))
                    environment.remove(name);
        } else if (verb == u"export"_s) {
            for (const auto& pair : words) {
                const auto equals = pair.indexOf(u'=');
                if (equals > 0)
                    environment.insert(pair.left(equals), pair.mid(equals + 1));
            }
        }
    }
    environment.insert(u"KYTY_RT_STATS"_s, u"0"_s);
    return environment;
}

QString crashedShader(const QString& output)
{
    static const QRegularExpression crash(uR"(\[precook-crash\] signal=\S+ kind=\w+ hash=([0-9a-f]{16}))"_s);
    QString found;
    for (auto it = crash.globalMatch(output); it.hasNext();)
        found = it.next().captured(1);
    return found;
}

} // namespace precook

Precook::Precook(PrecookSetup setup, QObject* parent)
    : QObject(parent), setup_(std::move(setup)), steps_(precook::steps())
{
    load();
}

Precook::~Precook()
{
    if (process_) {
        process_->disconnect(this);
        process_->kill();
        process_->waitForFinished(3000);
    }
}

bool Precook::running() const { return active_; }
bool Precook::stopping() const { return active_ && stopping_; }
const QList<Step>& Precook::steps() const { return steps_; }
const PrecookSetup& Precook::setup() const { return setup_; }
QString Precook::stamp() const { return stamp_; }
QString Precook::stem() const { return precook::stem(setup_); }
int Precook::current() const { return current_; }

qint64 Precook::totalMs() const
{
    qint64 total = 0;
    for (const auto& step : steps_)
        total += step.elapsedMs;
    return total;
}

bool Precook::auditPending() const
{
    return state_.value(u"audit_pending"_s).toBool();
}

QString Precook::playStamp() const
{
    return state_.value(u"start"_s).toObject().value(u"stamp"_s).toString();
}

void Precook::load()
{
    state_ = QJsonDocument::fromJson(readAll(precook::stateFile(setup_))).object();
    stamp_ = state_.value(u"stamp"_s).toString();
    const auto saved = state_.value(u"steps"_s).toObject();
    for (auto& step : steps_) {
        const auto row = saved.value(step.id).toObject();
        const auto name = row.value(u"state"_s).toString();
        step.state = name == u"done"_s ? StepState::Done : name == u"failed"_s ? StepState::Failed
                   : name == u"skipped"_s ? StepState::Skipped : StepState::Pending;
        step.detail = name == u"running"_s ? u"Interrupted: Prepare shaders resumes here."_s : row.value(u"detail"_s).toString();
        step.elapsedMs = row.value(u"elapsed_ms"_s).toInteger();
    }
    const auto resume = state_.value(u"resume_progress"_s).toObject();
    resumeStamp_ = resume.value(u"stamp"_s).toString();
    resume_ = {resume.value(u"done"_s).toInteger(), resume.value(u"total"_s).toInteger(), u"modules and pipelines"_s, -1};
}

void Precook::save()
{
    QJsonObject rows;
    for (const auto& step : steps_)
        rows.insert(step.id, QJsonObject{{u"state"_s, stateName(step.state)}, {u"detail"_s, step.detail},
                                         {u"elapsed_ms"_s, step.elapsedMs}});
    state_.insert(u"steps"_s, rows);
    state_.insert(u"stamp"_s, stamp_);
    state_.insert(u"stem"_s, stem());
    if (QDir().mkpath(setup_.store))
        writeText(precook::stateFile(setup_), QJsonDocument(state_).toJson());
    writeRun();
}

void Precook::refreshTimes() const
{
    const auto now = QDateTime::currentMSecsSinceEpoch();
    for (auto& step : steps_) {
        if (step.state == step.seen)
            continue;
        if (step.state == StepState::Running) {
            step.startedAt = now;
            step.finishedAt = 0;
        } else if (step.seen == StepState::Running) {
            step.finishedAt = now;
        }
        step.seen = step.state;
    }
}

RunStatus Precook::status() const
{
    refreshTimes();
    RunStatus run;
    run.stem = stem();
    run.stamp = stamp_;
    run.store = setup_.store;
    run.game = setup_.game;
    run.title = setup_.title;
    run.version = setup_.version;
    run.runner = setup_.runner;
    run.pid = QCoreApplication::applicationPid();
    run.startedAt = startedAt_;
    run.updatedAt = QDateTime::currentMSecsSinceEpoch();
    run.cpuOnly = setup_.cpuOnly;
    run.current = active_ ? current_ : -1;
    for (int i = 0; i < steps_.size(); ++i) {
        const auto& step = steps_[i];
        RunStep row;
        row.id = step.id;
        row.title = step.title;
        row.state = stateName(step.state);
        row.detail = step.detail;
        row.startedAt = step.startedAt;
        row.finishedAt = step.finishedAt;
        row.elapsedMs = step.elapsedMs;
        const auto log = logPath(run.stem, i, step.id);
        row.logFile = QFileInfo::exists(log) ? log : QString();
        run.steps.append(row);
    }
    run.progress = progress_;
    if (resume_.valid() && resumeStamp_ == stamp_ && steps_[4].state != StepState::Done && steps_[4].state != StepState::Skipped)
        run.resume = resume_;
    if (!active_ && !outcome_.isEmpty()) {
        run.result = outcome_;
        run.message = outcomeMessage_;
        run.finishedAt = run.updatedAt;
    }
    return run;
}

void Precook::writeRun() const
{
    if (!startedAt_ || stem().isEmpty())
        return;
    writeStatus(status());
}

void Precook::restartLog(int index)
{
    logFile_.close();
    logIndex_ = -1;
    if (index < 0 || index >= steps_.size() || stem().isEmpty() || !QDir().mkpath(logFolder(stem())))
        return;
    logFile_.setFileName(logPath(stem(), index, steps_[index].id));
    if (logFile_.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Unbuffered))
        logIndex_ = index;
}

void Precook::writeLog(int index, const QString& text)
{
    if (index < 0 || index >= steps_.size() || stem().isEmpty())
        return;
    if (logIndex_ != index || !logFile_.isOpen()) {
        logFile_.close();
        if (!QDir().mkpath(logFolder(stem())))
            return;
        logFile_.setFileName(logPath(stem(), index, steps_[index].id));
        if (!logFile_.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Unbuffered))
            return;
        logIndex_ = index;
    }
    logFile_.write(text.toUtf8() + '\n');
}

bool Precook::takeProgress(const QString& row)
{
    static const QString prefix = u"precook-progress "_s;
    if (!row.startsWith(prefix))
        return false;
    const auto value = QJsonDocument::fromJson(row.mid(prefix.size()).toUtf8()).object();
    if (value.isEmpty())
        return true;
    qint64 done = 0;
    qint64 total = 0;
    for (const auto* key : {"compute", "graphics", "pipelines"}) {
        const auto pair = value.value(QLatin1String(key)).toArray();
        done += pair.at(0).toInteger();
        total += pair.at(1).toInteger();
    }
    const auto second = value.value(u"seconds"_s).toInteger();
    const auto pending = std::max<qint64>(0, value.value(u"queued"_s).toInteger()) + std::max<qint64>(0, value.value(u"running"_s).toInteger());
    const auto remaining = std::max<qint64>(0, total - done) + pending;
    known_ = std::max(known_, std::max(total, done) + pending);
    total = known_;
    done = known_ - remaining;
    samples_.append({second, done});
    while (samples_.size() > 1 && samples_[1].first <= second - 1800)
        samples_.removeFirst();
    qint64 eta = -1;
    const auto previous = [&] {
        for (auto it = samples_.crbegin(); it != samples_.crend(); ++it)
            if (it->first <= second - 60)
                return *it;
        return samples_.front();
    }();
    const auto span = second - previous.first;
    if (span > 0 && done > previous.second && total > done && !value.value(u"scanning"_s).toInt() && !value.value(u"scanning"_s).toBool())
        eta = (total - done) * span / (done - previous.second);
    progress_ = {done, total, u"modules and pipelines"_s, eta};
    return true;
}

void Precook::keepProgress(int index)
{
    if (index != 4 || !progress_.valid())
        return;
    resume_ = {progress_.done, progress_.total, progress_.unit, -1};
    resumeStamp_ = stamp_;
    state_.insert(u"resume_progress"_s, QJsonObject{{u"stamp"_s, stamp_}, {u"done"_s, resume_.done}, {u"total"_s, resume_.total}});
}

void Precook::reset(bool session)
{
    session_ = session;
    stopping_ = false;
    crashes_ = 0;
    collected_ = false;
    recoverDetail_.clear();
    for (int i = session ? 7 : 0; i < steps_.size(); ++i) {
        steps_[i].state = StepState::Pending;
        steps_[i].detail.clear();
        steps_[i].elapsedMs = 0;
        steps_[i].startedAt = 0;
        steps_[i].finishedAt = 0;
        steps_[i].seen = StepState::Pending;
        steps_[i].log.clear();
    }
}

void Precook::start()
{
    if (active_)
        throw std::runtime_error("The shader preparation is already running.");
    claim();
    reset(false);
    active_ = true;
    totalClock_.start();
    auto* timer = new QTimer(this);
    timer->setObjectName(u"precookClock"_s);
    connect(timer, &QTimer::timeout, this, [this] { tick(); });
    timer->start(1000);
    QTimer::singleShot(0, this, [this] {
        if (const auto problem = precookProblem(setup_); !problem.isEmpty()) {
            current_ = 0;
            stepClock_.start();
            fail(0, problem);
            return;
        }
        if (!QDir().mkpath(setup_.store)) {
            current_ = 0;
            stepClock_.start();
            fail(0, u"Cannot create the precook store %1. Choose another folder in Edit game."_s.arg(QDir::toNativeSeparators(setup_.store)));
            return;
        }
        enter(0);
    });
}

void Precook::checkSession(const QString& log, bool failed)
{
    if (active_)
        throw std::runtime_error("The shader preparation is already running.");
    if (playStamp().isEmpty())
        return;
    claim();
    reset(true);
    sessionLog_ = log;
    sessionFailed_ = failed;
    active_ = true;
    auto* timer = new QTimer(this);
    timer->setObjectName(u"precookClock"_s);
    connect(timer, &QTimer::timeout, this, [this] { tick(); });
    timer->start(1000);
    QTimer::singleShot(0, this, [this] { enter(7); });
}

void Precook::claim()
{
    QString message;
    if (!stem().isEmpty() && !lock_.acquire(stem(), &message))
        throw RunRefused(message.toStdString());
    startedAt_ = QDateTime::currentMSecsSinceEpoch();
    outcome_.clear();
    outcomeMessage_.clear();
    progress_ = {};
    samples_.clear();
    known_ = 0;
}

void Precook::tick()
{
    if (current_ >= 0 && steps_[current_].state == StepState::Running)
        steps_[current_].elapsedMs = stepBase_ + stepClock_.elapsed();
    if (current_ == 4 && progress_.valid()) {
        resume_ = {progress_.done, progress_.total, progress_.unit, -1};
        resumeStamp_ = stamp_;
    }
    writeRun();
    if (changed)
        changed();
}

void Precook::stop()
{
    if (!active_ || stopping_)
        return;
    stopping_ = true;
    if (process_) {
#ifdef Q_OS_UNIX
        const auto root = process_->processId();
        const auto cooker = current_ == 4 ? descendant(root, "kyty_precache") : 0;
        if (cooker > 0) {
            ::kill(pid_t(cooker), SIGTERM);
            publish(current_, u"Sent one SIGTERM to kyty_precache (pid %1). It finishes the running compilations, saves and exits. Prepare shaders resumes later."_s.arg(cooker));
        } else if (root > 0) {
            ::kill(-pid_t(root), SIGTERM);
            publish(current_, u"Stopping the running command."_s);
        }
#else
        process_->kill();
#endif
    }
    if (changed)
        changed();
}

void Precook::publish(int index, const QString& text)
{
    const auto bounded = text.right(8192);
    if (index >= 0 && index < steps_.size()) {
        auto& log = steps_[index].log;
        log.append(bounded);
        if (log.size() > 4000)
            log.removeFirst();
    }
    writeLog(index, bounded);
    if (line)
        line(index, bounded);
}

void Precook::enter(int index)
{
    if (stopping_) {
        pause(index, u"Stopped: Prepare shaders resumes here."_s);
        return;
    }
    current_ = index;
    auto& step = steps_[index];
    step.state = StepState::Running;
    step.detail.clear();
    stepBase_ = step.elapsedMs;
    stepClock_.start();
    progress_ = {};
    samples_.clear();
    known_ = 0;
    restartLog(index);
    publish(index, u"== Step %1/9: %2"_s.arg(index + 1).arg(step.title));
    save();
    if (changed)
        changed();
    switch (index) {
    case 0: stepTool(); break;
    case 1: stepStem(); break;
    case 2: stepCollect(); break;
    case 3: stepStore(); break;
    case 4: stepPrecook(); break;
    case 5: stepRecover({}); break;
    case 6: stepKeep(); break;
    case 7: session_ ? sessionMerge() : stepStart(); break;
    default: stepCheck(); break;
    }
}

void Precook::complete(int index, StepState state, const QString& detail)
{
    auto& step = steps_[index];
    step.elapsedMs = stepBase_ + stepClock_.elapsed();
    step.state = state;
    step.detail = detail;
    if (index == 4) {
        resume_ = {};
        resumeStamp_.clear();
        state_.remove(u"resume_progress"_s);
    }
    publish(index, u"== %1 (%2): %3"_s.arg(stateName(state), duration(step.elapsedMs), detail));
    save();
    if (changed)
        changed();
    if (stopping_ && index < precook::lastStep) {
        finish(false);
        return;
    }
    if (index == precook::lastStep || (setup_.cpuOnly && !session_ && index == precook::lastCpuStep)) {
        if (setup_.cpuOnly && !session_)
            for (int i = index + 1; i < steps_.size(); ++i)
                steps_[i].detail = u"Not run: CPU steps only."_s;
        finish(true);
        return;
    }
    enter(index + 1);
}

void Precook::fail(int index, const QString& message)
{
    keepProgress(index);
    auto& step = steps_[index];
    step.elapsedMs = stepBase_ + stepClock_.elapsed();
    step.state = StepState::Failed;
    step.detail = message;
    outcome_ = u"failed"_s;
    outcomeMessage_ = message;
    publish(index, u"== failed: "_s + message);
    finish(false);
}

void Precook::pause(int index, const QString& message)
{
    keepProgress(index);
    auto& step = steps_[index];
    if (step.state == StepState::Running)
        step.elapsedMs = stepBase_ + stepClock_.elapsed();
    step.state = StepState::Pending;
    step.detail = message;
    outcome_ = u"stopped"_s;
    outcomeMessage_ = message;
    publish(index, u"== "_s + message);
    finish(false);
}

void Precook::finish(bool ok)
{
    active_ = false;
    current_ = -1;
    progress_ = {};
    if (outcome_.isEmpty()) {
        outcome_ = ok ? u"finished"_s : u"stopped"_s;
        if (ok && outcomeMessage_.isEmpty())
            outcomeMessage_ = setup_.cpuOnly ? u"Steps 1 to 4 done."_s : u"All steps done."_s;
    }
    if (auto* timer = findChild<QTimer*>(u"precookClock"_s)) {
        timer->stop();
        timer->deleteLater();
    }
    save();
    lock_.release();
    if (changed)
        changed();
    if (finished)
        finished(ok);
}

void Precook::run(const Command& command, Handler handler, const QString& tee)
{
    const auto program = resolve(command.program, command.environment);
    const auto index = current_;
    if (program.isEmpty()) {
        fail(index, u"%1 was not found. Install it or add its folder to the tool paths in Runtime setup."_s.arg(command.program));
        return;
    }
    if (!command.directory.isEmpty() && !QDir().mkpath(command.directory)) {
        fail(index, u"Cannot create %1."_s.arg(QDir::toNativeSeparators(command.directory)));
        return;
    }
    publish(index, u"$ "_s + display(command.program, command.arguments));
    auto* process = new QProcess(this);
    process_ = process;
    process->setProgram(program);
    process->setArguments(command.arguments);
    process->setWorkingDirectory(command.directory);
    process->setProcessEnvironment(command.environment);
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->setStandardInputFile(QProcess::nullDevice());
#ifdef Q_OS_UNIX
    process->setChildProcessModifier([] { ::setpgid(0, 0); });
#endif
    if (!tee.isEmpty()) {
        tee_.setFileName(tee);
        if (!tee_.open(QIODevice::WriteOnly | QIODevice::Truncate))
            publish(index, u"Cannot write %1: %2"_s.arg(tee, tee_.errorString()));
    }
    output_.clear();
    buffer_.clear();
    handler_ = std::move(handler);
    const auto done = [this, process](int code, bool crashed) {
        if (process_ != process)
            return;
        drain(true);
        if (tee_.isOpen())
            tee_.close();
        process_ = nullptr;
        process->deleteLater();
        auto callback = std::exchange(handler_, {});
        if (callback)
            callback(code, crashed, output_);
    };
    connect(process, &QProcess::readyReadStandardOutput, this, [this] { drain(false); });
    connect(process, &QProcess::finished, this, [done](int code, QProcess::ExitStatus status) {
        done(code, status == QProcess::CrashExit);
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            output_ += process->errorString();
            done(-1, true);
        }
    });
    process->start();
}

void Precook::drain(bool final)
{
    if (!process_)
        return;
    const auto incoming = process_->readAllStandardOutput();
    if (tee_.isOpen())
        tee_.write(incoming);
    buffer_.append(incoming);
    qsizetype start = 0;
    for (auto end = buffer_.indexOf('\n'); end >= 0; end = buffer_.indexOf('\n', start)) {
        auto entry = QString::fromUtf8(buffer_.sliced(start, end - start));
        if (entry.endsWith(u'\r'))
            entry.chop(1);
        output_ += entry + u'\n';
        if (!takeProgress(entry))
            publish(current_, entry);
        start = end + 1;
    }
    buffer_.remove(0, start);
    if ((final || buffer_.size() > 65536) && !buffer_.isEmpty()) {
        const auto entry = QString::fromUtf8(buffer_);
        output_ += entry + u'\n';
        publish(current_, entry);
        buffer_.clear();
    }
    if (output_.size() > 8 * 1024 * 1024)
        output_.remove(0, output_.size() - 4 * 1024 * 1024);
}

void Precook::stepTool()
{
    if (precook::toolCurrent(setup_)) {
        stamp_ = precook::readStamp(setup_.build);
        if (stamp_.isEmpty()) {
            fail(0, u"The build has no shader store stamp. Build AnyKyty again, then Prepare shaders."_s);
            return;
        }
        publish(0, u"The precook tool in %1 matches this build."_s.arg(QDir::toNativeSeparators(precook::toolDirectory(setup_))));
        complete(0, StepState::Skipped, u"Tool up to date · stamp %1"_s.arg(stamp_));
        return;
    }
    run(precook::buildTool(setup_), [this](int code, bool, const QString&) {
        if (stopping_) {
            pause(0, u"Stopped: Prepare shaders resumes here."_s);
            return;
        }
        if (code != 0) {
            fail(0, u"The precook tool did not build (exit %1). %2 must be a finished AnyKyty build of %3: build it, then Prepare shaders again."_s
                        .arg(code).arg(QDir::toNativeSeparators(setup_.build), QDir::toNativeSeparators(setup_.checkout)));
            return;
        }
        run(precook::stampCommand(setup_), [this](int code, bool, const QString& output) {
            static const QRegularExpression value(uR"(\A0x[0-9a-f]{16}\z)"_s);
            const auto read = lastLine(output, value);
            if (code != 0 || read.isEmpty()) {
                fail(0, u"The stamp could not be read from the build (exit %1). Build AnyKyty again."_s.arg(code));
                return;
            }
            stamp_ = read;
            complete(0, StepState::Done, u"Tool built · stamp %1"_s.arg(stamp_));
        });
    });
}

void Precook::stepStem()
{
    const auto name = stem();
    publish(1, u"Title %1, version %2: the store, manifests and code are named %3."_s
                   .arg(setup_.title, setup_.version.isEmpty() ? u"(none)"_s : setup_.version, name));
    const auto cache = precook::gameCache(setup_);
    if (QFileInfo(cache).isDir()) {
        QStringList found;
        for (const auto& file : QDir(cache).entryList({u"*.code"_s}, QDir::Files))
            found.append(file.chopped(5));
        if (!found.isEmpty() && !found.contains(name))
            publish(1, u"Note: %1 holds %2, not %3. Check the title ID and version in Edit game."_s
                           .arg(QDir::toNativeSeparators(cache), found.join(u", "_s), name));
    }
    complete(1, StepState::Done, name);
}

void Precook::stepCollect()
{
    const auto folder = precook::inventory(setup_);
    const auto marker = join(folder, u".launcher-complete"_s);
    const auto fingerprint = QStringList{setup_.assets, setup_.executable, fileStamp(setup_.executable), setup_.bundle}.join(u'\n').toUtf8();
    if (QFileInfo(join(folder, u"compute-recipes.txt"_s)).isFile() && readAll(marker) == fingerprint) {
        publish(2, u"3a. The title was already scanned: %1"_s.arg(QDir::toNativeSeparators(folder)));
        collectCompute();
        return;
    }
    if (QFileInfo::exists(folder)) {
        publish(2, u"Removing the unfinished scan in %1."_s.arg(QDir::toNativeSeparators(folder)));
        QDir(folder).removeRecursively();
    }
    if (const auto local = join(setup_.game, u"app0"_s); QDir(setup_.assets) != QDir(local) && QFileInfo(local).isDir())
        publish(2, u"%1 links into %2: the scan reads %2, because it skips links."_s
                       .arg(QDir::toNativeSeparators(local), QDir::toNativeSeparators(setup_.assets)));
    publish(2, setup_.bundle.isEmpty() ? u"3a. Scanning the title. No effect bundle: graphics stages will be built in game when first drawn."_s
                                       : u"3a. Scanning the title with the effect bundle %1."_s.arg(QDir::toNativeSeparators(setup_.bundle)));
    run(precook::inventoryCommand(setup_), [this, marker, fingerprint](int code, bool, const QString&) {
        if (stopping_) {
            pause(2, u"Stopped: Prepare shaders scans again from the start."_s);
            return;
        }
        if (code != 0) {
            fail(2, u"The scan of the title failed (exit %1). Read the log of this step: check the data folder, the executable and the effect bundle in Edit game."_s.arg(code));
            return;
        }
        writeText(marker, fingerprint);
        collected_ = true;
        collectCompute();
    });
}

void Precook::collectCompute()
{
    const auto saved = state_.value(u"compute"_s).toObject();
    const auto tool = fileStamp(precook::tool(setup_));
    const auto inventoryStamp = fileStamp(join(precook::inventory(setup_), u"compute-recipes.txt"_s));
    const auto previous = saved.value(u"dir"_s).toString();
    if (!collected_ && !previous.isEmpty() && saved.value(u"tool"_s).toString() == tool
        && saved.value(u"inventory"_s).toString() == inventoryStamp
        && QFileInfo(join(previous, u"_PipelineCache/shaders.compute.kpm"_s)).isFile()) {
        publish(2, u"3b. Compute shaders already translated: %1"_s.arg(QDir::toNativeSeparators(previous)));
        collectGraphics();
        return;
    }
    collected_ = true;
    if (!previous.isEmpty() && QFileInfo(previous).absolutePath() == QFileInfo(precook::tool(setup_)).absolutePath())
        QDir(previous).removeRecursively();
    publish(2, u"3b. Translating the compute shaders on the CPU."_s);
    run(precook::computeCommand(setup_), [this, tool, inventoryStamp](int code, bool, const QString& output) {
        if (stopping_) {
            pause(2, u"Stopped: Prepare shaders resumes here."_s);
            return;
        }
        static const QRegularExpression folderLine(uR"(^(/\S*/compute-[A-Za-z0-9_]+)$)"_s, QRegularExpression::MultilineOption);
        const auto match = folderLine.match(output);
        const auto folder = match.hasMatch() ? match.captured(1) : QString();
        const auto manifest = join(folder, u"_PipelineCache/shaders.compute.kpm"_s);
        if (folder.isEmpty() || !QFileInfo(manifest).isFile()) {
            fail(2, u"The compute translation failed (exit %1). Read the log of this step."_s.arg(code));
            return;
        }
        static const QRegularExpression summaryLine(uR"(^\d+ modules, recipe status)"_s);
        const auto summary = lastLine(output, summaryLine);
        if (code != 0)
            publish(2, u"prepare exited with code %1: %2 lists the modules that translated; the others are built in game."_s
                           .arg(code).arg(QDir::toNativeSeparators(manifest)));
        state_.insert(u"compute"_s, QJsonObject{{u"dir"_s, folder}, {u"tool"_s, tool}, {u"inventory"_s, inventoryStamp},
                                                {u"summary"_s, summary}, {u"exit"_s, code}});
        save();
        collectGraphics();
    });
}

void Precook::collectGraphics()
{
    const auto inv = precook::inventory(setup_);
    const auto graphicsCode = join(inv, u"graphics-code.kpm"_s);
    const auto conclude = [this](bool graphics) {
        const auto summary = state_.value(u"compute"_s).toObject().value(u"summary"_s).toString();
        auto detail = summary.isEmpty() ? u"Compute shaders translated"_s : u"Compute: "_s + summary;
        detail += graphics ? u" · graphics stages prepared"_s : u" · no effect bundle, graphics stages build in game"_s;
        complete(2, collected_ ? StepState::Done : StepState::Skipped, collected_ ? detail : u"Already collected · "_s + detail);
    };
    if (!QFileInfo(graphicsCode).isFile()) {
        state_.remove(u"graphics"_s);
        conclude(false);
        return;
    }
    const auto saved = state_.value(u"graphics"_s).toObject();
    const auto tool = fileStamp(precook::tool(setup_));
    const auto inputs = fileStamp(graphicsCode) + u'|' + fileStamp(join(inv, u"graphics-effects.kpm"_s));
    const auto previous = saved.value(u"dir"_s).toString();
    if (!collected_ && !previous.isEmpty() && saved.value(u"tool"_s).toString() == tool && saved.value(u"inputs"_s).toString() == inputs
        && QFileInfo(join(previous, u"_PipelineCache/shaders.graphics.kpm"_s)).isFile()) {
        publish(2, u"3c. Graphics stages already prepared: %1"_s.arg(QDir::toNativeSeparators(previous)));
        conclude(true);
        return;
    }
    collected_ = true;
    if (!previous.isEmpty() && QFileInfo(previous).absolutePath() == QFileInfo(precook::tool(setup_)).absolutePath())
        QDir(previous).removeRecursively();
    const auto output = join(precook::toolDirectory(setup_), u"graphics-"_s + QDateTime::currentDateTime().toString(u"yyyyMMdd-HHmmss"_s));
    publish(2, u"3c. Preparing the graphics stages on the CPU."_s);
    run(precook::graphicsCommand(setup_, output), [this, output, tool, inputs, conclude](int code, bool, const QString&) {
        if (stopping_) {
            pause(2, u"Stopped: Prepare shaders resumes here."_s);
            return;
        }
        if (code != 0 || !QFileInfo(join(output, u"_PipelineCache/shaders.graphics.kpm"_s)).isFile()) {
            fail(2, u"The graphics preparation failed (exit %1). Read the log of this step."_s.arg(code));
            return;
        }
        state_.insert(u"graphics"_s, QJsonObject{{u"dir"_s, output}, {u"tool"_s, tool}, {u"inputs"_s, inputs}});
        save();
        conclude(true);
    });
}

void Precook::stepStore()
{
    const auto inv = precook::inventory(setup_);
    const auto code = join(inv, u"shaders.code"_s);
    const auto compute = join(state_.value(u"compute"_s).toObject().value(u"dir"_s).toString(), u"_PipelineCache/shaders.compute.kpm"_s);
    const auto graphicsDir = state_.value(u"graphics"_s).toObject().value(u"dir"_s).toString();
    const auto graphics = graphicsDir.isEmpty() ? QString() : join(graphicsDir, u"_PipelineCache/shaders.graphics.kpm"_s);
    const auto played = join(precook::gameCache(setup_), stem() + u".kpm"_s);
    QList<QStringList> merges{{u"init"_s, u"--code"_s, code, u"--kpm"_s, compute}};
    QStringList fingerprint{fileStamp(code), compute, fileStamp(compute)};
    if (!graphics.isEmpty()) {
        merges.append({u"init"_s, u"--code"_s, code, u"--kpm"_s, graphics});
        fingerprint.append({graphics, fileStamp(graphics)});
    }
    if (QFileInfo(played).isFile() && !QFileInfo(played).isSymLink()) {
        merges.append({u"init"_s, u"--kpm"_s, played});
        fingerprint.append({played, fileStamp(played)});
        publish(3, u"Merging the manifest of earlier play: %1"_s.arg(QDir::toNativeSeparators(played)));
    }
    const auto key = fingerprint.join(u'|');
    const auto shared = join(setup_.store, u"shared/"_s + stem() + u".code"_s);
    if (state_.value(u"store_inputs"_s).toString() == key && QFileInfo(shared).isFile()) {
        publish(3, u"The store already holds what step 3 collected."_s);
        complete(3, StepState::Skipped, u"Already filled · "_s + state_.value(u"store_status"_s).toString());
        return;
    }
    auto pending = std::make_shared<QList<QStringList>>(merges);
    auto next = std::make_shared<std::function<void()>>();
    *next = [this, pending, next, key] {
        if (pending->isEmpty()) {
            run(precook::storeCommand(setup_, {u"status"_s}), [this, key, next](int code, bool, const QString& output) {
                static const QRegularExpression sharedLine(uR"(^shared: )"_s);
                const auto status = lastLine(output, sharedLine);
                if (stopping_ || code != 0) {
                    stopping_ ? pause(3, u"Stopped: Prepare shaders resumes here."_s)
                              : fail(3, u"cache_store.py status failed (exit %1). Read the log of this step."_s.arg(code));
                    *next = nullptr;
                    return;
                }
                state_.insert(u"store_inputs"_s, key);
                state_.insert(u"store_status"_s, status);
                *next = nullptr;
                complete(3, StepState::Done, status);
            });
            return;
        }
        const auto arguments = pending->takeFirst();
        run(precook::storeCommand(setup_, arguments), [this, next](int code, bool, const QString&) {
            if (stopping_ || code != 0) {
                stopping_ ? pause(3, u"Stopped: Prepare shaders resumes here."_s)
                          : fail(3, u"Merging into the store failed (exit %1). Read the log of this step."_s.arg(code));
                *next = nullptr;
                return;
            }
            (*next)();
        });
    };
    (*next)();
}

void Precook::stepPrecook()
{
    const auto manifest = fileStamp(join(setup_.store, u"shared/"_s + stem() + u".shared.kpm"_s));
    const auto done = state_.value(u"precook"_s).toObject();
    const auto workCache = join(precook::work(setup_, stamp_), u"_PipelineCache"_s);
    if (done.value(u"stamp"_s).toString() == stamp_ && done.value(u"manifest"_s).toString() == manifest
        && QFileInfo(workCache).isDir()) {
        publish(4, u"Everything in the shared manifest was already precooked for stamp %1."_s.arg(stamp_));
        complete(4, StepState::Skipped, u"Already precooked for stamp %1"_s.arg(stamp_));
        return;
    }
    if (QFileInfo(workCache).isDir()) {
        publish(4, u"Resuming the run in %1."_s.arg(QDir::toNativeSeparators(precook::work(setup_, stamp_))));
        precookDriver();
        return;
    }
    run(precook::storeCommand(setup_, {u"prepare"_s, workCache, u"--stamp"_s, stamp_}), [this](int code, bool, const QString&) {
        if (stopping_) {
            pause(4, u"Stopped: Prepare shaders resumes here."_s);
            return;
        }
        if (code != 0) {
            fail(4, u"The work folder could not be prepared (exit %1). Read the log of this step."_s.arg(code));
            return;
        }
        precookDriver();
    });
}

void Precook::precookDriver()
{
    run(precook::storeCommand(setup_, {u"driver-cache-env"_s, u"--app-name"_s, setup_.title}), [this](int code, bool, const QString& output) {
        if (stopping_) {
            pause(4, u"Stopped: Prepare shaders resumes here."_s);
            return;
        }
        if (code != 0) {
            fail(4, u"cache_store.py driver-cache-env failed (exit %1)."_s.arg(code));
            return;
        }
        state_.insert(u"driver_env"_s, output);
        cookEnvironment_ = precook::driverEnvironment(setup_.environment, output, false);
        const auto cache = precook::gameCache(setup_);
        if (!QFileInfo(cache).isDir()) {
            publish(4, u"No device signature: the title has not run on this PC yet, so the precook cannot check the GPU against it."_s);
            signature_.clear();
            precookRun();
            return;
        }
        run(precook::storeCommand(setup_, {u"signature"_s, cache}), [this](int code, bool, const QString& output) {
            static const QRegularExpression any(uR"(\S)"_s);
            signature_ = code == 0 ? lastLine(output, any) : QString();
            if (signature_.isEmpty())
                publish(4, u"No device signature in the game's cache: the precook does not check the GPU against it."_s);
            if (stopping_) {
                pause(4, u"Stopped: Prepare shaders resumes here."_s);
                return;
            }
            precookRun();
        });
    });
}

void Precook::precookRun()
{
    const auto folder = precook::work(setup_, stamp_);
    const auto log = join(folder, u"precache.log"_s);
    if (QFileInfo::exists(log)) {
        QFile::remove(join(folder, u"precache.previous.log"_s));
        QFile::rename(log, join(folder, u"precache.previous.log"_s));
    }
    const auto command = precook::precookCommand(setup_, stamp_, signature_, cookEnvironment_);
    if (resolve(u"gdb"_s, cookEnvironment_).isEmpty())
        publish(4, u"gdb is not installed: a driver crash stops the precook without naming the shader. Install gdb to recover automatically."_s);
    if (command.program != u"systemd-run"_s)
        publish(4, u"systemd-run was not found: the precook runs without a memory ceiling. Close other programs while it runs."_s);
    const auto manifest = fileStamp(join(setup_.store, u"shared/"_s + stem() + u".shared.kpm"_s));
    run(command, [this, manifest](int code, bool crashed, const QString& output) {
        if (code == 0 && !crashed) {
            state_.insert(u"precook"_s, QJsonObject{{u"stamp"_s, stamp_}, {u"manifest"_s, manifest}});
            complete(4, StepState::Done, u"Everything built and saved for stamp %1"_s.arg(stamp_));
            return;
        }
        if (code == 139) {
            const auto shader = precook::crashedShader(output);
            if (shader.isEmpty()) {
                fail(4, u"The driver crashed outside pipeline creation, so no shader can be refused (exit 139). Read the log, then Prepare shaders again: it resumes."_s);
                return;
            }
            if (++crashes_ > precook::crashLimit) {
                fail(4, u"The driver crashed %1 times in a row. Read the log and report the driver version (docs/user/PRECOOK.md)."_s.arg(crashes_));
                return;
            }
            auto& step = steps_[4];
            step.elapsedMs = stepBase_ + stepClock_.elapsed();
            step.state = StepState::Pending;
            step.detail = u"Driver crash on shader %1: recovering (step 6), then resuming"_s.arg(shader);
            publish(4, u"== "_s + step.detail);
            if (stopping_) {
                pause(4, u"Stopped after a driver crash on shader %1: Prepare shaders refuses it and resumes."_s.arg(shader));
                return;
            }
            stepRecover(shader);
            return;
        }
        if (stopping_ && (code == 124 || code == 0 || (code > 128 && code < 160))) {
            pause(4, u"Stopped and saved (exit %1): Prepare shaders resumes here."_s.arg(code));
            return;
        }
        if (code == 124) {
            pause(4, u"Not finished (exit 124): the time limit was reached or a part is still missing. Prepare shaders resumes here."_s);
            return;
        }
        if (code > 128 && code < 160) {
            pause(4, u"Stopped by signal %1 and saved: Prepare shaders resumes here."_s.arg(code - 128));
            return;
        }
        if (code == 12) {
            fail(4, u"This GPU or driver is not the one the title last ran on (exit 12). Precook on the PC that plays the title."_s);
            return;
        }
        if (code == 3) {
            fail(4, u"The Vulkan device could not be created (exit 3). Check the GPU driver (vulkaninfo), then try again."_s);
            return;
        }
        if (output.contains(u"Failed to start transient scope unit"_s)) {
            fail(4, u"systemd-run could not create the memory-limited scope. Check that your user session runs systemd (systemctl --user status)."_s);
            return;
        }
        fail(4, u"kyty_precache ended with code %1. Read the log of this step; Prepare shaders resumes from what was saved."_s.arg(code));
    }, log);
}

void Precook::stepRecover(const QString& shader)
{
    if (shader.isEmpty()) {
        if (crashes_ > 0) {
            complete(5, StepState::Done, recoverDetail_);
        } else {
            publish(5, u"The driver did not crash."_s);
            complete(5, StepState::Skipped, u"No driver crash"_s);
        }
        return;
    }
    current_ = 5;
    auto& step = steps_[5];
    step.state = StepState::Running;
    stepBase_ = step.elapsedMs;
    stepClock_.start();
    restartLog(5);
    publish(5, u"== Step 6/9: %1 (shader %2)"_s.arg(step.title, shader));
    save();
    if (changed)
        changed();
    const auto workCache = join(precook::work(setup_, stamp_), u"_PipelineCache"_s);
    run(precook::storeCommand(setup_, {u"refuse"_s, shader, u"crashes the driver"_s}), [this, shader, workCache](int code, bool, const QString&) {
        if (code != 0) {
            fail(5, u"cache_store.py refuse %1 failed (exit %2). Read the log of this step."_s.arg(shader).arg(code));
            return;
        }
        run(precook::storeCommand(setup_, {u"drop"_s, shader, u"--stamp"_s, stamp_, u"--cache"_s, workCache}),
            [this, shader](int code, bool, const QString&) {
            if (code != 0) {
                fail(5, u"cache_store.py drop %1 failed (exit %2). Read the log of this step."_s.arg(shader).arg(code));
                return;
            }
            auto& step = steps_[5];
            step.elapsedMs = stepBase_ + stepClock_.elapsed();
            step.state = StepState::Done;
            step.detail = u"Refused %1 shader(s) that crashed the driver, last %2; they build in game"_s.arg(crashes_).arg(shader);
            recoverDetail_ = step.detail;
            publish(5, u"== done: "_s + step.detail);
            save();
            if (stopping_) {
                pause(4, u"Stopped: Prepare shaders resumes here."_s);
                return;
            }
            enter(4);
        });
    });
}

void Precook::stepKeep()
{
    const auto manifestPath = join(setup_.store, u"shared/"_s + stem() + u".shared.kpm"_s);
    const auto manifest = fileStamp(manifestPath);
    const auto saved = state_.value(u"keep"_s).toObject();
    if (saved.value(u"stamp"_s).toString() == stamp_ && saved.value(u"manifest"_s).toString() == manifest) {
        complete(6, StepState::Skipped, u"Already kept under by-stamp/%1"_s.arg(stamp_));
        return;
    }
    const auto folder = precook::work(setup_, stamp_);
    const auto cache = join(folder, u"_PipelineCache"_s);
    run(precook::storeCommand(setup_, {u"import-stamp"_s, cache, u"--stamp"_s, stamp_}), [=, this](int code, bool, const QString&) {
        if (code != 0) {
            fail(6, u"cache_store.py import-stamp failed (exit %1). Read the log of this step."_s.arg(code));
            return;
        }
        run(precook::storeCommand(setup_, {u"index-binaries"_s, u"--stamp"_s, stamp_, u"--manifest"_s, manifestPath,
                                           join(folder, u"precache.log"_s)}),
            [=, this](int code, bool, const QString&) {
            const bool indexed = code == 0;
            if (!indexed)
                publish(6, u"The binary index was not written (exit %1): gc cannot clean the compute binaries of this stamp yet. The precooked data is kept."_s.arg(code));
            run(precook::storeCommand(setup_, {u"status"_s}), [=, this](int, bool, const QString&) {
                state_.insert(u"keep"_s, QJsonObject{{u"stamp"_s, stamp_}, {u"manifest"_s, manifest}});
                complete(6, StepState::Done, u"Kept under by-stamp/%1%2"_s.arg(stamp_, indexed ? QString() : u" · no binary index"_s));
            });
        });
    });
}

void Precook::stepStart()
{
    const auto cache = precook::gameCache(setup_);
    if (QFileInfo(cache).isSymLink()) {
        fail(7, u"%1 is a link and the game writes into it. Move it aside (do not delete it: it may hold the only copy of recorded manifests), then Prepare shaders again."_s
                    .arg(QDir::toNativeSeparators(cache)));
        return;
    }
    const auto saved = state_.value(u"start"_s).toObject();
    const auto kept = state_.value(u"keep"_s).toObject().value(u"manifest"_s).toString();
    if (saved.value(u"stamp"_s).toString() == stamp_ && saved.value(u"kept"_s).toString() == kept && QFileInfo(cache).isDir()) {
        complete(7, StepState::Skipped, u"The game's cache already holds stamp %1 · Play uses it"_s.arg(stamp_));
        return;
    }
    run(precook::storeCommand(setup_, {u"prepare"_s, cache, u"--stamp"_s, stamp_}), [this, kept](int code, bool, const QString&) {
        if (code != 0) {
            fail(7, u"The game's cache could not be filled (exit %1). Read the log of this step."_s.arg(code));
            return;
        }
        state_.insert(u"start"_s, QJsonObject{{u"stamp"_s, stamp_}, {u"kept"_s, kept}});
        state_.insert(u"audit_pending"_s, true);
        const bool wayland = !setup_.environment.value(u"WAYLAND_DISPLAY"_s).isEmpty();
        publish(7, wayland ? u"Play starts the title without DISPLAY and with the precook's driver cache, and merges each session back into the store."_s
                           : u"No Wayland session: Play keeps DISPLAY so the title can open its window, and the driver cache written by the precook (without DISPLAY) is not shared. Expect compilations in game."_s);
        complete(7, StepState::Done, u"Game cache filled for stamp %1 · Play uses it"_s.arg(stamp_));
    });
}

void Precook::stepCheck()
{
    if (auditPending()) {
        publish(8, u"Play the title once: the launcher turns the compile audit on for that session and checks it here when it ends."_s);
        auto& step = steps_[8];
        step.elapsedMs = 0;
        step.state = StepState::Pending;
        step.detail = u"Waiting for a session: press Play, play the first scenes, then quit."_s;
        finish(true);
        return;
    }
    const auto last = state_.value(u"check"_s).toObject().value(u"detail"_s).toString();
    complete(8, StepState::Skipped, last.isEmpty() ? u"No audited session yet"_s : u"Last check: "_s + last);
}

void Precook::sessionMerge()
{
    const auto cache = precook::gameCache(setup_);
    stamp_ = playStamp();
    QStringList arguments{u"merge"_s, cache, u"--stamp"_s, stamp_};
    if (sessionFailed_)
        arguments.append(u"--recover"_s);
    run(precook::storeCommand(setup_, arguments), [this](int code, bool, const QString&) {
        if (code != 0) {
            fail(7, u"Merging the session into the store failed (exit %1). Read the log of this step."_s.arg(code));
            return;
        }
        if (!auditPending()) {
            complete(7, StepState::Done, u"Session merged into the store"_s);
            return;
        }
        auto& step = steps_[7];
        step.elapsedMs = stepBase_ + stepClock_.elapsed();
        step.state = StepState::Done;
        step.detail = sessionFailed_ ? u"Session merged with --recover"_s : u"Session merged into the store"_s;
        save();
        current_ = 8;
        steps_[8].state = StepState::Running;
        stepBase_ = 0;
        stepClock_.start();
        restartLog(8);
        publish(8, u"== Step 9/9: %1"_s.arg(steps_[8].title));
        run(precook::auditCommand(setup_, sessionLog_), [this](int code, bool, const QString& output) {
            const auto open = output.indexOf(u'{');
            const auto close = output.lastIndexOf(u'}');
            const auto report = open >= 0 && close > open ? QJsonDocument::fromJson(output.mid(open, close - open + 1).toUtf8()).object()
                                                          : QJsonObject();
            for (const auto& row : QString::fromUtf8(readAll(sessionLog_)).split(u'\n'))
                if (row.contains(u"[kyty-pipeline-compile-summary] scope=session"_s))
                    publish(8, row.trimmed());
            if (code == 2 || report.isEmpty()) {
                fail(8, u"The session log cannot be read as one run (exit %1). Play once more to check again."_s.arg(code));
                return;
            }
            const auto compiles = report.value(u"guest_creates_requiring_compilation"_s).toInteger();
            const auto translations = report.value(u"guest_shader_builds"_s).toInteger();
            const auto counts = u"%1 pipeline compilation(s), %2 shader translation(s) in game"_s.arg(compiles).arg(translations);
            state_.insert(u"check"_s, QJsonObject{{u"detail"_s, counts}, {u"compiles"_s, compiles}, {u"translations"_s, translations},
                                                  {u"zero"_s, code == 0}, {u"log"_s, sessionLog_}});
            if (code == 0) {
                state_.insert(u"audit_pending"_s, false);
                complete(8, StepState::Done, u"Nothing compiled in game: "_s + counts);
                return;
            }
            if (!report.value(u"guest_work_observed"_s).toBool()) {
                fail(8, u"The session never reached a draw, so there is no proof yet. Play longer next time: the audit stays on."_s);
                return;
            }
            state_.insert(u"audit_pending"_s, false);
            fail(8, counts + u". Report them with the audit output (docs/user/PRECOOK.md)."_s);
        });
    });
}

QProcessEnvironment Precook::playEnvironment(const QProcessEnvironment& base) const
{
    if (playStamp().isEmpty())
        return base;
    const bool keepDisplay = base.value(u"WAYLAND_DISPLAY"_s).isEmpty();
    auto environment = precook::driverEnvironment(base, state_.value(u"driver_env"_s).toString(), keepDisplay);
    if (auditPending()) {
        environment.insert(u"KYTY_PIPELINE_COMPILE_AUDIT"_s, u"1"_s);
        environment.insert(u"KYTY_SHADER_VARIANT_LOG"_s, u"1"_s);
    }
    return environment;
}

} // namespace launcher
