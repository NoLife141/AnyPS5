#include "dialogs.hpp"

#include "components.hpp"
#include "launcher_version.hpp"
#include "precook.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QStyle>
#include <QTabWidget>
#include <QUrl>

#include <stdexcept>

namespace launcher {
namespace {

enum class Kind { File, Folder, Destination };

class PathField : public QWidget
{
public:
    PathField(const QString& initial, Kind type = Kind::File, QString filter = {})
        : line(new QLineEdit(initial)), kind(type)
    {
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(6);
        row->addWidget(line, 1);
        auto* browse = button("Browse…");
        row->addWidget(browse);
        connect(browse, &QPushButton::clicked, this, [this, filter] {
            QString chosen;
            if (kind == Kind::Folder)
                chosen = QFileDialog::getExistingDirectory(this, "Choose folder", line->text());
            else if (kind == Kind::Destination)
                chosen = QFileDialog::getSaveFileName(this, "Name the new runtime folder", line->text());
            else
                chosen = QFileDialog::getOpenFileName(this, "Choose file", line->text(), filter);
            if (!chosen.isEmpty()) {
                line->setText(QDir::toNativeSeparators(chosen));
                Q_EMIT line->editingFinished();
            }
        });
    }

    QString value() const { return pathText(line->text().trimmed()); }
    QLineEdit* line;
    Kind kind;
};

QFormLayout* tab(QTabWidget* notebook, const QString& name)
{
    auto* widget = new QWidget;
    auto* layout = new QFormLayout(widget);
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->setHorizontalSpacing(18);
    layout->setVerticalSpacing(12);
    notebook->addTab(widget, name);
    return layout;
}

QPlainTextEdit* lines(const QString& content, const QString& hint, int height = 60)
{
    auto* edit = new QPlainTextEdit(content);
    edit->setPlaceholderText(hint);
    edit->setMaximumHeight(height);
    return edit;
}

QDialogButtonBox* controls(QDialog& dialog)
{
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    auto* save = buttons->button(QDialogButtonBox::Save);
    save->setObjectName("primary");
    save->style()->unpolish(save);
    save->style()->polish(save);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    return buttons;
}

void check(bool valid, const char* error)
{
    if (!valid)
        throw std::runtime_error(error);
}

} // namespace

std::optional<Game> editGameDialog(QWidget* parent, const Game* current, const QString& managedDirectory)
{
    auto game = current ? *current : Game{};
    if (!current)
        game.intel = cpuIsIntel();
    QDialog dialog(parent);
    dialog.setWindowTitle(current ? "Edit game" : "Add a game");
    dialog.resize(725, 525);
    auto* body = new QVBoxLayout(&dialog);
    body->setContentsMargins(18, 18, 18, 18);
    body->setSpacing(12);
    body->addWidget(text(dialog.windowTitle(), "heading"));
    auto* notebook = new QTabWidget;
    body->addWidget(notebook, 1);

    auto* general = tab(notebook, "Game");
    auto* workflow = new QComboBox;
    workflow->addItem("Use an existing native runtime", false);
    workflow->addItem("Prepare a decrypted PS5 dump", true);
    workflow->setCurrentIndex(!current || game.executable.isEmpty() ? 1 : 0);
    auto* name = new QLineEdit(game.name);
    auto* directory = new PathField(game.directory, Kind::Destination);
    auto* executable = new PathField(game.executable);
    auto* source = new PathField(game.source, Kind::File, "Game executable (*.elf *.bin *.self);;All files (*)");
    auto* generalHint = text({}, "muted", true);
    general->addRow("Workflow", workflow);
    general->addRow("Name", name);
    general->addRow("Runtime folder", directory);
    general->addRow("Native executable", executable);
    general->addRow("Decrypted ELF or SELF", source);
    general->addRow(generalHint);

    auto* assets = tab(notebook, "Assets");
    auto* mode = new QComboBox;
    mode->addItem("Normal App0 folder", "folder");
    mode->addItem("Upstream ZArchive (.zar)", "zar");
    mode->addItem("Mounted external App0 folder", "external");
#ifdef Q_OS_WIN
    mode->addItem("Sparse Btrfs image TAR (Windows)", "tar");
#else
    if (game.assetMode == "tar")
        mode->addItem("Sparse Btrfs image TAR (Windows)", "tar");
#endif
    mode->setCurrentIndex(qMax(0, mode->findData(game.assetMode)));
    auto* app0 = new PathField(game.app0, Kind::Folder);
    auto* archive = new PathField(game.archive, Kind::File, "Title archives (*.zar *.tar);;All files (*)");
    auto* member = new QLineEdit(game.archiveMember);
    auto* content = new QLineEdit(game.archiveContent);
    member->setPlaceholderText("title-assets.btrfs");
    content->setPlaceholderText("dump");
    auto* art = new PathField(game.artwork, Kind::File, "Images (*.png *.jpg *.jpeg *.webp);;All files (*)");
    auto* copy = new QCheckBox("Copy assets into the runtime");
    copy->setChecked(game.copyAssets);
    auto* assetHint = text({}, "muted", true);
    assets->addRow("Source type", mode);
    assets->addRow("App0 folder", app0);
    assets->addRow("Archive", archive);
    assets->addRow("TAR image member", member);
    assets->addRow("App0 inside image", content);
    assets->addRow("Library artwork", art);
    assets->addRow(copy);
    assets->addRow(assetHint);

    auto* advanced = tab(notebook, "Advanced");
    auto* id = new QLineEdit(game.titleId);
    auto* version = new QLineEdit(game.version);
    auto* modules = new PathField(game.moduleParent, Kind::Folder);
    auto* intel = new QCheckBox("Translate supported AMD instructions for Intel");
    intel->setChecked(game.intel);
    auto* relinkerArgs = lines(game.relinkerArguments, "One option or value per line");
    auto* args = lines(game.arguments, "One argument per line");
    auto* environment = lines(game.environment, "One NAME=value per line");
    auto* audit = new QCheckBox("Record a Vulkan compile audit when playing");
    audit->setChecked(game.audit);
    auto* store = new PathField(game.precookStore, Kind::Folder);
    store->line->setPlaceholderText("precook-store in the runtime folder");
    auto* bundle = new PathField(game.effectBundle, Kind::File, "All files (*)");
    bundle->line->setPlaceholderText("Optional. Without it, the graphics stages are built in game");
    advanced->addRow("Title ID", id);
    advanced->addRow("Content version", version);
    advanced->addRow("Module parent", modules);
    advanced->addRow(intel);
    advanced->addRow("Relinker options", relinkerArgs);
    advanced->addRow("Launch arguments", args);
    advanced->addRow("Environment", environment);
    advanced->addRow(audit);
    advanced->addRow("Precook store", store);
    advanced->addRow("Effect bundle", bundle);

    const auto refresh = [=] {
        const bool prepare = workflow->currentData().toBool();
        const auto format = mode->currentData().toString();
        source->setEnabled(prepare);
        executable->setEnabled(!prepare);
        directory->kind = prepare ? Kind::Destination : Kind::Folder;
        generalHint->setText(prepare ? "Leave the runtime folder blank to create a fresh managed folder." :
                          "Choose the converted executable. Its folder is used unless you enter a working folder.");
        app0->setEnabled(format != "tar");
        archive->setEnabled(format == "tar" || (format == "zar" && prepare));
        member->setEnabled(format == "tar");
        content->setEnabled(format == "tar");
        copy->setEnabled(prepare && (format == "folder" || format == "zar"));
        if (format == "tar")
            assetHint->setText("The sparse Btrfs archive mounts during preparation and play. Leave the executable blank to use eboot.bin from the image.");
        else if (format == "external")
            assetHint->setText("Select the mounted folder. The game runtime must support External App0.");
        else if (format == "zar")
            assetHint->setText(prepare ? "Select the ZArchive and the App0 startup files." : "Place app0.zar beside the runtime's app0 folder.");
        else
            assetHint->setText("Choose the folder containing the title assets. Preparation links assets by default.");
    };
    const auto detect = [=] {
        auto sourceApp0 = app0->value();
        const auto existing = executable->value();
        auto root = directory->value();
        if (!workflow->currentData().toBool() && root.isEmpty() && !existing.isEmpty()) {
            root = QFileInfo(existing).absolutePath();
            directory->line->setText(QDir::toNativeSeparators(root));
        }
        if (sourceApp0.isEmpty() && !source->value().isEmpty() && workflow->currentData().toBool())
            sourceApp0 = QFileInfo(source->value()).absolutePath();
        if (sourceApp0.isEmpty() && !root.isEmpty())
            sourceApp0 = QDir(root).filePath("app0");
        const auto metadata = readMetadata(sourceApp0);
        if (name->text().trimmed().isEmpty())
            name->setText(metadata.name);
        if (id->text().trimmed().isEmpty())
            id->setText(metadata.titleId);
        if (version->text().trimmed().isEmpty())
            version->setText(metadata.version);
    };
    for (auto* field : {directory, executable, source, app0})
        QObject::connect(field->line, &QLineEdit::editingFinished, &dialog, detect);
    QObject::connect(mode, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect(workflow, &QComboBox::currentIndexChanged, &dialog, refresh);
    refresh();

    auto* buttons = controls(dialog);
    body->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        try {
            detect();
            const bool prepare = workflow->currentData().toBool();
            game.assetMode = mode->currentData().toString();
            game.directory = directory->value();
            game.executable = prepare ? QString() : executable->value();
            game.source = prepare ? source->value() : QString();
            game.app0 = game.assetMode == "tar" ? QString() : app0->value();
            game.archive = (game.assetMode == "tar" || (game.assetMode == "zar" && prepare)) ? archive->value() : QString();
            const bool existing = current && QFileInfo(current->binary()).isFile() && game.directory == current->directory;
            if (prepare && !existing)
                check(game.source.isEmpty() ? game.assetMode == "tar" : QFileInfo(game.source).isFile(),
                      "Choose the decrypted game executable.");
            if (!prepare)
                check(QFileInfo(game.executable).isFile(), "Choose the relinked native executable.");
            if (game.assetMode == "external")
                check(QFileInfo(game.app0).isDir(), "Choose an accessible mounted App0 folder.");
            if (game.assetMode == "tar" || (game.assetMode == "zar" && prepare && !existing))
                check(QFileInfo(game.archive).isFile(), "Choose the title archive.");
            if (game.directory.isEmpty())
                game.directory = QDir(managedDirectory).filePath(game.id);
            game.name = name->text().trimmed();
            const auto candidate = game.source.isEmpty() ? game.executable : game.source;
            if (game.name.isEmpty())
                game.name = candidate.isEmpty() ? QFileInfo(game.archive).completeBaseName() :
                                                  QFileInfo(QFileInfo(candidate).absolutePath()).fileName();
            check(!game.name.isEmpty(), "Enter a game name.");
            game.archiveMember = member->text().trimmed();
            game.archiveContent = content->text().trimmed();
            game.artwork = art->value();
            game.titleId = id->text().trimmed();
            game.version = version->text().trimmed();
            game.moduleParent = modules->value();
            game.intel = intel->isChecked();
            game.copyAssets = copy->isChecked();
            game.arguments = args->toPlainText();
            game.relinkerArguments = relinkerArgs->toPlainText();
            game.environment = environment->toPlainText();
            game.audit = audit->isChecked();
            game.precookStore = store->value();
            game.effectBundle = bundle->value();
            validateGameEnvironment(game);
            dialog.accept();
        } catch (const std::exception& error) {
            QMessageBox::warning(&dialog, "Check game setup", QString::fromUtf8(error.what()));
        }
    });
    if (dialog.exec() == QDialog::Accepted)
        return game;
    return {};
}

std::optional<bool> editLauncherDialog(QWidget* parent, const QString& profileDirectory, bool checkForUpdates)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("Launcher setup");
    auto* body = new QVBoxLayout(&dialog);
    body->setContentsMargins(18, 18, 18, 18);
    body->setSpacing(12);
    auto* form = new QFormLayout;
    form->setHorizontalSpacing(18);
    form->setVerticalSpacing(12);
    body->addLayout(form);
    auto* profileRow = new QWidget;
    auto* profileLayout = new QHBoxLayout(profileRow);
    profileLayout->setContentsMargins(0, 0, 0, 0);
    profileLayout->setSpacing(6);
    auto* profile = new QLineEdit(QDir::toNativeSeparators(profileDirectory));
    profile->setObjectName("profilePath");
    profile->setReadOnly(true);
    profile->setAccessibleName("Launcher profile folder");
    profile->setToolTip(profile->text());
    profileLayout->addWidget(profile, 1);
    auto* openProfile = button("Open folder");
    openProfile->setAutoDefault(false);
    profileLayout->addWidget(openProfile);
    QObject::connect(openProfile, &QPushButton::clicked, &dialog, [&dialog, profileDirectory] {
        if (!QFileInfo(profileDirectory).isDir() || !QDesktopServices::openUrl(QUrl::fromLocalFile(profileDirectory)))
            QMessageBox::warning(&dialog, "Launcher profile", "Could not open the launcher profile folder.");
    });
    form->addRow("Launcher profile", profileRow);
    auto* updates = new QCheckBox("Check for launcher updates at startup");
    updates->setObjectName("checkForUpdates");
    updates->setChecked(checkForUpdates);
    body->addWidget(updates);
    auto* note = text(QString("Off unless you turn it on. When on, the launcher sends one HTTPS GET request for %1 at each start. "
                              "Its only headers are Accept: text/plain, Accept-Encoding, Accept-Language: en-US, "
                              "Cache-Control and Pragma: no-cache, and User-Agent: Mozilla/5.0. GitHub sees your IP address. "
                              "Nothing about your games, files or PC is sent, and the launcher sends nothing else over the network.")
                          .arg(QString::fromLatin1(build::updateVersionUrl)), "muted", true);
    note->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    body->addWidget(note);
    auto* buttons = controls(dialog);
    body->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    dialog.setMinimumWidth(565);
    const int neededHeight = body->hasHeightForWidth() ? body->totalHeightForWidth(565) : dialog.sizeHint().height();
    dialog.resize(565, qMax(dialog.sizeHint().height(), neededHeight));
    if (dialog.exec() != QDialog::Accepted)
        return {};
    return updates->isChecked();
}

std::optional<Runtime> editRuntimeDialog(QWidget* parent, const Runtime& current)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("Runtime setup");
    dialog.resize(698, 400);
    auto* body = new QVBoxLayout(&dialog);
    body->setContentsMargins(18, 18, 18, 18);
    body->setSpacing(12);
    body->addWidget(text("Runtime setup", "heading"));
    body->addWidget(text("Choose your AnyKyty build folder. The launcher finds the source checkout, the relinker, the libraries "
                         "and the precook tools from it. The other fields override what it finds.", "muted", true));
    auto* form = new QFormLayout;
    form->setHorizontalSpacing(18);
    form->setVerticalSpacing(12);
    body->addLayout(form, 1);
    auto* build = new PathField(current.buildDir, Kind::Folder);
    auto* checkout = new PathField(current.checkout, Kind::Folder);
    checkout->line->setPlaceholderText("found from the build folder");
    auto* relinker = new PathField(current.relinker);
    relinker->line->setPlaceholderText("core/relinker/relinker in the build folder");
    auto* libraries = new PathField(current.libraries, Kind::Folder);
    libraries->line->setPlaceholderText("core/libs/libs in the build folder");
    auto* toolPaths = lines(current.toolPaths, "CMake, compiler or Ninja bin folders, one per line", 74);
    form->addRow("AnyKyty build folder", build);
    form->addRow("Source checkout", checkout);
    form->addRow("Relinker", relinker);
    form->addRow("Runtime libraries", libraries);
    form->addRow("Tool paths", toolPaths);
    auto* buttons = controls(dialog);
    body->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto folder = build->value();
        if (!folder.isEmpty() && !QFileInfo(QDir(folder).filePath("CMakeCache.txt")).isFile()) {
            QMessageBox::warning(&dialog, "Runtime setup", "This folder has no CMakeCache.txt. Choose the folder you built AnyKyty in.");
            return;
        }
        dialog.accept();
    });
    if (dialog.exec() != QDialog::Accepted)
        return {};
    auto checkoutPath = checkout->value();
    if (checkoutPath.isEmpty())
        checkoutPath = checkoutOfBuild(build->value());
    Runtime result;
    result.checkout = checkoutPath;
    result.buildDir = build->value();
    result.relinker = relinker->value();
    result.libraries = libraries->value();
    result.toolPaths = toolPaths->toPlainText();
    result.upstreamBranch = checkoutPath == pathText(current.checkout) ? current.upstreamBranch : branch;
    return result;
}

std::optional<FirstRun> firstRunDialog(QWidget* parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("Welcome");
    dialog.resize(640, 300);
    auto* body = new QVBoxLayout(&dialog);
    body->setContentsMargins(18, 18, 18, 18);
    body->setSpacing(12);
    body->addWidget(text("Set up AnyKyty", "heading"));
    body->addWidget(text("Choose two folders. The launcher finds the rest: the source checkout and its tools from the build, "
                         "the executable, the data folder and the title ID from the game.", "muted", true));
    auto* form = new QFormLayout;
    form->setHorizontalSpacing(18);
    form->setVerticalSpacing(12);
    body->addLayout(form);
    auto* build = new PathField({}, Kind::Folder);
    build->line->setPlaceholderText("the folder you built AnyKyty in");
    auto* game = new PathField({}, Kind::Folder);
    game->line->setPlaceholderText("the folder of the converted title");
    form->addRow("AnyKyty build folder", build);
    form->addRow("Game folder", game);
    auto* found = text({}, "muted", true);
    body->addWidget(found);
    body->addStretch();
    FirstRun result;
    const auto detect = [&]() -> QString {
        result = {};
        QStringList lines;
        const auto buildDir = build->value();
        if (!buildDir.isEmpty()) {
            result.runtime.buildDir = buildDir;
            result.runtime.checkout = checkoutOfBuild(buildDir);
            if (!QFileInfo(QDir(buildDir).filePath("CMakeCache.txt")).isFile())
                return "The build folder has no CMakeCache.txt. Choose the folder you built AnyKyty in.";
            if (result.runtime.checkout.isEmpty() || !QFileInfo(result.runtime.checkout).isDir())
                return "The source checkout of this build was not found. Choose another build folder.";
            lines.append("Source checkout  " + QDir::toNativeSeparators(result.runtime.checkout));
            if (!QFileInfo(QDir(result.runtime.checkout).filePath("tools/precache/cache_store.py")).isFile())
                lines.append("This checkout has no precook tools (tools/precache/cache_store.py): update it before preparing shaders.");
        }
        const auto folder = game->value();
        if (!folder.isEmpty()) {
            auto& entry = result.game;
            entry.directory = folder;
            entry.executable = findGameExecutable(folder);
            if (entry.executable.isEmpty())
                return "No converted executable was found in the game folder. Choose the folder that holds it.";
            const auto app0 = QDir(folder).filePath("app0");
            if (!QFileInfo(app0).isDir())
                return "The game folder has no app0 data folder. Choose the folder you start the title from.";
            const auto metadata = readMetadata(app0);
            entry.name = metadata.name.isEmpty() ? QFileInfo(folder).fileName() : metadata.name;
            entry.titleId = metadata.titleId;
            entry.version = metadata.version;
            entry.intel = cpuIsIntel();
            lines.append("Executable  " + QFileInfo(entry.executable).fileName());
            lines.append("Title  " + (entry.titleId.isEmpty() ? QString("unknown: enter it later in Edit game") : entry.titleId)
                         + (entry.version.isEmpty() ? QString() : "  ·  version " + entry.version));
        }
        found->setText(lines.join("\n"));
        return {};
    };
    for (auto* field : {build, game})
        QObject::connect(field->line, &QLineEdit::editingFinished, &dialog, [&] {
            const auto problem = detect();
            if (!problem.isEmpty())
                found->setText(problem);
        });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto* ok = buttons->button(QDialogButtonBox::Ok);
    ok->setText("Continue");
    ok->setObjectName("primary");
    ok->style()->unpolish(ok);
    ok->style()->polish(ok);
    buttons->button(QDialogButtonBox::Cancel)->setText("Later");
    body->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (build->value().isEmpty() || game->value().isEmpty()) {
            QMessageBox::warning(&dialog, "Set up AnyKyty", "Choose both folders, or press Later.");
            return;
        }
        if (const auto problem = detect(); !problem.isEmpty()) {
            QMessageBox::warning(&dialog, "Set up AnyKyty", problem);
            return;
        }
        dialog.accept();
    });
    if (dialog.exec() != QDialog::Accepted)
        return {};
    return result;
}

} // namespace launcher
