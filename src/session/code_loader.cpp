#include "session/code_loader.h"
#include "symbols/local_path.h"
#include "symbols/source_finder.h"
#include "symbols/symbolizer.h"

#include <algorithm>
#include <deque>
#include <mutex>

namespace kprof
{
namespace
{
constexpr size_t kKept = 32;        // functions, so that going back to one is immediate
}

struct CodeLoader::State
{
    std::shared_ptr<const Trace> trace;
    SymbolOptions options;
    std::mutex mutex;               // protects what follows
    std::unique_ptr<Symbolizer> symbols;
    std::deque<std::shared_ptr<const FunctionCode>> recent;     // last used first
};

CodeLoader::CodeLoader(std::shared_ptr<const Trace> trace, std::filesystem::path cache, bool allowDownload, std::vector<std::filesystem::path> folders)
    : state_(std::make_unique<State>())
{
    state_->trace = std::move(trace);
    // No messages: what could not be found was already reported when the names were resolved.
    state_->options = { std::move(cache), allowDownload, {}, std::move(folders) };
}

CodeLoader::~CodeLoader() = default;

Symbolizer& CodeLoader::symbols()
{
    if (!state_->symbols) state_->symbols = std::make_unique<Symbolizer>(*state_->trace, state_->options);
    return *state_->symbols;
}

Frame CodeLoader::functionStart(Frame inside)
{
    std::scoped_lock lock(state_->mutex);
    return symbols().functionStart(inside);
}

std::optional<Frame> CodeLoader::findFunction(std::string_view name)
{
    std::scoped_lock lock(state_->mutex);
    return symbols().findFunction(name);
}

std::shared_ptr<const FunctionCode> CodeLoader::code(Frame inside, std::string& error, std::stop_token stop)
{
    std::scoped_lock lock(state_->mutex);
    const Frame start = symbols().functionStart(inside);
    auto& recent = state_->recent;
    auto known = std::ranges::find(recent, start, [](const auto& code) { return code->start; });
    std::shared_ptr<const FunctionCode> code;
    if (known != recent.end())
    {
        code = *known;
        recent.erase(known);
    }
    else code = symbols().code(inside, error, stop);
    if (!code) return nullptr;
    recent.push_front(code);
    if (recent.size() > kKept) recent.pop_back();
    return code;
}

Result<SourceText> CodeLoader::source(const SourceFile& file, const std::wstring& folders)
{
    return readSource(file, splitFolders(folders).folders);
}
}
