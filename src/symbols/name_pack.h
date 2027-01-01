#pragma once
#include "model/packed_names.h"
#include "symbols/module_symbols.h"

#include <cstdint>
#include <span>
#include <stop_token>

namespace kprof
{
// Addresses of a module that a capture mentions, as RVAs. All of them are sorted.
struct AddressesToName
{
    std::span<const uint32_t> all;
    std::span<const uint32_t> samples, returns;         // those whose inlined functions are wanted
};

// Finds the names of those addresses, to send them with the capture. Incomplete if a stop is requested.
PackedNames packNames(const ModuleSymbols& symbols, const AddressesToName& addresses, std::stop_token stop);
}
