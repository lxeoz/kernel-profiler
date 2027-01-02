#pragma once
#include "model/trace.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Removes private information from the texts of a report. A capture contains the name of the Windows user in its paths
// and the name of every program that was open, and a report about a game does not need them.
namespace kprof
{
struct ReportNamesOptions
{
    std::vector<std::string> privateWords;  // the names of the user and of the PC: removed from any text
    bool allPrograms = false;
    std::vector<uint32_t> programs;         // without allPrograms, the only ones to name. Indices in Trace::processes
};

class ReportNames
{
public:
    ReportNames(const Trace& trace, const ReportNamesOptions& options);

    // A text without folders, private words or the programs that must not be named. The result is plain text: escape it
    // before writing it to a page.
    std::string clean(std::string_view text) const;
    std::string program(uint32_t process) const;            // the name of its file
    std::string label(uint32_t process) const;              // with its services, if it has any
    bool named(uint32_t process) const;
    // How many different programs must not be named.
    size_t unnamed() const { return hidden_.size(); }

private:
    std::string withoutTheirThreads(std::string_view text) const;
    std::string withoutTheirServices(std::string_view text) const;

    const Trace& trace_;
    // Names of threads of the hidden programs, by how a sentence mentions their program: " of other.exe (123)".
    std::vector<std::pair<std::string, std::vector<std::string>>> threads_;
    // How a text calls each hidden program that has Windows services in it, and the same without them.
    std::vector<std::pair<std::string, std::string>> services_;
    std::vector<std::string> private_;
    std::vector<std::string> hidden_;       // names of programs, longest first
};

// Names of Windows users, taken from the paths of the capture: what follows \Users\.
std::vector<std::string> usersInPaths(const Trace& trace);
std::string withoutFolders(std::string_view text);      // "read C:\Users\me\a.pak" -> "read a.pak"

// Safe as text and as the value of a quoted attribute. It also removes invisible characters and the ones that change
// the direction of the text.
std::string escapeHtml(std::string_view text);
}
