#include "board_syzygy_pane.hpp"

#include <ocdb/board_syzygy_view_model.hpp>

#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

namespace {

using Model = ocdb::BoardSyzygyViewModel;

void setUpTable(QTableWidget& table, const QStringList& labels)
{
    table.setColumnCount(static_cast<int>(labels.size()));
    table.setHorizontalHeaderLabels(labels);
    table.setEditTriggers(QAbstractItemView::NoEditTriggers);
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    table.setAlternatingRowColors(true);
    table.verticalHeader()->hide();
    table.horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table.horizontalHeader()->setStretchLastSection(true);
}

QString sizeText(qint64 size) { return QLocale().formattedDataSize(size); }

class FilesDialog final : public QDialog {
public:
    FilesDialog(Model& model, QWidget& parent) : QDialog(&parent), model_(model)
    {
        setWindowTitle(tr("Syzygy Tablebases — Homebase"));
        setObjectName(QStringLiteral("syzygyFiles"));
        resize(780, 580);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(24, 24, 24, 24);
        auto* folderRow = new QHBoxLayout;
        folder_ = new QLabel(this);
        folder_->setTextFormat(Qt::PlainText);
        folder_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        folder_->setWordWrap(true);
        choose_ = new QPushButton(tr("Choose Folder…"), this);
        open_ = new QPushButton(tr("Open Folder"), this);
        refresh_ = new QPushButton(tr("Refresh"), this);
        folderRow->addWidget(folder_, 1);
        folderRow->addWidget(choose_);
        folderRow->addWidget(open_);
        folderRow->addWidget(refresh_);
        layout->addLayout(folderRow);

        auto* filterRow = new QHBoxLayout;
        filter_ = new QComboBox(this);
        filter_->setAccessibleName(tr("Tablebase file filter"));
        filter_->addItem(tr("For This Position"), 0);
        for (int count = 3; count <= 7; ++count) filter_->addItem(tr("%1 Pieces").arg(count), count);
        filter_->addItem(tr("Local Files"), -1);
        auto* selectMissing = new QPushButton(tr("Select Missing"), this);
        filterRow->addWidget(filter_);
        filterRow->addWidget(selectMissing);
        filterRow->addStretch();
        layout->addLayout(filterRow);

        files_ = new QTableWidget(this);
        files_->setObjectName(QStringLiteral("syzygyFileList"));
        setUpTable(*files_, {tr("File"), tr("Download Size"), tr("Status")});
        files_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        layout->addWidget(files_, 1);
        status_ = new QLabel(this);
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);
        status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(status_);
        progress_ = new QProgressBar(this);
        progress_->setRange(0, 1000);
        layout->addWidget(progress_);

        auto* buttons = new QHBoxLayout;
        download_ = new QPushButton(tr("Download Selected"), this);
        download_->setObjectName(QStringLiteral("syzygyDownloadSelected"));
        remove_ = new QPushButton(tr("Delete Selected…"), this);
        cancel_ = new QPushButton(tr("Cancel Download"), this);
        selectionSize_ = new QLabel(this);
        for (auto* button : {download_, remove_, cancel_}) {
            button->setAutoDefault(false);
            buttons->addWidget(button);
        }
        buttons->addWidget(selectionSize_);
        buttons->addStretch();
        layout->addLayout(buttons);

        connect(choose_, &QPushButton::clicked, this, [this] {
            const auto folder = QFileDialog::getExistingDirectory(this, tr("Choose Syzygy Folder"), model_.directory());
            model_.setDirectory(folder);
        });
        connect(open_, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(model_.directory())); });
        connect(refresh_, &QPushButton::clicked, &model_, &Model::refreshFiles);
        connect(cancel_, &QPushButton::clicked, &model_, &Model::cancelDownload);
        connect(filter_, &QComboBox::currentIndexChanged, this, [this] { rebuild(); });
        connect(selectMissing, &QPushButton::clicked, this, [this] {
            QItemSelection selected;
            for (int row = 0; row < files_->rowCount(); ++row) {
                if (!model_.localFiles().contains(files_->item(row, 0)->text()))
                    selected.select(files_->model()->index(row, 0), files_->model()->index(row, files_->columnCount() - 1));
            }
            files_->selectionModel()->select(selected, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        });
        connect(files_, &QTableWidget::itemSelectionChanged, this, [this] { updateActions(); });
        connect(download_, &QPushButton::clicked, this, [this] { model_.download(selectedNames(false)); });
        connect(remove_, &QPushButton::clicked, this, [this] {
            const auto names = selectedNames(true);
            QMessageBox confirm(QMessageBox::Question, tr("Delete %n tablebase file(s)?", nullptr, static_cast<int>(names.size())),
                tr("The selected files will be deleted from %1.").arg(QDir::toNativeSeparators(model_.directory())), QMessageBox::NoButton, this);
            auto* remove = confirm.addButton(tr("Delete"), QMessageBox::DestructiveRole);
            auto* cancel = confirm.addButton(QMessageBox::Cancel);
            confirm.setDefaultButton(cancel);
            confirm.exec();
            if (confirm.clickedButton() == remove) model_.deleteFiles(names);
        });
        connect(&model_, &Model::positionUpdated, this, [this] {
            if (isVisible() && filter_->currentData().toInt() == 0 && needed_ != model_.positionFiles()) rebuild();
        });
        connect(&model_, &Model::filesUpdated, this, [this] { if (isVisible()) rebuild(); });
        connect(&model_, &Model::transferUpdated, this, [this] { if (isVisible()) updateActions(); });
    }

    void present()
    {
        show();
        raise();
        activateWindow();
        rebuild();
        model_.refreshFiles();
    }

private:
    QStringList selectedNames(bool local) const
    {
        QStringList names;
        for (const auto& row : files_->selectionModel()->selectedRows()) {
            const auto name = files_->item(row.row(), 0)->text();
            if (model_.localFiles().contains(name) == local) names.append(name);
        }
        return names;
    }

    void rebuild()
    {
        const QSignalBlocker block(files_);
        const auto filter = filter_->currentData().toInt();
        needed_ = filter == 0 ? model_.positionFiles() : QStringList{};
        const QSet<QString> needed(needed_.cbegin(), needed_.cend());
        const auto existing = model_.localFiles();
        auto remaining = existing;
        const auto& catalog = ocdb::services::syzygyCatalog();
        files_->setRowCount(0);
        const auto append = [this](const QString& name, qint64 bytes, const QString& state) {
            const auto row = files_->rowCount();
            files_->insertRow(row);
            auto* label = new QTableWidgetItem(name);
            label->setData(Qt::UserRole, bytes);
            files_->setItem(row, 0, label);
            files_->setItem(row, 1, new QTableWidgetItem(sizeText(bytes)));
            files_->setItem(row, 2, new QTableWidgetItem(state));
        };
        for (const auto& file : catalog) {
            const auto local = existing.value(file.name, -1);
            if ((filter > 0 && filter != file.pieces()) || (filter == 0 && !needed.contains(file.name)) || (filter == -1 && local < 0)) continue;
            append(file.name, file.bytes, local == file.bytes ? tr("Local") : local < 0 ? tr("Missing") : tr("Size mismatch"));
            remaining.remove(file.name);
        }
        if (filter == -1) {
            auto names = remaining.keys();
            names.sort();
            for (const auto& name : names) append(name, remaining.value(name), tr("Local"));
        }
        folder_->setText(QDir::toNativeSeparators(model_.directory()));
        updateActions();
    }

    void updateActions()
    {
        const bool idle = !model_.busy();
        qint64 bytes = 0;
        for (const auto& row : files_->selectionModel()->selectedRows()) {
            const auto* item = files_->item(row.row(), 0);
            if (!model_.localFiles().contains(item->text())) bytes += item->data(Qt::UserRole).toLongLong();
        }
        selectionSize_->setText(bytes > 0 ? tr("%1 selected").arg(sizeText(bytes)) : QString{});
        choose_->setEnabled(idle);
        refresh_->setEnabled(idle);
        open_->setEnabled(QDir(model_.directory()).exists());
        download_->setEnabled(idle && bytes > 0);
        remove_->setEnabled(idle && !selectedNames(true).isEmpty());
        cancel_->setVisible(model_.downloading());
        progress_->setVisible(model_.downloading());
        status_->setText(!model_.busy() && files_->rowCount() == 0 && filter_->currentData().toInt() == 0
            ? tr("Open a position with up to seven pieces, or choose a file filter.") : model_.fileStatus());
        if (model_.downloading() && model_.total() > 0) {
            progress_->setValue(static_cast<int>(1000.0 * static_cast<double>(model_.received()) / static_cast<double>(model_.total())));
            progress_->setFormat(tr("%1 of %2").arg(sizeText(model_.received()), sizeText(model_.total())));
        } else {
            progress_->setValue(0);
            progress_->setFormat(QString{});
        }
    }

    Model& model_;
    QLabel* folder_;
    QLabel* status_;
    QLabel* selectionSize_;
    QComboBox* filter_;
    QTableWidget* files_;
    QProgressBar* progress_;
    QPushButton *choose_, *open_, *refresh_, *download_, *remove_, *cancel_;
    QStringList needed_;
};

}

QWidget* ocdb::ui::makeBoardSyzygyPane(BoardSyzygyViewModel& model, QMenu& menu, QWidget& window)
{
    auto* panel = new QWidget;
    panel->setObjectName(QStringLiteral("boardSyzygy"));
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(12, 12, 12, 12);
    auto* status = new QLabel(panel);
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    layout->addWidget(status);
    auto* moves = new QTableWidget(panel);
    moves->setObjectName(QStringLiteral("syzygyMoves"));
    setUpTable(*moves, {QObject::tr("Move"), QObject::tr("Result")});
    moves->setSelectionMode(QAbstractItemView::SingleSelection);
    layout->addWidget(moves, 1);
    menu.addSeparator();
    auto* manage = menu.addAction(QObject::tr("Manage Tablebases…"));
    manage->setObjectName(QStringLiteral("manageSyzygyFiles"));
    auto* controls = new QHBoxLayout;
    auto* button = new QToolButton(panel);
    button->setDefaultAction(manage);
    controls->addWidget(button);
    controls->addStretch();
    layout->addLayout(controls);
    QObject::connect(manage, &QAction::triggered, panel, [&model, &window, dialog = static_cast<FilesDialog*>(nullptr)]() mutable {
        if (!dialog) dialog = new FilesDialog(model, window);
        dialog->present();
    });
    QObject::connect(moves, &QTableWidget::activated, panel, [&model](const QModelIndex& index) { model.playMove(index.row()); });
    QObject::connect(&model, &Model::positionUpdated, panel, [&model, status, moves] {
        status->setText(model.status());
        moves->setRowCount(0);
        for (const auto& move : model.moves()) {
            const int row = moves->rowCount();
            moves->insertRow(row);
            moves->setItem(row, 0, new QTableWidgetItem(move.notation));
            moves->setItem(row, 1, new QTableWidgetItem(move.outcome));
        }
    });
    return panel;
}
