#pragma once
#include <windows.h>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace kprof::gui
{
// Empty if the user cancels. Needs COM and must not be called inside a frame.
std::optional<std::filesystem::path> askForTrace(HWND owner, const wchar_t* title);

struct FileType { const wchar_t* name; const wchar_t* pattern; };       // L"*.a;*.b"
// The same, for one or several files of any type.
std::vector<std::filesystem::path> askForFiles(HWND owner, const wchar_t* title, std::span<const FileType> types, bool several);
std::optional<std::filesystem::path> askForFolder(HWND owner, const wchar_t* title, const std::filesystem::path& current = {});     // where to begin
// Where to save. extension, without the dot, is added if the user leaves it out.
std::optional<std::filesystem::path> askWhereToSave(HWND owner, const wchar_t* title, std::span<const FileType> types, const wchar_t* name, const wchar_t* extension);
}
