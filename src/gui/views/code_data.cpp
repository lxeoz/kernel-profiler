#include "gui/views/code_data.h"
#include "analysis/function_costs.h"
#include "analysis/program_choice.h"

#include <algorithm>

namespace kprof::gui
{
namespace
{
constexpr uint32_t kLongestJump = 400;      // instructions; with more, both ends would never be on screen together
constexpr size_t kMaxFiles = 24;            // files with samples; any others would hardly have any

std::vector<CodeJump> findJumps(const FunctionCode& code)
{
    std::vector<CodeJump> jumps;
    for (uint32_t i = 0; i < code.instructions.size(); ++i)
    {
        const Instruction& instruction = code.instructions[i];
        if (instruction.target == kNoIndex || (instruction.flow != Flow::Branch && instruction.flow != Flow::Jump)) continue;
        const uint32_t to = code.indexOf(instruction.target);
        if (to != kNoIndex && code.instructions[to].rva == instruction.target) jumps.push_back({ i, to, kNoLane });
    }
    // Shortest first, so that the short jumps are next to the code and the longer ones go around them.
    std::ranges::stable_sort(jumps, {}, [](const CodeJump& j) { return j.last() - j.first(); });
    std::vector<std::vector<bool>> taken(kJumpLanes, std::vector<bool>(code.instructions.size()));
    for (CodeJump& jump : jumps)
    {
        if (jump.last() - jump.first() > kLongestJump) break;
        for (uint8_t lane = 0; lane < kJumpLanes && jump.lane == kNoLane; ++lane)
        {
            const auto begin = taken[lane].begin() + jump.first(), end = taken[lane].begin() + jump.last() + 1;
            if (std::find(begin, end, true) != end) continue;
            std::fill(begin, end, true);
            jump.lane = lane;
        }
    }
    return jumps;
}

std::vector<CodeFile> findFiles(const AnnotatedCode& annotated, const std::wstring& folders)
{
    const FunctionCode& code = *annotated.code;
    std::vector<CodeFile> files(code.files.size());
    for (uint32_t i = 0; i < files.size(); ++i)
    {
        const std::string& path = code.files[i].path;
        files[i].index = i;
        files[i].name = path.substr(path.find_last_of("\\/") + 1);
    }
    uint32_t own = kNoIndex;
    for (const Instruction& instruction : code.instructions)
        for (uint32_t place = instruction.place; place < code.places.size();)
        {
            const SourcePlace& p = code.places[place];
            if (p.file < files.size())
            {
                CodeFile& file = files[p.file];
                file.first = file.first ? std::min(file.first, p.line) : p.line;
                file.last = std::max(file.last, p.line);
                if (p.inlined == kNoIndex && own == kNoIndex) own = p.file;
            }
            if (p.caller >= place) break;
            place = p.caller;
        }
    for (const LineCost& line : annotated.lines)
        if (line.file < files.size())
        {
            files[line.file].cost.self += line.cost.self;
            files[line.file].cost.total += line.cost.total;
        }
    std::erase_if(files, [&](const CodeFile& f) { return f.index != own && !f.cost.total; });
    std::ranges::stable_sort(files, std::ranges::greater{}, [&](const CodeFile& f) { return std::tuple(f.index == own, f.cost.self, f.cost.total); });
    if (files.size() > kMaxFiles) files.resize(kMaxFiles);
    for (CodeFile& file : files)
    {
        file.text = CodeLoader::source(code.files[file.index], folders);
        if (file.text) file.colors = colorSource(file.text->lines);
    }
    return files;
}

// The process to start with when nothing is selected.
std::optional<uint32_t> processOfInterest(const AnalysisContext& context)
{
    const ProgramChoice& choice = context.programs();
    if (choice.game()) return choice.game()->process;
    const auto& processes = context.usage().processes;
    return processes.empty() ? std::nullopt : std::optional(processes[0].process);
}

// Takes the function with the most own time whose code is available. That of a driver that is not on this PC, for example, is not.
void chooseFunction(const AnalysisContext& context, const CodeKey& key, std::span<const uint32_t> samples, CodeData& out, std::stop_token stop)
{
    constexpr size_t kTries = 12;
    out.code.error = "Nothing in the selection was sampled in a function whose code can be shown. Choose one in Functions, or find it by name with Ctrl+P.";
    for (const FunctionCost& cost : topBySelf(functionCosts(context.trace(), samples, context.names(), stop), kTries))
    {
        if (stop.stop_requested()) return;
        AnnotatedCode code = annotateCode(context.trace(), samples, context.names(), context.code(), cost.name, key.copy, stop);
        if (!code.code) continue;
        out.function = cost.name;
        out.code = std::move(code);
        return;
    }
}
}

CodeData buildCode(const AnalysisContext& context, const CodeKey& key, std::stop_token stop)
{
    CodeData out{ .scope = key.scope, .function = key.function, .chosenHere = key.function.empty() };
    if (out.chosenHere && !out.scope.process && !out.scope.thread) out.scope.process = processOfInterest(context);
    const std::vector<uint32_t> samples = samplesIn(context.trace(), out.scope, stop);
    if (out.chosenHere) chooseFunction(context, key, samples, out, stop);
    else out.code = annotateCode(context.trace(), samples, context.names(), context.code(), key.function, key.copy, stop);
    out.kind = CodeKinds(context.trace()).of(out.function);
    if (!out.code.code || stop.stop_requested()) return out;
    out.jumps = findJumps(*out.code.code);
    out.files = findFiles(out.code, key.sourceFolders);
    for (uint32_t i = 0; i < out.code.instructions.size(); ++i)
        if (out.code.instructions[i].total) out.hottest.push_back(i);
    std::ranges::stable_sort(out.hottest, std::ranges::greater{}, [&](uint32_t i) { return std::pair(out.code.instructions[i].self, out.code.instructions[i].total); });
    return out;
}

bool comesFrom(const FunctionCode& code, uint32_t instruction, uint32_t file, uint32_t line)
{
    for (uint32_t place = code.instructions[instruction].place; place < code.places.size();)
    {
        const SourcePlace& p = code.places[place];
        if (p.file == file && p.line == line) return true;
        if (p.caller >= place) return false;
        place = p.caller;
    }
    return false;
}
}
