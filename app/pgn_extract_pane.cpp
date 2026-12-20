#include "pgn_extract_pane.hpp"

#include <ocdb/pgn_extract_view_model.hpp>
#include <ocdb/workspace_view_model.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {

using Split = ocdb::services::PgnExtractJob::Split;

void buttonRow(QVBoxLayout& layout, QWidget* parent, const QList<QAction*>& actions)
{
    auto* row = new QHBoxLayout;
    for (auto* action : actions) {
        auto* control = new QToolButton(parent);
        control->setToolButtonStyle(Qt::ToolButtonTextOnly);
        control->setDefaultAction(action);
        row->addWidget(control);
    }
    row->addStretch();
    layout.addLayout(row);
}

// Zero means no limit and shows as an empty choice.
QSpinBox* limit(QFormLayout& form, const QString& label, const QString& name, int maximum, int step = 1)
{
    auto* control = new QSpinBox;
    control->setObjectName(name);
    control->setRange(0, maximum);
    control->setSingleStep(step);
    control->setSpecialValueText(QObject::tr("Any"));
    form.addRow(label, control);
    return control;
}

}

ocdb::ui::PgnExtractPanes ocdb::ui::makePgnExtractPanes(PgnExtractViewModel& model, WorkspaceViewModel& workspace, QMenu& commands)
{
    auto* files = new QWidget;
    files->setObjectName(QStringLiteral("pgnExtractFiles"));
    auto* layout = new QVBoxLayout(files);
    layout->setContentsMargins(12, 12, 12, 12);
    auto* sources = new QListWidget(files);
    sources->setObjectName(QStringLiteral("pgnExtractSources"));
    sources->setAccessibleName(QObject::tr("Input files"));
    sources->setAlternatingRowColors(true);
    sources->setTextElideMode(Qt::ElideMiddle);
    layout->addWidget(sources, 1);
    auto* addFiles = commands.addAction(QObject::tr("Add PGN Files…"));
    auto* addDatabase = commands.addAction(QObject::tr("Add Database…"));
    auto* remove = commands.addAction(QObject::tr("Remove from List"));
    buttonRow(*layout, files, {addFiles, addDatabase, remove});
    commands.addSeparator();

    auto* write = commands.addAction(QObject::tr("Write Output…"));
    write->setObjectName(QStringLiteral("runPgnExtract"));
    auto* cancel = commands.addAction(QObject::tr("Cancel"));
    buttonRow(*layout, files, {write, cancel});
    commands.addSeparator();
    auto* status = new QLabel(files);
    status->setObjectName(QStringLiteral("pgnExtractStatus"));
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(status);
    auto* import = commands.addAction(QObject::tr("Import Output to Clipbase"));
    auto* openReport = commands.addAction(QObject::tr("Open Report"));
    auto* openFolder = commands.addAction(QObject::tr("Open Output Folder"));
    buttonRow(*layout, files, {import, openReport, openFolder});
    commands.addSeparator();
    auto* chooseTool = commands.addAction(QObject::tr("Choose pgn-extract.exe…"));
    buttonRow(*layout, files, {chooseTool});

    auto* scroll = new QScrollArea;
    scroll->setObjectName(QStringLiteral("pgnExtractOptions"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* options = new QWidget;
    // Dock panes paint the Base role, which hides the outlines of check boxes and fields.
    options->setBackgroundRole(QPalette::Window);
    options->setAutoFillBackground(true);
    auto* optionLayout = new QVBoxLayout(options);
    optionLayout->setContentsMargins(12, 12, 12, 12);
    const auto group = [&](const QString& title) {
        auto* box = new QGroupBox(title, options);
        optionLayout->addWidget(box);
        return box;
    };

    auto* filter = new QFormLayout(group(QObject::tr("Keep games")));
    const auto text = [&](const QString& label, const QString& name) {
        auto* control = new QLineEdit;
        control->setObjectName(name);
        control->setPlaceholderText(QObject::tr("Any"));
        control->setToolTip(QObject::tr("Matches any part of the name. Capital and small letters must match."));
        filter->addRow(label, control);
        return control;
    };
    auto* player = text(QObject::tr("Player"), QStringLiteral("extractPlayer"));
    auto* event = text(QObject::tr("Event"), QStringLiteral("extractEvent"));
    auto* eco = text(QObject::tr("ECO code"), QStringLiteral("extractEco"));
    eco->setMaxLength(3);
    eco->setToolTip(QObject::tr("A code or its start, such as B or B90."));
    auto* result = new QComboBox;
    result->setObjectName(QStringLiteral("extractResult"));
    result->addItem(QObject::tr("Any"), QString{});
    for (const auto* value : {"1-0", "0-1", "1/2-1/2", "*"}) result->addItem(QString::fromLatin1(value), QString::fromLatin1(value));
    filter->addRow(QObject::tr("Result"), result);
    auto* firstYear = limit(*filter, QObject::tr("From year"), QStringLiteral("extractFirstYear"), 9998);
    auto* lastYear = limit(*filter, QObject::tr("To year"), QStringLiteral("extractLastYear"), 9998);
    for (auto* year : {firstYear, lastYear}) year->setToolTip(QObject::tr("Games without a date do not match."));
    auto* rating = limit(*filter, QObject::tr("Both rated at least"), QStringLiteral("extractRating"), 4000, 100);
    rating->setToolTip(QObject::tr("Games without both ratings do not match."));
    auto* minimumMoves = limit(*filter, QObject::tr("Minimum moves"), QStringLiteral("extractMinimumMoves"), 999);
    auto* maximumMoves = limit(*filter, QObject::tr("Maximum moves"), QStringLiteral("extractMaximumMoves"), 999);

    auto* clean = new QVBoxLayout(group(QObject::tr("Clean")));
    const auto check = [&](const QString& label, const QString& tip = {}) {
        auto* control = new QCheckBox(label);
        control->setToolTip(tip);
        clean->addWidget(control);
        return control;
    };
    auto* sameMoves = check(QObject::tr("Move games with repeated moves to a separate file"),
        QObject::tr("pgn-extract compares only the moves. Short games by different players can match, and so can games without moves."));
    auto* fixResults = check(QObject::tr("Correct Result tags that conflict with the game"));
    auto* classify = check(QObject::tr("Set ECO codes from the moves"), QObject::tr("Uses eco.pgn from the pgn-extract folder."));
    auto* removeComments = check(QObject::tr("Remove comments"));
    auto* removeVariations = check(QObject::tr("Remove variations"));
    auto* removeGlyphs = check(QObject::tr("Remove annotation symbols"));
    auto* sevenTags = check(QObject::tr("Keep only the seven standard tags"));

    auto* splitForm = new QFormLayout(group(QObject::tr("Split")));
    auto* split = new QComboBox;
    split->setObjectName(QStringLiteral("extractSplit"));
    split->addItem(QObject::tr("One file"), static_cast<int>(Split::None));
    split->addItem(QObject::tr("By number of games"), static_cast<int>(Split::GameCount));
    split->addItem(QObject::tr("By ECO letter"), static_cast<int>(Split::EcoLetter));
    split->addItem(QObject::tr("By ECO letter and digit"), static_cast<int>(Split::EcoGroup));
    split->addItem(QObject::tr("By full ECO code"), static_cast<int>(Split::EcoCode));
    splitForm->addRow(QObject::tr("Output"), split);
    auto* gamesPerFile = new QSpinBox;
    gamesPerFile->setObjectName(QStringLiteral("extractGamesPerFile"));
    gamesPerFile->setRange(1, 100'000'000);
    gamesPerFile->setSingleStep(1000);
    gamesPerFile->setGroupSeparatorShown(true);
    gamesPerFile->setValue(10'000);
    gamesPerFile->setToolTip(QObject::tr("Games with repeated moves count toward the number, so a file can hold fewer."));
    splitForm->addRow(QObject::tr("Games per file"), gamesPerFile);
    optionLayout->addStretch();
    scroll->setWidget(options);

    const auto refresh = [=, &model, &workspace] {
        const bool idle = !model.running();
        sources->setEnabled(idle);
        options->setEnabled(idle);
        addFiles->setEnabled(idle);
        addDatabase->setEnabled(idle);
        chooseTool->setEnabled(idle);
        chooseTool->setToolTip(QDir::toNativeSeparators(model.executable()));
        remove->setEnabled(idle && sources->currentRow() >= 0);
        write->setEnabled(idle && sources->count() > 0);
        cancel->setEnabled(!idle && !model.cancelling());
        const auto& done = model.result();
        import->setEnabled(idle && !done.output.isEmpty() && QFileInfo(done.output).isFile() && !workspace.importing());
        openReport->setEnabled(idle && !done.reportFile.isEmpty());
        openFolder->setEnabled(idle && !done.output.isEmpty());
        gamesPerFile->setEnabled(split->currentData().toInt() == static_cast<int>(Split::GameCount));
        status->setText(model.status());
    };
    QObject::connect(&model, &PgnExtractViewModel::changed, files, refresh);
    QObject::connect(&model, &PgnExtractViewModel::sourcesChanged, files, [=, &model] {
        const int row = sources->currentRow();
        sources->clear();
        for (const auto& path : model.sources()) {
            auto* item = new QListWidgetItem(path, sources);
            item->setToolTip(path);
        }
        sources->setCurrentRow(std::min(row, sources->count() - 1));
        refresh();
    });
    QObject::connect(&workspace, &WorkspaceViewModel::importingChanged, files, refresh);
    QObject::connect(sources, &QListWidget::currentRowChanged, files, refresh);
    QObject::connect(split, &QComboBox::currentIndexChanged, files, refresh);

    QObject::connect(addFiles, &QAction::triggered, files, [=, &model] {
        model.addSources(QFileDialog::getOpenFileNames(files, QObject::tr("Add PGN Files"), {}, QObject::tr("PGN files (*.pgn)")));
    });
    QObject::connect(addDatabase, &QAction::triggered, files, [=, &model] {
        const auto folder = QFileDialog::getExistingDirectory(files, QObject::tr("Add Homebase Database Folder (.ocdb)"));
        if (!folder.isEmpty()) model.addSources({folder});
    });
    QObject::connect(remove, &QAction::triggered, files, [=, &model] { model.removeSource(sources->currentRow()); });
    const auto pickTool = [=, &model] {
        model.setExecutable(QFileDialog::getOpenFileName(files, QObject::tr("Choose pgn-extract"), model.executable(),
            QObject::tr("Windows executables (*.exe)")));
    };
    QObject::connect(chooseTool, &QAction::triggered, files, pickTool);
    QObject::connect(write, &QAction::triggered, files, [=, &model] {
        if (!QFileInfo(model.executable()).isFile()) {
            pickTool();
            if (!QFileInfo(model.executable()).isFile()) return;
        }
        services::PgnExtractJob job;
        job.split = static_cast<Split>(split->currentData().toInt());
        const bool folder = job.split != Split::None;
        QFileDialog dialog(files, folder ? QObject::tr("Name a New Output Folder") : QObject::tr("Save Output PGN"), {},
            folder ? QString{} : QObject::tr("PGN files (*.pgn)"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        if (!folder) dialog.setDefaultSuffix(QStringLiteral("pgn"));
        dialog.setOption(QFileDialog::DontConfirmOverwrite);
        if (dialog.exec() != QDialog::Accepted) return;
        job.output = dialog.selectedFiles().value(0);
        job.gamesPerFile = gamesPerFile->value();
        job.player = player->text().trimmed();
        job.event = event->text().trimmed();
        job.eco = eco->text().trimmed().toUpper();
        job.result = result->currentData().toString();
        job.firstYear = firstYear->value();
        job.lastYear = lastYear->value();
        job.minimumRating = rating->value();
        job.minimumMoves = minimumMoves->value();
        job.maximumMoves = maximumMoves->value();
        job.separateSameMoves = sameMoves->isChecked();
        job.fixResults = fixResults->isChecked();
        job.classify = classify->isChecked();
        job.removeComments = removeComments->isChecked();
        job.removeVariations = removeVariations->isChecked();
        job.removeGlyphs = removeGlyphs->isChecked();
        job.sevenTagsOnly = sevenTags->isChecked();
        model.run(std::move(job));
    });
    QObject::connect(cancel, &QAction::triggered, &model, &PgnExtractViewModel::cancel);
    QObject::connect(import, &QAction::triggered, files, [&model, &workspace] {
        workspace.importToClipbase(model.result().output, WorkspaceViewModel::PgnTextEncoding::mixed_utf8_windows1252);
    });
    QObject::connect(openReport, &QAction::triggered, files, [&model] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(model.result().reportFile));
    });
    QObject::connect(openFolder, &QAction::triggered, files, [&model] {
        const QFileInfo output(model.result().output);
        QDesktopServices::openUrl(QUrl::fromLocalFile(output.isDir() ? output.absoluteFilePath() : output.absolutePath()));
    });
    refresh();
    return {files, scroll};
}
