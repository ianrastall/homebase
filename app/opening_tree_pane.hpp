#pragma once

class QMenu;
class QWidget;
namespace ocdb { class OpeningTreeViewModel; }

namespace ocdb::ui {
QWidget* makeOpeningTreePane(OpeningTreeViewModel& model, QMenu& menu);
}
