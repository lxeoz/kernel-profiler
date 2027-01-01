#pragma once
#include "model/trace.h"
#include <span>

namespace kprof
{
// Where the function names of a module come from. Every address gets some text, so the name alone does not tell.
enum class NameSource : uint8_t
{
    Pending,        // not looked up yet
    NoFile,         // this PC does not have that version of the file, and the capture does not include its names
    Exports,        // only exported functions have a name; the rest are made up from their address
    Symbols         // a PDB, or names from one saved in the capture
};

// Names an address. The analysis depends on this interface and not on DbgHelp.
class FrameNamer
{
public:
    virtual ~FrameNamer() = default;
    // The reference is valid for the lifetime of the object.
    virtual const std::string& name(Frame frame) = 0;
    // module: index into Trace::modules. By default, for namers with no source to look up, every name is known.
    virtual NameSource sourceOf(uint32_t module)
    {
        (void)module;
        return NameSource::Symbols;
    }
    // Functions that the compiler inlined at that address, innermost first. name() gives the function that contains them all.
    // returnAddress: the address comes from a stack and not from a sample, so the code in question is the call right before it.
    // The result is valid for as long as the name.
    virtual std::span<const std::string> inlined(Frame frame, bool returnAddress)
    {
        (void)frame;
        (void)returnAddress;
        return {};
    }
};
}
