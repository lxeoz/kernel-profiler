#pragma once
#include "model/code.h"
#include "model/packed_names.h"
#include "symbols/dbghelp_session.h"
#include "symbols/disassembler.h"
#include "symbols/pe_image.h"
#include "symbols/pe_links.h"

#include <functional>
#include <map>
#include <unordered_map>

// Internal to symbols: the functions of one binary, from its PDB or, without one, from the tables of
// the binary itself. To be used from a single thread at a time.
namespace kprof
{
class ModuleSymbols
{
public:
    // index: position in Trace::modules. name: file name, which goes before that of each function.
    // packed: names that came with the capture, used if this PC has no symbols; may be nullptr.
    ModuleSymbols(uint32_t index, std::string name, std::filesystem::path file, PeImage image, const PackedNames* packed = nullptr)
        : index_(index), name_(std::move(name)), file_(std::move(file)), image_(std::move(image)), packed_(packed) {}

    const std::filesystem::path& file() const { return file_; }
    const PeImage& image() const { return image_; }
    // The session must outlive this object.
    void loadPdb(DbgHelpSession& session, const std::wstring& folders);
    bool hasPdb() const { return session_; }
    bool hasLines() const { return lines_; }    // it then has the inlined functions too

    struct Function
    {
        uint32_t start = 0;
        std::string name;           // without the module
        bool known = false;         // false: made up from the address
    };
    Function functionAt(uint32_t rva) const;
    std::optional<uint32_t> find(const std::string& function) const;
    std::vector<std::string> inlinedAt(uint32_t rva, bool returnAddress) const;

    // properModule: how the trace writes the name of a module that this one imports from.
    std::shared_ptr<const FunctionCode> code(uint32_t rva, const std::function<std::string(const std::string&)>& properModule, std::string& error, std::stop_token stop) const;

private:
    CodeWidth width() const;
    std::vector<std::byte> read(uint32_t rva, uint32_t size) const;     // shorter if the section ends before
    const PeLinks& links() const;
    std::optional<CodeExtent> leafAt(uint32_t rva) const;               // a function without an entry in .pdata
    bool holds(uint32_t symbol, uint32_t rva) const;                    // whether both are in the same function
    std::vector<CodeExtent> partsOf(uint32_t rva, uint32_t start) const;
    std::string nameOf(uint32_t address, uint32_t ownStart) const;
    void addPlaces(FunctionCode& code, std::stop_token stop) const;

    uint32_t index_;
    std::string name_;
    std::filesystem::path file_;
    PeImage image_;
    const PackedNames* packed_;
    DbgHelpSession* session_ = nullptr;     // only with a PDB
    bool lines_ = false;
    mutable std::optional<PeLinks> links_;
    mutable std::unordered_map<uint32_t, std::vector<CodeExtent>> leaves_;      // by start of the gap between functions of .pdata
};
}
