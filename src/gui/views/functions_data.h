#pragma once
#include "gui/views/functions_scope.h"

// CPU time added up by module, without any drawing.
namespace kprof::gui
{
struct ModuleCost
{
    std::string name;                       // file name; empty = code outside any module
    CodeKind kind = CodeKind::Unknown;
    uint32_t self = 0;                      // samples in its code; over all the modules they add up to the total
    uint32_t total = 0;                     // samples with the module anywhere on the stack; these do not
};
// Only the modules with samples. Files with the same name count as one, as they do in the names of
// functions. Returns an empty result if a stop is requested.
std::vector<ModuleCost> moduleCosts(const Trace& trace, std::span<const uint32_t> samples, const CodeKinds& kinds, std::stop_token stop = {});

// What to write in the filter to see the functions of that module and no others.
std::string filterForModule(std::string_view module);
}
