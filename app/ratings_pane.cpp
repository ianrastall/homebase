#include "ratings_pane.hpp"

#include <ocdb/ratings_view_model.hpp>
#include <ocdb/workspace_view_model.hpp>

#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSpinBox>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

QWidget* ocdb::ui::makeRatingsPane(WorkspaceViewModel& workspace, QMenu& commands)
{
    auto& model = workspace.ratings();
    auto* pane = new QWidget;
    pane->setObjectName(QStringLiteral("ratingsPane"));
    pane->setBackgroundRole(QPalette::Window);
    pane->setAutoFillBackground(true);
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);

    auto* options = new QHBoxLayout;
    options->setSpacing(8);
    const auto field = [&](const QString& text, QWidget* control, int stretch = 0) {
        auto* label = new QLabel(text, pane);
        label->setBuddy(control);
        options->addWidget(label);
        options->addWidget(control, stretch);
    };
    auto* average = new QDoubleSpinBox(pane);
    average->setObjectName(QStringLiteral("ratingAverage"));
    average->setDecimals(0);
    average->setRange(0, 5000);
    average->setSingleStep(50);
    average->setValue(2500);
    average->setToolTip(QObject::tr("The average of all rated players, or the rating of the player entered next to it."));
    field(QObject::tr("Average rating"), average);
    auto* anchor = new QLineEdit(pane);
    anchor->setObjectName(QStringLiteral("ratingAnchor"));
    anchor->setPlaceholderText(QObject::tr("None"));
    anchor->setToolTip(QObject::tr("Gives this player the average rating and places everyone else around it. Enter the exact name."));
    field(QObject::tr("Fixed player"), anchor, 1);
    auto* minimum = new QSpinBox(pane);
    minimum->setObjectName(QStringLiteral("ratingMinimumGames"));
    minimum->setRange(1, 100'000);
    minimum->setToolTip(QObject::tr("Leaves out players with fewer games. Ratings from a few games are unreliable."));
    field(QObject::tr("Minimum games"), minimum);
    auto* simulations = new QSpinBox(pane);
    simulations->setObjectName(QStringLiteral("ratingSimulations"));
    simulations->setRange(0, 10'000);
    simulations->setSingleStep(100);
    simulations->setSpecialValueText(QObject::tr("None"));
    simulations->setToolTip(QObject::tr("Simulations estimate the error margins. They can take hours when many players have only a few games, "
        "so raise the minimum games first. The ratings appear before the simulations start."));
    field(QObject::tr("Simulations"), simulations);
    layout->addLayout(options);

    auto* table = new QTableView(pane);
    table->setObjectName(QStringLiteral("ratingsTable"));
    table->setAccessibleName(QObject::tr("Ratings"));
    table->setModel(model.model());
    table->setAlternatingRowColors(true);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    table->verticalHeader()->hide();
    auto* headings = table->horizontalHeader();
    for (int column = 0; column < table->model()->columnCount(); ++column) {
        const auto title = table->model()->headerData(column, Qt::Horizontal).toString();
        headings->resizeSection(column, std::max(60, headings->fontMetrics().horizontalAdvance(title) + 24));
    }
    headings->setSectionResizeMode(RatingsViewModel::Player, QHeaderView::Stretch);
    headings->setSortIndicator(RatingsViewModel::Rank, Qt::AscendingOrder);
    table->setSortingEnabled(true);
    layout->addWidget(table, 1);

    auto* status = new QLabel(pane);
    status->setObjectName(QStringLiteral("ratingsStatus"));
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(status);

    auto* calculate = commands.addAction(QObject::tr("Calculate Ratings"));
    calculate->setObjectName(QStringLiteral("calculateRatings"));
    auto* stop = commands.addAction(QObject::tr("Stop Calculation"));
    commands.addSeparator();
    auto* showGames = commands.addAction(QObject::tr("Show Player's Games"));
    auto* save = commands.addAction(QObject::tr("Export Ratings as CSV…"));
    commands.addSeparator();
    auto* choose = commands.addAction(QObject::tr("Choose Ordo…"));
    auto* buttons = new QHBoxLayout;
    for (auto* action : {calculate, stop, showGames, save, choose}) {
        auto* control = new QToolButton(pane);
        control->setToolButtonStyle(Qt::ToolButtonTextOnly);
        control->setDefaultAction(action);
        buttons->addWidget(control);
    }
    buttons->addStretch();
    layout->addLayout(buttons);

    struct Source {
        bool busy = false;
        quint64 games = 0;
    };
    const auto source = std::make_shared<Source>();
    const auto refresh = [=, &model] {
        const bool idle = !model.busy();
        for (QWidget* control : std::initializer_list<QWidget*>{average, anchor, minimum, simulations}) control->setEnabled(idle);
        calculate->setEnabled(idle && !source->busy && source->games > 0);
        stop->setEnabled(!idle);
        choose->setEnabled(idle);
        choose->setToolTip(QDir::toNativeSeparators(model.executable()));
        showGames->setEnabled(!source->busy && table->currentIndex().isValid());
        save->setEnabled(table->model()->rowCount() > 0);
        status->setText(model.status().isEmpty() ? QObject::tr("Calculate ratings from the games listed in the Games tab.") : model.status());
    };
    QObject::connect(&model, &RatingsViewModel::changed, pane, refresh);
    QObject::connect(&workspace, &WorkspaceViewModel::gameTableBusy, pane, [=](bool busy) {
        source->busy = busy;
        refresh();
    });
    QObject::connect(&workspace, &WorkspaceViewModel::gameTableSource, pane, [=](const QString&, quint64 games) {
        source->games = games;
        refresh();
    });
    QObject::connect(table->selectionModel(), &QItemSelectionModel::currentChanged, pane, refresh);
    QObject::connect(table->model(), &QAbstractItemModel::modelReset, pane, refresh);

    const auto pick = [=, &model] {
        model.setExecutable(QFileDialog::getOpenFileName(pane, QObject::tr("Choose Ordo"), model.executable(),
            QObject::tr("Windows executables (*.exe)")));
    };
    QObject::connect(choose, &QAction::triggered, pane, pick);
    QObject::connect(calculate, &QAction::triggered, pane, [=, &model, &workspace] {
        if (!QFileInfo(model.executable()).isFile()) {
            pick();
            if (!QFileInfo(model.executable()).isFile()) return;
        }
        workspace.calculateRatings({average->value(), anchor->text().trimmed(), simulations->value(), minimum->value()});
    });
    QObject::connect(stop, &QAction::triggered, &model, &RatingsViewModel::stop);
    QObject::connect(showGames, &QAction::triggered, pane, [=, &model] { model.requestGames(table->currentIndex().row()); });
    QObject::connect(table, &QTableView::activated, pane, [=, &model](const QModelIndex& row) {
        if (showGames->isEnabled()) model.requestGames(row.row());
    });
    QObject::connect(save, &QAction::triggered, pane, [=, &model] {
        QFileDialog dialog(pane, QObject::tr("Export Ratings"), {}, QObject::tr("CSV files (*.csv)"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix(QStringLiteral("csv"));
        if (dialog.exec() == QDialog::Accepted) model.exportCsv(dialog.selectedFiles().value(0));
    });
    refresh();
    return pane;
}
