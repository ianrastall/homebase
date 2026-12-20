#pragma once

#include "game.hpp"

namespace chesscore::detail {

using TagView = std::pair<std::string_view, std::string_view>;

struct CatalogHeaders {
    std::string_view white;
    std::string_view black;
    std::string_view event;
    std::string_view site;
    std::string_view round;
    Result result;
    std::uint16_t white_elo;
    std::uint16_t black_elo;
    std::uint32_t date;
    std::uint32_t edition;
};

class HeaderProjection {
public:
    void reset(std::string_view body);
    [[nodiscard]] std::string_view value(std::string_view column, std::string& derived) const;
    [[nodiscard]] std::string_view sort_value(std::string_view body, std::string_view column, std::string& derived);
    [[nodiscard]] CatalogHeaders catalog_headers(std::string_view body);

private:
    [[nodiscard]] std::uint32_t read_prefix(std::string_view& body);
    [[nodiscard]] std::string_view header(std::string_view name) const;

    std::vector<TagView> tags_;
    std::string_view moves_;
    Result result_ = Result::unfinished;
    std::uint32_t resultIndex_ = 0;
};

}
