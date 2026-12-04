#pragma once

#include "game.hpp"

namespace chesscore::detail {

using TagView = std::pair<std::string_view, std::string_view>;

class HeaderProjection {
public:
    void reset(std::string_view body);
    [[nodiscard]] std::string_view value(std::string_view column, std::string& derived) const;
    [[nodiscard]] std::string_view sort_value(std::string_view body, std::string_view column, std::string& derived);

private:
    [[nodiscard]] std::uint32_t read_prefix(std::string_view& body);
    [[nodiscard]] std::string_view header(std::string_view name) const;

    std::vector<TagView> tags_;
    std::string_view moves_;
    Result result_ = Result::unfinished;
    std::uint32_t resultIndex_ = 0;
};

}
