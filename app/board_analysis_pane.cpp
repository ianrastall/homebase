#include "board_analysis_pane.hpp"

#include <ocdb/board_analysis_view_model.hpp>

#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QProgressBar>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTableView>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

class EvaluationBar final : public QWidget {
public:
    explicit EvaluationBar(QWidget* parent) : QWidget(parent)
    {
        setAccessibleName(tr("Position evaluation from White’s perspective"));
        setToolTip(accessibleName());
        setFixedWidth(22);
    }

    void setEvaluation(const std::optional<ocdb::services::EngineEvaluation>& evaluation)
    {
        const int share = evaluation ? evaluation->whiteShare : -1;
        const auto description = evaluation ? evaluation->score : tr("No evaluation");
        if (whiteShare_ != share) {
            whiteShare_ = share;
            update();
        }
        if (accessibleDescription() != description) setAccessibleDescription(description);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), palette().brush(QPalette::Mid));
        const auto inside = rect().adjusted(1, 1, -1, -1);
        if (whiteShare_ < 0 || inside.isEmpty()) return;
        const int white = qRound(inside.height() * whiteShare_ / 100.0);
        painter.fillRect(inside, palette().brush(QPalette::Base));
        painter.fillRect(QRect(inside.left(), inside.bottom() - white + 1, inside.width(), white), palette().brush(QPalette::Text));
    }

private:
    int whiteShare_ = -1;
};

}

QWidget* ocdb::ui::makeEvaluationBar(BoardAnalysisViewModel& model)
{
    auto* pane = new QWidget;
    pane->setFixedWidth(60);
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto* bar = new EvaluationBar(pane);
    bar->setObjectName(QStringLiteral("boardEvaluationBar"));
    auto* score = new QLabel(pane);
    score->setObjectName(QStringLiteral("boardEvaluationScore"));
    score->setAlignment(Qt::AlignCenter);
    score->setTextFormat(Qt::PlainText);
    score->setMinimumWidth(48);
    layout->addWidget(bar, 1, Qt::AlignHCenter);
    layout->addWidget(score);
    const auto refresh = [=, &model] {
        const auto evaluation = model.evaluation();
        bar->setEvaluation(evaluation);
        score->setText(evaluation ? evaluation->score : QStringLiteral("—"));
    };
    QObject::connect(&model, &BoardAnalysisViewModel::changed, pane, refresh);
    refresh();
    return pane;
}

QWidget* ocdb::ui::makeBoardAnalysisPane(BoardAnalysisViewModel& model, QMenu& menu)
{
    auto* pane = new QWidget;
    pane->setObjectName(QStringLiteral("stockfishAnalysis"));
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(12, 8, 12, 8);
    layout->setSpacing(8);
    auto* controls = new QHBoxLayout;
    layout->addLayout(controls);

    const auto button = [pane](QHBoxLayout* row, QAction* action) {
        auto* control = new QToolButton(pane);
        control->setToolButtonStyle(Qt::ToolButtonTextOnly);
        control->setDefaultAction(action);
        row->addWidget(control);
    };
    auto* live = menu.addAction(QObject::tr("Start Stockfish"));
    live->setObjectName(QStringLiteral("toggleStockfish"));
    button(controls, live);
    auto* multiPv = new QSpinBox(pane);
    multiPv->setObjectName(QStringLiteral("stockfishMultiPv"));
    multiPv->setRange(1, 8);
    multiPv->setValue(3);
    auto* linesLabel = new QLabel(QObject::tr("Lines"), pane);
    linesLabel->setBuddy(multiPv);
    controls->addWidget(linesLabel);
    controls->addWidget(multiPv);
    controls->addStretch();

    auto* jobControls = new QHBoxLayout;
    layout->addLayout(jobControls);
    auto* analyze = menu.addAction(QObject::tr("Analyze Game and Save"));
    analyze->setObjectName(QStringLiteral("analyzeAndSaveGame"));
    analyze->setToolTip(QObject::tr("Analyze the main line, then save the game with its current edits."));
    button(jobControls, analyze);
    auto* depth = new QSpinBox(pane);
    depth->setObjectName(QStringLiteral("stockfishGameDepth"));
    depth->setRange(6, 24);
    depth->setValue(14);
    auto* depthLabel = new QLabel(QObject::tr("Depth"), pane);
    depthLabel->setBuddy(depth);
    jobControls->addWidget(depthLabel);
    jobControls->addWidget(depth);
    auto* cancel = menu.addAction(QObject::tr("Cancel Analysis"));
    button(jobControls, cancel);
    jobControls->addStretch();
    menu.addSeparator();
    auto* choose = menu.addAction(QObject::tr("Choose Stockfish…"));
    auto* bundled = menu.addAction(QObject::tr("Use Bundled Stockfish"));

    auto* table = new QTableView(pane);
    table->setObjectName(QStringLiteral("stockfishLines"));
    table->setAccessibleName(QObject::tr("Stockfish principal variations"));
    auto* rows = new QStandardItemModel(0, 3, table);
    rows->setHorizontalHeaderLabels({QObject::tr("Evaluation"), QObject::tr("Depth"), QObject::tr("Principal variation")});
    table->setModel(rows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    table->setMinimumHeight(104);
    layout->addWidget(table, 1);
    auto* status = new QLabel(pane);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto* progress = new QProgressBar(pane);
    progress->setObjectName(QStringLiteral("stockfishProgress"));
    progress->setFormat(QObject::tr("%v of %m positions"));
    layout->addWidget(progress);

    const auto refresh = [=, &model] {
        live->setText(model.live() ? QObject::tr("Stop Stockfish") : QObject::tr("Start Stockfish"));
        live->setEnabled(model.live() || model.canStart());
        multiPv->setEnabled(!model.busy() || model.live());
        analyze->setEnabled(model.canAnalyzeGame());
        depth->setEnabled(analyze->isEnabled());
        cancel->setVisible(model.canCancel());
        choose->setEnabled(!model.busy());
        bundled->setEnabled(!model.busy() && !model.executableOverride().isEmpty());
        const auto& lines = model.lines();
        rows->setRowCount(static_cast<int>(lines.size()));
        for (int index = 0; index < lines.size(); ++index) {
            const auto& line = lines[index];
            rows->setData(rows->index(index, 0), line.evaluation.score);
            rows->setData(rows->index(index, 1), line.depth);
            rows->setData(rows->index(index, 2), line.notation);
            rows->setData(rows->index(index, 2), line.notation, Qt::ToolTipRole);
        }
        if (!model.status().isEmpty()) status->setText(model.status());
        else if (!lines.isEmpty() && lines.front().nodesPerSecond > 0) status->setText(QObject::tr("%1 nodes/s").arg(QLocale().toString(lines.front().nodesPerSecond)));
        else status->setText(model.live() ? QObject::tr("Analyzing position…") : QObject::tr("Stockfish is stopped"));
        progress->setVisible(model.total() > 0);
        if (model.total() > 0) {
            progress->setRange(0, model.total());
            progress->setValue(model.completed());
        }
    };
    QObject::connect(live, &QAction::triggered, &model, &BoardAnalysisViewModel::toggleLive);
    QObject::connect(multiPv, &QSpinBox::valueChanged, &model, &BoardAnalysisViewModel::setMultiPv);
    QObject::connect(analyze, &QAction::triggered, pane, [depth, &model] { model.analyzeGame(depth->value()); });
    QObject::connect(cancel, &QAction::triggered, &model, &BoardAnalysisViewModel::cancel);
    QObject::connect(choose, &QAction::triggered, pane, [pane, &model] {
        const auto path = QFileDialog::getOpenFileName(pane, QObject::tr("Choose Stockfish"), model.executableOverride(),
            QObject::tr("Windows executables (*.exe)"));
        if (!path.isEmpty()) model.setExecutable(path);
    });
    QObject::connect(bundled, &QAction::triggered, pane, [&model] { model.setExecutable({}); });
    QObject::connect(&model, &BoardAnalysisViewModel::changed, pane, refresh);
    refresh();
    return pane;
}
