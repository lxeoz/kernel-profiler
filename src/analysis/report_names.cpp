#include "analysis/report_names.h"
#include "analysis/cpu_usage.h"
#include "analysis/culprit_names.h"
#include "analysis/known_software.h"
#include "analysis/process_label.h"
#include "base/text.h"

#include <algorithm>
#include <format>
#include <map>
#include <ranges>
#include <set>

namespace kprof
{
namespace
{
constexpr std::string_view kNoName = "(hidden)", kOther = "another program";
// User names that are also common words: they reveal nothing, and hiding them would break the sentences of the report.
constexpr std::string_view kEverydayWords[] = { "pc", "user", "windows", "game", "frame", "disk", "screen", "program", "processor", "memory", "public", "default", "all users", "default user" };
constexpr size_t kLongName = 5;             // letters from which a name is also replaced inside other words

char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
bool inWord(char c) { return (c >= '0' && c <= '9') || (lower(c) >= 'a' && lower(c) <= 'z') || (unsigned char)c >= 0x80; }

size_t findNoCase(std::string_view text, std::string_view wanted, size_t from)
{
    const auto at = std::ranges::search(text.substr(std::min(from, text.size())), wanted, [](char a, char b) { return lower(a) == lower(b); });
    return at.empty() ? std::string_view::npos : (size_t)(at.data() - text.data());
}

void replaceWord(std::string& text, std::string_view word, std::string_view with, bool insideToo)
{
    for (size_t at = 0; (at = findNoCase(text, word, at)) != std::string::npos;)
    {
        const size_t end = at + word.size();
        const bool alone = (!at || !inWord(text[at - 1]) || !inWord(word.front())) && (end == text.size() || !inWord(text[end]) || !inWord(word.back()));
        if (!alone && !insideToo) { ++at; continue; }
        text.replace(at, word.size(), with);
        at += with.size();
    }
}

void addWord(std::vector<std::string>& words, std::string word)
{
    if (word.size() < 2 || std::ranges::any_of(kEverydayWords, [&](std::string_view w) { return equalsNoCase(w, word); })) return;
    if (std::ranges::none_of(words, [&](const std::string& w) { return equalsNoCase(w, word); })) words.push_back(std::move(word));
}

// Adds a name and its variants: its parts, because a first name or a surname can appear alone, and each of them in
// lower and upper case, because the search only ignores case in the English alphabet.
void addName(std::vector<std::string>& words, const std::string& name)
{
    constexpr size_t kShortestPart = 3;
    std::vector<std::string> parts{ name };
    if (name.contains(' '))
        for (const auto part : std::views::split(name, ' '))
            if (std::ranges::distance(part) >= (ptrdiff_t)kShortestPart) parts.emplace_back(part.begin(), part.end());
    for (const std::string& part : parts)
        for (const std::string& form : { part, lowerCase(part), upperCase(part) }) addWord(words, form);
}

void longestFirst(std::vector<std::string>& words) { std::ranges::stable_sort(words, std::greater{}, &std::string::size); }
}

std::vector<std::string> usersInPaths(const Trace& trace)
{
    std::vector<std::string> users;
    auto look = [&](const std::wstring& path) {
        constexpr std::wstring_view kUsers = L"\\users\\";
        for (size_t i = 0; i + kUsers.size() < path.size(); ++i)
        {
            if (path[i] != L'\\' || !startsWithNoCase(std::wstring_view(path).substr(i), kUsers)) continue;
            const size_t from = i + kUsers.size(), to = path.find(L'\\', from);
            if (to != std::wstring::npos) addWord(users, narrow(std::wstring_view(path).substr(from, to - from)));
            return;
        }
    };
    for (const Module& module : trace.modules) look(module.path);
    for (const std::wstring& file : trace.files) look(file);
    return users;
}

std::string withoutFolders(std::string_view text)
{
    std::string out;
    while (!text.empty())
    {
        // A path starts at its drive or at a backslash. Folders can have spaces, so it ends at the first character that
        // a path cannot contain.
        constexpr std::string_view kNotInPaths = "\"<>|*?\n\r\t";
        size_t slash = text.find('\\');
        if (const size_t drive = text.find(":/"); drive != std::string_view::npos && drive < slash) slash = drive + 1;
        if (slash == std::string_view::npos) { out += text; break; }
        size_t start = slash;
        while (start && text[start - 1] != ' ' && !kNotInPaths.contains(text[start - 1]) && text[start - 1] != '(' && text[start - 1] != '\'') --start;
        const size_t end = std::min(text.find_first_of(kNotInPaths, slash), text.size());
        const size_t last = text.substr(0, end).find_last_of(text[slash] == '/' ? "/\\" : "\\");
        out += text.substr(0, start);
        text.remove_prefix(last + 1);
    }
    return out;
}

std::string escapeHtml(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + 16);
    for (size_t i = 0; i < text.size(); ++i)
    {
        const unsigned char c = (unsigned char)text[i];
        switch (c)
        {
        case '&': out += "&amp;"; continue;
        case '<': out += "&lt;"; continue;
        case '>': out += "&gt;"; continue;
        case '"': out += "&quot;"; continue;
        case '\'': out += "&#39;"; continue;
        }
        if (c < 0x20 || c == 0x7F) { out += ' '; continue; }
        // U+200B to U+200F, U+202A to U+202E and U+2066 to U+2069
        if (c == 0xE2 && i + 2 < text.size())
        {
            const unsigned char second = (unsigned char)text[i + 1], third = (unsigned char)text[i + 2];
            if ((second == 0x80 && ((third >= 0x8B && third <= 0x8F) || (third >= 0xAA && third <= 0xAE))) || (second == 0x81 && third >= 0xA6 && third <= 0xA9)) { i += 2; continue; }
        }
        out += (char)c;
    }
    return out;
}

ReportNames::ReportNames(const Trace& trace, const ReportNamesOptions& options) : trace_(trace)
{
    for (const std::string& word : options.privateWords) addName(private_, word);
    for (const std::string& user : usersInPaths(trace)) addName(private_, user);
    longestFirst(private_);
    if (options.allPrograms) return;

    auto allowed = [&](const std::string& name) {
        return std::ranges::any_of(options.programs, [&](uint32_t p) { return p < trace.processes.size() && equalsNoCase(trace.processes[p].name, name); });
    };
    std::set<std::string> seen;
    for (const Process& process : trace.processes)
        // System and Idle are on every PC, and a very short name could be part of any sentence.
        if (process.pid != kIdlePid && process.pid != kSystemProcess && process.name.size() > 2 && seen.insert(process.name).second && !allowed(process.name)) hidden_.push_back(process.name);
    longestFirst(hidden_);

    for (uint32_t i = 0; i < trace.processes.size(); ++i)
    {
        const Process& process = trace.processes[i];
        if (const std::string label = processLabel(process); label != process.name && !named(i))
        {
            services_.emplace_back(processLabelWithPid(process), std::format("{} ({})", process.name, process.pid));
            services_.emplace_back(label, process.name);
        }
    }

    std::map<uint32_t, std::vector<std::string>> threads;
    for (uint32_t i = 0; i < trace.threads.size(); ++i)
    {
        const Thread& thread = trace.threads[i];
        if (thread.process >= trace.processes.size() || named(thread.process)) continue;
        // The number of a thread alone says nothing, but the module that it started in can be as telling as a name.
        if (!thread.name.empty() || !threadOrigin(trace, i).empty()) threads[thread.process].push_back(threadLabel(trace, i));
    }
    for (auto& [process, names] : threads)
    {
        longestFirst(names);
        threads_.emplace_back(std::format(" of {} ({})", trace.processes[process].name, trace.processes[process].pid), std::move(names));
    }
}

// The name of a thread can reveal its program. It is said before it, "X of other.exe (123)", or after it with its part of a
// cause: "threads of other.exe (123), mostly X", ", all of them X", "threads of other.exe (123) (X 62%, Y 38%)" or the same
// with a colon. Without a name of its own it is "thread 456 (module.dll)".
std::string ReportNames::withoutTheirThreads(std::string_view text) const
{
    std::string out(text);
    if (!out.contains(" of ")) return out;
    constexpr std::string_view kThread = "thread ", kThreadFirst = "Thread ", kNobody = "a thread";
    const auto hideAfter = [&](size_t at, const std::vector<std::string>& names) {
        constexpr std::string_view kBefore[] = { ", mostly ", ", all of them ", " (", ": " };
        const auto before = std::ranges::find_if(kBefore, [&](std::string_view b) { return std::string_view(out).substr(at).starts_with(b); });
        if (before == std::end(kBefore)) return;
        at += before->size();
        const bool list = before->size() == 2;
        while (true)
        {
            std::string_view rest = std::string_view(out).substr(at);
            const size_t prefix = rest.starts_with(kThread) ? kThread.size() : 0;
            rest.remove_prefix(prefix);
            const auto name = std::ranges::find_if(names, [&](const std::string& n) { return rest.starts_with(n) && (rest.size() == n.size() || !inWord(n.back()) || !inWord(rest[n.size()])); });
            if (name != names.end()) { out.replace(at, prefix + name->size(), kNobody); at += kNobody.size(); }
            constexpr std::string_view kNext = "%, ";
            const size_t part = list ? out.find('%', at) : std::string::npos;
            if (part == std::string::npos || !std::string_view(out).substr(part).starts_with(kNext)) return;
            at = part + kNext.size();
        }
    };
    for (const auto& [owner, names] : threads_)
        for (size_t at = 0; (at = out.find(owner, at)) != std::string::npos;)
        {
            hideAfter(at + owner.size(), names);
            const std::string_view before = std::string_view(out).substr(0, at);
            const auto name = std::ranges::find_if(names, [&](const std::string& n) { return before.ends_with(n); });
            if (name == names.end()) { at += owner.size(); continue; }
            size_t from = at - name->size();
            if (const std::string_view rest = before.substr(0, from); rest.ends_with(kThread) || rest.ends_with(kThreadFirst)) from -= kThread.size();
            const std::string_view nobody = !from || before.substr(0, from).ends_with(". ") ? "A thread" : kNobody;
            out.replace(from, at - from, nobody);
            at = from + nobody.size() + owner.size();
        }
    return out;
}

std::string ReportNames::withoutTheirServices(std::string_view text) const
{
    std::string out(text);
    for (const auto& [label, name] : services_)
        for (size_t at = 0; (at = out.find(label, at)) != std::string::npos; at += name.size()) out.replace(at, label.size(), name);
    return out;
}

std::string ReportNames::clean(std::string_view text) const
{
    std::string out = withoutFolders(withoutTheirThreads(withoutTheirServices(text)));
    for (const std::string& name : hidden_)
    {
        if (findNoCase(out, name, 0) == std::string::npos) continue;
        const std::string label = withLabel(name, knownProcess(name));
        if (label != name) replaceWord(out, label, kOther, false);
        replaceWord(out, name, kOther, false);
    }
    for (const std::string& word : private_) replaceWord(out, word, kNoName, word.size() >= kLongName);
    return out;
}

bool ReportNames::named(uint32_t process) const
{
    return process < trace_.processes.size() && !std::ranges::contains(hidden_, trace_.processes[process].name);
}

std::string ReportNames::label(uint32_t process) const
{
    return process < trace_.processes.size() ? clean(processLabel(trace_.processes[process])) : program(process);
}

std::string ReportNames::program(uint32_t process) const
{
    return process < trace_.processes.size() ? clean(trace_.processes[process].name) : std::string("an unknown program");
}
}
