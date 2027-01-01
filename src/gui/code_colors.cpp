#include "gui/code_colors.h"

#include <algorithm>
#include <array>
#include <cctype>

namespace kprof::gui
{
namespace
{
constexpr auto kKeywords = [] {
    std::string_view all[] = {
    "alignas", "alignof", "and", "asm", "async", "await", "break", "case", "catch", "class", "co_await", "co_return", "co_yield", "concept", "const",
    "const_cast", "consteval", "constexpr", "constinit", "continue", "decltype", "default", "defer", "delete", "do", "dynamic_cast", "else", "enum", "explicit",
    "export", "extern", "false", "final", "finally", "fn", "for", "foreach", "friend", "goto", "if", "impl", "import", "in", "inline", "internal", "let", "loop",
    "match", "module", "mut", "mutable", "namespace", "new", "noexcept", "not", "null", "nullptr", "operator", "or", "out", "override", "private",
    "protected", "pub", "public", "readonly", "ref", "register", "reinterpret_cast", "requires", "return", "sealed", "self", "sizeof", "static", "static_assert",
    "static_cast", "struct", "switch", "template", "this", "thread_local", "throw", "trait", "true", "try", "typedef", "typeid", "typename", "union", "unsafe",
    "use", "using", "virtual", "volatile", "where", "while", "yield",
    "__assume", "__cdecl", "__declspec", "__except", "__fastcall", "__finally", "__forceinline", "__restrict", "__stdcall", "__try", "__vectorcall",
    };
    std::ranges::sort(all);
    return std::to_array(all);
}();
constexpr std::string_view kTypes[] = {
    "__int128", "__int16", "__int32", "__int64", "__int8", "__m128", "__m128d", "__m128i", "__m256", "__m256d", "__m256i",
    "auto", "bool", "byte", "char", "char16_t", "char32_t", "char8_t", "decimal", "double", "f32", "f64", "float", "i16", "i32", "i64", "i8", "int", "long",
    "object", "sbyte", "short", "signed", "string", "u16", "u32", "u64", "u8", "uint", "ulong", "unsigned", "ushort", "usize", "var", "void", "wchar_t",
};
constexpr std::string_view kSizes[] = { "byte", "dword", "far", "fword", "oword", "ptr", "qword", "short", "tbyte", "word", "xmmword", "ymmword", "zmmword" };
constexpr std::string_view kRegisters[] = {
    "ah", "al", "ax", "bh", "bl", "bp", "bpl", "bx", "ch", "cl", "cs", "cx", "dh", "di", "dil", "dl", "ds", "dx", "eax", "ebp", "ebx", "ecx", "edi", "edx",
    "eip", "es", "esi", "esp", "fs", "gs", "rax", "rbp", "rbx", "rcx", "rdi", "rdx", "rip", "rsi", "rsp", "si", "sil", "sp", "spl", "ss",
};
constexpr std::string_view kNumberedRegisters[] = { "bnd", "cr", "dr", "k", "mm", "r", "st", "tmm", "xmm", "ymm", "zmm" };
static_assert(std::ranges::is_sorted(kTypes) && std::ranges::is_sorted(kSizes) && std::ranges::is_sorted(kRegisters));

bool digit(char c) { return c >= '0' && c <= '9'; }
bool starts(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' || (unsigned char)c >= 0x80; }
bool follows(char c) { return starts(c) || digit(c); }

bool isRegister(std::string_view word)
{
    if (std::ranges::binary_search(kRegisters, word)) return true;
    const size_t number = word.find_first_of("0123456789");
    if (number == word.npos || !std::ranges::contains(kNumberedRegisters, word.substr(0, number))) return false;
    size_t end = number;
    while (end < word.size() && digit(word[end])) ++end;
    // r8d, r8w, r8b
    return end - number <= 2 && (end == word.size() || (word[0] == 'r' && end + 1 == word.size() && std::string_view("bdwl").contains(word[end])));
}

class SourceLine
{
public:
    SourceLine(std::string_view line, SourceState& state) : line_(line), state_(state) {}

    CodeColors color()
    {
        finishWhatWasOpen();
        const size_t first = line_.find_first_not_of(" \t", at_);
        if (!at_ && first != line_.npos && line_[first] == '#') directive(first);
        while (at_ < line_.size()) next();
        return std::move(out_);
    }

private:
    char peek(size_t offset = 0) const { return at_ + offset < line_.size() ? line_[at_ + offset] : '\0'; }
    void paint(size_t end, CodeColor color)
    {
        end = std::min(end, line_.size());
        if (end > at_) out_.push_back({ (uint32_t)at_, (uint32_t)end, color });
        at_ = std::max(at_, end);
    }

    void finishWhatWasOpen()
    {
        if (state_.comment) comment(0);
        else if (!state_.rawEnd.empty()) raw(0);
    }

    // A comment that starts at the current position. `skip` is the length of its opening mark.
    void comment(size_t skip)
    {
        const size_t end = line_.find("*/", at_ + skip);
        state_.comment = end == line_.npos;
        paint(state_.comment ? line_.size() : end + 2, CodeColor::Comment);
    }

    void raw(size_t skip)
    {
        const size_t end = line_.find(state_.rawEnd, std::min(at_ + skip, line_.size()));
        const size_t closed = end == line_.npos ? line_.size() : end + state_.rawEnd.size();
        if (end != line_.npos) state_.rawEnd.clear();
        paint(closed, CodeColor::String);
    }

    void directive(size_t first)
    {
        at_ = first;
        size_t end = line_.find_first_not_of(" \t", first + 1);
        while (end < line_.size() && follows(line_[end])) ++end;
        const bool include = line_.substr(first, end - first).ends_with("include");
        paint(end, CodeColor::Directive);
        const size_t open = line_.find_first_not_of(" \t", at_);
        if (!include || open == line_.npos || line_[open] != '<') return;
        const size_t close = line_.find('>', open);
        at_ = open;
        paint(close == line_.npos ? line_.size() : close + 1, CodeColor::String);
    }

    void quoted(size_t from)
    {
        const char quote = line_[from];
        size_t end = from + 1;
        while (end < line_.size() && line_[end] != quote) end += line_[end] == '\\' ? 2 : 1;
        paint(end + 1, CodeColor::String);
    }

    void number()
    {
        size_t end = at_ + 1;
        const bool hex = line_[at_] == '0' && (peek(1) == 'x' || peek(1) == 'X');
        for (; end < line_.size(); ++end)
        {
            const char c = line_[end], before = line_[end - 1];
            const bool exponent = (c == '+' || c == '-') && (hex ? before == 'p' || before == 'P' : before == 'e' || before == 'E');
            const bool separator = c == '\'' && end + 1 < line_.size() && std::isxdigit((unsigned char)line_[end + 1]);
            if (!follows(c) && c != '.' && !exponent && !separator) break;
        }
        paint(end, CodeColor::Number);
    }

    void word()
    {
        size_t end = at_;
        while (end < line_.size() && follows(line_[end])) ++end;
        const std::string_view name = line_.substr(at_, end - at_);
        if (end < line_.size() && (line_[end] == '"' || line_[end] == '\'') && (name == "L" || name == "u" || name == "U" || name == "u8" || name.ends_with('R')))
        {
            if (!name.ends_with('R') || line_[end] != '"') return quoted(end);
            const size_t open = line_.find('(', end);
            if (open == line_.npos) return quoted(end);
            state_.rawEnd = ")" + std::string(line_.substr(end + 1, open - end - 1)) + "\"";
            return raw(open - at_);
        }
        paint(end, colorOf(name, end));
    }

    CodeColor colorOf(std::string_view name, size_t end)
    {
        const std::string_view before = line_.substr(0, end - name.size());
        const bool declares = std::exchange(declares_, name == "class" || name == "struct" || name == "enum" || name == "union" || name == "namespace");
        if (std::ranges::binary_search(kKeywords, name)) return declares_ |= declares && name == "class", CodeColor::Keyword;
        if (std::ranges::binary_search(kTypes, name)) return CodeColor::Type;
        const size_t next = line_.find_first_not_of(' ', end);
        const std::string_view after = next == line_.npos ? std::string_view() : line_.substr(next);
        if (after.starts_with('(')) return CodeColor::Function;
        if (before.ends_with('.') || before.ends_with("->")) return CodeColor::Plain;           // a member, even if its name looks like that of a type
        if (declares || name.ends_with("_t") || after.starts_with("::") || before.ends_with("std::")) return CodeColor::Type;
        const bool lower = std::ranges::any_of(name, [](char c) { return c >= 'a' && c <= 'z'; });
        return name[0] >= 'A' && name[0] <= 'Z' && lower ? CodeColor::Type : CodeColor::Plain;
    }

    void next()
    {
        const char c = line_[at_];
        if (c == '/' && peek(1) == '/') paint(line_.size(), CodeColor::Comment);
        else if (c == '/' && peek(1) == '*') comment(2);
        else if (c == '"' || c == '\'') quoted(at_);
        else if (digit(c) || (c == '.' && digit(peek(1)))) number();
        else if (starts(c)) word();
        else ++at_;
    }

    std::string_view line_;
    SourceState& state_;
    CodeColors out_;
    size_t at_ = 0;
    bool declares_ = false;                 // the last word was one like "struct", and the name of a type follows
};
}

CodeColors colorSource(std::string_view line, SourceState& state) { return SourceLine(line, state).color(); }

std::vector<CodeColors> colorSource(const std::vector<std::string>& lines)
{
    std::vector<CodeColors> out;
    out.reserve(lines.size());
    SourceState state;
    for (const std::string& line : lines) out.push_back(colorSource(line, state));
    return out;
}

CodeColors colorOperands(std::string_view operands)
{
    CodeColors out;
    for (size_t at = 0; at < operands.size();)
    {
        const char c = operands[at];
        size_t end = at + 1;
        CodeColor color = CodeColor::Symbol;
        if (digit(c))
        {
            while (end < operands.size() && std::isalnum((unsigned char)operands[end])) ++end;
            color = CodeColor::Number;
        }
        else if (starts(c) || c == '?' || c == '@')
        {
            // The names of functions include their scope, and those made by the compiler can have any of these symbols.
            while (end < operands.size() && (follows(operands[end]) || std::string_view("?@!~.").contains(operands[end]) || (operands[end] == ':' && (operands[end - 1] == ':' || operands.substr(end).starts_with("::"))))) ++end;
            const std::string_view word = operands.substr(at, end - at);
            color = isRegister(word) ? CodeColor::Register : std::ranges::binary_search(kSizes, word) ? CodeColor::Symbol : CodeColor::Function;
        }
        else if (c == ' ') { ++at; continue; }
        if (!out.empty() && out.back().end == at && out.back().color == color) out.back().end = (uint32_t)end;
        else out.push_back({ (uint32_t)at, (uint32_t)end, color });
        at = end;
    }
    return out;
}
}
