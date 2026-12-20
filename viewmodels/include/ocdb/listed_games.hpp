#pragma once

#include <QString>

#include <cstdint>
#include <memory>
#include <vector>

namespace chesscore { struct GameSource; }

namespace ocdb {

// The games that the Games tab lists after its filter.
struct ListedGames {
    std::shared_ptr<const std::vector<chesscore::GameSource>> sources;
    std::shared_ptr<const std::vector<std::uint32_t>> selection; // Null for every game.
    QString title;
};

}
