#include "trace/piece_event.h"
#include "trace/payload_reader.h"

#include <evntrace.h>

namespace kprof
{
const EVENT_DESCRIPTOR kPieceEvent = { 1, 0, 0, TRACE_LEVEL_INFORMATION, 0, 0, 1 };

std::vector<uint8_t> encodePiece(const Piece& piece)
{
    std::vector<uint8_t> data;
    auto add = [&](auto value) {
        const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
        data.insert(data.end(), bytes, bytes + sizeof(value));
    };
    add(piece.t0);
    add(piece.t1);
    add(piece.whole);
    add(piece.frame);
    add(piece.pid);
    return data;
}

std::optional<Piece> decodePiece(Payload data)
{
    Reader in(data);
    Piece piece;
    piece.t0 = in.get<int64_t>();
    piece.t1 = in.get<int64_t>();
    piece.whole = in.get<int64_t>();
    piece.frame = in.get<int64_t>();
    piece.pid = in.get<uint32_t>();
    if (!in.ok() || piece.t0 <= 0 || piece.t1 <= piece.t0 || piece.whole < piece.t1 - piece.t0) return {};
    if (piece.frame && (piece.frame < piece.t0 || piece.frame > piece.t1)) return {};
    return piece;
}
}
