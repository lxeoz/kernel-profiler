#pragma once
#include "base/error.h"
#include "model/code.h"

#include <filesystem>
#include <memory>
#include <string>

namespace kprof
{
class Symbolizer;

// Code of the functions of a capture, for the calculations of its document. Any thread can use it, one
// at a time. Files are opened the first time they are needed.
class CodeLoader final : public CodeProvider
{
public:
    // folders: where to look for more PDBs. Nothing is written outside cache.
    CodeLoader(std::shared_ptr<const Trace> trace, std::filesystem::path cache, bool allowDownload, std::vector<std::filesystem::path> folders);
    ~CodeLoader() override;

    Frame functionStart(Frame inside) override;
    std::optional<Frame> findFunction(std::string_view name) override;
    std::shared_ptr<const FunctionCode> code(Frame inside, std::string& error, std::stop_token stop) override;
    // Looks for a source file where the compiler found it and in `folders`, separated by semicolons.
    static Result<SourceText> source(const SourceFile& file, const std::wstring& folders);

private:
    struct State;
    Symbolizer& symbols();

    std::unique_ptr<State> state_;
};
}
