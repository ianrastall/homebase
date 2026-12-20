#pragma once

class QMenu;
class QWidget;

namespace ocdb { class TournamentViewModel; class WorkspaceViewModel; }

namespace ocdb::ui {

struct TournamentPanes {
    QWidget* setup;
    QWidget* results;
    QWidget* standings;
};

TournamentPanes makeTournamentPanes(TournamentViewModel& model, WorkspaceViewModel& workspace, QMenu& commands);

}
