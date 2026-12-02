#include "dialogs.hpp"

#include "components.hpp"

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
    layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->setVerticalSpacing(9);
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
    buttons->button(QDialogButtonBox::Save)->setObjectName("primary");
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
    body->setContentsMargins(18, 16, 18, 15);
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
    advanced->addRow("Title ID", id);
    advanced->addRow("Content version", version);
    advanced->addRow("Module parent", modules);
    advanced->addRow(intel);
    advanced->addRow("Relinker options", relinkerArgs);
    advanced->addRow("Launch arguments", args);
    advanced->addRow("Environment", environment);
    advanced->addRow(audit);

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
    body->setContentsMargins(18, 16, 18, 15);
    body->setSpacing(10);
    auto* form = new QFormLayout;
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
    auto* updates = new QCheckBox("Check for updates at startup");
    updates->setObjectName("checkForUpdates");
    updates->setChecked(checkForUpdates);
    body->addWidget(updates);
    auto* buttons = controls(dialog);
    body->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    dialog.resize(565, dialog.sizeHint().height());
    if (dialog.exec() != QDialog::Accepted)
        return {};
    return updates->isChecked();
}

std::optional<Runtime> editRuntimeDialog(QWidget* parent, const Runtime& current)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("Runtime setup");
    dialog.resize(698, 440);
    auto* body = new QVBoxLayout(&dialog);
    body->setContentsMargins(18, 16, 18, 15);
    body->addWidget(text("Runtime setup", "heading"));
    body->addWidget(text("Choose an AnyKyty checkout or set paths to existing tools.", "muted", true));
    auto* form = new QFormLayout;
    form->setVerticalSpacing(9);
    body->addLayout(form, 1);
    auto* checkout = new PathField(current.checkout, Kind::Folder);
    auto* build = new PathField(current.buildDir, Kind::Folder);
    auto* relinker = new PathField(current.relinker);
    auto* libraries = new PathField(current.libraries, Kind::Folder);
    auto* cooker = new PathField(current.cooker);
    auto* toolPaths = lines(current.toolPaths, "CMake, compiler or Ninja bin folders, one per line", 74);
    form->addRow("Git checkout", checkout);
    form->addRow("Build folder", build);
    form->addRow("Relinker", relinker);
    form->addRow("Runtime libraries", libraries);
    form->addRow("Native precook tool", cooker);
    form->addRow("Toolchain paths", toolPaths);
    auto* buttons = controls(dialog);
    body->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    if (dialog.exec() != QDialog::Accepted)
        return {};
    const auto checkoutPath = checkout->value();
    return Runtime{checkoutPath, build->value(), relinker->value(), libraries->value(),
                   cooker->value(), toolPaths->toPlainText(),
                   checkoutPath == pathText(current.checkout) ? current.upstreamBranch : branch};
}

} // namespace launcher
