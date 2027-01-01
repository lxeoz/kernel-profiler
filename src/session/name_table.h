#pragma once
#include "model/frame_namer.h"
#include <functional>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <vector>

namespace kprof
{
// Distinct addresses of one module, by where they come from: the code that was running or a return address.
struct ModuleAddresses
{
    std::vector<uint32_t> samples, returns;     // RVAs
};
ModuleAddresses addressesIn(const Trace& trace, uint32_t module, std::stop_token stop);

// Names of the addresses of one module that appear in the trace. Immutable.
class ModuleNames
{
public:
    // rvas, sorted and without duplicates.
    ModuleNames(std::vector<uint32_t> rvas, const std::function<const std::string&(uint32_t rva)>& nameOf, NameSource source = NameSource::Symbols);
    const std::string* find(uint32_t rva) const;
    NameSource source() const { return source_; }

    // Returns a copy of `names` that also has the functions inlined at each address (FrameNamer::inlined).
    // It is incomplete if a stop is requested.
    using InlinedAt = std::function<std::span<const std::string>(uint32_t rva, bool returnAddress)>;
    static std::shared_ptr<const ModuleNames> withInlined(const ModuleNames& names, const ModuleAddresses& addresses, const InlinedAt& inlinedAt, std::stop_token stop);
    std::span<const std::string> inlined(uint32_t rva, bool returnAddress) const;

private:
    NameSource source_;
    std::vector<uint32_t> rvas_;
    std::vector<uint32_t> text_;            // parallel to rvas_, index into texts_
    std::vector<std::string> texts_;
    // Only the addresses with something inlined. Many share the same list.
    std::unordered_map<uint32_t, uint32_t> inlinedAt_[2];       // of samples and of return addresses; index into lists_
    std::vector<std::vector<std::string>> lists_;
};

// Every name known at a given moment. It is immutable, so any thread can read it without locks: each
// module resolved gives a new table, which shares the other modules with the previous one.
class NameTable
{
public:
    explicit NameTable(const Trace& trace);
    std::shared_ptr<const NameTable> with(uint32_t module, std::shared_ptr<const ModuleNames> names) const;

    const std::string& find(Frame frame) const;     // always a text, provisional while the module is unresolved
    std::span<const std::string> inlined(Frame frame, bool returnAddress) const;
    const std::shared_ptr<const ModuleNames>& names(uint32_t module) const { return modules_[module]; }
    bool resolved(uint32_t module) const { return module < modules_.size() && modules_[module]; }
    NameSource sourceOf(uint32_t module) const { return resolved(module) ? modules_[module]->source() : NameSource::Pending; }

private:
    std::vector<std::shared_ptr<const ModuleNames>> modules_;       // empty = unresolved
    std::shared_ptr<const std::vector<std::string>> provisional_;   // by module
    std::shared_ptr<const std::vector<std::string>> managed_;       // Trace::managedFunctions
};

// A table of names as the analyses ask for it. It modifies nothing, so any thread can use it. The
// references that it returns last as long as the object, which holds the table.
class PublishedNamer final : public FrameNamer
{
public:
    explicit PublishedNamer(std::shared_ptr<const NameTable> table) : table_(std::move(table)) {}
    const std::string& name(Frame frame) override { return table_->find(frame); }
    std::span<const std::string> inlined(Frame frame, bool returnAddress) override { return table_->inlined(frame, returnAddress); }
    NameSource sourceOf(uint32_t module) override { return table_->sourceOf(module); }

private:
    std::shared_ptr<const NameTable> table_;
};

// Distinct addresses in the trace, sorted (and therefore grouped by module). Empty if a stop
// is requested.
std::vector<Frame> distinctFrames(const Trace& trace, std::stop_token stop);
}
