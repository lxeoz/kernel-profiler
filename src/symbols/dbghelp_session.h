#pragma once
#include "model/code.h"

#include <windows.h>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// Internal to symbols: the only place that uses DbgHelp. Several sessions can be used at once from
// different threads.
namespace kprof
{
struct PdbSymbol
{
    std::string name;
    uint32_t start = 0;
};

// Where an instruction comes from: the function itself, or another one that was inlined into it.
struct PdbPlace
{
    std::string function;           // the inlined one; empty for the function itself
    std::string file;               // empty if the PDB does not say
    uint32_t line = 0;
};

// Writes functions of an unnamed namespace always the same way: "(anonymous)::spin". Each version of the
// compiler and of DbgHelp has its own, and one of them has a number that changes with every file.
std::string plainName(std::string name);

class DbgHelpSession
{
public:
    // If it fails, it sets error and finds nothing about any module.
    DbgHelpSession(const std::filesystem::path& cacheDir, std::string& error);
    ~DbgHelpSession();
    DbgHelpSession(const DbgHelpSession&) = delete;
    DbgHelpSession& operator=(const DbgHelpSession&) = delete;

    struct Loaded { bool pdb = false, lines = false; };
    // folders: where to look for the PDB, separated by semicolons.
    Loaded load(uint32_t module, const std::filesystem::path& binary, uint32_t size, const std::wstring& folders);

    // The closest symbol at or before the address, which may be that of another function.
    std::optional<PdbSymbol> symbolAt(uint32_t module, uint32_t rva) const;
    std::optional<uint32_t> addressOf(uint32_t module, const std::string& name) const;
    // Functions inlined at that address, innermost first.
    std::vector<std::string> inlinedAt(uint32_t module, uint32_t rva) const;
    std::vector<PdbPlace> placesAt(uint32_t module, uint32_t rva) const;    // innermost first; the function itself comes last
    void readChecksum(uint32_t module, SourceFile& file) const;

    static std::string undecorated(const std::string& name);    // "?run@Game@@..." -> "Game::run"

private:
    HANDLE session_;
    bool open_ = false;
};
}
