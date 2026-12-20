#include <chesscore/maintenance.hpp>

#include "maintenance.hpp"
#include "ordered_jobs.hpp"
#include "position_file.hpp"
#include "storage.hpp"

#include <algorithm>
#include <map>

namespace chesscore {
namespace {

using namespace detail;
namespace fs = std::filesystem;

constexpr std::string_view compacting = ".compacting";

// Follows every move of a record, in variations too. It keeps its board between games.
class RecordReader {
public:
    // Throws when the record is not a complete game. Marks the positions of the main line.
    void check(std::string_view body, Signature* signature)
    {
        Bytes bytes(body);
        const auto game = read_game_header(bytes);
        const bool standard = std::ranges::none_of(game.tags,
            [](const auto& item) { return item.first == "FEN" || item.first == "SetUp" || item.first == "Variant"; });
        replay_ = standard ? standard_ : Replay(game.tags);
        const auto mark = [&] {
            if (signature && !replay_.inside_variation()) mark_position(*signature, replay_.board().hash());
        };
        mark();
        std::uint32_t count = 0;
        for (; !bytes.empty(); ++count) {
            if (count == max_game_events) throw std::runtime_error("too many moves and comments");
            const auto event = read_game_event(bytes);
            if (count >= game.result_index && event.kind != EventKind::comment && event.kind != EventKind::line_comment) {
                throw std::runtime_error("moves after the result");
            }
            switch (event.kind) {
            case EventKind::move:
                replay_.play(replay_.decode_move(event.value));
                mark();
                break;
            case EventKind::branch: replay_.branch(); break;
            case EventKind::end_branch: replay_.end_branch(); break;
            default: break;
            }
        }
        if (game.result_index > count) throw std::runtime_error("the result is missing");
        if (replay_.inside_variation()) throw std::runtime_error("an unclosed variation");
    }

private:
    const Replay standard_{Tags{}};
    Replay replay_{standard_};
};

struct IndexEntry {
    std::uint64_t offset;
    std::uint64_t length;
};

// The files as they are. Nothing is assumed about their contents.
struct Files {
    explicit Files(const fs::path& directory) : path(directory)
    {
        for (const auto* name : {"games.idx", "moves.dat"}) {
            if (!fs::is_regular_file(path / name)) throw std::runtime_error(std::string(name) + " is missing, so the games cannot be read");
        }
        index_size = fs::file_size(path / "games.idx");
        moves_size = fs::file_size(path / "moves.dat");
        games = index_size / index_record_size;
    }

    fs::path path;
    std::uint64_t index_size;
    std::uint64_t moves_size;
    std::uint64_t games;
};

struct Record {
    std::size_t begin = 0;
    std::size_t length = 0;
    std::string problem; // Why the record could not be read from the file.
};

struct RecordBatch {
    std::uint64_t first = 0;
    std::string bytes;
    std::vector<Record> records;
    std::vector<Signature> signatures; // As saved, when they are compared.
};

struct CheckedBatch {
    std::uint64_t games = 0;
    std::uint64_t damaged = 0;
    std::uint64_t restored = 0;
    std::vector<DatabaseProblem> problems;
    std::string bodies;
    std::vector<std::uint64_t> sizes;
    bool signatures_differ = false;
};

CheckedBatch check_batch(const RecordBatch& batch, const EditedGames& edits, bool copy, std::stop_token stop)
{
    CheckedBatch result;
    RecordReader reader;
    std::string edited;
    for (std::size_t i = 0; i < batch.records.size(); ++i) {
        if ((i & 63) == 0 && stop.stop_requested()) throw std::runtime_error("cancelled");
        const auto game = batch.first + i;
        const auto& record = batch.records[i];
        const auto body = std::string_view(batch.bytes).substr(record.begin, record.length);
        auto problem = record.problem;
        if (problem.empty()) {
            try {
                Signature signature{};
                reader.check(body, batch.signatures.empty() ? nullptr : &signature);
                if (!batch.signatures.empty() && signature != batch.signatures[i]) result.signatures_differ = true;
            } catch (const std::exception& error) {
                problem = error.what();
            }
        }
        const bool readable = problem.empty();
        auto current = body;
        if (edits.contains(game)) {
            try {
                (void)edits.read_if_edited(game, edited);
                reader.check(edited, nullptr);
                current = edited;
                if (!readable) result.problems.push_back({game, "The original record is damaged. The edited game is intact: " + problem});
                problem.clear();
            } catch (const std::exception& error) {
                result.problems.push_back({game, (readable ? "The edited game is damaged. The game from before the edit is intact: "
                    : "Both the edited game and the original record are damaged: ") + std::string(error.what())});
                if (readable) ++result.restored;
                else ++result.damaged;
                if (!readable) continue;
            }
        }
        if (!problem.empty()) {
            result.problems.push_back({game, "The game is damaged: " + problem});
            ++result.damaged;
            continue;
        }
        ++result.games;
        if (copy) {
            result.bodies += current;
            result.sizes.push_back(current.size());
        }
    }
    return result;
}

class ProblemList {
public:
    void add(std::vector<DatabaseProblem> problems)
    {
        count += problems.size();
        for (auto& problem : problems) {
            if (kept.size() == maximum_problems) return;
            kept.push_back(std::move(problem));
        }
    }
    void add(std::string message) { add({{std::nullopt, std::move(message)}}); }

    std::vector<DatabaseProblem> kept;
    std::uint64_t count = 0;
};

// Reads all records in order and checks them on workers. The results arrive in database order.
void read_records(const Files& files, const EditedGames& edits, bool copy, const GameSource* positions, ProblemList& problems,
    std::stop_token stop, const SortObserver& observer, const std::function<void(CheckedBatch&&)>& consume)
{
    constexpr std::size_t batch_games = 2048;
    constexpr std::size_t batch_bytes = 2 * 1024 * 1024;
    auto index = open_file(files.path / "games.idx");
    auto moves = open_file(files.path / "moves.dat");
    std::ifstream signatures;
    if (positions) {
        signatures = open_file(position_file(*positions));
        signatures.seekg(static_cast<std::streamoff>(position_header_size));
    }
    std::stop_source internal_stop;
    std::stop_callback forward_stop(stop, [&internal_stop] { internal_stop.request_stop(); });
    std::uint64_t done = 0;
    OrderedJobs<CheckedBatch> jobs([&](CheckedBatch&& batch) {
        done += batch.games + batch.damaged;
        consume(std::move(batch));
        if (observer) observer(done, files.games);
    });
    const auto read_at = [&moves](std::uint64_t offset, char* bytes, std::size_t length) {
        moves.clear();
        moves.seekg(static_cast<std::streamoff>(offset));
        return static_cast<bool>(moves.read(bytes, static_cast<std::streamsize>(length)));
    };
    try {
        std::vector<char> entry_bytes(batch_games * index_record_size);
        std::uint64_t expected = 0;
        bool contiguous = true;
        for (std::uint64_t first = 0; first < files.games;) {
            if (stop.stop_requested()) throw std::runtime_error("cancelled");
            const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(batch_games, files.games - first));
            index.seekg(static_cast<std::streamoff>(first * index_record_size));
            read(index, entry_bytes.data(), count * index_record_size);
            Bytes fields(std::string_view(entry_bytes.data(), count * index_record_size));
            RecordBatch batch;
            batch.first = first;
            std::vector<IndexEntry> entries;
            std::uint64_t total = 0;
            while (entries.size() < count && (entries.empty() || total < batch_bytes)) {
                const auto offset = fields.integer<std::uint64_t>();
                const auto length = fields.integer<std::uint64_t>();
                const bool valid = length != 0 && length <= max_game_bytes && offset <= files.moves_size && length <= files.moves_size - offset;
                contiguous = contiguous && offset == expected;
                expected = offset + length;
                entries.push_back({offset, length});
                batch.records.push_back({static_cast<std::size_t>(total), valid ? static_cast<std::size_t>(length) : 0,
                    valid ? "" : "its place in moves.dat is not valid"});
                if (valid) total += length;
            }
            batch.bytes.resize(static_cast<std::size_t>(total));
            // Games normally follow each other, so one read covers them. A failed read is tried again game by game.
            const auto last = entries.back();
            if (total == 0 || last.offset + last.length - entries.front().offset != total || !contiguous ||
                !read_at(entries.front().offset, batch.bytes.data(), batch.bytes.size())) {
                for (std::size_t i = 0; i < entries.size(); ++i) {
                    auto& record = batch.records[i];
                    if (record.problem.empty() && !read_at(entries[i].offset, batch.bytes.data() + record.begin, record.length)) {
                        record.problem = "the disk could not read it";
                    }
                }
            }
            if (positions) {
                batch.signatures.resize(entries.size());
                read(signatures, reinterpret_cast<char*>(batch.signatures.data()), batch.signatures.size() * sizeof(Signature));
            }
            first += entries.size();
            jobs.submit([batch = std::move(batch), &edits, copy, work_stop = internal_stop.get_token()] {
                return check_batch(batch, edits, copy, work_stop);
            });
        }
        jobs.finish();
        if (!contiguous || expected != files.moves_size) problems.add("games.idx does not describe all of moves.dat");
    } catch (...) {
        internal_stop.request_stop();
        throw;
    }
}

struct FileHashes {
    std::uint64_t index = 0;
    std::vector<std::uint64_t> blocks;
    std::vector<bool> readable;
};

FileHashes hash_files(const Files& files, std::stop_token stop, const SortObserver& observer, std::uint64_t total)
{
    FileHashes hashes;
    Hash64 index_hash;
    auto index = open_file(files.path / "games.idx");
    std::string bytes(static_cast<std::size_t>(Checksums::block_size), '\0');
    for (std::uint64_t left = files.index_size; left != 0;) {
        if (stop.stop_requested()) throw std::runtime_error("cancelled");
        const auto length = static_cast<std::size_t>(std::min<std::uint64_t>(left, bytes.size()));
        read(index, bytes.data(), length);
        index_hash.add({bytes.data(), length});
        left -= length;
    }
    hashes.index = index_hash.value();

    // Each job reads several blocks in one go, which suits hard disks as well.
    constexpr std::uint64_t run = 8;
    struct Part {
        std::vector<std::uint64_t> blocks;
        std::vector<bool> readable;
    };
    OrderedJobs<Part> jobs([&](Part&& part) {
        hashes.blocks.append_range(part.blocks);
        hashes.readable.insert(hashes.readable.end(), part.readable.begin(), part.readable.end());
        // The first half of the progress. Reading the games is the second.
        if (observer && files.moves_size != 0) {
            const auto done = static_cast<double>(hashes.blocks.size() * Checksums::block_size) / static_cast<double>(files.moves_size);
            observer(static_cast<std::uint64_t>(std::min(1.0, done) * static_cast<double>(files.games)), total);
        }
    });
    const auto blocks = (files.moves_size + Checksums::block_size - 1) / Checksums::block_size;
    for (std::uint64_t first = 0; first < blocks; first += run) {
        if (stop.stop_requested()) throw std::runtime_error("cancelled");
        jobs.submit([&files, first, last = std::min(blocks, first + run)] {
            Part part;
            auto file = open_file(files.path / "moves.dat");
            std::string block;
            for (auto i = first; i < last; ++i) {
                block.resize(static_cast<std::size_t>(std::min(Checksums::block_size, files.moves_size - i * Checksums::block_size)));
                file.clear();
                file.seekg(static_cast<std::streamoff>(i * Checksums::block_size));
                const bool ok = static_cast<bool>(file.read(block.data(), static_cast<std::streamsize>(block.size())));
                part.blocks.push_back(ok ? hash64(block) : 0);
                part.readable.push_back(ok);
            }
            return part;
        });
    }
    jobs.finish();
    return hashes;
}

// The games that have a byte in a part of moves.dat, when games.idx is in order.
std::string games_between(const Files& files, std::uint64_t begin, std::uint64_t end)
{
    auto index = open_file(files.path / "games.idx");
    const auto offset_of = [&](std::uint64_t game) {
        std::array<char, index_record_size> entry;
        index.seekg(static_cast<std::streamoff>(game * index_record_size));
        read(index, entry.data(), entry.size());
        return Bytes({entry.data(), entry.size()}).integer<std::uint64_t>();
    };
    const auto first_at = [&](std::uint64_t offset) { // The first game that begins at the offset or later.
        std::uint64_t low = 0;
        for (auto high = files.games; low < high;) {
            const auto middle = low + (high - low) / 2;
            if (offset_of(middle) < offset) low = middle + 1;
            else high = middle;
        }
        return low;
    };
    auto first = first_at(begin + 1);
    if (first != 0) --first;
    const auto last = std::max(first + 1, first_at(end));
    return last == first + 1 ? "game " + std::to_string(first + 1) : "games " + std::to_string(first + 1) + " to " + std::to_string(last);
}

void compare_checksums(const Files& files, const Checksums::Saved& saved, const FileHashes& hashes, ProblemList& problems)
{
    if (saved.index != hashes.index) problems.add("games.idx has changed since it was written");
    for (std::uint64_t i = 0; i < hashes.blocks.size();) {
        const auto differs = [&](std::uint64_t block) { return hashes.readable[block] && saved.blocks[block] != hashes.blocks[block]; };
        if (!differs(i)) {
            ++i;
            continue;
        }
        const auto first = i;
        while (i < hashes.blocks.size() && differs(i)) ++i;
        problems.add("Data in moves.dat has changed since it was written, in " +
            games_between(files, first * Checksums::block_size, std::min(files.moves_size, i * Checksums::block_size)));
    }
}

std::optional<std::uint64_t> folder_size(const fs::path& directory)
{
    std::error_code error;
    std::uint64_t size = 0;
    for (fs::recursive_directory_iterator file(directory, error), end; !error && file != end; file.increment(error)) {
        if (file->is_regular_file(error)) size += file->file_size(error);
    }
    return error ? std::nullopt : std::optional(size);
}

// What an edit looks like from outside: its size and time.
std::map<std::uint64_t, std::pair<std::uint64_t, fs::file_time_type>> edit_versions(const fs::path& directory)
{
    std::map<std::uint64_t, std::pair<std::uint64_t, fs::file_time_type>> versions;
    for (const auto ordinal : EditedGames(directory).ordinals()) {
        const auto file = directory / "edits" / (std::to_string(ordinal) + ".bin");
        versions[ordinal] = {fs::file_size(file), fs::last_write_time(file)};
    }
    return versions;
}

}

void detail::settle_compaction(const fs::path& directory)
{
    const auto old = with_suffix(directory, moved_aside);
    std::error_code ignored;
    if (!fs::exists(old, ignored)) return;
    const auto settle = [&] {
        const FileLock lock(with_suffix(with_suffix(directory, compacting), ".lock"), "this database is being compacted");
        if (!fs::exists(directory)) {
            // The old database is whole until the new one has its name.
            rename_path(old, directory);
            return;
        }
        (void)DatabaseReader(directory, false);
        remove_database_files(old);
    };
    if (!fs::exists(directory, ignored)) {
        settle();
        return;
    }
    try {
        settle();
    } catch (const std::exception&) {
        // The database itself is there. Its old copy can wait.
    }
}

std::expected<DatabaseCheck, std::string> check_database(const fs::path& directory, std::stop_token stop, const SortObserver& observer)
{
    try {
        settle_compaction(directory);
        const Files files(directory);
        const EditedGames edits(directory);
        DatabaseCheck result;
        result.games = files.games;
        result.edited = edits.ordinals().size();
        ProblemList problems;

        bool consistent = true; // The header describes the files.
        try {
            (void)DatabaseReader(directory, false);
        } catch (const std::exception& error) {
            consistent = false;
            problems.add("The files do not fit together: " + std::string(error.what()));
        }
        for (const auto ordinal : edits.ordinals()) {
            if (ordinal >= files.games) problems.add("An edited record belongs to game " + std::to_string(ordinal + 1) + ", which does not exist");
        }

        const auto total = files.games * 2;
        const auto hashes = hash_files(files, stop, observer, total);
        std::optional<Checksums::Saved> saved;
        bool record = consistent;
        try {
            saved = Checksums::read(directory, files.games, files.moves_size);
        } catch (const std::exception& error) {
            problems.add(error.what());
            record = false;
        }
        if (saved) {
            compare_checksums(files, *saved, hashes, problems);
            result.compared = true;
            record = false;
        }

        const GameSource source{directory, files.games};
        const bool indexed = consistent && files.games != 0 && has_saved_positions(source);
        bool signatures_differ = false;
        read_records(files, edits, false, indexed ? &source : nullptr, problems, stop,
            [&](std::uint64_t done, std::uint64_t) { if (observer) observer(files.games + done, total); },
            [&](CheckedBatch&& batch) {
                result.damaged_games += batch.damaged;
                signatures_differ = signatures_differ || batch.signatures_differ;
                problems.add(std::move(batch.problems));
            });
        if (stop.stop_requested()) throw std::runtime_error("cancelled");

        if (signatures_differ) {
            std::error_code error;
            result.index_removed = fs::remove(position_file(source), error);
            if (!result.index_removed) problems.add("positions.idx is wrong and could not be deleted, so position searches can miss games");
        }
        if (record && problems.count == 0) {
            try {
                const FileLock lock(directory / "checksums.lock", "another check is running");
                const auto staging = directory / "checksums.pending";
                fs::remove(staging);
                auto file = create_file(staging);
                write(file, Checksums::encode(files.games, files.moves_size, {hashes.index, hashes.blocks}));
                file.close();
                flush_file(staging);
                rename_path(staging, directory / "checksums.bin");
                result.recorded = true;
            } catch (const std::exception&) {
                // A read-only folder. The check itself is complete.
            }
        }
        result.problem_count = problems.count;
        result.problems = std::move(problems.kept);
        return result;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<Salvage, std::string> salvage_database(const fs::path& directory, const fs::path& destination,
    std::stop_token stop, const SortObserver& observer)
{
    try {
        settle_compaction(directory);
        const Files files(directory);
        const EditedGames edits(directory);
        if (!destination.has_filename()) throw std::runtime_error("give the new database a name");
        DatabaseWriter output(destination);
        Salvage result;
        ProblemList problems;
        read_records(files, edits, true, nullptr, problems, stop, observer, [&](CheckedBatch&& batch) {
            output.append(batch.bodies, batch.sizes);
            result.skipped += batch.damaged;
            result.restored += batch.restored;
            problems.add(std::move(batch.problems));
        });
        if (output.count() == 0) throw std::runtime_error("no game in this database can be read");
        if (stop.stop_requested()) throw std::runtime_error("cancelled");
        result.games = output.finish();
        result.problems = std::move(problems.kept);
        return result;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

std::expected<Compaction, std::string> compact_database(const fs::path& directory, std::stop_token stop, const SortObserver& observer)
{
    try {
        settle_compaction(directory);
        const auto versions = edit_versions(directory);
        DatabaseReader input(directory);
        Compaction result;
        result.games = input.count();
        result.bytes_before = folder_size(directory).value_or(0);
        result.bytes_after = result.bytes_before;
        if (versions.empty()) return result;
        if (const auto unknown = unknown_files(directory); !unknown.empty()) {
            throw std::runtime_error("the database folder contains another file. Move it elsewhere first: " + utf8(unknown.front()));
        }
        std::error_code space_error;
        const auto space = fs::space(directory, space_error);
        if (!space_error && space.available < result.bytes_before) throw std::runtime_error("there is not enough free space for a second copy");

        DatabaseWriter output(directory, Durability::flushed, compacting, StagedDatabase::Target::existing);
        std::string body;
        std::string bodies;
        std::vector<std::uint64_t> sizes;
        for (std::uint64_t game = 0; game < input.count(); ++game) {
            input.next(body);
            bodies += body;
            sizes.push_back(body.size());
            if (bodies.size() < 2 * 1024 * 1024) continue;
            output.append(bodies, sizes);
            bodies.clear();
            sizes.clear();
            if (stop.stop_requested()) throw std::runtime_error("cancelled");
            if (observer) observer(game + 1, input.count());
        }
        input.finish();
        output.append(bodies, sizes);
        output.close();

        // Read the new files back before they replace the old ones.
        const Files written(output.staging());
        const auto saved = Checksums::read(output.staging(), input.count(), written.moves_size);
        ProblemList problems;
        compare_checksums(written, saved.value(), hash_files(written, stop, {}, 0), problems);
        if (problems.count != 0) throw std::runtime_error("the new files could not be read back correctly, so the database was not changed");
        if (stop.stop_requested()) throw std::runtime_error("cancelled");
        result.games = input.count();
        result.merged = versions.size();
        result.bytes_after = folder_size(output.staging()).value_or(0);
        { const auto closed = std::move(input); } // Windows does not rename a folder with open files.
        (void)output.finish([&](const fs::path& old) {
            if (edit_versions(old) != versions) throw std::runtime_error("a game was saved in the meantime, so the database was not changed. Try again");
        });
        if (observer) observer(result.games, result.games);
        return result;
    } catch (const std::exception& error) {
        return std::unexpected(error.what());
    }
}

}
