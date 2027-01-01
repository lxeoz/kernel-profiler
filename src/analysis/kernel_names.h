#pragma once
#include "analysis/frame_blame.h"

#include <string>

// What to tell the user when the functions of the Windows kernel have no names and the causes of some slow frames depend
// on them. Only the kernel symbols tell whether a timer woke a thread.
namespace kprof
{
struct KernelNamesNote
{
    NameSource source = NameSource::Symbols;    // Symbols if there is nothing to say
    std::string title;                          // a sentence without its period
    std::string effect;                         // on the explanations of the slow frames
    std::string reason, remedy;                 // why the names are missing, and how to get them

    bool needed() const { return source != NameSource::Symbols; }
    // The names are being loaded, and the analysis will be repeated with them.
    bool loading() const { return source == NameSource::Pending; }
};
KernelNamesNote kernelNamesNote(const SequenceBlame& blame);
}
