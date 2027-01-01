#pragma once
#include "model/trace.h"
#include "trace/kernel_events.h"

#include <evntprov.h>
#include <optional>
#include <vector>

namespace kprof
{
// Says which part of a longer capture this one is, as an event of a private provider. What comes before the start of the piece is
// only there to understand the rest: what was already running and what was in the graphics card.
extern const EVENT_DESCRIPTOR kPieceEvent;

std::vector<uint8_t> encodePiece(const Piece& piece);
std::optional<Piece> decodePiece(Payload data);
}
