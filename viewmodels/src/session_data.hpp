#pragma once

#include <QByteArray>
#include <QIODevice>
#include <QDataStream>
#include <QString>

#include <optional>
#include <vector>

// The files that hold unsaved edits in a session folder.
namespace ocdb::session_data {

struct Board {
    QString title;
    QString database;
    quint64 games = 0;
    quint64 ordinal = 0;
    QByteArray original;
    QByteArray edited;
};

// One step of editing a PGN file. Steps are added to the end of the file, so it can lack a part of the last one.
struct Step {
    // open: the text of a game before its first edit. text: a change in it. value and undo: a change of tag values.
    enum class Kind : quint8 { open, text, value, undo };
    Kind kind;
    quint32 game = 0;
    qint64 offset = 0;
    qint64 removed = 0;
    QByteArray text; // With value: the old one.
    QByteArray to;
    qint32 values = 0;
};

struct Source {
    QString path;
    std::vector<Step> steps;
};

inline constexpr quint32 boardMagic = 0x48424231;  // HBB1
inline constexpr quint32 sourceMagic = 0x48425331; // HBS1

inline void prepare(QDataStream& stream) { stream.setVersion(QDataStream::Qt_6_0); }

inline QByteArray encode(const Board& board)
{
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    prepare(stream);
    stream << boardMagic << board.title << board.database << board.games << board.ordinal << board.original << board.edited;
    return bytes;
}

inline std::optional<Board> readBoard(const QByteArray& bytes)
{
    QDataStream stream(bytes);
    prepare(stream);
    quint32 magic = 0;
    Board board;
    stream >> magic;
    if (magic != boardMagic) return {};
    stream >> board.title >> board.database >> board.games >> board.ordinal >> board.original >> board.edited;
    return stream.status() == QDataStream::Ok ? std::optional(std::move(board)) : std::nullopt;
}

inline QByteArray encodeHeader(const Source& source)
{
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    prepare(stream);
    stream << sourceMagic << source.path;
    return bytes;
}

inline QByteArray encode(const Step& step)
{
    QByteArray bytes;
    QDataStream stream(&bytes, QIODevice::WriteOnly);
    prepare(stream);
    stream << static_cast<quint8>(step.kind) << step.game << step.offset << step.removed << step.text << step.to << step.values;
    return bytes;
}

inline std::optional<Source> readSource(const QByteArray& bytes)
{
    QDataStream stream(bytes);
    prepare(stream);
    quint32 magic = 0;
    Source source;
    stream >> magic;
    if (magic != sourceMagic) return {};
    stream >> source.path;
    if (stream.status() != QDataStream::Ok) return {};
    while (!stream.atEnd()) {
        quint8 kind = 0;
        Step step{};
        stream >> kind >> step.game >> step.offset >> step.removed >> step.text >> step.to >> step.values;
        if (stream.status() != QDataStream::Ok || kind > static_cast<quint8>(Step::Kind::undo)) break;
        step.kind = static_cast<Step::Kind>(kind);
        source.steps.push_back(std::move(step));
    }
    return source;
}

}
