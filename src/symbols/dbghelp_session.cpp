#include "symbols/dbghelp_session.h"
#include "base/error.h"
#include "base/text.h"

#include <dbghelp.h>
#include <algorithm>
#include <atomic>
#include <cctype>

namespace kprof
{
namespace
{
// DbgHelp is not thread-safe, not even between sessions: every call to it in this process takes this lock.
std::mutex g_dbghelp;

// An identifier for each session. DbgHelp does not require it to be a process handle.
HANDLE newSession()
{
    static std::atomic<uintptr_t> next = 0x4B50'0000;
    return reinterpret_cast<HANDLE>(next += 4);
}

// Each module gets its own 4 GB range, so an RVA never falls into another one.
uint64_t baseOf(uint32_t module) { return ((uint64_t)module + 1) << 32; }

struct SymbolBuffer
{
    static constexpr ULONG kMaxName = 1024;
    alignas(SYMBOL_INFOW) char storage[sizeof(SYMBOL_INFOW) + kMaxName * sizeof(wchar_t)]{};
    SYMBOL_INFOW* info = reinterpret_cast<SYMBOL_INFOW*>(storage);
    SymbolBuffer()
    {
        info->SizeOfStruct = sizeof(SYMBOL_INFOW);
        info->MaxNameLen = kMaxName;
    }
};

// A PDB with more levels than this is damaged.
constexpr DWORD kMaxInlineDepth = 64;

// Returns how many inlined functions there are at the address, and the context of the first one. Needs the lock.
DWORD inlineContexts(HANDLE session, uint64_t address, DWORD& first)
{
    const DWORD count = SymAddrIncludeInlineTrace(session, address);
    DWORD index = 0;
    if (!count || count > kMaxInlineDepth || !SymQueryInlineTrace(session, address, INLINE_FRAME_CONTEXT_INIT, address, address, &first, &index)) return 0;
    return count;
}

constexpr std::string_view kAnonymous = "(anonymous)::";

struct NameSearch
{
    uint64_t from = 0, to = 0;
    std::string_view wanted;
    std::optional<uint64_t> found;
};
BOOL CALLBACK compareName(PSYMBOL_INFOW info, ULONG, PVOID context)
{
    NameSearch& search = *static_cast<NameSearch*>(context);
    if (info->Address < search.from || info->Address >= search.to || plainName(narrow(info->Name)) != search.wanted) return TRUE;
    search.found = info->Address;
    return FALSE;
}
}

std::string plainName(std::string name)
{
    constexpr std::string_view kWords[] = { "`anonymous namespace'::", "`anonymous-namespace'::", "(anonymous namespace)::" };
    for (std::string_view words : kWords)
        for (size_t at = 0; (at = name.find(words, at)) != std::string::npos; at += kAnonymous.size()) name.replace(at, words.size(), kAnonymous);
    // As a number: "?A0x6eafe166::", sometimes without the question mark.
    constexpr std::string_view kNumbered = "A0x";
    for (size_t at = 0; (at = name.find(kNumbered, at)) != std::string::npos;)
    {
        size_t start = at, end = at + kNumbered.size();
        while (end < name.size() && std::isxdigit((unsigned char)name[end])) ++end;
        if (start && name[start - 1] == '?') --start;
        const bool whole = !start || !(std::isalnum((unsigned char)name[start - 1]) || name[start - 1] == '_');
        if (!whole || end == at + kNumbered.size() || name.compare(end, 2, "::") != 0) { at = end; continue; }
        name.replace(start, end + 2 - start, kAnonymous);
        at = start + kAnonymous.size();
    }
    return name;
}

DbgHelpSession::DbgHelpSession(const std::filesystem::path& cacheDir, std::string& error) : session_(newSession())
{
    std::scoped_lock lock(g_dbghelp);
    // Without IGNORE_CVREC, DbgHelp opens the PDB path written in the binary, and if it is a network
    // path (\\server\...) it sends the user's credentials there.
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS | SYMOPT_EXACT_SYMBOLS
        | SYMOPT_IGNORE_CVREC | SYMOPT_IGNORE_NT_SYMPATH | SYMOPT_LOAD_LINES);
    open_ = SymInitializeW(session_, cacheDir.c_str(), FALSE);
    if (!open_) error = "Could not start DbgHelp: " + describeWin32(GetLastError());
}

DbgHelpSession::~DbgHelpSession()
{
    if (!open_) return;
    std::scoped_lock lock(g_dbghelp);
    SymCleanup(session_);
}

DbgHelpSession::Loaded DbgHelpSession::load(uint32_t module, const std::filesystem::path& binary, uint32_t size, const std::wstring& folders)
{
    if (!open_) return {};
    std::scoped_lock lock(g_dbghelp);
    if (!SymSetSearchPathW(session_, folders.c_str())) return {};
    if (!SymLoadModuleExW(session_, nullptr, binary.c_str(), nullptr, baseOf(module), size, nullptr, 0)) return {};
    IMAGEHLP_MODULEW64 info{};
    info.SizeOfStruct = sizeof(info);
    // Without a PDB, DbgHelp uses the exports, which would give wrong names.
    const bool pdb = SymGetModuleInfoW64(session_, baseOf(module), &info) && info.SymType == SymPdb;
    if (!pdb) SymUnloadModule64(session_, baseOf(module));
    return { pdb, pdb && info.LineNumbers };
}

std::optional<PdbSymbol> DbgHelpSession::symbolAt(uint32_t module, uint32_t rva) const
{
    SymbolBuffer symbol;
    DWORD64 displacement = 0;
    std::scoped_lock lock(g_dbghelp);
    if (!SymFromAddrW(session_, baseOf(module) + rva, &displacement, symbol.info)) return {};
    return PdbSymbol{ plainName(narrow(symbol.info->Name)), displacement <= rva ? rva - (uint32_t)displacement : 0 };
}

std::optional<uint32_t> DbgHelpSession::addressOf(uint32_t module, const std::string& name) const
{
    IMAGEHLP_MODULEW64 info{};
    info.SizeOfStruct = sizeof(info);
    SymbolBuffer symbol;
    std::scoped_lock lock(g_dbghelp);
    // The name of the module goes first, so that it only looks in that one.
    if (!SymGetModuleInfoW64(session_, baseOf(module), &info)) return {};
    if (const size_t anonymous = name.rfind(kAnonymous); anonymous != std::string::npos)
    {
        // DbgHelp writes unnamed namespaces in another way: look among all the names with the same ending.
        NameSearch search{ baseOf(module), baseOf(module + 1), name, {} };
        std::string mask = name.substr(anonymous + kAnonymous.size());
        std::ranges::replace_if(mask, [](char c) { return std::string_view("*?[]#+").contains(c); }, '?');
        SymEnumSymbolsW(session_, baseOf(module), widen("*" + mask).c_str(), compareName, &search);
        return search.found ? std::optional((uint32_t)(*search.found - baseOf(module))) : std::nullopt;
    }
    if (!SymFromNameW(session_, (std::wstring(info.ModuleName) + L"!" + widen(name)).c_str(), symbol.info)) return {};
    if (symbol.info->Address < baseOf(module) || symbol.info->Address >= baseOf(module + 1)) return {};
    return (uint32_t)(symbol.info->Address - baseOf(module));
}

std::vector<std::string> DbgHelpSession::inlinedAt(uint32_t module, uint32_t rva) const
{
    const uint64_t address = baseOf(module) + rva;
    std::vector<std::string> out;
    std::scoped_lock lock(g_dbghelp);
    DWORD context = 0;
    const DWORD count = inlineContexts(session_, address, context);
    for (DWORD i = 0; i < count; ++i)
    {
        SymbolBuffer symbol;
        DWORD64 displacement = 0;
        if (SymFromInlineContextW(session_, address, context + i, &displacement, symbol.info)) out.push_back(plainName(narrow(symbol.info->Name)));
    }
    return out;
}

std::vector<PdbPlace> DbgHelpSession::placesAt(uint32_t module, uint32_t rva) const
{
    // Line numbers that the compiler gives to instructions that come from no line.
    constexpr DWORD kNoLine = 0xF00F00, kNoStep = 0xFEEFEE;
    const uint64_t address = baseOf(module) + rva;
    std::vector<PdbPlace> out;
    std::scoped_lock lock(g_dbghelp);
    DWORD context = 0;
    const DWORD count = inlineContexts(session_, address, context);
    for (DWORD i = 0; i <= count; ++i)
    {
        PdbPlace place;
        if (i < count)
        {
            SymbolBuffer symbol;
            DWORD64 displacement = 0;
            if (!SymFromInlineContextW(session_, address, context + i, &displacement, symbol.info)) continue;
            place.function = plainName(narrow(symbol.info->Name));
        }
        IMAGEHLP_LINEW64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD offset = 0;
        const BOOL found = count ? SymGetLineFromInlineContextW(session_, address, context + i, 0, &offset, &line) : SymGetLineFromAddrW64(session_, address, &offset, &line);
        if (found && line.FileName && line.LineNumber && line.LineNumber != kNoLine && line.LineNumber != kNoStep)
        {
            place.file = narrow(line.FileName);
            place.line = line.LineNumber;
        }
        out.push_back(std::move(place));
    }
    return out;
}

void DbgHelpSession::readChecksum(uint32_t module, SourceFile& file) const
{
    DWORD kind = 0, size = 0;
    BYTE data[64];
    std::scoped_lock lock(g_dbghelp);
    if (!SymGetSourceFileChecksumW(session_, baseOf(module), widen(file.path).c_str(), &kind, data, sizeof(data), &size) || size > sizeof(data)) return;
    // The kinds of checksum of the PDB format, and the size of each one.
    if (kind == 1 && size == 16) file.kind = ChecksumKind::Md5;
    else if (kind == 2 && size == 20) file.kind = ChecksumKind::Sha1;
    else if (kind == 3 && size == 32) file.kind = ChecksumKind::Sha256;
    else return;
    file.checksum.assign(data, data + size);
}

std::string DbgHelpSession::undecorated(const std::string& name)
{
    if (!name.starts_with('?')) return name;
    char out[1024]{};
    std::scoped_lock lock(g_dbghelp);
    return UnDecorateSymbolName(name.c_str(), out, sizeof(out), UNDNAME_NAME_ONLY) ? plainName(out) : name;
}
}
