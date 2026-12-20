#include "player_names.hpp"

#include <chesscore/game_catalog.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <ranges>
#include <stdexcept>

namespace chesscore {
namespace {

namespace fs = std::filesystem;
using detail::NameRules;

constexpr std::string_view signature = "OCNAMES1";
constexpr std::string_view columns = "alias\tfamily\tgiven\tparticle\tsuffix";
constexpr std::uint32_t max_names = 2'000'000;
constexpr std::size_t max_field = 4096;

void check_stop(std::stop_token stop)
{
    if (stop.stop_requested()) throw std::runtime_error("player-name job cancelled");
}

bool utf8(std::string_view input)
{
    for (std::size_t i = 0; i < input.size();) {
        const auto lead = static_cast<unsigned char>(input[i++]);
        if (lead == 0) return false;
        if (lead < 128) continue;
        if (lead < 194 || lead > 244) return false;
        const unsigned tail = lead < 224 ? 1 : lead < 240 ? 2 : 3;
        std::uint32_t value = lead & (127u >> (tail + 1));
        if (input.size() - i < tail) return false;
        for (unsigned next = 0; next < tail; ++next) {
            const auto c = static_cast<unsigned char>(input[i++]);
            if ((c & 192) != 128) return false;
            value = (value << 6) | (c & 63);
        }
        constexpr std::array minimum{0u, 128u, 2048u, 65536u};
        if (value < minimum[tail] || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return false;
    }
    return true;
}

std::string unescape(std::string_view text)
{
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\') { result.push_back(text[i]); continue; }
        if (++i == text.size()) throw std::runtime_error("incomplete escape");
        switch (text[i]) {
        case 't': result.push_back('\t'); break;
        case 'n': result.push_back('\n'); break;
        case 'r': result.push_back('\r'); break;
        case '\\': result.push_back('\\'); break;
        default: throw std::runtime_error("unknown escape");
        }
    }
    return result;
}

std::string escape(std::string_view text)
{
    std::string result;
    for (const char c : text) {
        switch (c) {
        case '\t': result += "\\t"; break;
        case '\n': result += "\\n"; break;
        case '\r': result += "\\r"; break;
        case '\\': result += "\\\\"; break;
        default: result += c; break;
        }
    }
    return result;
}

std::string_view trim(std::string_view text)
{
    const auto first = text.find_first_not_of(' ');
    return first == std::string_view::npos ? std::string_view{} : text.substr(first, text.find_last_not_of(' ') - first + 1);
}

void add_rule(NameRules& rules, std::string alias, std::string name)
{
    if (alias.empty() || alias.size() > max_field || name.empty() || name.size() > max_field ||
        !utf8(alias) || !utf8(name) || name.find_first_of("\r\n\t") != std::string::npos) {
        throw std::runtime_error("invalid UTF-8 player name or alias");
    }
    if (const auto found = rules.find(alias); found != rules.end()) {
        if (found->second != name) throw std::runtime_error("an alias has more than one canonical name");
    } else {
        if (rules.size() >= max_names) throw std::runtime_error("too many player aliases");
        rules.emplace(std::move(alias), std::move(name));
    }
}

NameRules read_text(std::istream& file, std::stop_token stop)
{
    NameRules rules;
    std::string line;
    if (!std::getline(file, line)) throw std::runtime_error("empty player-name file");
    if (line.ends_with('\r')) line.pop_back();
    if (line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
    if (line != columns) throw std::runtime_error("expected TSV fields alias, family, given, particle and suffix");
    for (std::uint64_t line_number = 2; std::getline(file, line); ++line_number) {
        if ((line_number & 4095) == 0) check_stop(stop);
        if (line.ends_with('\r')) line.pop_back();
        if (line.empty()) continue;
        try {
            std::array<std::string, 5> fields;
            std::size_t field = 0;
            for (auto raw : line | std::views::split('\t')) {
                if (field == fields.size()) throw std::runtime_error("expected five tab-separated fields");
                const std::string_view value(raw.begin(), raw.end());
                if (value.size() > max_field * 2) throw std::runtime_error("player-name field exceeds its byte limit");
                fields[field] = unescape(field == 0 ? value : trim(value));
                ++field;
            }
            if (field != fields.size()) throw std::runtime_error("expected five tab-separated fields");
            auto& [alias, family, given, particle, suffix] = fields;
            if (family.empty() && given.empty() && particle.empty() && suffix.empty()) continue;
            if (family.empty() && (!particle.empty() || !suffix.empty())) {
                throw std::runtime_error("a particle or suffix requires a family name");
            }
            auto canonical = particle.empty() ? family : particle + ' ' + family;
            if (!given.empty()) canonical += (canonical.empty() ? "" : ", ") + given;
            if (!suffix.empty()) canonical += ", " + suffix;
            add_rule(rules, std::move(alias), std::move(canonical));
        } catch (const std::exception& error) {
            throw std::runtime_error("line " + std::to_string(line_number) + ": " + error.what());
        }
    }
    if (file.bad() || !file.eof()) throw std::runtime_error("cannot finish reading the player-name file");
    check_stop(stop);
    return rules;
}

template<std::size_t N>
std::uint32_t read_length(std::istream& file)
{
    std::array<unsigned char, N> bytes{};
    if (!file.read(reinterpret_cast<char*>(bytes.data()), N)) throw std::runtime_error("truncated player-name index");
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < N; ++i) value |= static_cast<std::uint32_t>(bytes[i]) << (8 * i);
    return value;
}

template<std::size_t N>
void append_length(std::string& output, std::uint32_t value)
{
    for (std::size_t i = 0; i < N; ++i) output += static_cast<char>((value >> (8 * i)) & 255);
}

std::string read_field(std::istream& file)
{
    auto size = read_length<1>(file);
    if (size >= 128) size = (size & 127) | (read_length<1>(file) << 7);
    if (size == 0 || size > max_field) throw std::runtime_error("invalid player-name index field length");
    std::string field(size, '\0');
    if (!file.read(field.data(), size)) throw std::runtime_error("truncated player-name index");
    return field;
}

NameRules read_pack(std::istream& file, std::stop_token stop)
{
    NameRules rules;
    const auto count = read_length<4>(file);
    if (count > max_names) throw std::runtime_error("invalid player-name index count");
    rules.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        if ((i & 4095) == 0) check_stop(stop);
        auto alias = read_field(file);
        add_rule(rules, std::move(alias), read_field(file));
    }
    if (file.peek() != std::char_traits<char>::eof() || file.bad() || rules.size() != count) {
        throw std::runtime_error("player-name index disagrees with its header");
    }
    return rules;
}

void write_new(const fs::path& destination, std::string_view bytes, std::stop_token stop)
{
    check_stop(stop);
    std::ofstream output(destination, std::ios::binary | std::ios::noreplace);
    if (!output) throw std::runtime_error("cannot create the output name file");
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (output) return;
    std::error_code ignored;
    fs::remove(destination, ignored);
    throw std::runtime_error("could not write the output name file");
}

}

detail::NameRules detail::load_player_names(const fs::path& path, std::stop_token stop)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open the player-name file");
    std::array<char, signature.size()> prefix{};
    file.read(prefix.data(), prefix.size());
    if (std::string_view(prefix.data(), prefix.size()) == signature) return read_pack(file, stop);
    file.clear();
    file.seekg(0);
    return read_text(file, stop);
}

std::expected<std::size_t, std::string> pack_player_names(const fs::path& text, const fs::path& destination, std::stop_token stop)
{
    try {
        std::ifstream file(text, std::ios::binary);
        if (!file) throw std::runtime_error("cannot open the player-name TSV");
        const auto rules = read_text(file, stop);
        if (rules.empty()) throw std::runtime_error("enter name parts for at least one alias");
        std::vector<const NameRules::value_type*> sorted;
        sorted.reserve(rules.size());
        for (const auto& entry : rules) sorted.push_back(&entry);
        std::ranges::sort(sorted, {}, [](const auto* entry) -> std::string_view { return entry->first; });
        std::string output(signature);
        append_length<4>(output, static_cast<std::uint32_t>(sorted.size()));
        for (const auto* entry : sorted) {
            if (stop.stop_requested()) throw std::runtime_error("player-name job cancelled");
            for (const auto& field : {std::string_view(entry->first), std::string_view(entry->second)}) {
                const auto size = static_cast<std::uint32_t>(field.size());
                append_length<1>(output, size < 128 ? size : (size & 127) | 128);
                if (size >= 128) append_length<1>(output, size >> 7);
                output += field;
            }
        }
        write_new(destination, output, stop);
        return rules.size();
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<std::size_t, std::string> export_player_names(std::span<const GameSource> sources, const fs::path& destination,
    std::stop_token stop, const SortObserver& observer)
{
    try {
        const auto catalog = build_game_catalog(sources, stop, observer);
        if (!catalog) return std::unexpected(catalog.error());
        std::string template_text(columns);
        template_text += '\n';
        for (const auto& player : catalog->players) {
            check_stop(stop);
            template_text += escape(player.name);
            template_text += "\t\t\t\t\n";
        }
        write_new(destination, template_text, stop);
        return catalog->players.size();
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

}
