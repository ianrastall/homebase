#pragma once

#include <chesscore/player_names.hpp>

#include <unordered_map>

namespace chesscore::detail {

struct NameHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view name) const noexcept { return std::hash<std::string_view>{}(name); }
};

using NameRules = std::unordered_map<std::string, std::string, NameHash, std::equal_to<>>;

[[nodiscard]] NameRules load_player_names(const std::filesystem::path& path, std::stop_token stop);

}
